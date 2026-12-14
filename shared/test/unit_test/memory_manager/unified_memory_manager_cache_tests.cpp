/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/svm_allocation_cache.h"
#include "shared/source/memory_manager/unified_memory_reuse_cleaner.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/helpers/raii_product_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_ail_configuration.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_cpu_page_fault_manager.h"
#include "shared/test/common/mocks/mock_debugger.h"
#include "shared/test/common/mocks/mock_deferred_deleter.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_os_context.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_sub_device.h"
#include "shared/test/common/mocks/mock_svm_manager.h"
#include "shared/test/common/mocks/mock_usm_memory_reuse_cleaner.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "gtest/gtest.h"
namespace NEO {

extern ApiSpecificConfig::ApiType apiTypeForUlts;

TEST(SortedVectorBasedAllocationTrackerTests, givenSortedVectorBasedAllocationTrackerWhenInsertRemoveAndGetThenStoreDataProperly) {
    SvmAllocationData data(1u);
    SVMAllocsManager::SortedVectorBasedAllocationTracker tracker;

    MockGraphicsAllocation graphicsAllocations[] = {{reinterpret_cast<void *>(0x1 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x2 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x3 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x4 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x5 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x6 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x7 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x8 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0x9 * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k},
                                                    {reinterpret_cast<void *>(0xA * MemoryConstants::pageSize64k), MemoryConstants::pageSize64k}};
    const auto graphicsAllocationsSize = sizeof(graphicsAllocations) / sizeof(MockGraphicsAllocation);
    for (uint32_t i = graphicsAllocationsSize - 1; i >= graphicsAllocationsSize / 2; --i) {
        data.gpuAllocations.addAllocation(&graphicsAllocations[i]);
        data.device = reinterpret_cast<Device *>(graphicsAllocations[i].getGpuAddress());
        tracker.insert(reinterpret_cast<void *>(data.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress()), data);
    }
    for (uint32_t i = 0; i < graphicsAllocationsSize / 2; ++i) {
        data.gpuAllocations.addAllocation(&graphicsAllocations[i]);
        data.device = reinterpret_cast<Device *>(graphicsAllocations[i].getGpuAddress());
        tracker.insert(reinterpret_cast<void *>(data.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress()), data);
    }

    EXPECT_EQ(tracker.getNumAllocs(), graphicsAllocationsSize);
    for (uint64_t i = 0; i < graphicsAllocationsSize; ++i) {
        EXPECT_EQ((i + 1) * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].first));
        EXPECT_EQ((i + 1) * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].second->device));
    }

    auto addr1 = reinterpret_cast<void *>(graphicsAllocations[7].getGpuAddress());
    auto data1 = tracker.get(addr1);
    EXPECT_EQ(data1->device, addr1);

    MockGraphicsAllocation graphicsAlloc{reinterpret_cast<void *>(0x0), MemoryConstants::pageSize64k};
    data.gpuAllocations.addAllocation(&graphicsAlloc);
    data.device = reinterpret_cast<Device *>(graphicsAlloc.getGpuAddress());
    tracker.insert(reinterpret_cast<void *>(data.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress()), data);

    EXPECT_EQ(tracker.getNumAllocs(), graphicsAllocationsSize + 1);
    for (uint64_t i = 0; i < graphicsAllocationsSize + 1; ++i) {
        EXPECT_EQ(i * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].first));
        EXPECT_EQ(i * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].second->device));
    }
    EXPECT_EQ(data1->device, addr1);

    auto addr2 = reinterpret_cast<void *>(graphicsAllocations[1].getGpuAddress());
    auto data2 = tracker.get(addr2);
    EXPECT_EQ(data1->device, addr1);
    EXPECT_EQ(data2->device, addr2);
    tracker.remove(addr2);
    EXPECT_EQ(tracker.getNumAllocs(), graphicsAllocationsSize);
    for (uint64_t i = 0; i < graphicsAllocationsSize; ++i) {
        if (i < 2) {
            EXPECT_EQ(i * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].first));
            EXPECT_EQ(i * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].second->device));
        } else {
            EXPECT_EQ((i + 1) * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].first));
            EXPECT_EQ((i + 1) * MemoryConstants::pageSize64k, reinterpret_cast<uint64_t>(tracker.allocations[static_cast<uint32_t>(i)].second->device));
        }
    }
    EXPECT_EQ(data1->device, addr1);

    tracker.allocations.clear();
}

using SvmAllocationCacheSimpleTest = ::testing::Test;

TEST(SvmAllocationCacheSimpleTest, givenDifferentSizesWhenCheckingIfAllocUtilizationAllowedThenReturnCorrectValue) {
    using SvmAllocationCache = SVMAllocsManager::SvmAllocationCache;
    static constexpr size_t allocationSizeBasis = SvmAllocationCache::minimalSizeToCheckUtilization;
    EXPECT_TRUE(SvmAllocationCache::allocUtilizationAllows(1u, allocationSizeBasis - 1));
    EXPECT_TRUE(SvmAllocationCache::allocUtilizationAllows(allocationSizeBasis - 1, allocationSizeBasis - 1));
    EXPECT_FALSE(SvmAllocationCache::allocUtilizationAllows(allocationSizeBasis / 2 - 1, allocationSizeBasis));
    EXPECT_TRUE(SvmAllocationCache::allocUtilizationAllows(allocationSizeBasis / 2, allocationSizeBasis));
    EXPECT_TRUE(SvmAllocationCache::allocUtilizationAllows(allocationSizeBasis, allocationSizeBasis));
}

TEST(SvmAllocationCacheSimpleTest, givenDifferentAlignmentsWhenCheckingIfAlignmentAllowedThenReturnCorrectValue) {
    using SvmAllocationCache = SVMAllocsManager::SvmAllocationCache;
    void *ptr = addrToPtr(512u);
    EXPECT_TRUE(SvmAllocationCache::alignmentAllows(ptr, 0u));
    EXPECT_TRUE(SvmAllocationCache::alignmentAllows(ptr, 256u));
    EXPECT_TRUE(SvmAllocationCache::alignmentAllows(ptr, 512u));
    EXPECT_FALSE(SvmAllocationCache::alignmentAllows(ptr, 1024u));
}

TEST(SvmAllocationCacheSimpleTest, givenDifferentSizesWhenCheckingIfSizeAllowsThenReturnCorrectValue) {
    EXPECT_TRUE(SVMAllocsManager::SvmAllocationCache::sizeAllowed(256 * MemoryConstants::megaByte));
    EXPECT_FALSE(SVMAllocsManager::SvmAllocationCache::sizeAllowed(256 * MemoryConstants::megaByte + 1));
}

TEST(SvmAllocationCacheSimpleTest, givenSvmAllocationCacheInfoWhenMarkedForDeleteThenSetSizeToZero) {
    SVMAllocsManager::SvmCacheAllocationInfo info(MemoryConstants::pageSize64k, nullptr, nullptr, false);
    EXPECT_FALSE(SVMAllocsManager::SvmCacheAllocationInfo::isMarkedForDelete(info));
    info.markForDelete();
    EXPECT_EQ(0u, info.allocationSize);
    EXPECT_TRUE(SVMAllocsManager::SvmCacheAllocationInfo::isMarkedForDelete(info));
}

TEST(SvmAllocationCacheSimpleTest, givenAllocationsWhenCheckingIsInUseThenReturnCorrectValue) {
    using SvmCacheAllocationInfo = SVMAllocsManager::SvmCacheAllocationInfo;
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;

    {
        constexpr bool inUseCheckRequired = true;
        memoryManager.deferAllocInUse = false;
        MockGraphicsAllocation gpuGfxAllocation;
        SvmAllocationData svmAllocData(mockRootDeviceIndex);
        SvmCacheAllocationInfo svmCacheAllocInfo(1u, addrToPtr(0xFULL), &svmAllocData, inUseCheckRequired);
        EXPECT_FALSE(allocationCache.isInUse(svmCacheAllocInfo));
        svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
        EXPECT_FALSE(allocationCache.isInUse(svmCacheAllocInfo));
        memoryManager.deferAllocInUse = true;
        EXPECT_TRUE(allocationCache.isInUse(svmCacheAllocInfo));
    }
    {
        constexpr bool inUseCheckRequired = true;
        memoryManager.deferAllocInUse = false;
        MockGraphicsAllocation cpuGfxAllocation;
        SvmAllocationData svmAllocData(mockRootDeviceIndex);
        svmAllocData.cpuAllocation = &cpuGfxAllocation;
        SvmCacheAllocationInfo svmCacheAllocInfo(1u, addrToPtr(0xFULL), &svmAllocData, inUseCheckRequired);
        EXPECT_FALSE(allocationCache.isInUse(svmCacheAllocInfo));
        memoryManager.deferAllocInUse = true;
        EXPECT_TRUE(allocationCache.isInUse(svmCacheAllocInfo));
    }
    {
        constexpr bool inUseCheckRequired = false;
        memoryManager.deferAllocInUse = false;
        MockGraphicsAllocation cpuGfxAllocation;
        SvmAllocationData svmAllocData(mockRootDeviceIndex);
        svmAllocData.cpuAllocation = &cpuGfxAllocation;
        SvmCacheAllocationInfo svmCacheAllocInfo(1u, addrToPtr(0xFULL), &svmAllocData, inUseCheckRequired);
        EXPECT_FALSE(allocationCache.isInUse(svmCacheAllocInfo));
        memoryManager.deferAllocInUse = true;
        EXPECT_FALSE(allocationCache.isInUse(svmCacheAllocInfo));
    }
}

TEST(SvmAllocationCacheSimpleTest, givenAllocationsWhenInsertingAllocationThenDoNotInsertImportedInternalNorExternalMemmap) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation;
    SvmAllocationData svmAllocData(mockRootDeviceIndex);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    {
        svmAllocData.isImportedAllocation = false;
        svmAllocData.isInternalAllocation = false;
        EXPECT_TRUE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
        allocationCache.allocations.clear();
    }
    {
        svmAllocData.isImportedAllocation = true;
        svmAllocData.isInternalAllocation = false;
        EXPECT_FALSE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
        allocationCache.allocations.clear();
    }
    {
        svmAllocData.isImportedAllocation = false;
        svmAllocData.isInternalAllocation = true;
        EXPECT_FALSE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
        allocationCache.allocations.clear();
    }
    {
        svmAllocData.isInternalAllocation = false;
        svmAllocData.isExternalMemmapAllocation = true;
        EXPECT_FALSE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
        allocationCache.allocations.clear();
    }
}

TEST(SvmAllocationCacheSimpleTest, givenExportedAllocationWhenInsertingAllocationThenDoNotInsert) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation;
    SvmAllocationData svmAllocData(mockRootDeviceIndex);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    svmAllocData.isExportedAllocation = true;

    EXPECT_FALSE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    EXPECT_TRUE(allocationCache.allocations.empty());
}

TEST(SvmAllocationCacheSimpleTest, givenAllocationWithAtomicAccessSetWhenInsertingAllocationThenDoNotInsert) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation;
    SvmAllocationData svmAllocData(mockRootDeviceIndex);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    svmAllocData.isAtomicAccessSet = true;

    EXPECT_FALSE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    EXPECT_TRUE(allocationCache.allocations.empty());
}

TEST(SvmAllocationCacheSimpleTest, givenAllocIdAlreadyScannedForIndirectAccessWhenGettingAllocationFromCacheThenAllocationsMapEntriesAreMovedToNewAllocId) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);
    svmAllocsManager.allocationsCounter.store(1u);
    svmAllocsManager.maxLatestResidentObjectId.store(1u);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation(0u, ptr, MemoryConstants::pageSize);
    MockGraphicsAllocation secondGpuGfxAllocation(1u, ptr, MemoryConstants::pageSize);
    SvmAllocationData svmAllocData(1u);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    svmAllocData.gpuAllocations.addAllocation(&secondGpuGfxAllocation);
    svmAllocData.setAllocId(1u);
    svmAllocsManager.insertSVMAlloc(ptr, svmAllocData);

    RootDeviceIndicesContainer rootDeviceIndices = {0u, 1u};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{0u, mockDeviceBitfield}, {1u, mockDeviceBitfield}};
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);

    EXPECT_EQ(2u, svmAllocsManager.internalAllocationsMap.count(1u));
    EXPECT_TRUE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    EXPECT_EQ(2u, svmAllocsManager.internalAllocationsMap.count(1u));
    auto reusedPtr = allocationCache.get(1u, unifiedMemoryProperties);
    EXPECT_EQ(ptr, reusedPtr);
    EXPECT_EQ(2u, svmAllocData.getAllocId());
    EXPECT_EQ(2u, svmAllocsManager.allocationsCounter.load());
    EXPECT_EQ(0u, svmAllocsManager.internalAllocationsMap.count(1u));
    EXPECT_EQ(2u, svmAllocsManager.internalAllocationsMap.count(2u));
    auto allocMapEntry = svmAllocsManager.internalAllocationsMap.find(2u);
    EXPECT_EQ(&gpuGfxAllocation, allocMapEntry->second);
    EXPECT_EQ(&secondGpuGfxAllocation, std::next(allocMapEntry)->second);
    allocationCache.allocations.clear();
}

TEST(SvmAllocationCacheSimpleTest, givenStorageOwnerRootDeviceIndexRequestedWhenGettingHostAllocationFromCacheThenOnlyAllocationWithThatStorageOwnerIsReused) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation(0u, ptr, MemoryConstants::pageSize);
    MockGraphicsAllocation secondGpuGfxAllocation(1u, ptr, MemoryConstants::pageSize);
    SvmAllocationData svmAllocData(1u);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    svmAllocData.gpuAllocations.addAllocation(&secondGpuGfxAllocation);
    svmAllocData.gpuAllocations.setStorageOwnerRootDeviceIndex(1u);
    svmAllocsManager.insertSVMAlloc(ptr, svmAllocData);

    RootDeviceIndicesContainer rootDeviceIndices = {0u, 1u};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{0u, mockDeviceBitfield}, {1u, mockDeviceBitfield}};
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);

    EXPECT_TRUE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    EXPECT_EQ(nullptr, allocationCache.get(1u, unifiedMemoryProperties, 0u));
    EXPECT_EQ(1u, allocationCache.allocations.size());
    EXPECT_EQ(ptr, allocationCache.get(1u, unifiedMemoryProperties, 1u));
    EXPECT_EQ(0u, allocationCache.allocations.size());

    EXPECT_TRUE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    EXPECT_EQ(ptr, allocationCache.get(1u, unifiedMemoryProperties, std::nullopt));
    EXPECT_EQ(0u, allocationCache.allocations.size());
}

TEST(SvmAllocationCacheSimpleTest, givenAllocIdNotYetScannedForIndirectAccessWhenGettingAllocationFromCacheThenAllocIdAndAllocationsMapEntryAreKept) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);
    svmAllocsManager.allocationsCounter.store(2u);
    svmAllocsManager.maxLatestResidentObjectId.store(1u);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation;
    SvmAllocationData svmAllocData(mockRootDeviceIndex);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    svmAllocData.setAllocId(2u);
    svmAllocsManager.insertSVMAlloc(ptr, svmAllocData);

    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);

    EXPECT_TRUE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    auto reusedPtr = allocationCache.get(1u, unifiedMemoryProperties);
    EXPECT_EQ(ptr, reusedPtr);
    EXPECT_EQ(2u, svmAllocData.getAllocId());
    EXPECT_EQ(2u, svmAllocsManager.allocationsCounter.load());
    EXPECT_EQ(1u, svmAllocsManager.internalAllocationsMap.count(2u));
    EXPECT_EQ(0u, svmAllocsManager.internalAllocationsMap.count(3u));
    allocationCache.allocations.clear();
}

TEST(SvmAllocationCacheSimpleTest, givenUpdatingAllocsForIndirectAccessRequiredWhenInsertingAndGettingAllocationThenItIsRemovedFromAllocationsMapAndReinsertedWithNewAllocId) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);
    svmAllocsManager.allocationsCounter.store(1u);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    allocationCache.requireUpdatingAllocsForIndirectAccess = true;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation;
    SvmAllocationData svmAllocData(1u);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    svmAllocData.setAllocId(1u);
    svmAllocsManager.insertSVMAlloc(ptr, svmAllocData);

    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);

    EXPECT_EQ(1u, svmAllocsManager.internalAllocationsMap.count(1u));
    EXPECT_TRUE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    EXPECT_EQ(0u, svmAllocsManager.internalAllocationsMap.count(1u));
    EXPECT_EQ(0u, svmAllocsManager.internalAllocationsMap.count(2u));
    auto reusedPtr = allocationCache.get(1u, unifiedMemoryProperties);
    EXPECT_EQ(ptr, reusedPtr);
    EXPECT_EQ(2u, svmAllocData.getAllocId());
    EXPECT_EQ(2u, svmAllocsManager.allocationsCounter.load());
    EXPECT_EQ(0u, svmAllocsManager.internalAllocationsMap.count(1u));
    EXPECT_EQ(1u, svmAllocsManager.internalAllocationsMap.count(2u));
    auto allocMapEntry = svmAllocsManager.internalAllocationsMap.find(2u);
    EXPECT_EQ(&gpuGfxAllocation, allocMapEntry->second);
    allocationCache.allocations.clear();
}

TEST(SvmAllocationCacheSimpleTest, givenAllocationsInCacheWhenCallingTrimThenUseBlockingFreePolicy) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmAllocsManager(&memoryManager);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation;
    SvmAllocationData svmAllocData(mockRootDeviceIndex);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);

    allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::blocking);
    EXPECT_EQ(1u, allocationCache.allocations.size());
    svmAllocsManager.freeSVMAllocImplCallBase = false;
    allocationCache.trim();
    EXPECT_EQ(0u, allocationCache.allocations.size());

    EXPECT_EQ(ptr, svmAllocsManager.freeSVMAllocImplLastPtr.load());
    EXPECT_EQ(SVMAllocsManager::FreePolicyType::blocking, svmAllocsManager.freeSVMAllocImplLastFreePolicy.load());
}

TEST(SvmAllocationCacheSimpleTest, givenReuseCleanerWhenInsertingAllocationIntoCacheThenStartThread) {
    SVMAllocsManager::SvmAllocationCache allocationCache;
    MockMemoryManager memoryManager;
    memoryManager.executionEnvironment.unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(false));
    MockUnifiedMemoryReuseCleaner *reuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(memoryManager.executionEnvironment.unifiedMemoryReuseCleaner.get());
    MockSVMAllocsManager svmAllocsManager(&memoryManager);
    svmAllocsManager.allocationsCounter.store(1u);

    allocationCache.memoryManager = &memoryManager;
    allocationCache.svmAllocsManager = &svmAllocsManager;
    memoryManager.usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);

    void *ptr = addrToPtr(0xFULL);
    MockGraphicsAllocation gpuGfxAllocation;
    SvmAllocationData svmAllocData(mockRootDeviceIndex);
    svmAllocData.gpuAllocations.addAllocation(&gpuGfxAllocation);
    svmAllocData.setAllocId(1u);
    svmAllocsManager.insertSVMAlloc(ptr, svmAllocData);

    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);

    EXPECT_FALSE(reuseCleaner->startThreadCalled);
    EXPECT_TRUE(allocationCache.insert(1u, ptr, &svmAllocData, FreePolicyType::none));
    EXPECT_TRUE(reuseCleaner->startThreadCalled);

    EXPECT_FALSE(reuseCleaner->stopThreadCalled);
    memoryManager.executionEnvironment.prepareForCleanup();
    EXPECT_TRUE(reuseCleaner->stopThreadCalled);

    allocationCache.allocations.clear();
    svmAllocsManager.internalAllocationsMap.clear();
}

struct SvmAllocationCacheTestFixture {
    void setUp() {
    }
    void tearDown() {
    }
    UnifiedMemoryProperties createMemoryProperties(InternalMemoryType memoryType, Device *device) {
        UnifiedMemoryProperties properties(memoryType, 1, rootDeviceIndices, deviceBitfields);
        properties.device = device;
        return properties;
    }
    static constexpr size_t allocationSizeBasis = MemoryConstants::pageSize64k;
    static constexpr uint64_t alwaysLimited = 0u;
    RootDeviceIndicesContainer rootDeviceIndices{mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};
};

using SvmDeviceAllocationCacheTest = Test<SvmAllocationCacheTestFixture>;

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheDisabledWhenCheckingIfEnabledThenItIsDisabled) {
    DebugManagerStateRestore restorer;
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(0);
    device->initUsmReuseLimits();
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledAndMaxSizeZeroWhenCallingCleanupThenNoError) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(0);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(0, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenNullCachesWhenCallingTrimUSMAllocCachesThenNoErrorIsThrown) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
    svmManager->trimUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenCachedAllocationsWhenCallingTrimUSMAllocCachesThenBothCachesAreEmptied) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);

    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);

    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);

    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});

    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto deviceMemProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto deviceAlloc = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, deviceMemProperties);
    ASSERT_NE(nullptr, deviceAlloc);
    svmManager->freeSVMAlloc(deviceAlloc);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto hostMemProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, device);
    auto hostAlloc = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis, hostMemProperties);
    ASSERT_NE(nullptr, hostAlloc);
    svmManager->freeSVMAlloc(hostAlloc);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->trimUSMAllocCaches();

    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);

    svmManager->cleanupUSMAllocCaches();
}

HWTEST_F(SvmDeviceAllocationCacheTest, givenOclApiSpecificConfigAndProductHelperAndDebuggerWhenCheckingIfEnabledThenEnableCorrectly) {
    VariableBackup<ApiSpecificConfig::ApiType> backup(&apiTypeForUlts, ApiSpecificConfig::OCL);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    RAIIProductHelperFactory<MockProductHelper> raii(*device->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    MockAILConfiguration mockAilConfigurationHelper;
    device->mockAilConfigurationHelper = &mockAilConfigurationHelper;
    raii.mockProductHelper->isHostUsmAllocationReuseSupportedResult = false;
    {
        raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = false;
        device->initUsmReuseLimits();
        EXPECT_EQ(0u, device->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    }
    {
        raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
        device->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        const auto expectedMaxSize = static_cast<size_t>(0.08 * device->getGlobalMemorySize(static_cast<uint32_t>(device->getDeviceBitfield().to_ullong())));
        EXPECT_EQ(expectedMaxSize, device->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
    }
    {
        raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
        mockAilConfigurationHelper.limitAmountOfDeviceMemoryForRecyclingReturn = true;
        device->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        EXPECT_EQ(0u, device->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
    }
    {
        device->getRootDeviceEnvironmentRef().debugger.reset(new MockDebugger);
        device->setDebugger(device->getRootDeviceEnvironmentRef().debugger.get());
        raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
        mockAilConfigurationHelper.limitAmountOfDeviceMemoryForRecyclingReturn = false;
        device->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

        device->getRootDeviceEnvironmentRef().debugger.reset(nullptr);
        device->setDebugger(nullptr);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    }

    for (int32_t csrType = 0;
         csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum);
         ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(csrType);
        debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(8);
        raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
        mockAilConfigurationHelper.limitAmountOfDeviceMemoryForRecyclingReturn = false;
        device->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        svmManager->initUsmAllocationsCaches({device});
        ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        EXPECT_EQ(csrType != 0, svmManager->usmDeviceAllocationsCaches[0]->requireUpdatingAllocsForIndirectAccess);
    }

    for (int32_t csrType = 0;
         csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum);
         ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(csrType);
        raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
        mockAilConfigurationHelper.limitAmountOfDeviceMemoryForRecyclingReturn = false;
        device->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(NEO::DeviceFactory::isHwModeSelected(), nullptr != svmManager->usmDeviceAllocationsCaches[0]);
    }
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledWhenDirectSubmissionLightActiveThenCleanerDisabled) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    device->initUsmReuseLimits();
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->anyDirectSubmissionEnabledReturnValue = true;

    svmManager->initUsmAllocationsCaches({device});

    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_FALSE(device->getExecutionEnvironment()->unifiedMemoryReuseCleaner.get());
}

TEST_F(SvmDeviceAllocationCacheTest, givenReuseLimitFlagWhenInitUsmReuseLimitCalledThenLimitThresholdSetCorrectly) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];

    {
        DebugManagerStateRestore restore;
        debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.set(0);
        device->initUsmReuseLimits();
        EXPECT_EQ(UsmReuseInfo::notLimited, device->usmReuseInfo.getLimitAllocationsReuseThreshold());
    }
    {
        DebugManagerStateRestore restore;
        debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.set(70);
        device->initUsmReuseLimits();
        const auto totalDeviceMemory = device->getGlobalMemorySize(static_cast<uint32_t>(device->getDeviceBitfield().to_ulong()));
        const auto expectedLimitThreshold = static_cast<uint64_t>(0.7 * totalDeviceMemory);
        EXPECT_EQ(expectedLimitThreshold, device->usmReuseInfo.getLimitAllocationsReuseThreshold());
    }
    {
        DebugManagerStateRestore restore;
        debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.set(-1);
        device->initUsmReuseLimits();
        const auto totalDeviceMemory = device->getGlobalMemorySize(static_cast<uint32_t>(device->getDeviceBitfield().to_ulong()));
        const auto expectedLimitThreshold = static_cast<uint64_t>(0.8 * totalDeviceMemory);
        EXPECT_EQ(expectedLimitThreshold, device->usmReuseInfo.getLimitAllocationsReuseThreshold());
    }
}

struct SvmDeviceAllocationCacheSimpleTestDataType {
    size_t allocationSize;
    void *allocation;
};

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledWhenFreeingDeviceAllocationThenItIsPutIntoCache) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto testDataset = std::vector<SvmDeviceAllocationCacheSimpleTestDataType>(
        {{1u, nullptr},
         {(allocationSizeBasis * 1) - 1, nullptr},
         {(allocationSizeBasis * 1), nullptr},
         {(allocationSizeBasis * 1) + 1, nullptr},
         {(allocationSizeBasis * 2) - 1, nullptr},
         {(allocationSizeBasis * 2), nullptr},
         {(allocationSizeBasis * 2) + 1, nullptr}});

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    for (auto &testData : testDataset) {
        testData.allocation = svmManager->createUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        ASSERT_NE(testData.allocation, nullptr);
    }
    size_t expectedCacheSize = 0u;
    ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), expectedCacheSize);

    for (auto const &testData : testDataset) {
        svmManager->freeSVMAlloc(testData.allocation);
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), ++expectedCacheSize);
        bool foundInCache = false;
        for (auto i = 0u; i < svmManager->usmDeviceAllocationsCaches[0]->allocations.size(); ++i) {
            if (svmManager->usmDeviceAllocationsCaches[0]->allocations[i].allocation == testData.allocation) {
                foundInCache = true;
                auto svmData = svmManager->getSVMAlloc(testData.allocation);
                EXPECT_NE(nullptr, svmData);
                EXPECT_EQ(svmData, svmManager->usmDeviceAllocationsCaches[0]->allocations[i].svmData);
                EXPECT_EQ(svmData->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBufferSize(),
                          svmManager->usmDeviceAllocationsCaches[0]->allocations[i].allocationSize);
                break;
            }
        }
        EXPECT_TRUE(foundInCache);
    }
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), testDataset.size());

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
}

TEST_F(SvmDeviceAllocationCacheTest, givenNotLockableAllocationInCacheWhenLockableDeviceAllocationIsRequestedThenCachedAllocationIsNotReused) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto cachedAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_NE(nullptr, cachedAllocation);
    EXPECT_FALSE(svmManager->getSVMAlloc(cachedAllocation)->gpuAllocations.getDefaultGraphicsAllocation()->storageInfo.isLockable);
    svmManager->freeSVMAlloc(cachedAllocation);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    unifiedMemoryProperties.makeDeviceBufferLockable = true;
    auto lockableAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_NE(nullptr, lockableAllocation);
    EXPECT_NE(cachedAllocation, lockableAllocation);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    unifiedMemoryProperties.makeDeviceBufferLockable = false;
    EXPECT_EQ(cachedAllocation, svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties));
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->freeSVMAlloc(lockableAllocation);
    svmManager->freeSVMAlloc(cachedAllocation);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenLockableAllocationInCacheWhenLockableDeviceAllocationIsRequestedThenCachedAllocationIsReused) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    unifiedMemoryProperties.makeDeviceBufferLockable = true;
    auto cachedAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_NE(nullptr, cachedAllocation);
    svmManager->getSVMAlloc(cachedAllocation)->gpuAllocations.getDefaultGraphicsAllocation()->storageInfo.isLockable = true;
    svmManager->freeSVMAlloc(cachedAllocation);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    EXPECT_EQ(cachedAllocation, svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties));
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->freeSVMAlloc(cachedAllocation);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledWhenFreeingSamePtrMultipleTimesThenNoError) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_NE(allocation, nullptr);
    auto svmData = svmManager->getSVMAlloc(allocation);

    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
    EXPECT_FALSE(svmData->isSavedForReuse);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);
    EXPECT_TRUE(svmData->isSavedForReuse);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);
    EXPECT_TRUE(svmData->isSavedForReuse);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledWhenRequestingSpecificAlignmentThenCheckIfAllocationIsAligned) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto mockGa = std::make_unique<MockGraphicsAllocation>(mockRootDeviceIndex, nullptr, allocationSizeBasis);
    mockGa->gpuAddress = 0xff0000;
    mockGa->cpuPtr = reinterpret_cast<void *>(0xff0000);
    mockGa->setAllocationType(AllocationType::svmGpu);
    memoryManager->mockGa = mockGa.release();
    memoryManager->returnMockGAFromDevicePool = true;
    auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    memoryManager->returnMockGAFromDevicePool = false;
    EXPECT_EQ(reinterpret_cast<void *>(0xff0000), allocation);

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);

    unifiedMemoryProperties.alignment = MemoryConstants::pageSize2M;
    EXPECT_FALSE(SVMAllocsManager::SvmAllocationCache::alignmentAllows(allocation, unifiedMemoryProperties.alignment));
    auto differentAlignmentAlloc = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_NE(differentAlignmentAlloc, allocation);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    svmManager->freeSVMAlloc(differentAlignmentAlloc);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledWhenInitializedThenMaxSizeIsSetCorrectly) {
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(2);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    device->initUsmReuseLimits();
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto expectedMaxSize = static_cast<uint64_t>(device->getGlobalMemorySize(static_cast<uint32_t>(mockDeviceBitfield.to_ulong())) * 0.02);
    EXPECT_EQ(expectedMaxSize, device->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledWhenFreeingDeviceAllocationThenItIsPutIntoCacheOnlyIfMaxSizeWillNotBeExceeded) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    constexpr auto allocationSize = MemoryConstants::pageSize64k;
    device->usmReuseInfo.init(allocationSize, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    {
        auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);
        EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(allocation);
        EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(allocation2);
        EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation);
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(recycledAllocation);

        svmManager->usmDeviceAllocationsCaches[0]->trim();
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
    {
        auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);
        EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAllocDefer(allocation);
        EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAllocDefer(allocation2);
        EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation);
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAllocDefer(recycledAllocation);

        svmManager->usmDeviceAllocationsCaches[0]->trim();
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationCacheEnabledAndMultipleSVMManagersWhenFreeingDeviceAllocationThenItIsPutIntoCacheOnlyIfMaxSizeWillNotBeExceeded) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    auto secondSvmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    constexpr auto allocationSize = MemoryConstants::pageSize64k;
    device->usmReuseInfo.init(allocationSize, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    secondSvmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, secondSvmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    {
        auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = secondSvmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);

        svmManager->freeSVMAlloc(allocation);
        EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        secondSvmManager->freeSVMAlloc(allocation2);
        EXPECT_EQ(0u, secondSvmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation);
        EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(recycledAllocation);

        svmManager->usmDeviceAllocationsCaches[0]->trim();
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
    {
        auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = secondSvmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);

        secondSvmManager->freeSVMAlloc(allocation2);
        EXPECT_EQ(1u, secondSvmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(allocation);
        EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(allocationSize, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = secondSvmManager->createUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation2);
        EXPECT_EQ(0u, secondSvmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());

        secondSvmManager->freeSVMAlloc(recycledAllocation);

        secondSvmManager->usmDeviceAllocationsCaches[0]->trim();
        EXPECT_EQ(secondSvmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        EXPECT_EQ(0u, device->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationsWithDifferentSizesWhenAllocatingAfterFreeThenReturnCorrectCachedAllocation) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto testDataset = std::vector<SvmDeviceAllocationCacheSimpleTestDataType>(
        {
            {(allocationSizeBasis * 1), nullptr},
            {(allocationSizeBasis * 2), nullptr},
            {(allocationSizeBasis * 3), nullptr},
        });

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    for (auto &testData : testDataset) {
        testData.allocation = svmManager->createUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        ASSERT_NE(testData.allocation, nullptr);
    }

    size_t expectedCacheSize = 0u;
    ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), expectedCacheSize);

    for (auto const &testData : testDataset) {
        svmManager->freeSVMAlloc(testData.allocation);
    }

    ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), testDataset.size());

    std::vector<void *> allocationsToFree;

    for (auto &testData : testDataset) {
        auto secondAllocation = svmManager->createUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), testDataset.size() - 1);
        EXPECT_EQ(secondAllocation, testData.allocation);
        svmManager->freeSVMAlloc(secondAllocation);
        EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), testDataset.size());
    }

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationWithDifferentSizeWhenAllocatingAfterFreeThenCorrectSizeIsSet) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);

    size_t firstAllocationSize = allocationSizeBasis - 2;
    size_t secondAllocationSize = allocationSizeBasis - 1;

    auto allocation = svmManager->createUnifiedMemoryAllocation(firstAllocationSize, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);

    size_t expectedCacheSize = 0u;
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), expectedCacheSize);

    svmManager->freeSVMAlloc(allocation);

    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);

    SvmAllocationData *svmData = svmManager->getSVMAlloc(allocation);
    EXPECT_EQ(svmData->size, firstAllocationSize);

    auto secondAllocation = svmManager->createUnifiedMemoryAllocation(secondAllocationSize, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
    EXPECT_EQ(secondAllocation, allocation);

    svmManager->freeSVMAlloc(secondAllocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);

    svmData = svmManager->getSVMAlloc(secondAllocation);
    EXPECT_EQ(svmData->size, secondAllocationSize);

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationWithMemAdviseWhenAllocatingAfterFreeThenMemAdviseIsResetToDefault) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_NE(nullptr, allocation);

    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);

    MemAdviseFlags flags{};
    flags.cachedMemory = 0;
    flags.devicePreferredLocation = 1;
    memoryManager->setMemAdvise(svmData->gpuAllocations.getDefaultGraphicsAllocation(), flags, device->getRootDeviceIndex());
    EXPECT_EQ(flags.allFlags, memoryManager->memAdviseFlags.allFlags);

    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto reusedAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_EQ(allocation, reusedAllocation);

    EXPECT_EQ(MemAdviseFlags{}.allFlags, memoryManager->memAdviseFlags.allFlags);

    svmManager->freeSVMAlloc(reusedAllocation);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationsWithDifferentSizesWhenAllocatingAfterFreeThenLimitMemoryWastage) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(SVMAllocsManager::SvmAllocationCache::minimalSizeToCheckUtilization, unifiedMemoryProperties);
    ASSERT_NE(allocation, nullptr);

    svmManager->freeSVMAlloc(allocation);

    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    constexpr auto allowedSizeForReuse = static_cast<size_t>(SVMAllocsManager::SvmAllocationCache::minimalSizeToCheckUtilization * SVMAllocsManager::SvmAllocationCache::minimalAllocUtilization);
    constexpr auto notAllowedSizeDueToMemoryWastage = allowedSizeForReuse - 1u;

    auto notReusedDueToMemoryWastage = svmManager->createUnifiedMemoryAllocation(notAllowedSizeDueToMemoryWastage, unifiedMemoryProperties);
    EXPECT_NE(nullptr, notReusedDueToMemoryWastage);
    EXPECT_NE(notReusedDueToMemoryWastage, allocation);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto reused = svmManager->createUnifiedMemoryAllocation(allowedSizeForReuse, unifiedMemoryProperties);
    EXPECT_NE(nullptr, notReusedDueToMemoryWastage);
    EXPECT_EQ(reused, allocation);
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->freeSVMAlloc(notReusedDueToMemoryWastage);
    svmManager->freeSVMAlloc(reused);
    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationOverSizeLimitWhenAllocatingAfterFreeThenDontSaveForReuse) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    const auto notAcceptedAllocSize = SVMAllocsManager::SvmAllocationCache::maxServicedSize + 1;

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto mockMemoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto mockGa = std::make_unique<MockGraphicsAllocation>(mockRootDeviceIndex, nullptr, notAcceptedAllocSize);
    mockGa->gpuAddress = 0xbadf00;
    mockGa->cpuPtr = reinterpret_cast<void *>(0xbadf00);
    mockGa->setAllocationType(AllocationType::svmGpu);
    mockMemoryManager->mockGa = mockGa.release();
    mockMemoryManager->returnMockGAFromDevicePool = true;
    auto allocation = svmManager->createUnifiedMemoryAllocation(notAcceptedAllocSize, unifiedMemoryProperties);
    EXPECT_EQ(reinterpret_cast<void *>(0xbadf00), allocation);

    svmManager->freeSVMAlloc(allocation);

    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
}

TEST_F(SvmDeviceAllocationCacheTest, givenMultipleAllocationsWhenAllocatingAfterFreeThenReturnAllocationsInCacheStartingFromSmallest) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto testDataset = std::vector<SvmDeviceAllocationCacheSimpleTestDataType>(
        {
            {(allocationSizeBasis * 1), nullptr},
            {(allocationSizeBasis * 2), nullptr},
            {(allocationSizeBasis * 3), nullptr},
        });

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    for (auto &testData : testDataset) {
        testData.allocation = svmManager->createUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        ASSERT_NE(testData.allocation, nullptr);
    }

    ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);

    for (auto const &testData : testDataset) {
        svmManager->freeSVMAlloc(testData.allocation);
    }

    size_t expectedCacheSize = testDataset.size();
    ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), expectedCacheSize);

    auto allocationLargerThanInCache = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis << 3, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), expectedCacheSize);

    auto firstAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_EQ(firstAllocation, testDataset[0].allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), --expectedCacheSize);

    auto secondAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_EQ(secondAllocation, testDataset[1].allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), --expectedCacheSize);

    auto thirdAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_EQ(thirdAllocation, testDataset[2].allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);

    svmManager->freeSVMAlloc(firstAllocation);
    svmManager->freeSVMAlloc(secondAllocation);
    svmManager->freeSVMAlloc(thirdAllocation);
    svmManager->freeSVMAlloc(allocationLargerThanInCache);

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
}

struct SvmDeviceAllocationCacheTestDataType {
    SvmDeviceAllocationCacheTestDataType(size_t allocationSize,
                                         const RootDeviceIndicesContainer &rootDeviceIndicesArg,
                                         std::map<uint32_t, DeviceBitfield> &subdeviceBitFields,
                                         Device *device,
                                         std::string name) : allocationSize(allocationSize),
                                                             rootDeviceIndicesStorage(rootDeviceIndicesArg),
                                                             unifiedMemoryProperties(InternalMemoryType::deviceUnifiedMemory,
                                                                                     1,
                                                                                     rootDeviceIndicesStorage,
                                                                                     subdeviceBitFields),
                                                             name(name) {
        unifiedMemoryProperties.device = device;
    };
    size_t allocationSize;
    void *allocation{nullptr};
    RootDeviceIndicesContainer rootDeviceIndicesStorage;
    UnifiedMemoryProperties unifiedMemoryProperties;
    std::string name;
};

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationsWithDifferentFlagsWhenAllocatingAfterFreeThenReturnCorrectAllocation) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(2, 2);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto rootDevice = deviceFactory->rootDevices[0];
    auto secondRootDevice = deviceFactory->rootDevices[1];
    auto subDevice1 = reinterpret_cast<MockSubDevice *>(deviceFactory->subDevices[0]);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(rootDevice->getMemoryManager());
    rootDevice->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    secondRootDevice->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    subDevice1->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({rootDevice, secondRootDevice});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[1]);

    size_t defaultAllocSize = allocationSizeBasis;
    std::map<uint32_t, DeviceBitfield> subDeviceBitfields = {{0u, {01}}, {1u, {10}}};
    SvmDeviceAllocationCacheTestDataType
        defaultAlloc(defaultAllocSize,
                     {rootDevice->getRootDeviceIndex()},
                     subDeviceBitfields,
                     rootDevice, "defaultAlloc"),
        writeOnly(defaultAllocSize,
                  {rootDevice->getRootDeviceIndex()},
                  subDeviceBitfields,
                  rootDevice, "writeOnly"),
        readOnly(defaultAllocSize,
                 {rootDevice->getRootDeviceIndex()},
                 subDeviceBitfields,
                 rootDevice, "readOnly"),
        allocWriteCombined(defaultAllocSize,
                           {rootDevice->getRootDeviceIndex()},
                           subDeviceBitfields,
                           rootDevice, "allocWriteCombined"),
        secondDevice(defaultAllocSize,
                     {secondRootDevice->getRootDeviceIndex()},
                     subDeviceBitfields,
                     secondRootDevice, "secondDevice"),
        subDevice(defaultAllocSize,
                  {rootDevice->getRootDeviceIndex()},
                  subDeviceBitfields,
                  subDevice1, "subDevice");
    writeOnly.unifiedMemoryProperties.allocationFlags.flags.writeOnly = true;
    readOnly.unifiedMemoryProperties.allocationFlags.flags.readOnly = true;
    allocWriteCombined.unifiedMemoryProperties.allocationFlags.allocFlags.allocWriteCombined = true;

    auto testDataset = std::vector<SvmDeviceAllocationCacheTestDataType>({defaultAlloc, writeOnly, readOnly, allocWriteCombined, secondDevice, subDevice});
    for (auto &allocationDataToVerify : testDataset) {

        for (auto &testData : testDataset) {
            testData.allocation = svmManager->createUnifiedMemoryAllocation(testData.allocationSize, testData.unifiedMemoryProperties);
        }
        ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[1]->allocations.size(), 0u);

        for (auto &testData : testDataset) {
            svmManager->freeSVMAlloc(testData.allocation);
        }
        ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), testDataset.size() - 1);
        ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[1]->allocations.size(), 1u);

        auto allocationFromCache = svmManager->createUnifiedMemoryAllocation(allocationDataToVerify.allocationSize, allocationDataToVerify.unifiedMemoryProperties);
        EXPECT_EQ(allocationFromCache, allocationDataToVerify.allocation);

        auto allocationNotFromCache = svmManager->createUnifiedMemoryAllocation(allocationDataToVerify.allocationSize, allocationDataToVerify.unifiedMemoryProperties);
        for (auto &cachedAllocation : testDataset) {
            EXPECT_NE(allocationNotFromCache, cachedAllocation.allocation);
        }
        svmManager->freeSVMAlloc(allocationFromCache);
        svmManager->freeSVMAlloc(allocationNotFromCache);

        svmManager->usmDeviceAllocationsCaches[0]->trim();
        svmManager->usmDeviceAllocationsCaches[1]->trim();
        ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
        ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[1]->allocations.size(), 0u);
    }
}

TEST_F(SvmDeviceAllocationCacheTest, givenDeviceOutOfMemoryWhenAllocatingThenCacheIsTrimmedAndAllocationSucceeds) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    device->injectMemoryManager(new MockMemoryManagerWithCapacity(*device->getExecutionEnvironment()));
    MockMemoryManagerWithCapacity *memoryManager = static_cast<MockMemoryManagerWithCapacity *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    memoryManager->capacity = MemoryConstants::pageSize64k * 3;

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);

    auto allocationInCache = svmManager->createUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocationInCache2 = svmManager->createUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocationInCache3 = svmManager->createUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
    svmManager->freeSVMAlloc(allocationInCache);
    svmManager->freeSVMAlloc(allocationInCache2);
    svmManager->freeSVMAllocDefer(allocationInCache3);

    ASSERT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 3u);
    ASSERT_NE(svmManager->getSVMAlloc(allocationInCache), nullptr);
    ASSERT_NE(svmManager->getSVMAlloc(allocationInCache2), nullptr);
    ASSERT_NE(svmManager->getSVMAlloc(allocationInCache3), nullptr);
    auto ptr = svmManager->createUnifiedMemoryAllocation(MemoryConstants::pageSize64k * 2, unifiedMemoryProperties);
    EXPECT_NE(ptr, nullptr);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 0u);
    svmManager->freeSVMAlloc(ptr);

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
}

TEST_F(SvmDeviceAllocationCacheTest, givenDeferFreedCachedAllocationWithPendingWorkWhenCacheIsTrimmedThenItIsFreedAfterThatWorkIsWaitedFor) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    memoryManager->callBaseAllocInUse = true;
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);

    auto allocationInCache = svmManager->createUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    ASSERT_NE(nullptr, allocationInCache);
    auto csr = device->getDefaultEngine().commandStreamReceiver;
    constexpr TaskCountType taskCount = 1u;
    svmManager->getSVMAlloc(allocationInCache)->gpuAllocations.getDefaultGraphicsAllocation()->updateTaskCount(taskCount, csr->getOsContext().getContextId());
    *csr->getTagAddress() = taskCount - 1;
    memoryManager->waitForEnginesCompletionCallback = [csr]() { *csr->getTagAddress() = taskCount; };
    svmManager->freeSVMAllocDefer(allocationInCache);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->usmDeviceAllocationsCaches[0]->trim();

    EXPECT_TRUE(svmManager->usmDeviceAllocationsCaches[0]->allocations.empty());
    EXPECT_LT(waitsBefore, memoryManager->waitForEnginesCompletionCalled);
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(allocationInCache));

    svmManager->cleanupUSMAllocCaches();
}

namespace {
void setIntegratedDevice(MockDevice &device, bool isIntegratedDevice) {
    device.executionEnvironment->rootDeviceEnvironments[device.getRootDeviceIndex()]->getMutableHardwareInfo()->capabilityTable.isIntegratedDevice = isIntegratedDevice;
}
} // namespace

struct SvmDeviceAllocationCacheReuseLimitTest : public SvmDeviceAllocationCacheTest {
    void SetUp() override {
        SvmDeviceAllocationCacheTest::SetUp();
        debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    }
    void TearDown() override {
        this->svmManager->cleanupUSMAllocCaches();
        this->svmManager.reset();
        this->deviceFactory.reset();
        SvmDeviceAllocationCacheTest::TearDown();
    }
    static constexpr size_t cachedAllocationSize = MemoryConstants::pageSize64k;
    static constexpr size_t missAllocationSize = 2 * MemoryConstants::pageSize2M;
    DebugManagerStateRestore restore;
    std::unique_ptr<UltDeviceFactory> deviceFactory;
    MockMemoryManager *memoryManager = nullptr;
    std::unique_ptr<MockSVMAllocsManager> svmManager;
};

struct SvmDeviceAllocationCacheMissTest : public SvmDeviceAllocationCacheReuseLimitTest {
    void SetUp() override {
        SvmDeviceAllocationCacheReuseLimitTest::SetUp();
        this->deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
        this->device = this->deviceFactory->rootDevices[0];
        setIntegratedDevice(*this->device, false);
        this->memoryManager = reinterpret_cast<MockMemoryManager *>(this->device->getMemoryManager());
        this->svmManager = std::make_unique<MockSVMAllocsManager>(this->memoryManager);
        this->device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
        this->svmManager->initUsmAllocationsCaches({this->device});
        ASSERT_NE(nullptr, this->svmManager->usmDeviceAllocationsCaches[0]);
    }
    void setReuseLimitThresholdRelativeToMissAllocation(size_t offset) {
        const auto usedLocalMemory = this->memoryManager->getUsedLocalMemorySize(this->device->getRootDeviceIndex());
        this->device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, usedLocalMemory + missAllocationSize + offset);
    }
    MockDevice *device = nullptr;
};

TEST_F(SvmDeviceAllocationCacheMissTest, givenCacheMissReachingReuseLimitThresholdWhenAllocatingThenCacheIsTrimmedBeforeAllocating) {
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    svmManager->freeSVMAlloc(svmManager->createUnifiedMemoryAllocation(cachedAllocationSize, unifiedMemoryProperties));
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    setReuseLimitThresholdRelativeToMissAllocation(0);
    auto ptr = svmManager->createUnifiedMemoryAllocation(missAllocationSize, unifiedMemoryProperties);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    svmManager->freeSVMAlloc(ptr);
}

TEST_F(SvmDeviceAllocationCacheMissTest, givenCacheMissBelowReuseLimitThresholdWhenAllocatingThenCacheIsNotTrimmed) {
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    svmManager->freeSVMAlloc(svmManager->createUnifiedMemoryAllocation(cachedAllocationSize, unifiedMemoryProperties));
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    setReuseLimitThresholdRelativeToMissAllocation(1);
    auto ptr = svmManager->createUnifiedMemoryAllocation(missAllocationSize, unifiedMemoryProperties);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    svmManager->freeSVMAlloc(ptr);
}

TEST_F(SvmDeviceAllocationCacheMissTest, givenCachedAllocationStillInUseWhenCacheMissReachesReuseLimitThresholdThenItIsQueuedForDeferredFreeWithoutWaiting) {
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    svmManager->freeSVMAllocDefer(svmManager->createUnifiedMemoryAllocation(cachedAllocationSize, unifiedMemoryProperties));
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    memoryManager->deferAllocInUse = true;
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, alwaysLimited);
    auto ptr = svmManager->createUnifiedMemoryAllocation(missAllocationSize, unifiedMemoryProperties);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(1u, svmManager->getNumDeferFreeAllocs());

    memoryManager->deferAllocInUse = false;
    svmManager->freeSVMAllocDeferImpl();
    EXPECT_EQ(0u, svmManager->getNumDeferFreeAllocs());
    svmManager->freeSVMAlloc(ptr);
}

struct SvmDeviceAllocationCacheMissIntegratedTest : public SvmDeviceAllocationCacheMissTest {
    void SetUp() override {
        SvmDeviceAllocationCacheMissTest::SetUp();
        setIntegratedDevice(*this->device, true);
        this->memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    }
    void setHostReuseLimitThresholdRelativeToMissAllocation(size_t offset) {
        const auto usedSystemMemory = this->memoryManager->getUsedSystemMemorySize();
        this->memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, usedSystemMemory + missAllocationSize + offset);
    }
};

TEST_F(SvmDeviceAllocationCacheMissIntegratedTest, givenIntegratedDeviceAndCacheMissReachingHostReuseLimitThresholdWhenAllocatingThenCacheIsTrimmedBeforeAllocating) {
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    svmManager->freeSVMAlloc(svmManager->createUnifiedMemoryAllocation(cachedAllocationSize, unifiedMemoryProperties));
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    setHostReuseLimitThresholdRelativeToMissAllocation(0);
    auto ptr = svmManager->createUnifiedMemoryAllocation(missAllocationSize, unifiedMemoryProperties);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    svmManager->freeSVMAlloc(ptr);
}

TEST_F(SvmDeviceAllocationCacheMissIntegratedTest, givenIntegratedDeviceAndCacheMissBelowHostReuseLimitThresholdWhenAllocatingThenCacheIsNotTrimmed) {
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    svmManager->freeSVMAlloc(svmManager->createUnifiedMemoryAllocation(cachedAllocationSize, unifiedMemoryProperties));
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    setHostReuseLimitThresholdRelativeToMissAllocation(1);
    auto ptr = svmManager->createUnifiedMemoryAllocation(missAllocationSize, unifiedMemoryProperties);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    svmManager->freeSVMAlloc(ptr);
}

struct SvmDeviceAllocationCachePerRootDeviceTest : public SvmDeviceAllocationCacheReuseLimitTest {
    void SetUp() override {
        SvmDeviceAllocationCacheReuseLimitTest::SetUp();
        this->deviceFactory = std::make_unique<UltDeviceFactory>(2, 0);
        for (auto device : this->deviceFactory->rootDevices) {
            const auto rootDeviceIndex = device->getRootDeviceIndex();
            this->rootDeviceIndicesPerDevice[rootDeviceIndex].pushUnique(rootDeviceIndex);
            this->deviceBitfieldsPerDevice[rootDeviceIndex] = {{rootDeviceIndex, device->getDeviceBitfield()}};
            setIntegratedDevice(*device, false);
            device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
        }
        this->device0 = this->deviceFactory->rootDevices[0];
        this->device1 = this->deviceFactory->rootDevices[1];
    }
    void initSvmManager() {
        this->memoryManager = static_cast<MockMemoryManager *>(this->device0->getMemoryManager());
        this->svmManager = std::make_unique<MockSVMAllocsManager>(this->memoryManager);
        this->svmManager->initUsmAllocationsCaches({this->device0, this->device1});
    }
    UnifiedMemoryProperties createDeviceMemoryProperties(MockDevice *device) {
        const auto rootDeviceIndex = device->getRootDeviceIndex();
        UnifiedMemoryProperties properties(InternalMemoryType::deviceUnifiedMemory, 1, this->rootDeviceIndicesPerDevice[rootDeviceIndex], this->deviceBitfieldsPerDevice[rootDeviceIndex]);
        properties.device = device;
        return properties;
    }
    void allocateAndFree(MockDevice *device, size_t size) {
        auto ptr = this->svmManager->createUnifiedMemoryAllocation(size, this->createDeviceMemoryProperties(device));
        EXPECT_NE(nullptr, ptr);
        this->svmManager->freeSVMAlloc(ptr);
    }
    MockDevice *device0 = nullptr;
    MockDevice *device1 = nullptr;
    std::array<RootDeviceIndicesContainer, 2> rootDeviceIndicesPerDevice;
    std::array<std::map<uint32_t, DeviceBitfield>, 2> deviceBitfieldsPerDevice;
};

struct SvmDeviceAllocationCacheMultiDeviceTest : public SvmDeviceAllocationCachePerRootDeviceTest {
    void SetUp() override {
        SvmDeviceAllocationCachePerRootDeviceTest::SetUp();
        auto mockMemoryManager = static_cast<MockMemoryManager *>(this->device0->getMemoryManager());
        mockMemoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
        this->device0->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(false));
        this->initSvmManager();
        ASSERT_NE(nullptr, this->svmManager->usmDeviceAllocationsCaches[0]);
        ASSERT_NE(nullptr, this->svmManager->usmDeviceAllocationsCaches[1]);
        for (auto device : this->deviceFactory->rootDevices) {
            auto properties = this->createDeviceMemoryProperties(device);
            this->svmManager->freeSVMAlloc(this->svmManager->createUnifiedMemoryAllocation(cachedAllocationSize, properties));
        }
        ASSERT_EQ(1u, this->svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
        ASSERT_EQ(1u, this->svmManager->usmDeviceAllocationsCaches[1]->allocations.size());
    }
};

TEST_F(SvmDeviceAllocationCacheMultiDeviceTest, givenTwoRootDevicesWhenCacheMissReachesReuseLimitThresholdOnOneThenOnlyItsCachedAllocationsAreTrimmed) {
    device0->usmReuseInfo.init(1 * MemoryConstants::gigaByte, memoryManager->getUsedLocalMemorySize(device0->getRootDeviceIndex()) + missAllocationSize);
    auto properties = this->createDeviceMemoryProperties(device0);
    auto ptr = svmManager->createUnifiedMemoryAllocation(missAllocationSize, properties);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[1]->allocations.size());
    svmManager->freeSVMAlloc(ptr);
}

TEST_F(SvmDeviceAllocationCacheMultiDeviceTest, givenTwoRootDevicesAndOneUnderMemoryPressureWhenTrimOldInCachesCalledThenOnlyItsCachedAllocationsAreTrimmed) {
    auto mockUnifiedMemoryReuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(this->deviceFactory->rootDevices[0]->executionEnvironment->unifiedMemoryReuseCleaner.get());
    const auto oldTimePoint = std::chrono::high_resolution_clock::now() - UnifiedMemoryReuseCleaner::limitedHoldTime;
    for (auto &usmDeviceAllocationsCache : svmManager->usmDeviceAllocationsCaches) {
        for (auto &cachedAllocation : usmDeviceAllocationsCache->allocations) {
            cachedAllocation.saveTime = oldTimePoint;
        }
    }
    this->deviceFactory->rootDevices[0]->usmReuseInfo.init(1 * MemoryConstants::gigaByte, alwaysLimited);
    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[1]->allocations.size());
}

TEST_F(SvmDeviceAllocationCachePerRootDeviceTest, givenTwoRootDevicesWhenDeviceAllocationOfSecondRootDeviceIsFreedThenItIsSavedOnlyInCacheOfSecondRootDevice) {
    initSvmManager();
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[1]);

    allocateAndFree(device1, cachedAllocationSize);

    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[1]->allocations.size());
    EXPECT_EQ(device1, svmManager->usmDeviceAllocationsCaches[1]->allocations[0].svmData->device);
}

TEST_F(SvmDeviceAllocationCachePerRootDeviceTest, givenSecondRootDeviceWithoutReuseBudgetWhenInitializingCachesThenOnlyCacheOfFirstRootDeviceIsCreated) {
    device1->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    initSvmManager();

    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[1]);
}

TEST_F(SvmDeviceAllocationCachePerRootDeviceTest, givenDeviceOutOfMemoryOnFirstRootDeviceWhenAllocatingThenOnlyCacheOfFirstRootDeviceIsTrimmed) {
    device0->injectMemoryManager(new MockMemoryManagerWithCapacity(*device0->getExecutionEnvironment()));
    auto memoryManagerWithCapacity = static_cast<MockMemoryManagerWithCapacity *>(device0->getMemoryManager());
    memoryManagerWithCapacity->capacity = 3 * cachedAllocationSize;
    initSvmManager();
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[1]);
    allocateAndFree(device1, cachedAllocationSize);
    allocateAndFree(device0, cachedAllocationSize);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[1]->allocations.size());

    auto ptr = svmManager->createUnifiedMemoryAllocation(2 * cachedAllocationSize, createDeviceMemoryProperties(device0));

    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[1]->allocations.size());
    svmManager->freeSVMAlloc(ptr);
}

TEST_F(SvmDeviceAllocationCachePerRootDeviceTest, givenAllocationsCachedForBothRootDevicesWhenGettingRecycledDeviceMemorySizeThenOnlyCacheOfThatRootDeviceIsCounted) {
    initSvmManager();
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[1]);
    allocateAndFree(device0, cachedAllocationSize);
    allocateAndFree(device1, 2 * cachedAllocationSize);

    EXPECT_EQ(cachedAllocationSize, svmManager->getRecycledDeviceMemorySize(*device0));
    EXPECT_EQ(2 * cachedAllocationSize, svmManager->getRecycledDeviceMemorySize(*device1));
}

struct SvmHostAndSharedAllocationCachePerRootDeviceTest : public SvmDeviceAllocationCachePerRootDeviceTest {
    void SetUp() override {
        SvmDeviceAllocationCachePerRootDeviceTest::SetUp();
        for (auto device : this->deviceFactory->rootDevices) {
            auto &rootDeviceEnvironment = device->getRootDeviceEnvironmentRef();
            this->productHelpers.push_back(std::make_unique<RAIIProductHelperFactory<MockProductHelper>>(rootDeviceEnvironment));
            this->productHelpers.back()->mockProductHelper->isHostUsmAllocationReuseSupportedResult = true;
            rootDeviceEnvironment.getMutableHardwareInfo()->caps.sharedUsmAllocationReuseSupported = true;
            device->sharedUsmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
        }
        auto mockMemoryManager = static_cast<MockMemoryManager *>(this->device0->getMemoryManager());
        mockMemoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
        this->device0->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(false));
    }
    void TearDown() override {
        while (!this->productHelpers.empty()) {
            this->productHelpers.pop_back();
        }
        SvmDeviceAllocationCachePerRootDeviceTest::TearDown();
    }
    VariableBackup<ApiSpecificConfig::ApiType> apiTypeBackup{&apiTypeForUlts, ApiSpecificConfig::OCL};
    std::vector<std::unique_ptr<RAIIProductHelperFactory<MockProductHelper>>> productHelpers;
};

TEST_F(SvmHostAndSharedAllocationCachePerRootDeviceTest, givenBothRootDevicesSupportingReuseWhenInitializingCachesThenHostAndSharedAllocationCachesAreCreated) {
    initSvmManager();

    EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);
    EXPECT_NE(nullptr, svmManager->usmSharedAllocationsCache);
}

TEST_F(SvmHostAndSharedAllocationCachePerRootDeviceTest, givenSecondRootDeviceWithoutHostUsmReuseSupportWhenInitializingCachesThenHostAllocationCacheIsNotCreated) {
    productHelpers[1]->mockProductHelper->isHostUsmAllocationReuseSupportedResult = false;
    initSvmManager();

    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
}

TEST_F(SvmHostAndSharedAllocationCachePerRootDeviceTest, givenDebuggerOnSecondRootDeviceWhenInitializingCachesThenHostAndSharedAllocationCachesAreNotCreated) {
    device1->getRootDeviceEnvironmentRef().debugger.reset(new MockDebugger);
    device1->setDebugger(device1->getRootDeviceEnvironmentRef().debugger.get());
    initSvmManager();

    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
    EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);
}

TEST_F(SvmHostAndSharedAllocationCachePerRootDeviceTest, givenSecondRootDeviceWithoutSharedUsmReuseSupportWhenInitializingCachesThenSharedAllocationCacheIsNotCreated) {
    device1->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps.sharedUsmAllocationReuseSupported = false;
    initSvmManager();

    EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);
}

TEST_F(SvmHostAndSharedAllocationCachePerRootDeviceTest, givenSharedUsmReuseBudgetOnlyOnSecondRootDeviceWhenInitializingCachesThenSharedAllocationCacheIsCreated) {
    device0->sharedUsmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    initSvmManager();

    EXPECT_NE(nullptr, svmManager->usmSharedAllocationsCache);
}

TEST_F(SvmHostAndSharedAllocationCachePerRootDeviceTest, givenDebuggerOnSecondRootDeviceWhenInitializingCachesThenOnlyDeviceAllocationCacheOfFirstRootDeviceIsCreated) {
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(-1);
    for (auto &productHelper : productHelpers) {
        productHelper->mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
    }
    device1->getRootDeviceEnvironmentRef().debugger.reset(new MockDebugger);
    device1->setDebugger(device1->getRootDeviceEnvironmentRef().debugger.get());
    initSvmManager();

    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_EQ(nullptr, svmManager->usmDeviceAllocationsCaches[1]);
}

struct SvmDeviceAllocationCacheSubDeviceTest : public SvmDeviceAllocationCacheReuseLimitTest {
    void SetUp() override {
        SvmDeviceAllocationCacheReuseLimitTest::SetUp();
        debugManager.flags.EnableLocalMemory.set(1);
        this->deviceFactory = std::make_unique<UltDeviceFactory>(1, 2);
        this->rootDevice = this->deviceFactory->rootDevices[0];
        this->subDevice = this->deviceFactory->subDevices[0];
        setIntegratedDevice(*this->rootDevice, false);
        this->memoryManager = reinterpret_cast<MockMemoryManager *>(this->rootDevice->getMemoryManager());
        this->subDevice->usmReuseInfo.init(1 * MemoryConstants::gigaByte, subDeviceThreshold);
        this->rootDevice->usmReuseInfo.init(1 * MemoryConstants::gigaByte, rootDeviceThreshold);
        this->svmManager = std::make_unique<MockSVMAllocsManager>(this->memoryManager);
        this->svmManager->initUsmAllocationsCaches({this->rootDevice});
        ASSERT_NE(nullptr, this->svmManager->usmDeviceAllocationsCaches[0]);
        this->svmManager->freeSVMAlloc(this->svmManager->createUnifiedMemoryAllocation(cachedAllocationSize, this->createSubDeviceMemoryProperties()));
        ASSERT_EQ(1u, this->svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    }
    size_t allocateOnSubDeviceWithAdditionalRootUsage(uint64_t additionalUsage) {
        auto &usedLocalMemory = this->memoryManager->localMemAllocsSize[this->rootDevice->getRootDeviceIndex()];
        usedLocalMemory += static_cast<size_t>(additionalUsage);
        auto ptr = this->svmManager->createUnifiedMemoryAllocation(missAllocationSize, this->createSubDeviceMemoryProperties());
        usedLocalMemory -= static_cast<size_t>(additionalUsage);
        EXPECT_NE(nullptr, ptr);
        this->svmManager->freeSVMAlloc(ptr);
        return this->svmManager->usmDeviceAllocationsCaches[0]->allocations.size();
    }
    UnifiedMemoryProperties createSubDeviceMemoryProperties() {
        return this->createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, this->subDevice);
    }
    MockDevice *rootDevice = nullptr;
    SubDevice *subDevice = nullptr;
    static constexpr uint64_t subDeviceThreshold = 1 * MemoryConstants::gigaByte;
    static constexpr uint64_t rootDeviceThreshold = 2 * MemoryConstants::gigaByte;
};

TEST_F(SvmDeviceAllocationCacheSubDeviceTest, givenRootDeviceUsageAboveOneTileThresholdButBelowRootThresholdWhenCacheMissOnSubDeviceThenCacheIsNotTrimmed) {
    EXPECT_EQ(2u, allocateOnSubDeviceWithAdditionalRootUsage(subDeviceThreshold));
}

TEST_F(SvmDeviceAllocationCacheSubDeviceTest, givenRootDeviceUsageReachingRootThresholdWhenCacheMissOnSubDeviceThenCacheIsTrimmed) {
    EXPECT_EQ(1u, allocateOnSubDeviceWithAdditionalRootUsage(rootDeviceThreshold));
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationWithIsInternalAllocationSetWhenAllocatingAfterFreeThenDoNotReuseAllocation) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);

    unifiedMemoryProperties.isInternalAllocation = true;
    auto testedAllocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);
    auto svmData = svmManager->getSVMAlloc(testedAllocation);
    EXPECT_NE(nullptr, svmData);
    EXPECT_TRUE(svmData->isInternalAllocation);

    svmManager->freeSVMAlloc(testedAllocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenCachedAllocationWithDifferentIpcHandleTypeFlagsWhenAllocatingAfterFreeThenIpcHandleTypeFlagsAreTakenFromRequest) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    constexpr uint32_t defaultIpcHandleTypeFlag = 0x1u;
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    unifiedMemoryProperties.ipcHandleTypeFlags = NEO::unifiedMemoryPropertiesIpcHandleTypeFlagFabricAccessible;
    auto cachedPtr = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    ASSERT_NE(nullptr, cachedPtr);
    svmManager->freeSVMAlloc(cachedPtr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    unifiedMemoryProperties.ipcHandleTypeFlags = defaultIpcHandleTypeFlag;
    auto ptr = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_EQ(cachedPtr, ptr);
    auto svmData = svmManager->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, svmData);
    EXPECT_EQ(defaultIpcHandleTypeFlag, svmData->ipcHandleTypeFlags);

    svmManager->freeSVMAlloc(ptr);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationInUsageWhenAllocatingAfterFreeThenDoNotReuseAllocation) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    svmManager->freeSVMAllocDefer(allocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);

    MockMemoryManager *mockMemoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    mockMemoryManager->deferAllocInUse = true;
    auto testedAllocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 1u);
    auto svmData = svmManager->getSVMAlloc(testedAllocation);
    EXPECT_NE(nullptr, svmData);

    svmManager->freeSVMAllocDefer(testedAllocation);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 2u);

    svmManager->cleanupUSMAllocCaches();
}

struct SvmDeviceAllocationCachePeerTest : public SvmDeviceAllocationCacheTest {
    void SetUp() override {
        SvmDeviceAllocationCacheTest::SetUp();
        debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
        deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
        device = deviceFactory->rootDevices[0];
        memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
        svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
        device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
        svmManager->initUsmAllocationsCaches({device});
        svmManager->setPeerAllocationsCallbacks(
            [this](const void *peerOwnerPtr) {
                StackVec<GraphicsAllocation *, 4> peerAllocations;
                if (peerOwnerPtr == this->ptr) {
                    peerAllocations.push_back(&this->peerAllocation);
                }
                return peerAllocations;
            },
            [this](const void *peerOwnerPtr) { this->releasedPeerOwnerPtrs.push_back(peerOwnerPtr); });

        unifiedMemoryProperties = std::make_unique<UnifiedMemoryProperties>(createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device));
        ptr = svmManager->createUnifiedMemoryAllocation(allocationSize, *unifiedMemoryProperties);
        csr = device->getDefaultEngine().commandStreamReceiver;
    }

    void TearDown() override {
        svmManager->cleanupUSMAllocCaches();
        SvmDeviceAllocationCacheTest::TearDown();
    }

    static constexpr size_t allocationSize = MemoryConstants::pageSize64k;
    DebugManagerStateRestore restore;
    std::unique_ptr<UltDeviceFactory> deviceFactory;
    Device *device = nullptr;
    MockMemoryManager *memoryManager = nullptr;
    std::unique_ptr<MockSVMAllocsManager> svmManager;
    std::unique_ptr<UnifiedMemoryProperties> unifiedMemoryProperties;
    void *ptr = nullptr;
    CommandStreamReceiver *csr = nullptr;
    MockGraphicsAllocation peerAllocation;
    std::vector<const void *> releasedPeerOwnerPtrs;
};

TEST_F(SvmDeviceAllocationCachePeerTest, givenCachedAllocationWhenCacheIsTrimmedThenItsPeerAllocationsAreReleased) {
    svmManager->freeSVMAlloc(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_TRUE(releasedPeerOwnerPtrs.empty());

    svmManager->usmDeviceAllocationsCaches[0]->trim();

    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenCachedAllocationWhenOldAllocationsAreTrimmedThenItsPeerAllocationsAreReleased) {
    svmManager->freeSVMAlloc(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->usmDeviceAllocationsCaches[0]->trimOldAllocs(std::chrono::high_resolution_clock::now(), false);

    EXPECT_TRUE(svmManager->usmDeviceAllocationsCaches[0]->allocations.empty());
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenCachedAllocationWhenOldAllocationsAreTrimmedThenPeerAllocationsAreReleasedWithoutHoldingCacheLock) {
    auto cache = svmManager->usmDeviceAllocationsCaches[0].get();
    bool cacheLockFreeDuringRelease = false;
    svmManager->setPeerAllocationsCallbacks(
        [](const void *) { return StackVec<GraphicsAllocation *, 4>{}; },
        [cache, &cacheLockFreeDuringRelease](const void *) {
            cacheLockFreeDuringRelease = cache->mtx.try_lock();
            if (cacheLockFreeDuringRelease) {
                cache->mtx.unlock();
            }
        });
    svmManager->freeSVMAlloc(ptr);
    ASSERT_EQ(1u, cache->allocations.size());

    cache->trimOldAllocs(std::chrono::high_resolution_clock::now(), false);

    EXPECT_TRUE(cache->allocations.empty());
    EXPECT_TRUE(cacheLockFreeDuringRelease);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenAllocationWhenFreedBlockingThenItsPeerAllocationsAreWaitedFor) {
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->freeSVMAlloc(ptr, true);

    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(waitsBefore + 2u, memoryManager->waitForEnginesCompletionCalled);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenPeerAllocationWithPendingWorkWhenDeferFreedAllocationIsRequestedThenItIsNotReusedUntilPeerWorkCompletes) {
    memoryManager->callBaseAllocInUse = true;
    constexpr TaskCountType peerTaskCount = 1u;
    peerAllocation.updateTaskCount(peerTaskCount, csr->getOsContext().getContextId());
    *csr->getTagAddress() = peerTaskCount - 1;

    svmManager->freeSVMAllocDefer(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto newAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, *unifiedMemoryProperties);
    EXPECT_NE(ptr, newAllocation);

    *csr->getTagAddress() = peerTaskCount;
    auto reusedAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, *unifiedMemoryProperties);
    EXPECT_EQ(ptr, reusedAllocation);

    svmManager->freeSVMAlloc(newAllocation);
    svmManager->freeSVMAlloc(reusedAllocation);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenImportedAllocationWhenFreedThroughInteriorPointerThenItsPeerAllocationsAreReleasedByAllocationBase) {
    svmManager->getSVMAlloc(ptr)->isImportedAllocation = true;

    svmManager->freeSVMAlloc(ptrOffset(ptr, 0x100));

    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenImportedAllocationWhenFreedBlockingThroughInteriorPointerThenItsPeerAllocationsAreWaitedFor) {
    svmManager->getSVMAlloc(ptr)->isImportedAllocation = true;
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->freeSVMAlloc(ptrOffset(ptr, 0x100), true);

    EXPECT_EQ(waitsBefore + 2u, memoryManager->waitForEnginesCompletionCalled);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenImportedAllocationWithPendingPeerWorkWhenDeferFreedThroughInteriorPointerThenItIsFreedOnlyAfterPeerWorkCompletes) {
    svmManager->getSVMAlloc(ptr)->isImportedAllocation = true;
    memoryManager->callBaseAllocInUse = true;
    constexpr TaskCountType peerTaskCount = 1u;
    peerAllocation.updateTaskCount(peerTaskCount, csr->getOsContext().getContextId());
    *csr->getTagAddress() = peerTaskCount - 1;

    svmManager->freeSVMAllocDefer(ptrOffset(ptr, 0x100));

    EXPECT_NE(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_TRUE(releasedPeerOwnerPtrs.empty());

    *csr->getTagAddress() = peerTaskCount;
    svmManager->freeSVMAllocDeferImpl();

    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

struct SvmDeviceAllocationCachePendingPeerWorkTest : public SvmDeviceAllocationCachePeerTest {
    void SetUp() override {
        SvmDeviceAllocationCachePeerTest::SetUp();
        memoryManager->callBaseAllocInUse = true;
        peerAllocation.updateTaskCount(peerTaskCount, csr->getOsContext().getContextId());
        *csr->getTagAddress() = peerTaskCount - 1;
    }

    void TearDown() override {
        completePeerWork();
        SvmDeviceAllocationCachePeerTest::TearDown();
    }

    void completePeerWork() {
        *csr->getTagAddress() = peerTaskCount;
    }

    static constexpr TaskCountType peerTaskCount = 1u;
};

TEST_F(SvmDeviceAllocationCachePendingPeerWorkTest, givenDeferFreedCachedAllocationWithPendingPeerWorkWhenCacheIsTrimmedThenItIsKeptAndItsPeerAllocationsAreNotReleased) {
    svmManager->freeSVMAllocDefer(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->usmDeviceAllocationsCaches[0]->trim();

    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_TRUE(releasedPeerOwnerPtrs.empty());

    completePeerWork();
    svmManager->usmDeviceAllocationsCaches[0]->trim();

    EXPECT_TRUE(svmManager->usmDeviceAllocationsCaches[0]->allocations.empty());
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePendingPeerWorkTest, givenDeferFreedCachedAllocationWithPendingPeerWorkWhenCachesAreCleanedUpThenPeerAllocationsAreWaitedForBeforeTheyAreReleased) {
    svmManager->freeSVMAllocDefer(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    size_t releasesBeforeWait = std::numeric_limits<size_t>::max();
    memoryManager->waitForEnginesCompletionCallback = [this, &releasesBeforeWait]() {
        releasesBeforeWait = std::min(releasesBeforeWait, releasedPeerOwnerPtrs.size());
        completePeerWork();
    };
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->cleanupUSMAllocCaches();

    EXPECT_EQ(waitsBefore + 2u, memoryManager->waitForEnginesCompletionCalled);
    EXPECT_EQ(0u, releasesBeforeWait);
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePendingPeerWorkTest, givenCachedAllocationWithPendingPeerWorkWhenDeviceAllocCacheOfRootDeviceIsTrimmedThenItIsDeferredWithoutWaiting) {
    svmManager->freeSVMAllocDefer(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->trimUSMDeviceAllocCacheOfRootDevice(device->getRootDeviceIndex());

    EXPECT_TRUE(svmManager->usmDeviceAllocationsCaches[0]->allocations.empty());
    EXPECT_EQ(1u, svmManager->getNumDeferFreeAllocs());
    EXPECT_EQ(waitsBefore, memoryManager->waitForEnginesCompletionCalled);
    EXPECT_TRUE(releasedPeerOwnerPtrs.empty());

    completePeerWork();
    svmManager->freeSVMAllocDeferImpl();
    EXPECT_EQ(0u, svmManager->getNumDeferFreeAllocs());
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenCachedAndDeferFreedDeviceAllocationsWhenGettingRecycledDeviceMemorySizeThenOnlyDeviceMemoryOfThisDeviceIsCounted) {
    EXPECT_EQ(0u, svmManager->getRecycledDeviceMemorySize(*device));
    svmManager->freeSVMAlloc(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(allocationSize, svmManager->getRecycledDeviceMemorySize(*device));

    MockGraphicsAllocation deviceGraphicsAllocation(device->getRootDeviceIndex(), nullptr, 3 * allocationSize);
    SvmAllocationData deferFreedDeviceAllocation(device->getRootDeviceIndex());
    deferFreedDeviceAllocation.device = device;
    deferFreedDeviceAllocation.memoryType = InternalMemoryType::deviceUnifiedMemory;
    deferFreedDeviceAllocation.gpuAllocations.addAllocation(&deviceGraphicsAllocation);
    MockGraphicsAllocation hostGraphicsAllocation(device->getRootDeviceIndex(), nullptr, 5 * allocationSize);
    SvmAllocationData deferFreedHostAllocation(device->getRootDeviceIndex());
    deferFreedHostAllocation.device = device;
    deferFreedHostAllocation.memoryType = InternalMemoryType::hostUnifiedMemory;
    deferFreedHostAllocation.gpuAllocations.addAllocation(&hostGraphicsAllocation);
    auto &deferFreeAllocs = svmManager->svmDeferFreeAllocs.allocations;
    deferFreeAllocs.emplace(reinterpret_cast<const void *>(0x1000), deferFreedDeviceAllocation);
    deferFreeAllocs.emplace(reinterpret_cast<const void *>(0x2000), deferFreedHostAllocation);

    EXPECT_EQ(4 * allocationSize, svmManager->getRecycledDeviceMemorySize(*device));

    SvmAllocationData importedDeviceAllocation(deferFreedDeviceAllocation);
    importedDeviceAllocation.isImportedAllocation = true;
    deferFreeAllocs.emplace(reinterpret_cast<const void *>(0x3000), importedDeviceAllocation);
    EXPECT_EQ(4 * allocationSize, svmManager->getRecycledDeviceMemorySize(*device));

    memoryManager->memoryBackingGuaranteed = false;
    EXPECT_EQ(0u, svmManager->getRecycledDeviceMemorySize(*device));
    memoryManager->memoryBackingGuaranteed = true;
    deferFreeAllocs.clear();

    UltDeviceFactory otherDeviceFactory{1, 0};
    EXPECT_EQ(0u, svmManager->getRecycledDeviceMemorySize(*otherDeviceFactory.rootDevices[0]));
}

TEST(SvmRecycledDeviceMemoryTest, givenDeferFreedAllocationOfSubDeviceWhenGettingRecycledDeviceMemorySizeThenOnlyThatSubDeviceAndItsRootDeviceCountIt) {
    UltDeviceFactory deviceFactory{2, 2};
    MockSVMAllocsManager svmManager(deviceFactory.rootDevices[0]->getMemoryManager());
    MockGraphicsAllocation graphicsAllocation(0u, nullptr, MemoryConstants::pageSize64k);
    SvmAllocationData subDeviceAllocation(1u);
    subDeviceAllocation.device = deviceFactory.subDevices[0];
    subDeviceAllocation.memoryType = InternalMemoryType::deviceUnifiedMemory;
    subDeviceAllocation.gpuAllocations.addAllocation(&graphicsAllocation);
    SvmAllocationData allocationWithoutDevice(1u);
    allocationWithoutDevice.memoryType = InternalMemoryType::deviceUnifiedMemory;
    allocationWithoutDevice.gpuAllocations.addAllocation(&graphicsAllocation);
    auto &deferFreeAllocs = svmManager.svmDeferFreeAllocs.allocations;
    deferFreeAllocs.emplace(reinterpret_cast<const void *>(0x1000), subDeviceAllocation);
    deferFreeAllocs.emplace(reinterpret_cast<const void *>(0x2000), allocationWithoutDevice);

    EXPECT_EQ(MemoryConstants::pageSize64k, svmManager.getRecycledDeviceMemorySize(*deviceFactory.rootDevices[0]));
    EXPECT_EQ(MemoryConstants::pageSize64k, svmManager.getRecycledDeviceMemorySize(*deviceFactory.subDevices[0]));
    EXPECT_EQ(0u, svmManager.getRecycledDeviceMemorySize(*deviceFactory.subDevices[1]));
    EXPECT_EQ(0u, svmManager.getRecycledDeviceMemorySize(*deviceFactory.rootDevices[1]));
    deferFreeAllocs.clear();
}

TEST(SvmAllocationCacheReleaseTest, givenDeviceAllocationCacheNotInitializedWhenDeviceAllocCacheOfRootDeviceIsTrimmedThenNothingHappens) {
    MockMemoryManager memoryManager;
    MockSVMAllocsManager svmManager(&memoryManager);

    svmManager.trimUSMDeviceAllocCacheOfRootDevice(0u);

    EXPECT_EQ(nullptr, svmManager.usmDeviceAllocationsCaches[0]);
}

TEST_F(SvmDeviceAllocationCachePendingPeerWorkTest, givenCachedAllocationWithPendingPeerWorkWhenOldAllocationsAreTrimmedThenItIsDeferredWithItsPeerAllocationsUntilPeerWorkCompletes) {
    svmManager->freeSVMAllocDefer(ptr);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->usmDeviceAllocationsCaches[0]->trimOldAllocs(std::chrono::high_resolution_clock::now(), false);

    EXPECT_TRUE(svmManager->usmDeviceAllocationsCaches[0]->allocations.empty());
    EXPECT_TRUE(releasedPeerOwnerPtrs.empty());
    EXPECT_NE(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_EQ(1u, svmManager->getNumClaimableDeferFreeAllocs());

    completePeerWork();
    svmManager->freeSVMAllocDeferImpl();

    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePendingPeerWorkTest, givenAllocationWithPendingPeerWorkWhenFreedDeferredOutsideCacheThenItIsDeferredWithItsPeerAllocationsUntilPeerWorkCompletes) {
    svmManager->freeSVMAllocImpl(ptr, FreePolicyType::defer, svmManager->getSVMAlloc(ptr));

    EXPECT_TRUE(releasedPeerOwnerPtrs.empty());
    EXPECT_NE(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_EQ(1u, svmManager->getNumClaimableDeferFreeAllocs());

    completePeerWork();
    svmManager->freeSVMAllocDeferImpl();

    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePendingPeerWorkTest, givenAllocationWithPendingPeerWorkWhenFreedBlockingOutsideCacheThenPeerAllocationsAreWaitedForBeforeTheyAreReleased) {
    size_t releasesBeforeWait = std::numeric_limits<size_t>::max();
    memoryManager->waitForEnginesCompletionCallback = [this, &releasesBeforeWait]() {
        releasesBeforeWait = std::min(releasesBeforeWait, releasedPeerOwnerPtrs.size());
        completePeerWork();
    };
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->freeSVMAllocImpl(ptr, FreePolicyType::blocking, svmManager->getSVMAlloc(ptr));

    EXPECT_EQ(waitsBefore + 2u, memoryManager->waitForEnginesCompletionCalled);
    EXPECT_EQ(0u, releasesBeforeWait);
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenAllocationWhenFreedNonBlockingOutsideCacheThenPeerAllocationsAreReleasedWithoutWaiting) {
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->freeSVMAllocImpl(ptr, FreePolicyType::none, svmManager->getSVMAlloc(ptr));

    EXPECT_EQ(waitsBefore, memoryManager->waitForEnginesCompletionCalled);
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

TEST_F(SvmDeviceAllocationCachePeerTest, givenImportedAllocationWhenFreedBlockingThenItsPeerAllocationsAreWaitedForAndReleased) {
    auto svmData = svmManager->getSVMAlloc(ptr);
    svmData->isImportedAllocation = true;
    const auto waitsBefore = memoryManager->waitForEnginesCompletionCalled;

    svmManager->freeSVMAllocImpl(ptr, FreePolicyType::blocking, svmData);

    EXPECT_EQ(waitsBefore + 2u, memoryManager->waitForEnginesCompletionCalled);
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    ASSERT_EQ(1u, releasedPeerOwnerPtrs.size());
    EXPECT_EQ(ptr, releasedPeerOwnerPtrs[0]);
}

struct SvmDeviceAllocationCacheIndirectAccessTest : public SvmDeviceAllocationCacheTest {
    void SetUp() override {
        SvmDeviceAllocationCacheTest::SetUp();
        debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
        deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
        device = deviceFactory->rootDevices[0];
        svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
        svmManager->initUsmAllocationsCaches({device});
        static_cast<MockMemoryManager *>(device->getMemoryManager())->callBaseAllocInUse = true;

        unifiedMemoryProperties = std::make_unique<UnifiedMemoryProperties>(createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device));
        ptr = svmManager->createUnifiedMemoryAllocation(allocationSize, *unifiedMemoryProperties);
        auto svmData = svmManager->getSVMAlloc(ptr);
        gpuAllocation = svmData->gpuAllocations.getDefaultGraphicsAllocation();
        csr = device->getDefaultEngine().commandStreamReceiver;
        contextId = csr->getOsContext().getContextId();

        gpuAllocation->updateTaskCount(packedTaskCount, contextId);
        gpuAllocation->updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, contextId);
        svmManager->indirectAllocationsResidency.emplace(csr, SVMAllocsManager::InternalAllocationsTracker{.latestSentTaskCount = latestIndirectTaskCount, .latestResidentObjectId = svmData->getAllocId()});
        svmManager->maxLatestResidentObjectId = svmData->getAllocId();
    }

    void TearDown() override {
        *csr->getTagAddress() = latestIndirectTaskCount;
        svmManager->indirectAllocationsResidency.clear();
        svmManager->cleanupUSMAllocCaches();
        SvmDeviceAllocationCacheTest::TearDown();
    }

    static constexpr size_t allocationSize = 10u;
    static constexpr TaskCountType packedTaskCount = 1u;
    static constexpr TaskCountType latestIndirectTaskCount = 5u;
    static constexpr TaskCountType laterIndirectTaskCount = 9u;
    DebugManagerStateRestore restore;
    std::unique_ptr<UltDeviceFactory> deviceFactory;
    Device *device = nullptr;
    std::unique_ptr<MockSVMAllocsManager> svmManager;
    std::unique_ptr<UnifiedMemoryProperties> unifiedMemoryProperties;
    void *ptr = nullptr;
    GraphicsAllocation *gpuAllocation = nullptr;
    CommandStreamReceiver *csr = nullptr;
    uint32_t contextId = 0u;
};

TEST_F(SvmDeviceAllocationCacheIndirectAccessTest, givenAllocationKeptResidentForIndirectAccessWithPendingIndirectWorkWhenFreedDeferredThenItIsNotReusedBeforeThatWorkCompletes) {
    *csr->getTagAddress() = packedTaskCount + 1;
    svmManager->freeSVMAllocDefer(ptr);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto newAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, *unifiedMemoryProperties);
    EXPECT_NE(ptr, newAllocation);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->freeSVMAlloc(newAllocation);
}

TEST_F(SvmDeviceAllocationCacheIndirectAccessTest, givenAllocationKeptResidentForIndirectAccessWhenFreedBlockingThenItWaitsForTheLatestIndirectSubmission) {
    *csr->getTagAddress() = latestIndirectTaskCount;
    svmManager->freeSVMAlloc(ptr, true);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    EXPECT_EQ(latestIndirectTaskCount, gpuAllocation->getTaskCount(contextId));
}

TEST_F(SvmDeviceAllocationCacheIndirectAccessTest, givenAllocIdNotYetScannedForIndirectAccessWhenFreedBlockingThenIndirectAccessTaskCountFloorIsNotApplied) {
    svmManager->maxLatestResidentObjectId = svmManager->getSVMAlloc(ptr)->getAllocId() - 1;
    *csr->getTagAddress() = latestIndirectTaskCount;
    svmManager->freeSVMAlloc(ptr, true);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    EXPECT_EQ(packedTaskCount, gpuAllocation->getTaskCount(contextId));
}

TEST_F(SvmDeviceAllocationCacheIndirectAccessTest, givenAllocationNoLongerResidentForIndirectAccessWhenReusedFromCacheThenNextIndirectSubmissionMakesItResident) {
    gpuAllocation->updateResidencyTaskCount(GraphicsAllocation::objectNotResident, contextId);
    *csr->getTagAddress() = latestIndirectTaskCount;
    svmManager->freeSVMAlloc(ptr);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto reusedAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, *unifiedMemoryProperties);
    EXPECT_EQ(ptr, reusedAllocation);

    svmManager->makeIndirectAllocationsResident(*csr, latestIndirectTaskCount);
    EXPECT_TRUE(gpuAllocation->isAlwaysResident(contextId));

    svmManager->freeSVMAlloc(reusedAllocation);
}

TEST_F(SvmDeviceAllocationCacheIndirectAccessTest, givenCachedAllocationWithIndirectSubmissionsAfterInsertWhenTrimmedAfterInsertTimeWorkCompletedThenItIsFreed) {
    svmManager->freeSVMAllocDefer(ptr);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    svmManager->indirectAllocationsResidency.at(csr).latestSentTaskCount = laterIndirectTaskCount;
    *csr->getTagAddress() = latestIndirectTaskCount;

    svmManager->usmDeviceAllocationsCaches[0]->trimOldAllocs(std::chrono::high_resolution_clock::now(), true);

    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_EQ(0u, svmManager->getNumClaimableDeferFreeAllocs());
}

TEST_F(SvmDeviceAllocationCacheIndirectAccessTest, givenCachedAllocationWithInsertTimeWorkPendingWhenTrimmedThenItIsDeferredUntilThatWorkCompletes) {
    svmManager->freeSVMAllocDefer(ptr);
    svmManager->indirectAllocationsResidency.at(csr).latestSentTaskCount = laterIndirectTaskCount;
    *csr->getTagAddress() = latestIndirectTaskCount - 1;

    svmManager->usmDeviceAllocationsCaches[0]->trimOldAllocs(std::chrono::high_resolution_clock::now(), true);

    EXPECT_NE(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_EQ(1u, svmManager->getNumClaimableDeferFreeAllocs());

    *csr->getTagAddress() = latestIndirectTaskCount;
    svmManager->freeSVMAllocDeferImpl();
    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
}

HWTEST_F(SvmDeviceAllocationCacheIndirectAccessTest, givenCachedAllocationWithIndirectSubmissionsAfterInsertWhenTrimmedBlockingThenItWaitsOnlyForInsertTimeWork) {
    auto &ultCsr = deviceFactory->rootDevices[0]->getUltCommandStreamReceiver<FamilyType>();
    ultCsr.callBaseWaitForCompletionWithTimeout = false;
    svmManager->freeSVMAllocDefer(ptr);
    svmManager->indirectAllocationsResidency.at(csr).latestSentTaskCount = laterIndirectTaskCount;
    *csr->getTagAddress() = latestIndirectTaskCount - 1;

    svmManager->usmDeviceAllocationsCaches[0]->trim();

    EXPECT_EQ(nullptr, svmManager->getSVMAlloc(ptr));
    EXPECT_EQ(latestIndirectTaskCount, ultCsr.latestWaitForCompletionWithTimeoutTaskCount.load());
}

TEST_F(SvmDeviceAllocationCacheTest, givenUsmReuseCleanerWhenTrimOldInCachesCalledThenOldAllocationsAreRemovedIfDeferredDeleterHasNoWork) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(0);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(false));
    auto mockUnifiedMemoryReuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(device->executionEnvironment->unifiedMemoryReuseCleaner.get());
    EXPECT_EQ(0u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_EQ(1u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0].get(), mockUnifiedMemoryReuseCleaner->allocationCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    auto allocation2 = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    EXPECT_NE(allocation2, nullptr);
    svmManager->freeSVMAlloc(allocation);
    svmManager->freeSVMAlloc(allocation2);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 2u);

    const auto baseTimePoint = std::chrono::high_resolution_clock::now();
    const auto oldTimePoint = baseTimePoint - UnifiedMemoryReuseCleaner::maxHoldTime;
    const auto notTrimmedTimePoint = baseTimePoint + std::chrono::hours(24);

    svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime = oldTimePoint;
    svmManager->usmDeviceAllocationsCaches[0]->allocations[1].saveTime = notTrimmedTimePoint;

    memoryManager->setDeferredDeleter(new MockDeferredDeleter);
    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(2u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(notTrimmedTimePoint, svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime);

    svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime = oldTimePoint;
    memoryManager->setDeferredDeleter(nullptr);
    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(0u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
}

TEST_F(SvmDeviceAllocationCacheTest, givenDirectSubmissionLightWhenTrimOldInCachesCalledThenAllOldAllocationsAreRemoved) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(0);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(true));
    auto mockUnifiedMemoryReuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(device->executionEnvironment->unifiedMemoryReuseCleaner.get());
    EXPECT_EQ(0u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_EQ(1u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0].get(), mockUnifiedMemoryReuseCleaner->allocationCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    auto allocation2 = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    EXPECT_NE(allocation2, nullptr);
    svmManager->freeSVMAlloc(allocation);
    svmManager->freeSVMAlloc(allocation2);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 2u);

    const auto baseTimePoint = std::chrono::high_resolution_clock::now();
    const auto oldTimePoint = baseTimePoint - UnifiedMemoryReuseCleaner::maxHoldTime;

    svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime = oldTimePoint;
    svmManager->usmDeviceAllocationsCaches[0]->allocations[1].saveTime = oldTimePoint;

    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(0u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
}

namespace {
struct TrimOldInCachesScenario {
    bool trimAllAllocations = false;
    bool directSubmissionLightActive = false;
    bool ringRunning = false;
    bool ownershipBusy = false;
    bool underMemoryPressure = false;
};

size_t getCachedAllocationsCountAfterTrimOldInCaches(const TrimOldInCachesScenario &scenario) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(0);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    memoryManager->setDeferredDeleter(nullptr);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(scenario.trimAllAllocations));
    auto mockUnifiedMemoryReuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(device->executionEnvironment->unifiedMemoryReuseCleaner.get());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});

    OsContextMock osContext(0u, EngineDescriptorHelper::getDefaultDescriptor());
    osContext.mockDirectSubmissionLightActive = scenario.directSubmissionLightActive;
    MockCommandStreamReceiver csr(*device->executionEnvironment, 0u, device->getDeviceBitfield());
    csr.isDirectSubmissionRingRunningReturnValue = scenario.ringRunning;
    csr.tryObtainUniqueOwnershipFails = scenario.ownershipBusy;
    memoryManager->allRegisteredEngines[0].emplace_back(&csr, &osContext);

    RootDeviceIndicesContainer rootDeviceIndices{mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::deviceUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    unifiedMemoryProperties.device = device;
    auto allocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    auto allocation2 = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    svmManager->freeSVMAlloc(allocation);
    svmManager->freeSVMAlloc(allocation2);
    const auto oldTimePoint = std::chrono::high_resolution_clock::now() - UnifiedMemoryReuseCleaner::maxHoldTime;
    for (auto &cachedAllocation : svmManager->usmDeviceAllocationsCaches[0]->allocations) {
        cachedAllocation.saveTime = oldTimePoint;
    }
    if (scenario.underMemoryPressure) {
        memoryManager->usmReuseInfo.init(0u, 0u);
    }

    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    const auto cachedAllocationsCount = svmManager->usmDeviceAllocationsCaches[0]->allocations.size();

    memoryManager->allRegisteredEngines[0].pop_back();
    svmManager->cleanupUSMAllocCaches();
    return cachedAllocationsCount;
}

} // namespace

TEST_F(SvmDeviceAllocationCacheTest, givenTrimAllAllocationsAndDirectSubmissionLightRingRunningWhenTrimOldInCachesCalledThenNoAllocationIsRemoved) {
    EXPECT_EQ(2u, getCachedAllocationsCountAfterTrimOldInCaches({.trimAllAllocations = true, .directSubmissionLightActive = true, .ringRunning = true}));
}

TEST_F(SvmDeviceAllocationCacheTest, givenTrimAllAllocationsAndDirectSubmissionLightRingStoppedWhenTrimOldInCachesCalledThenAllOldAllocationsAreRemoved) {
    EXPECT_EQ(0u, getCachedAllocationsCountAfterTrimOldInCaches({.trimAllAllocations = true, .directSubmissionLightActive = true}));
}

TEST_F(SvmDeviceAllocationCacheTest, givenTrimAllAllocationsAndDirectSubmissionLightCsrOwnedByOtherThreadWhenTrimOldInCachesCalledThenNoAllocationIsRemoved) {
    EXPECT_EQ(2u, getCachedAllocationsCountAfterTrimOldInCaches({.trimAllAllocations = true, .directSubmissionLightActive = true, .ownershipBusy = true}));
}

TEST_F(SvmDeviceAllocationCacheTest, givenTrimAllAllocationsAndNonLightDirectSubmissionRingRunningWhenTrimOldInCachesCalledThenAllOldAllocationsAreRemoved) {
    EXPECT_EQ(0u, getCachedAllocationsCountAfterTrimOldInCaches({.trimAllAllocations = true, .ringRunning = true}));
}

TEST_F(SvmDeviceAllocationCacheTest, givenNoTrimAllAllocationsAndDirectSubmissionLightRingRunningWhenTrimOldInCachesCalledThenOneOldAllocationIsRemoved) {
    EXPECT_EQ(1u, getCachedAllocationsCountAfterTrimOldInCaches({.directSubmissionLightActive = true, .ringRunning = true}));
}

TEST_F(SvmDeviceAllocationCacheTest, givenTrimAllAllocationsAndDirectSubmissionLightRingRunningAndMemoryPressureWhenTrimOldInCachesCalledThenAllOldAllocationsAreRemoved) {
    EXPECT_EQ(0u, getCachedAllocationsCountAfterTrimOldInCaches({.trimAllAllocations = true, .directSubmissionLightActive = true, .ringRunning = true, .underMemoryPressure = true}));
}

TEST_F(SvmDeviceAllocationCacheTest, givenNoRegisteredAllocationCachesWhenCheckingIfAnyDirectSubmissionLightRingIsRunningThenFalseIsReturned) {
    MockUnifiedMemoryReuseCleaner cleaner(true);
    EXPECT_FALSE(cleaner.isAnyDirectSubmissionLightRingRunning());
}

TEST_F(SvmDeviceAllocationCacheTest, givenUsmReuseCleanerWhenTrimOldInCachesCalledAndDiscreteDeviceShouldLimitUsmReuseThenAllOldAllocationsAreRemovedEvenIfDeferredDeleterHasWork) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(0);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(false));
    auto mockUnifiedMemoryReuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(device->executionEnvironment->unifiedMemoryReuseCleaner.get());
    EXPECT_EQ(0u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    EXPECT_EQ(1u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0].get(), mockUnifiedMemoryReuseCleaner->allocationCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    auto allocation2 = svmManager->createUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    EXPECT_NE(allocation2, nullptr);
    svmManager->freeSVMAlloc(allocation);
    svmManager->freeSVMAlloc(allocation2);
    EXPECT_EQ(svmManager->usmDeviceAllocationsCaches[0]->allocations.size(), 2u);

    const auto baseTimePoint = std::chrono::high_resolution_clock::now();
    const auto oldTimePoint = baseTimePoint - UnifiedMemoryReuseCleaner::limitedHoldTime;

    svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime = oldTimePoint;
    svmManager->usmDeviceAllocationsCaches[0]->allocations[1].saveTime = oldTimePoint;

    memoryManager->setDeferredDeleter(new MockDeferredDeleter);
    setIntegratedDevice(*device, false);
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, alwaysLimited);
    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenDiscreteDeviceAndOnlyHostMemoryPressureWhenTrimOldInCachesCalledThenOnlyHostCacheIsTrimmedWhileDeferredDeleterHasWork) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(0);
    auto device = deviceFactory->rootDevices[0];
    setIntegratedDevice(*device, false);
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(false));
    auto mockUnifiedMemoryReuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(device->executionEnvironment->unifiedMemoryReuseCleaner.get());
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);
    ASSERT_EQ(2u, mockUnifiedMemoryReuseCleaner->allocationCaches.size());

    auto deviceAllocation = svmManager->createUnifiedMemoryAllocation(10u, createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device));
    auto hostAllocation = svmManager->createHostUnifiedMemoryAllocation(10u, createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr));
    ASSERT_NE(nullptr, deviceAllocation);
    ASSERT_NE(nullptr, hostAllocation);
    svmManager->freeSVMAlloc(deviceAllocation);
    svmManager->freeSVMAlloc(hostAllocation);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    ASSERT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    const auto oldTimePoint = std::chrono::high_resolution_clock::now() - UnifiedMemoryReuseCleaner::limitedHoldTime;
    svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime = oldTimePoint;
    svmManager->usmHostAllocationsCache->allocations[0].saveTime = oldTimePoint;

    memoryManager->setDeferredDeleter(new MockDeferredDeleter);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, alwaysLimited);
    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenAllocationsInReuseWhenTrimOldAllocsCalledThenTrimAllocationsSavedBeforeTimePointLargestFirst) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto allocation = svmManager->createUnifiedMemoryAllocation(1 * MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocation2 = svmManager->createUnifiedMemoryAllocation(2 * MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocation3 = svmManager->createUnifiedMemoryAllocation(3 * MemoryConstants::pageSize64k, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    EXPECT_NE(allocation2, nullptr);
    EXPECT_NE(allocation3, nullptr);
    svmManager->freeSVMAlloc(allocation);
    svmManager->freeSVMAlloc(allocation2);
    svmManager->freeSVMAlloc(allocation3);
    EXPECT_EQ(3u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(1 * MemoryConstants::pageSize64k, svmManager->usmDeviceAllocationsCaches[0]->allocations[0].allocationSize);
    EXPECT_EQ(2 * MemoryConstants::pageSize64k, svmManager->usmDeviceAllocationsCaches[0]->allocations[1].allocationSize);
    EXPECT_EQ(3 * MemoryConstants::pageSize64k, svmManager->usmDeviceAllocationsCaches[0]->allocations[2].allocationSize);

    const auto baseTimePoint = std::chrono::high_resolution_clock::now();
    const auto timeDiff = std::chrono::microseconds(1);

    svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime = baseTimePoint;
    svmManager->usmDeviceAllocationsCaches[0]->allocations[1].saveTime = baseTimePoint + timeDiff * 2;
    svmManager->usmDeviceAllocationsCaches[0]->allocations[2].saveTime = baseTimePoint + timeDiff;

    svmManager->usmDeviceAllocationsCaches[0]->trimOldAllocs(baseTimePoint + timeDiff, false);
    EXPECT_EQ(2u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(1 * MemoryConstants::pageSize64k, svmManager->usmDeviceAllocationsCaches[0]->allocations[0].allocationSize);
    EXPECT_EQ(2 * MemoryConstants::pageSize64k, svmManager->usmDeviceAllocationsCaches[0]->allocations[1].allocationSize);

    svmManager->usmDeviceAllocationsCaches[0]->trimOldAllocs(baseTimePoint + timeDiff, false);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(2 * MemoryConstants::pageSize64k, svmManager->usmDeviceAllocationsCaches[0]->allocations[0].allocationSize);

    svmManager->usmDeviceAllocationsCaches[0]->trimOldAllocs(baseTimePoint + timeDiff, false);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(baseTimePoint + timeDiff * 2, svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime);

    svmManager->cleanupUSMAllocCaches();
}

using SvmHostAllocationCacheTest = Test<SvmAllocationCacheTestFixture>;

TEST_F(SvmHostAllocationCacheTest, givenAllocationCacheDisabledWhenCheckingIfEnabledThenItIsDisabled) {
    DebugManagerStateRestore restorer;
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(0);
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto allocation = svmManager->createHostUnifiedMemoryAllocation(1u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);

    allocation = svmManager->createHostUnifiedMemoryAllocation(1u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    svmManager->freeSVMAllocDefer(allocation);
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
}

HWTEST_F(SvmHostAllocationCacheTest, givenOclApiSpecificConfigAndProductHelperAndDebuggerWhenCheckingIfEnabledThenEnableCorrectly) {
    VariableBackup<ApiSpecificConfig::ApiType> backup(&apiTypeForUlts, ApiSpecificConfig::OCL);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    device->initUsmReuseLimits();
    RAIIProductHelperFactory<MockProductHelper> raii(*device->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    const auto expectedMaxSize = static_cast<size_t>(0.02 * device->getMemoryManager()->getSystemSharedMemory(0u));
    EXPECT_EQ(expectedMaxSize, device->getMemoryManager()->usmReuseInfo.getMaxAllocationsSavedForReuseSize());

    {
        raii.mockProductHelper->isHostUsmAllocationReuseSupportedResult = false;
        device->getMemoryManager()->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
    }
    {
        raii.mockProductHelper->isHostUsmAllocationReuseSupportedResult = true;
        device->getMemoryManager()->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);
    }
    {
        device->getRootDeviceEnvironmentRef().debugger.reset(new MockDebugger);
        device->setDebugger(device->getRootDeviceEnvironmentRef().debugger.get());
        raii.mockProductHelper->isHostUsmAllocationReuseSupportedResult = true;
        device->getMemoryManager()->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);

        device->getRootDeviceEnvironmentRef().debugger.reset(nullptr);
        device->setDebugger(nullptr);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);
    }

    for (int32_t csrType = 0;
         csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum);
         ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(csrType);
        debugManager.flags.ExperimentalEnableHostAllocationCache.set(2);
        raii.mockProductHelper->isHostUsmAllocationReuseSupportedResult = true;
        device->getMemoryManager()->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
        svmManager->initUsmAllocationsCaches({device});
        ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);
        EXPECT_EQ(csrType != 0, svmManager->usmHostAllocationsCache->requireUpdatingAllocsForIndirectAccess);
    }

    for (int32_t csrType = 0;
         csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum);
         ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(csrType);
        raii.mockProductHelper->isHostUsmAllocationReuseSupportedResult = true;
        device->getMemoryManager()->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(NEO::DeviceFactory::isHwModeSelected(), nullptr != svmManager->usmHostAllocationsCache);
    }
}

TEST_F(SvmHostAllocationCacheTest, givenReuseLimitFlagWhenInitUsmReuseLimitCalledThenLimitThresholdSetCorrectly) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());

    {
        DebugManagerStateRestore restore;
        debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.set(0);
        memoryManager->initUsmReuseLimits();
        EXPECT_EQ(UsmReuseInfo::notLimited, memoryManager->usmReuseInfo.getLimitAllocationsReuseThreshold());
    }
    {
        DebugManagerStateRestore restore;
        debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.set(70);
        memoryManager->initUsmReuseLimits();
        const auto systemSharedMemory = memoryManager->getSystemSharedMemory(device->getRootDeviceIndex());
        const auto expectedLimitThreshold = static_cast<uint64_t>(0.7 * systemSharedMemory);
        EXPECT_EQ(expectedLimitThreshold, memoryManager->usmReuseInfo.getLimitAllocationsReuseThreshold());
    }
    {
        DebugManagerStateRestore restore;
        debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.set(-1);
        memoryManager->initUsmReuseLimits();
        const auto systemSharedMemory = memoryManager->getSystemSharedMemory(device->getRootDeviceIndex());
        const auto expectedLimitThreshold = static_cast<uint64_t>(0.8 * systemSharedMemory);
        EXPECT_EQ(expectedLimitThreshold, memoryManager->usmReuseInfo.getLimitAllocationsReuseThreshold());
    }
}

struct SvmHostAllocationCacheSimpleTestDataType {
    size_t allocationSize;
    void *allocation;
};

TEST_F(SvmHostAllocationCacheTest, givenAllocationCacheEnabledWhenFreeingHostAllocationThenItIsPutIntoCache) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto testDataset = std::vector<SvmHostAllocationCacheSimpleTestDataType>(
        {{1u, nullptr},
         {(allocationSizeBasis * 1) - 1, nullptr},
         {(allocationSizeBasis * 1), nullptr},
         {(allocationSizeBasis * 1) + 1, nullptr},
         {(allocationSizeBasis * 2) - 1, nullptr},
         {(allocationSizeBasis * 2), nullptr},
         {(allocationSizeBasis * 2) + 1, nullptr}});

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    for (auto &testData : testDataset) {
        testData.allocation = svmManager->createHostUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        ASSERT_NE(testData.allocation, nullptr);
    }
    size_t expectedCacheSize = 0u;
    ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), expectedCacheSize);

    for (auto const &testData : testDataset) {
        svmManager->freeSVMAlloc(testData.allocation);
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), ++expectedCacheSize);
        bool foundInCache = false;
        for (auto i = 0u; i < svmManager->usmHostAllocationsCache->allocations.size(); ++i) {
            if (svmManager->usmHostAllocationsCache->allocations[i].allocation == testData.allocation) {
                foundInCache = true;
                auto svmData = svmManager->getSVMAlloc(testData.allocation);
                EXPECT_NE(nullptr, svmData);
                EXPECT_EQ(svmData, svmManager->usmHostAllocationsCache->allocations[i].svmData);
                EXPECT_EQ(svmData->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBufferSize(),
                          svmManager->usmHostAllocationsCache->allocations[i].allocationSize);
                break;
            }
        }
        EXPECT_TRUE(foundInCache);
    }
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), testDataset.size());

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationCacheEnabledWhenInitializedThenMaxSizeIsSetCorrectly) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(2);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto expectedMaxSize = static_cast<size_t>(svmManager->memoryManager->getSystemSharedMemory(mockRootDeviceIndex) * 0.02);
    EXPECT_EQ(expectedMaxSize, device->getMemoryManager()->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationCacheEnabledWhenFreeingHostAllocationThenItIsPutIntoCacheOnlyIfMaxSizeWillNotBeExceeded) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    constexpr auto allocationSize = MemoryConstants::pageSize64k;
    memoryManager->usmReuseInfo.init(allocationSize, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    {
        auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = svmManager->createHostUnifiedMemoryAllocation(1u, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);
        EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(allocation);
        EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(allocation2);
        EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation);
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(recycledAllocation);

        svmManager->trimUSMHostAllocCache();
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
    {
        auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = svmManager->createHostUnifiedMemoryAllocation(1u, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);
        EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAllocDefer(allocation);
        EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAllocDefer(allocation2);
        EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation);
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAllocDefer(recycledAllocation);

        svmManager->trimUSMHostAllocCache();
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationCacheEnabledWhenFreeingHostAllocationAndShouldLimitUsmReuseThenItIsNotPutIntoCache) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    constexpr auto allocationSize = MemoryConstants::pageSize64k;
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
    ASSERT_NE(allocation, nullptr);
    auto allocation2 = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
    ASSERT_NE(allocation2, nullptr);
    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, alwaysLimited);
    svmManager->freeSVMAlloc(allocation2);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationCacheEnabledAndMultipleSVMManagersWhenFreeingHostAllocationThenItIsPutIntoCacheOnlyIfMaxSizeWillNotBeExceeded) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    auto secondSvmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    constexpr auto allocationSize = MemoryConstants::pageSize64k;
    memoryManager->usmReuseInfo.init(allocationSize, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    secondSvmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);
    ASSERT_NE(nullptr, secondSvmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    {
        auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = secondSvmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);
        EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(0u, secondSvmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(allocation);
        EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        secondSvmManager->freeSVMAlloc(allocation2);
        EXPECT_EQ(0u, secondSvmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation);
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(recycledAllocation);

        svmManager->trimUSMHostAllocCache();
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
    {
        auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation, nullptr);
        auto allocation2 = secondSvmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        ASSERT_NE(allocation2, nullptr);
        EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(0u, secondSvmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        secondSvmManager->freeSVMAlloc(allocation2);
        EXPECT_EQ(1u, secondSvmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        svmManager->freeSVMAlloc(allocation);
        EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
        EXPECT_EQ(allocationSize, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        auto recycledAllocation = secondSvmManager->createHostUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(recycledAllocation, allocation2);
        EXPECT_EQ(secondSvmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());

        secondSvmManager->freeSVMAlloc(recycledAllocation);

        secondSvmManager->trimUSMHostAllocCache();
        EXPECT_EQ(secondSvmManager->usmHostAllocationsCache->allocations.size(), 0u);
        EXPECT_EQ(0u, memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize());
    }
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationsWithDifferentSizesWhenAllocatingAfterFreeThenReturnCorrectCachedAllocationAndSetAubTbxWritable) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto testDataset = std::vector<SvmHostAllocationCacheSimpleTestDataType>(
        {
            {(allocationSizeBasis * 1), nullptr},
            {(allocationSizeBasis * 1) + 1, nullptr},
            {(allocationSizeBasis * 2), nullptr},
            {(allocationSizeBasis * 2) + 1, nullptr},
            {(allocationSizeBasis * 3), nullptr},
            {(allocationSizeBasis * 3) + 1, nullptr},
        });

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    for (auto &testData : testDataset) {
        testData.allocation = svmManager->createHostUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        ASSERT_NE(testData.allocation, nullptr);
    }

    size_t expectedCacheSize = 0u;
    ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), expectedCacheSize);

    for (auto const &testData : testDataset) {
        svmManager->freeSVMAlloc(testData.allocation);
    }

    ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), testDataset.size());

    std::vector<void *> allocationsToFree;

    constexpr auto allBanks = std::numeric_limits<uint32_t>::max();
    for (auto allocInfo : svmManager->usmHostAllocationsCache->allocations) {
        allocInfo.svmData->gpuAllocations.getDefaultGraphicsAllocation()->setAubWritable(false, allBanks);
        allocInfo.svmData->gpuAllocations.getDefaultGraphicsAllocation()->setTbxWritable(false, allBanks);
    }

    for (auto &testData : testDataset) {
        auto secondAllocation = svmManager->createHostUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), testDataset.size() - 1);
        EXPECT_EQ(secondAllocation, testData.allocation);
        auto allocData = svmManager->getSVMAlloc(secondAllocation);
        EXPECT_NE(nullptr, allocData);
        EXPECT_TRUE(allocData->gpuAllocations.getDefaultGraphicsAllocation()->isAubWritable(allBanks));
        EXPECT_TRUE(allocData->gpuAllocations.getDefaultGraphicsAllocation()->isTbxWritable(allBanks));
        svmManager->freeSVMAlloc(secondAllocation);
        EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), testDataset.size());
    }

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationsWithDifferentSizesWhenAllocatingAfterFreeThenLimitMemoryWastage) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto allocation = svmManager->createHostUnifiedMemoryAllocation(SVMAllocsManager::SvmAllocationCache::minimalSizeToCheckUtilization, unifiedMemoryProperties);
    ASSERT_NE(allocation, nullptr);

    svmManager->freeSVMAlloc(allocation);

    ASSERT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    constexpr auto allowedSizeForReuse = static_cast<size_t>(SVMAllocsManager::SvmAllocationCache::minimalSizeToCheckUtilization * SVMAllocsManager::SvmAllocationCache::minimalAllocUtilization);
    constexpr auto notAllowedSizeDueToMemoryWastage = allowedSizeForReuse - 1u;

    auto notReusedDueToMemoryWastage = svmManager->createHostUnifiedMemoryAllocation(notAllowedSizeDueToMemoryWastage, unifiedMemoryProperties);
    EXPECT_NE(nullptr, notReusedDueToMemoryWastage);
    EXPECT_NE(notReusedDueToMemoryWastage, allocation);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    auto reused = svmManager->createHostUnifiedMemoryAllocation(allowedSizeForReuse, unifiedMemoryProperties);
    EXPECT_NE(nullptr, notReusedDueToMemoryWastage);
    EXPECT_EQ(reused, allocation);
    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(notReusedDueToMemoryWastage);
    svmManager->freeSVMAlloc(reused);
    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationOverSizeLimitWhenAllocatingAfterFreeThenDontSaveForReuse) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);
    const auto notAcceptedAllocSize = SVMAllocsManager::SvmAllocationCache::maxServicedSize + 1;

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto mockGa = std::make_unique<MockGraphicsAllocation>(mockRootDeviceIndex, nullptr, notAcceptedAllocSize);
    mockGa->gpuAddress = 0xbadf00;
    mockGa->cpuPtr = reinterpret_cast<void *>(0xbadf00);
    mockGa->setAllocationType(AllocationType::svmCpu);
    memoryManager->mockGa = mockGa.release();
    memoryManager->returnMockGAFromHostPool = true;
    auto allocation = svmManager->createHostUnifiedMemoryAllocation(notAcceptedAllocSize, unifiedMemoryProperties);
    EXPECT_EQ(reinterpret_cast<void *>(0xbadf00), allocation);

    svmManager->freeSVMAlloc(allocation);

    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());
}

TEST_F(SvmHostAllocationCacheTest, givenMultipleAllocationsWhenAllocatingAfterFreeThenReturnAllocationsInCacheStartingFromSmallest) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto testDataset = std::vector<SvmHostAllocationCacheSimpleTestDataType>(
        {
            {(allocationSizeBasis * 1), nullptr},
            {(allocationSizeBasis * 2), nullptr},
            {(allocationSizeBasis * 3), nullptr},
        });

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    for (auto &testData : testDataset) {
        testData.allocation = svmManager->createHostUnifiedMemoryAllocation(testData.allocationSize, unifiedMemoryProperties);
        ASSERT_NE(testData.allocation, nullptr);
    }

    ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);

    for (auto const &testData : testDataset) {
        svmManager->freeSVMAlloc(testData.allocation);
    }

    size_t expectedCacheSize = testDataset.size();
    ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), expectedCacheSize);

    auto allocationLargerThanInCache = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis << 3, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), expectedCacheSize);

    auto firstAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_EQ(firstAllocation, testDataset[0].allocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), --expectedCacheSize);

    auto secondAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_EQ(secondAllocation, testDataset[1].allocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), --expectedCacheSize);

    auto thirdAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_EQ(thirdAllocation, testDataset[2].allocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);

    svmManager->freeSVMAlloc(firstAllocation);
    svmManager->freeSVMAlloc(secondAllocation);
    svmManager->freeSVMAlloc(thirdAllocation);
    svmManager->freeSVMAlloc(allocationLargerThanInCache);

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
}

struct SvmHostAllocationCacheTestDataType {
    SvmHostAllocationCacheTestDataType(size_t allocationSize,
                                       const RootDeviceIndicesContainer &rootDeviceIndicesArg,
                                       std::map<uint32_t, DeviceBitfield> &subdeviceBitFields,
                                       Device *device,
                                       std::string name) : allocationSize(allocationSize),
                                                           unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory,
                                                                                   1,
                                                                                   rootDeviceIndicesArg,
                                                                                   subdeviceBitFields),
                                                           name(name) {

                                                           };
    size_t allocationSize;
    void *allocation{nullptr};
    UnifiedMemoryProperties unifiedMemoryProperties;
    std::string name;
};

TEST_F(SvmHostAllocationCacheTest, givenAllocationsWithDifferentFlagsWhenAllocatingAfterFreeThenReturnCorrectAllocation) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto rootDevice = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(rootDevice->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({rootDevice});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    size_t defaultAllocSize = allocationSizeBasis;
    std::map<uint32_t, DeviceBitfield> subDeviceBitfields = {{0u, rootDevice->getDeviceBitfield()}};
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDevice->getRootDeviceIndex());
    SvmHostAllocationCacheTestDataType
        defaultAlloc(defaultAllocSize,
                     rootDeviceIndices,
                     subDeviceBitfields,
                     rootDevice, "defaultAlloc"),
        writeOnly(defaultAllocSize,
                  rootDeviceIndices,
                  subDeviceBitfields,
                  rootDevice, "writeOnly"),
        readOnly(defaultAllocSize,
                 rootDeviceIndices,
                 subDeviceBitfields,
                 rootDevice, "readOnly"),
        allocWriteCombined(defaultAllocSize,
                           rootDeviceIndices,
                           subDeviceBitfields,
                           rootDevice, "allocWriteCombined");
    writeOnly.unifiedMemoryProperties.allocationFlags.flags.writeOnly = true;
    readOnly.unifiedMemoryProperties.allocationFlags.flags.readOnly = true;
    allocWriteCombined.unifiedMemoryProperties.allocationFlags.allocFlags.allocWriteCombined = true;

    auto testDataset = std::vector<SvmHostAllocationCacheTestDataType>({defaultAlloc, writeOnly, readOnly, allocWriteCombined});
    for (auto &allocationDataToVerify : testDataset) {

        for (auto &testData : testDataset) {
            testData.allocation = svmManager->createHostUnifiedMemoryAllocation(testData.allocationSize, testData.unifiedMemoryProperties);
        }
        ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);

        for (auto &testData : testDataset) {
            svmManager->freeSVMAlloc(testData.allocation);
        }
        ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), testDataset.size());

        auto allocationFromCache = svmManager->createHostUnifiedMemoryAllocation(allocationDataToVerify.allocationSize, allocationDataToVerify.unifiedMemoryProperties);
        EXPECT_EQ(allocationFromCache, allocationDataToVerify.allocation);

        auto allocationNotFromCache = svmManager->createHostUnifiedMemoryAllocation(allocationDataToVerify.allocationSize, allocationDataToVerify.unifiedMemoryProperties);
        for (auto &cachedAllocation : testDataset) {
            EXPECT_NE(allocationNotFromCache, cachedAllocation.allocation);
        }
        svmManager->freeSVMAlloc(allocationFromCache);
        svmManager->freeSVMAlloc(allocationNotFromCache);

        svmManager->trimUSMHostAllocCache();
        ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
    }
}

TEST_F(SvmHostAllocationCacheTest, givenHostOutOfMemoryWhenAllocatingThenCacheIsTrimmedAndAllocationSucceeds) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    device->injectMemoryManager(new MockMemoryManagerWithCapacity(*device->getExecutionEnvironment()));
    MockMemoryManagerWithCapacity *memoryManager = static_cast<MockMemoryManagerWithCapacity *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    memoryManager->capacity = MemoryConstants::pageSize64k * 3;

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);

    auto allocationInCache = svmManager->createHostUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocationInCache2 = svmManager->createHostUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocationInCache3 = svmManager->createHostUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
    svmManager->freeSVMAlloc(allocationInCache);
    svmManager->freeSVMAlloc(allocationInCache2);
    svmManager->freeSVMAllocDefer(allocationInCache3);

    ASSERT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 3u);
    ASSERT_NE(svmManager->getSVMAlloc(allocationInCache), nullptr);
    ASSERT_NE(svmManager->getSVMAlloc(allocationInCache2), nullptr);
    ASSERT_NE(svmManager->getSVMAlloc(allocationInCache3), nullptr);
    auto ptr = svmManager->createHostUnifiedMemoryAllocation(MemoryConstants::pageSize64k * 2, unifiedMemoryProperties);
    EXPECT_NE(ptr, nullptr);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
    svmManager->freeSVMAlloc(ptr);

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmHostAllocationsCache);
}

TEST_F(SvmHostAllocationCacheTest, givenMultiRootHostAllocationFailingOnSecondRootDeviceWhenAllocatingThenRetryAfterCacheTrimAllocatesMemoryForAllRootDevices) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(2, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    RootDeviceIndicesContainer multiRootDeviceIndices{0u, 1u};
    std::map<uint32_t, DeviceBitfield> multiRootDeviceBitfields{{0u, mockDeviceBitfield}, {1u, mockDeviceBitfield}};
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::hostUnifiedMemory, 1, multiRootDeviceIndices, multiRootDeviceBitfields);

    memoryManager->isMockHostMemoryManager = true;
    memoryManager->forceFailureInAllocationWithHostPointer = true;
    memoryManager->singleFailureInAllocationWithHostPointer = true;

    auto ptr = svmManager->createHostUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties);
    ASSERT_NE(nullptr, ptr);
    EXPECT_EQ(4u, memoryManager->allocateGraphicsMemoryWithPropertiesCount);

    auto svmData = svmManager->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, svmData);
    for (auto rootDeviceIndex : multiRootDeviceIndices) {
        auto allocation = svmData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(ptr, allocation->getUnderlyingBuffer());
    }

    svmManager->freeSVMAlloc(ptr);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationInUsageWhenAllocatingAfterFreeThenDoNotReuseAllocation) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto allocation = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    svmManager->freeSVMAllocDefer(allocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 1u);

    memoryManager->deferAllocInUse = true;
    auto testedAllocation = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 1u);
    auto svmData = svmManager->getSVMAlloc(testedAllocation);
    EXPECT_NE(nullptr, svmData);

    svmManager->freeSVMAllocDefer(testedAllocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 2u);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationInUsageWhenReleaseInPlaceAndAllocatingAfterFreeThenReuseAllocation) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto allocation = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 1u);

    memoryManager->deferAllocInUse = true;
    auto testedAllocation = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
    auto svmData = svmManager->getSVMAlloc(testedAllocation);
    EXPECT_NE(nullptr, svmData);

    svmManager->freeSVMAlloc(testedAllocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 1u);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationMarkedCompletedWhenAllocatingAfterFreeThenDoNotCallAllocInUse) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto allocation = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    EXPECT_EQ(0u, memoryManager->waitForEnginesCompletionCalled);
    svmManager->freeSVMAlloc(allocation, true);
    EXPECT_EQ(1u, memoryManager->waitForEnginesCompletionCalled);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 1u);

    auto &svmAllocCacheInfo = svmManager->usmHostAllocationsCache->allocations[0];
    EXPECT_FALSE(svmAllocCacheInfo.isInUseCheckRequired);

    memoryManager->deferAllocInUse = true;
    auto testedAllocation = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 0u);
    auto svmData = svmManager->getSVMAlloc(testedAllocation);
    EXPECT_EQ(0u, memoryManager->allocInUseCalled);
    EXPECT_NE(nullptr, svmData);

    svmManager->freeSVMAlloc(testedAllocation);
    EXPECT_EQ(svmManager->usmHostAllocationsCache->allocations.size(), 1u);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationsInReuseWhenTrimOldAllocsCalledThenTrimAllocationsSavedBeforeTimePointLargestFirst) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto allocation = svmManager->createUnifiedMemoryAllocation(1 * MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocation2 = svmManager->createUnifiedMemoryAllocation(2 * MemoryConstants::pageSize64k, unifiedMemoryProperties);
    auto allocation3 = svmManager->createUnifiedMemoryAllocation(3 * MemoryConstants::pageSize64k, unifiedMemoryProperties);
    EXPECT_NE(allocation, nullptr);
    EXPECT_NE(allocation2, nullptr);
    EXPECT_NE(allocation3, nullptr);
    svmManager->freeSVMAlloc(allocation);
    svmManager->freeSVMAlloc(allocation2);
    svmManager->freeSVMAlloc(allocation3);
    EXPECT_EQ(3u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_EQ(1 * MemoryConstants::pageSize64k, svmManager->usmHostAllocationsCache->allocations[0].allocationSize);
    EXPECT_EQ(2 * MemoryConstants::pageSize64k, svmManager->usmHostAllocationsCache->allocations[1].allocationSize);
    EXPECT_EQ(3 * MemoryConstants::pageSize64k, svmManager->usmHostAllocationsCache->allocations[2].allocationSize);

    auto baseTimePoint = std::chrono::high_resolution_clock::now();
    auto timeDiff = std::chrono::microseconds(1);

    svmManager->usmHostAllocationsCache->allocations[0].saveTime = baseTimePoint;
    svmManager->usmHostAllocationsCache->allocations[1].saveTime = baseTimePoint + timeDiff * 2;
    svmManager->usmHostAllocationsCache->allocations[2].saveTime = baseTimePoint + timeDiff;

    svmManager->usmHostAllocationsCache->trimOldAllocs(baseTimePoint + timeDiff, false);
    EXPECT_EQ(2u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_EQ(1 * MemoryConstants::pageSize64k, svmManager->usmHostAllocationsCache->allocations[0].allocationSize);
    EXPECT_EQ(2 * MemoryConstants::pageSize64k, svmManager->usmHostAllocationsCache->allocations[1].allocationSize);

    svmManager->usmHostAllocationsCache->trimOldAllocs(baseTimePoint + timeDiff, false);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_EQ(2 * MemoryConstants::pageSize64k, svmManager->usmHostAllocationsCache->allocations[0].allocationSize);

    svmManager->usmHostAllocationsCache->trimOldAllocs(baseTimePoint + timeDiff, false);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());
    EXPECT_EQ(baseTimePoint + timeDiff * 2, svmManager->usmHostAllocationsCache->allocations[0].saveTime);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenMultiDeviceWhenHostAllocationCachedForOneDeviceThenItIsNotReusedForDifferentDevice) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(2, 0);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device0 = deviceFactory->rootDevices[0];
    auto device1 = deviceFactory->rootDevices[1];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device0->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device0});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    constexpr auto allocationSize = MemoryConstants::pageSize64k;

    RootDeviceIndicesContainer rootDeviceIndices0;
    rootDeviceIndices0.pushUnique(device0->getRootDeviceIndex());
    std::map<uint32_t, DeviceBitfield> deviceBitfields0 = {{device0->getRootDeviceIndex(), device0->getDeviceBitfield()}};
    UnifiedMemoryProperties propertiesForDevice0(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices0, deviceBitfields0);

    RootDeviceIndicesContainer rootDeviceIndices1;
    rootDeviceIndices1.pushUnique(device1->getRootDeviceIndex());
    std::map<uint32_t, DeviceBitfield> deviceBitfields1 = {{device1->getRootDeviceIndex(), device1->getDeviceBitfield()}};
    UnifiedMemoryProperties propertiesForDevice1(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices1, deviceBitfields1);

    auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, propertiesForDevice0);
    ASSERT_NE(allocation, nullptr);

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    auto newAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, propertiesForDevice1);
    EXPECT_NE(newAllocation, nullptr);
    EXPECT_NE(newAllocation, allocation);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(newAllocation);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenMultiDeviceWhenHostAllocationCachedForOneDeviceThenItIsReusedForSameDevice) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(2, 0);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device0 = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device0->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device0});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    constexpr auto allocationSize = MemoryConstants::pageSize64k;

    RootDeviceIndicesContainer rootDeviceIndices0;
    rootDeviceIndices0.pushUnique(device0->getRootDeviceIndex());
    std::map<uint32_t, DeviceBitfield> deviceBitfields0 = {{device0->getRootDeviceIndex(), device0->getDeviceBitfield()}};
    UnifiedMemoryProperties propertiesForDevice0(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices0, deviceBitfields0);

    auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, propertiesForDevice0);
    ASSERT_NE(allocation, nullptr);

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    auto recycledAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, propertiesForDevice0);
    EXPECT_EQ(recycledAllocation, allocation);
    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(recycledAllocation);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenMultiDeviceWhenHostAllocationCachedForBothDevicesThenItIsReusedForEitherDevice) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(2, 0);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device0 = deviceFactory->rootDevices[0];
    auto device1 = deviceFactory->rootDevices[1];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device0->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device0});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    constexpr auto allocationSize = MemoryConstants::pageSize64k;

    RootDeviceIndicesContainer bothRootDeviceIndices;
    bothRootDeviceIndices.pushUnique(device0->getRootDeviceIndex());
    bothRootDeviceIndices.pushUnique(device1->getRootDeviceIndex());
    std::map<uint32_t, DeviceBitfield> bothDeviceBitfields = {
        {device0->getRootDeviceIndex(), device0->getDeviceBitfield()},
        {device1->getRootDeviceIndex(), device1->getDeviceBitfield()}};
    UnifiedMemoryProperties propertiesForBothDevices(InternalMemoryType::hostUnifiedMemory, 1, bothRootDeviceIndices, bothDeviceBitfields);

    auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, propertiesForBothDevices);
    ASSERT_NE(allocation, nullptr);

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    RootDeviceIndicesContainer rootDeviceIndices1;
    rootDeviceIndices1.pushUnique(device1->getRootDeviceIndex());
    std::map<uint32_t, DeviceBitfield> deviceBitfields1 = {{device1->getRootDeviceIndex(), device1->getDeviceBitfield()}};
    UnifiedMemoryProperties propertiesForDevice1(InternalMemoryType::hostUnifiedMemory, 1, rootDeviceIndices1, deviceBitfields1);

    auto recycledAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSize, propertiesForDevice1);
    EXPECT_EQ(recycledAllocation, allocation);
    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(recycledAllocation);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, givenMultiDeviceContextWhenDeviceAllocationIsRequestedForAllRootDevicesThenCachedAllocationOfSameDeviceIsReused) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(2, 0);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto device0 = deviceFactory->rootDevices[0];
    auto device1 = deviceFactory->rootDevices[1];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device0->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device0->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device0});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);

    RootDeviceIndicesContainer bothRootDeviceIndices;
    bothRootDeviceIndices.pushUnique(device0->getRootDeviceIndex());
    bothRootDeviceIndices.pushUnique(device1->getRootDeviceIndex());
    std::map<uint32_t, DeviceBitfield> bothDeviceBitfields = {
        {device0->getRootDeviceIndex(), device0->getDeviceBitfield()},
        {device1->getRootDeviceIndex(), device1->getDeviceBitfield()}};
    UnifiedMemoryProperties properties(InternalMemoryType::deviceUnifiedMemory, 1, bothRootDeviceIndices, bothDeviceBitfields);
    properties.device = device0;

    auto allocation = svmManager->createUnifiedMemoryAllocation(MemoryConstants::pageSize64k, properties);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(nullptr, svmManager->getSVMAlloc(allocation)->gpuAllocations.getGraphicsAllocation(device1->getRootDeviceIndex()));

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto recycledAllocation = svmManager->createUnifiedMemoryAllocation(MemoryConstants::pageSize64k, properties);
    EXPECT_EQ(allocation, recycledAllocation);
    EXPECT_EQ(0u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->freeSVMAlloc(recycledAllocation);
    svmManager->cleanupUSMAllocCaches();
}

struct SvmSharedAllocationCacheTestFixture : SvmAllocationCacheTestFixture {
    UnifiedMemoryProperties createSharedMemoryProperties(Device *device) {
        return createMemoryProperties(InternalMemoryType::sharedUnifiedMemory, device);
    }
    static void initReuseBudgets(Device &device, uint64_t budget) {
        device.usmReuseInfo.init(budget, UsmReuseInfo::notLimited);
        device.sharedUsmReuseInfo.init(budget, UsmReuseInfo::notLimited);
    }
};
using SvmSharedAllocationCacheTest = Test<SvmSharedAllocationCacheTestFixture>;

TEST_F(SvmSharedAllocationCacheTest, givenAllocationCacheDisabledWhenCheckingIfEnabledThenItIsDisabled) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(0);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    device->initUsmReuseLimits();
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);
    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    EXPECT_NE(allocation, nullptr);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);
}

HWTEST_F(SvmSharedAllocationCacheTest, givenApiSpecificConfigAndProductHelperAndDebuggerWhenCheckingIfEnabledThenEnableCorrectly) {
    VariableBackup<ApiSpecificConfig::ApiType> backup(&apiTypeForUlts, ApiSpecificConfig::OCL);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    device->initUsmReuseLimits();
    auto &hwInfo = *device->getRootDeviceEnvironmentRef().getMutableHardwareInfo();

    {
        hwInfo.caps.sharedUsmAllocationReuseSupported = false;
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);
    }
    {
        hwInfo.caps.sharedUsmAllocationReuseSupported = true;
        device->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(NEO::DeviceFactory::isHwModeSelected(), nullptr != svmManager->usmSharedAllocationsCache);
    }
    {
        device->getRootDeviceEnvironmentRef().debugger.reset(new MockDebugger);
        device->setDebugger(device->getRootDeviceEnvironmentRef().debugger.get());
        hwInfo.caps.sharedUsmAllocationReuseSupported = true;
        device->initUsmReuseLimits();
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        svmManager->initUsmAllocationsCaches({device});
        EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);
        device->getRootDeviceEnvironmentRef().debugger.reset(nullptr);
        device->setDebugger(nullptr);
    }
}

HWTEST_F(SvmSharedAllocationCacheTest, givenSharedReuseUnsupportedByProductWhenForceEnabledByDebugFlagThenReuseBudgetIsGrantedAndCacheInitialized) {
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    RAIIProductHelperFactory<MockProductHelper> raii(*device->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    auto &hwInfo = *device->getRootDeviceEnvironmentRef().getMutableHardwareInfo();
    raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = false;
    hwInfo.caps.sharedUsmAllocationReuseSupported = false;

    device->initUsmReuseLimits();
    EXPECT_LT(0u, device->sharedUsmReuseInfo.getMaxAllocationsSavedForReuseSize());

    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    svmManager->initUsmAllocationsCaches({device});
    EXPECT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    svmManager->cleanupUSMAllocCaches();
}

HWTEST_F(SvmSharedAllocationCacheTest, givenDeviceAndSharedCacheFlagCombinationsWhenInitUsmReuseLimitsThenEachBudgetIsSetIndependently) {
    VariableBackup<ApiSpecificConfig::ApiType> backup(&apiTypeForUlts, ApiSpecificConfig::OCL);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    RAIIProductHelperFactory<MockProductHelper> raii(*device->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    auto &hwInfo = *device->getRootDeviceEnvironmentRef().getMutableHardwareInfo();
    MockAILConfiguration mockAilConfigurationHelper;
    device->mockAilConfigurationHelper = &mockAilConfigurationHelper;
    mockAilConfigurationHelper.limitAmountOfDeviceMemoryForRecyclingReturn = false;
    raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
    hwInfo.caps.sharedUsmAllocationReuseSupported = true;

    const auto totalDeviceMemory = device->getGlobalMemorySize(static_cast<uint32_t>(device->getDeviceBitfield().to_ulong()));
    constexpr double defaultFraction = 0.08;

    constexpr int32_t flagDefault = -1;
    constexpr int32_t flagDisabled = 0;
    constexpr int32_t flagEnabledPercent = 50;
    const int32_t flagValues[] = {flagDefault, flagDisabled, flagEnabledPercent};

    // both caches are supported by the product here, so default (-1) maps to defaultFraction; any other value is the percent
    auto fractionForFlag = [&](int32_t flagValue) -> double {
        return flagValue == flagDefault ? defaultFraction : 0.01 * flagValue;
    };

    for (auto deviceFlag : flagValues) {
        for (auto sharedFlag : flagValues) {
            DebugManagerStateRestore restore;
            debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(deviceFlag);
            debugManager.flags.ExperimentalEnableSharedAllocationCache.set(sharedFlag);

            device->initUsmReuseLimits();

            const auto expectedDeviceMaxSize = static_cast<uint64_t>(fractionForFlag(deviceFlag) * totalDeviceMemory);
            const auto expectedSharedMaxSize = static_cast<uint64_t>(fractionForFlag(sharedFlag) * totalDeviceMemory);
            EXPECT_EQ(expectedDeviceMaxSize, device->usmReuseInfo.getMaxAllocationsSavedForReuseSize())
                << "deviceFlag=" << deviceFlag << " sharedFlag=" << sharedFlag;
            EXPECT_EQ(expectedSharedMaxSize, device->sharedUsmReuseInfo.getMaxAllocationsSavedForReuseSize())
                << "deviceFlag=" << deviceFlag << " sharedFlag=" << sharedFlag;
        }
    }
}

HWTEST_F(SvmSharedAllocationCacheTest, givenDeviceCacheDisabledByFlagAndSharedCacheDefaultWhenInitUsmReuseLimitsThenOnlySharedBudgetIsNonZero) {
    VariableBackup<ApiSpecificConfig::ApiType> backup(&apiTypeForUlts, ApiSpecificConfig::OCL);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(0);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    RAIIProductHelperFactory<MockProductHelper> raii(*device->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    auto &hwInfo = *device->getRootDeviceEnvironmentRef().getMutableHardwareInfo();
    MockAILConfiguration mockAilConfigurationHelper;
    device->mockAilConfigurationHelper = &mockAilConfigurationHelper;
    mockAilConfigurationHelper.limitAmountOfDeviceMemoryForRecyclingReturn = false;
    raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
    hwInfo.caps.sharedUsmAllocationReuseSupported = true;

    device->initUsmReuseLimits();

    const auto totalDeviceMemory = device->getGlobalMemorySize(static_cast<uint32_t>(device->getDeviceBitfield().to_ulong()));
    const auto expectedSharedMaxSize = static_cast<uint64_t>(0.08 * totalDeviceMemory);
    EXPECT_EQ(0u, device->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
    EXPECT_EQ(expectedSharedMaxSize, device->sharedUsmReuseInfo.getMaxAllocationsSavedForReuseSize());
}

HWTEST_F(SvmSharedAllocationCacheTest, givenAilLimitsDeviceMemoryForRecyclingAndSharedReuseSupportedWhenInitUsmReuseLimitsThenSharedBudgetIsZero) {
    VariableBackup<ApiSpecificConfig::ApiType> backup(&apiTypeForUlts, ApiSpecificConfig::OCL);
    DebugManagerStateRestore restore;
    // keep both flags at default so enablement is decided purely by product/AIL
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(-1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(-1);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    RAIIProductHelperFactory<MockProductHelper> raii(*device->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    auto &hwInfo = *device->getRootDeviceEnvironmentRef().getMutableHardwareInfo();
    MockAILConfiguration mockAilConfigurationHelper;
    device->mockAilConfigurationHelper = &mockAilConfigurationHelper;
    mockAilConfigurationHelper.limitAmountOfDeviceMemoryForRecyclingReturn = true;
    raii.mockProductHelper->isDeviceUsmAllocationReuseSupportedResult = true;
    hwInfo.caps.sharedUsmAllocationReuseSupported = true;

    device->initUsmReuseLimits();

    // AIL limit gates both default-enabled caches off, so neither budget is granted
    EXPECT_EQ(0u, device->usmReuseInfo.getMaxAllocationsSavedForReuseSize());
    EXPECT_EQ(0u, device->sharedUsmReuseInfo.getMaxAllocationsSavedForReuseSize());
}

HWTEST_F(SvmSharedAllocationCacheTest, givenNoUnifiedMemoryReuseCleanerWhenInitUsmAllocationsCachesThenSharedCacheIsBuiltWithoutRegistration) {
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    debugManager.flags.ExperimentalUSMAllocationReuseCleaner.set(0);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    // exercise the branch where no reuse cleaner exists; nothing is registered against it
    device->getExecutionEnvironment()->unifiedMemoryReuseCleaner.reset(nullptr);

    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);

    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});

    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);
    EXPECT_TRUE(svmManager->usmSharedAllocationsCache->usesSharedUsmReuseInfo);

    const auto rootDeviceIndex = device->getRootDeviceIndex();
    const bool roundTo2MB = device->getMemoryManager()->isKmdMigrationAvailable(rootDeviceIndex) ||
                            debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.get() ||
                            device->getProductHelper().is2MBLocalMemAlignmentEnabled();
    const auto expectedAlignment = roundTo2MB ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    EXPECT_EQ(expectedAlignment, svmManager->usmSharedAllocationsCache->allocationSizeAlignment);

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenKmdMigratedSharedAllocationWhenFreeingThenItIsPutIntoCacheAndReused) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->unifiedSharedMemoryUseGpuVaAsCpuPtr = true;
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    constexpr size_t kmdAllocationSize = 2 * MemoryConstants::megaByte;
    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(kmdAllocationSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    EXPECT_EQ(nullptr, svmData->cpuAllocation);

    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto recycled = svmManager->createSharedUnifiedMemoryAllocation(kmdAllocationSize, unifiedMemoryProperties, &cmdQ);
    EXPECT_EQ(recycled, allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(recycled);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenSharedAllocationWithoutDualStorageWhenFreeingThenItIsPutIntoCacheAndReused) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(0);
    debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    constexpr size_t allocationSize = 2 * MemoryConstants::megaByte;
    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    EXPECT_EQ(nullptr, svmData->cpuAllocation);

    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto recycled = svmManager->createSharedUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties, &cmdQ);
    EXPECT_EQ(recycled, allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(recycled);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenSeparateDeviceAndSharedBudgetsWhenSharedCacheIsFullThenDeviceAllocationIsStillCached) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(0);
    debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(0);
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);

    constexpr size_t allocationSize = 2 * MemoryConstants::megaByte;
    // each cache gets a budget for exactly one allocation; a single shared pool could not hold both
    initReuseBudgets(*device, allocationSize);
    memoryManager->usmReuseInfo.init(allocationSize, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto sharedProperties = createSharedMemoryProperties(device);
    auto sharedAllocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSize, sharedProperties, &cmdQ);
    ASSERT_NE(nullptr, sharedAllocation);
    svmManager->freeSVMAlloc(sharedAllocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto deviceProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);
    auto deviceAllocation = svmManager->createUnifiedMemoryAllocation(allocationSize, deviceProperties);
    ASSERT_NE(nullptr, deviceAllocation);
    svmManager->freeSVMAlloc(deviceAllocation);

    // full shared cache must not consume the separate device budget
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDualStorageSharedAllocationWhenFreeingThenItIsCachedAndDeregisteredFromPageFaultManager) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto mockPageFaultManager = new MockPageFaultManager();
    memoryManager->pageFaultManager.reset(mockPageFaultManager);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    EXPECT_NE(nullptr, svmData->cpuAllocation);
    EXPECT_TRUE(mockPageFaultManager->memoryData.contains(allocation));

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());
    EXPECT_FALSE(mockPageFaultManager->memoryData.contains(allocation));

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDualStorageSharedAllocationWhenReusedThenItIsReregisteredWithPageFaultManager) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto mockPageFaultManager = new MockPageFaultManager();
    memoryManager->pageFaultManager.reset(mockPageFaultManager);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());
    ASSERT_FALSE(mockPageFaultManager->memoryData.contains(allocation));

    auto recycled = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    EXPECT_EQ(recycled, allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());
    EXPECT_TRUE(mockPageFaultManager->memoryData.contains(recycled));

    svmManager->freeSVMAlloc(recycled);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, given2MBLocalMemAlignmentWhenSubAllocationFreedThenItIsReusedDespiteUtilizationCheck) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);
    ASSERT_EQ(MemoryConstants::pageSize2M, svmManager->usmSharedAllocationsCache->allocationSizeAlignment);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    ASSERT_EQ(MemoryConstants::pageSize2M, svmData->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBufferSize());

    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto recycled = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    EXPECT_EQ(recycled, allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(recycled);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmDeviceAllocationCacheTest, given2MBLocalMemAlignmentWhenDeviceSubAllocationFreedThenItIsNotReused) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
    device->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocationSizeAlignment);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device);

    auto allocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    ASSERT_EQ(MemoryConstants::pageSize2M, svmData->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBufferSize());

    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    auto notReused = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    EXPECT_NE(notReused, allocation);
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());

    svmManager->freeSVMAlloc(notReused);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenSharedAllocationInUsageWhenAllocatingAfterFreeThenDoNotReuseAllocation) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->unifiedSharedMemoryUseGpuVaAsCpuPtr = true;
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    constexpr size_t kmdAllocationSize = 2 * MemoryConstants::megaByte;
    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(kmdAllocationSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    svmManager->freeSVMAllocDefer(allocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    memoryManager->deferAllocInUse = true;
    auto notReused = svmManager->createSharedUnifiedMemoryAllocation(kmdAllocationSize, unifiedMemoryProperties, &cmdQ);
    EXPECT_NE(notReused, allocation);
    EXPECT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());
    memoryManager->deferAllocInUse = false;

    svmManager->freeSVMAlloc(notReused);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenCachedSharedAllocationsWhenCallingTrimThenCacheIsEmptied) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->unifiedSharedMemoryUseGpuVaAsCpuPtr = true;
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->trimUSMAllocCaches();
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());
    EXPECT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    svmManager->cleanupUSMAllocCaches();
    EXPECT_EQ(nullptr, svmManager->usmSharedAllocationsCache);
}

TEST_F(SvmSharedAllocationCacheTest, givenDualStorageSharedAllocationWhenFreeingWithoutPageFaultManagerThenItIsCachedWithoutDeregister) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->pageFaultManager.reset(new MockPageFaultManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    ASSERT_NE(nullptr, svmData->cpuAllocation);

    memoryManager->pageFaultManager.reset(nullptr);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDualStorageSharedAllocationWhenFreeingDeferThenItIsCachedAndDeregistered) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto mockPageFaultManager = new MockPageFaultManager();
    memoryManager->pageFaultManager.reset(mockPageFaultManager);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    EXPECT_TRUE(mockPageFaultManager->memoryData.contains(allocation));

    svmManager->freeSVMAllocDefer(allocation);
    EXPECT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());
    EXPECT_FALSE(mockPageFaultManager->memoryData.contains(allocation));

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDualStorageSharedAllocationWhenFreeingDeferWithoutPageFaultManagerThenItIsCached) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->pageFaultManager.reset(new MockPageFaultManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    ASSERT_NE(nullptr, svmData->cpuAllocation);

    memoryManager->pageFaultManager.reset(nullptr);
    svmManager->freeSVMAllocDefer(allocation);
    EXPECT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenSharedReuseBudgetExceededWhenFreeingDeferThenAllocationIsNotCachedAndFreed) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->unifiedSharedMemoryUseGpuVaAsCpuPtr = true;
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    constexpr size_t kmdAllocationSize = 2 * MemoryConstants::megaByte;
    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(kmdAllocationSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);

    device->sharedUsmReuseInfo.init(1u, UsmReuseInfo::notLimited);
    svmManager->freeSVMAllocDefer(allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDiscreteDeviceAndOnlyHostMemoryPressureWhenFreeingSharedAllocationThenItIsNotSavedForReuse) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    setIntegratedDevice(*device, false);
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->unifiedSharedMemoryUseGpuVaAsCpuPtr = true;
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(2 * MemoryConstants::megaByte, createSharedMemoryProperties(device), &cmdQ);
    ASSERT_NE(nullptr, allocation);

    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, alwaysLimited);
    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDiscreteDeviceAndOnlyHostMemoryPressureWhenTrimOldInCachesCalledThenSharedCacheIsTrimmedAndDeviceCacheIsNot) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.ExperimentalEnableDeviceAllocationCache.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    setIntegratedDevice(*device, false);
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->unifiedSharedMemoryUseGpuVaAsCpuPtr = true;
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    device->executionEnvironment->unifiedMemoryReuseCleaner.reset(new MockUnifiedMemoryReuseCleaner(false));
    auto mockUnifiedMemoryReuseCleaner = reinterpret_cast<MockUnifiedMemoryReuseCleaner *>(device->executionEnvironment->unifiedMemoryReuseCleaner.get());
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmDeviceAllocationsCaches[0]);
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto deviceAllocation = svmManager->createUnifiedMemoryAllocation(allocationSizeBasis, createMemoryProperties(InternalMemoryType::deviceUnifiedMemory, device));
    auto sharedAllocation = svmManager->createSharedUnifiedMemoryAllocation(2 * MemoryConstants::megaByte, createSharedMemoryProperties(device), &cmdQ);
    ASSERT_NE(nullptr, deviceAllocation);
    ASSERT_NE(nullptr, sharedAllocation);
    svmManager->freeSVMAlloc(deviceAllocation);
    svmManager->freeSVMAlloc(sharedAllocation);
    ASSERT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    const auto oldTimePoint = std::chrono::high_resolution_clock::now() - UnifiedMemoryReuseCleaner::limitedHoldTime;
    svmManager->usmDeviceAllocationsCaches[0]->allocations[0].saveTime = oldTimePoint;
    svmManager->usmSharedAllocationsCache->allocations[0].saveTime = oldTimePoint;

    memoryManager->setDeferredDeleter(new MockDeferredDeleter);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, alwaysLimited);
    mockUnifiedMemoryReuseCleaner->trimOldInCaches();
    EXPECT_EQ(1u, svmManager->usmDeviceAllocationsCaches[0]->allocations.size());
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenSharedAllocationCacheEnabledWhenSettingCommandStreamReceiverThenIndirectAccessFlagSetCorrectly) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];

    for (int32_t csrType = 0;
         csrType < static_cast<int32_t>(CommandStreamReceiverType::typesNum);
         ++csrType) {
        DebugManagerStateRestore restorer;
        debugManager.flags.SetCommandStreamReceiver.set(csrType);
        debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
        initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        svmManager->initUsmAllocationsCaches({device});
        ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);
        EXPECT_EQ(csrType != 0, svmManager->usmSharedAllocationsCache->requireUpdatingAllocsForIndirectAccess);
    }
}

HWTEST_F(SvmSharedAllocationCacheTest, givenLocalMemAlignmentSettingWhenInitSharedCacheThenAllocationSizeAlignmentSetCorrectly) {
    DebugManagerStateRestore restore;
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    MockDevice *device = deviceFactory->rootDevices[0];
    RAIIProductHelperFactory<MockProductHelper> raii(*device->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);

    {
        raii.mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        svmManager->initUsmAllocationsCaches({device});
        ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);
        EXPECT_EQ(MemoryConstants::pageSize2M, svmManager->usmSharedAllocationsCache->allocationSizeAlignment);
    }
    {
        raii.mockProductHelper->is2MBLocalMemAlignmentEnabledResult = false;
        auto svmManager = std::make_unique<MockSVMAllocsManager>(device->getMemoryManager());
        svmManager->initUsmAllocationsCaches({device});
        ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);
        EXPECT_EQ(MemoryConstants::pageSize64k, svmManager->usmSharedAllocationsCache->allocationSizeAlignment);
    }
}

TEST_F(SvmSharedAllocationCacheTest, givenSharedKmdMigratedOutOfMemoryWhenAllocatingThenCacheIsTrimmedAndAllocationSucceeds) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    device->injectMemoryManager(new MockMemoryManagerWithCapacity(*device->getExecutionEnvironment()));
    auto memoryManager = static_cast<MockMemoryManagerWithCapacity *>(device->getMemoryManager());
    memoryManager->unifiedSharedMemoryUseGpuVaAsCpuPtr = true;
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    constexpr size_t allocSize = 2 * MemoryConstants::megaByte;
    constexpr size_t largerAllocSize = 4 * MemoryConstants::megaByte;
    // KMD migrated shared allocations create a single GPU allocation each.
    memoryManager->capacity = 3 * allocSize;

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocationInCache = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    auto allocationInCache2 = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    auto allocationInCache3 = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocationInCache);
    ASSERT_NE(nullptr, allocationInCache2);
    ASSERT_NE(nullptr, allocationInCache3);
    svmManager->freeSVMAlloc(allocationInCache);
    svmManager->freeSVMAlloc(allocationInCache2);
    svmManager->freeSVMAllocDefer(allocationInCache3);
    ASSERT_EQ(3u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto ptr = svmManager->createSharedUnifiedMemoryAllocation(largerAllocSize, unifiedMemoryProperties, &cmdQ);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(ptr);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenSharedDualStorageOutOfMemoryWhenAllocatingThenCacheIsTrimmedAndAllocationSucceeds) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(1);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    device->injectMemoryManager(new MockMemoryManagerWithCapacity(*device->getExecutionEnvironment()));
    auto memoryManager = static_cast<MockMemoryManagerWithCapacity *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    constexpr size_t allocSize = 2 * MemoryConstants::megaByte;
    constexpr size_t largerAllocSize = 4 * MemoryConstants::megaByte;
    // Dual-storage shared allocations create a CPU and a GPU allocation each (2 * allocSize per allocation).
    memoryManager->capacity = 3 * 2 * allocSize;

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocationInCache = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    auto allocationInCache2 = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    auto allocationInCache3 = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocationInCache);
    ASSERT_NE(nullptr, allocationInCache2);
    ASSERT_NE(nullptr, allocationInCache3);
    auto svmData = svmManager->getSVMAlloc(allocationInCache);
    ASSERT_NE(nullptr, svmData);
    ASSERT_NE(nullptr, svmData->cpuAllocation);
    svmManager->freeSVMAlloc(allocationInCache);
    svmManager->freeSVMAlloc(allocationInCache2);
    svmManager->freeSVMAllocDefer(allocationInCache3);
    ASSERT_EQ(3u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto ptr = svmManager->createSharedUnifiedMemoryAllocation(largerAllocSize, unifiedMemoryProperties, &cmdQ);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(ptr);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenSharedNoDualStorageOutOfMemoryWhenAllocatingThenCacheIsTrimmedAndAllocationSucceeds) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(0);
    debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    device->injectMemoryManager(new MockMemoryManagerWithCapacity(*device->getExecutionEnvironment()));
    auto memoryManager = static_cast<MockMemoryManagerWithCapacity *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    memoryManager->usmReuseInfo.init(0u, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    constexpr size_t allocSize = 2 * MemoryConstants::megaByte;
    constexpr size_t largerAllocSize = 4 * MemoryConstants::megaByte;
    // Without dual storage each shared allocation is a single GPU allocation (allocSize per allocation).
    memoryManager->capacity = 3 * allocSize;

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocationInCache = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    auto allocationInCache2 = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    auto allocationInCache3 = svmManager->createSharedUnifiedMemoryAllocation(allocSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocationInCache);
    ASSERT_NE(nullptr, allocationInCache2);
    ASSERT_NE(nullptr, allocationInCache3);
    auto svmData = svmManager->getSVMAlloc(allocationInCache);
    ASSERT_NE(nullptr, svmData);
    EXPECT_EQ(nullptr, svmData->cpuAllocation);
    svmManager->freeSVMAlloc(allocationInCache);
    svmManager->freeSVMAlloc(allocationInCache2);
    svmManager->freeSVMAllocDefer(allocationInCache3);
    ASSERT_EQ(3u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto ptr = svmManager->createSharedUnifiedMemoryAllocation(largerAllocSize, unifiedMemoryProperties, &cmdQ);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(ptr);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDeviceLessSharedAllocationWhenFreeingThenItIsCachedViaManagerBudgetAndReused) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(0);
    debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = static_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    // device shared budget enables the cache; the device-less allocation must draw the manager budget instead
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    // shared USM with a null device (e.g. zeMemAllocShared with null hDevice) on a single-device context
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::sharedUnifiedMemory, nullptr);

    constexpr size_t allocationSize = 2 * MemoryConstants::megaByte;
    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    ASSERT_EQ(nullptr, svmData->device);

    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());
    // accounted against the manager budget, not the per-device shared budget
    EXPECT_GT(memoryManager->usmReuseInfo.getAllocationsSavedForReuseSize(), 0u);
    EXPECT_EQ(0u, device->sharedUsmReuseInfo.getAllocationsSavedForReuseSize());

    auto recycled = svmManager->createSharedUnifiedMemoryAllocation(allocationSize, unifiedMemoryProperties, &cmdQ);
    EXPECT_EQ(recycled, allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(recycled);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmSharedAllocationCacheTest, givenDualStorageSharedAllocationWhenReusedWithoutPageFaultManagerThenItIsNotReregistered) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableLocalMemory.set(1);
    debugManager.flags.UseKmdMigration.set(0);
    debugManager.flags.ExperimentalEnableSharedAllocationCache.set(1);
    void *cmdQ = reinterpret_cast<void *>(0x12345);
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    memoryManager->pageFaultManager.reset(new MockPageFaultManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    initReuseBudgets(*device, 1 * MemoryConstants::gigaByte);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmSharedAllocationsCache);

    auto unifiedMemoryProperties = createSharedMemoryProperties(device);

    auto allocation = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    ASSERT_NE(nullptr, allocation);
    auto svmData = svmManager->getSVMAlloc(allocation);
    ASSERT_NE(nullptr, svmData);
    ASSERT_NE(nullptr, svmData->cpuAllocation);

    // page fault manager goes away while the allocation sits in the cache: free caches without deregister,
    // reuse must skip re-registration instead of dereferencing the null manager
    memoryManager->pageFaultManager.reset(nullptr);
    svmManager->freeSVMAlloc(allocation);
    ASSERT_EQ(1u, svmManager->usmSharedAllocationsCache->allocations.size());

    auto recycled = svmManager->createSharedUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties, &cmdQ);
    EXPECT_EQ(recycled, allocation);
    EXPECT_EQ(0u, svmManager->usmSharedAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(recycled);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenCachedAllocationWithDifferentIpcHandleTypeFlagsWhenAllocatingAfterFreeThenIpcHandleTypeFlagsAreTakenFromRequest) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    constexpr uint32_t defaultIpcHandleTypeFlag = 0x1u;
    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    unifiedMemoryProperties.ipcHandleTypeFlags = NEO::unifiedMemoryPropertiesIpcHandleTypeFlagFabricAccessible;
    auto cachedPtr = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    ASSERT_NE(nullptr, cachedPtr);
    svmManager->freeSVMAlloc(cachedPtr);
    ASSERT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    unifiedMemoryProperties.ipcHandleTypeFlags = defaultIpcHandleTypeFlag;
    auto ptr = svmManager->createHostUnifiedMemoryAllocation(10u, unifiedMemoryProperties);
    EXPECT_EQ(cachedPtr, ptr);
    auto svmData = svmManager->getSVMAlloc(ptr);
    ASSERT_NE(nullptr, svmData);
    EXPECT_EQ(defaultIpcHandleTypeFlag, svmData->ipcHandleTypeFlags);

    svmManager->freeSVMAlloc(ptr);
    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenAllocationWrappingExternalHostPtrWhenFreedThenItIsNotPutIntoCache) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto externalStorage = reinterpret_cast<void *>(0x100000);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    unifiedMemoryProperties.allocationFlags.hostptr = reinterpret_cast<uintptr_t>(externalStorage);

    auto allocation = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_EQ(externalStorage, allocation);

    svmManager->freeSVMAlloc(allocation);
    EXPECT_EQ(0u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->cleanupUSMAllocCaches();
}

TEST_F(SvmHostAllocationCacheTest, givenCachedAllocationWhenAllocatingWithExternalHostPtrThenCacheIsNotUsed) {
    auto deviceFactory = std::make_unique<UltDeviceFactory>(1, 1);
    DebugManagerStateRestore restore;
    debugManager.flags.ExperimentalEnableHostAllocationCache.set(1);
    auto device = deviceFactory->rootDevices[0];
    auto memoryManager = reinterpret_cast<MockMemoryManager *>(device->getMemoryManager());
    auto svmManager = std::make_unique<MockSVMAllocsManager>(memoryManager);
    memoryManager->usmReuseInfo.init(1 * MemoryConstants::gigaByte, UsmReuseInfo::notLimited);
    svmManager->initUsmAllocationsCaches({device});
    ASSERT_NE(nullptr, svmManager->usmHostAllocationsCache);

    auto unifiedMemoryProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    auto cachedAllocation = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis, unifiedMemoryProperties);
    ASSERT_NE(nullptr, cachedAllocation);
    svmManager->freeSVMAlloc(cachedAllocation);
    ASSERT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    auto externalStorage = alignedMalloc(allocationSizeBasis, MemoryConstants::pageSize);
    ASSERT_NE(nullptr, externalStorage);

    auto importProperties = createMemoryProperties(InternalMemoryType::hostUnifiedMemory, nullptr);
    importProperties.allocationFlags.hostptr = reinterpret_cast<uintptr_t>(externalStorage);

    auto imported = svmManager->createHostUnifiedMemoryAllocation(allocationSizeBasis, importProperties);
    EXPECT_EQ(externalStorage, imported);
    EXPECT_EQ(1u, svmManager->usmHostAllocationsCache->allocations.size());

    svmManager->freeSVMAlloc(imported);
    svmManager->cleanupUSMAllocCaches();
    alignedFree(externalStorage);
}

namespace {
struct MockGenericAllocationReuseCache : public AllocationReuseCache {
    bool isEmpty() override { return this->emptyCache; }
    void trimOldAllocsUnderMemoryPressure(std::chrono::high_resolution_clock::time_point trimTimePoint) override {
        this->trimOldAllocsUnderMemoryPressureCalled++;
    }
    void trimOldAllocs(std::chrono::high_resolution_clock::time_point trimTimePoint, bool trimAll) override {
        this->trimOldAllocsCalled++;
        this->lastTrimAll = trimAll;
    }
    MemoryManager *getMemoryManager() const override { return this->memoryManager; }

    MemoryManager *memoryManager = nullptr;
    uint32_t trimOldAllocsCalled = 0u;
    uint32_t trimOldAllocsUnderMemoryPressureCalled = 0u;
    bool lastTrimAll = false;
    bool emptyCache = true;
};
} // namespace

TEST(UnifiedMemoryReuseCleanerGenericCacheTest, givenRegisteredGenericAllocationCacheWhenTrimmingOldInCachesThenItIsTrimmedUnderMemoryPressureAndByAgeUntilUnregistered) {
    MockMemoryManager memoryManager;
    MockGenericAllocationReuseCache allocationCache;
    allocationCache.memoryManager = &memoryManager;
    MockUnifiedMemoryReuseCleaner reuseCleaner(false);

    reuseCleaner.registerAllocationCache(&allocationCache);
    reuseCleaner.trimOldInCaches();
    EXPECT_EQ(1u, allocationCache.trimOldAllocsUnderMemoryPressureCalled);
    EXPECT_EQ(1u, allocationCache.trimOldAllocsCalled);
    EXPECT_FALSE(allocationCache.lastTrimAll);

    reuseCleaner.unregisterAllocationCache(&allocationCache);
    reuseCleaner.trimOldInCaches();
    EXPECT_EQ(1u, allocationCache.trimOldAllocsUnderMemoryPressureCalled);
    EXPECT_EQ(1u, allocationCache.trimOldAllocsCalled);
}

TEST(UnifiedMemoryReuseCleanerGenericCacheTest, givenRegisteredGenericAllocationCacheWhenItHoldsAllocationsThenCleanerIsNotEmpty) {
    MockMemoryManager memoryManager;
    MockGenericAllocationReuseCache allocationCache;
    allocationCache.memoryManager = &memoryManager;
    MockUnifiedMemoryReuseCleaner reuseCleaner(false);
    reuseCleaner.registerAllocationCache(&allocationCache);

    EXPECT_TRUE(reuseCleaner.isEmpty());
    allocationCache.emptyCache = false;
    EXPECT_FALSE(reuseCleaner.isEmpty());
    EXPECT_TRUE(reuseCleaner.waitPredicate());

    reuseCleaner.unregisterAllocationCache(&allocationCache);
}

} // namespace NEO
