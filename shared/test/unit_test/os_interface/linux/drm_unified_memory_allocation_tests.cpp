/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_properties.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/test/common/libult/linux/drm_mock_helper.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/unit_test/os_interface/linux/drm_memory_manager_local_memory_fixture.h"

#include "gtest/gtest.h"

namespace NEO {

TEST_F(DrmMemoryManagerLocalMemoryTest, givenUseKmdMigrationAndSharedSystemAllocEnabledWhenCreateSharedUnifiedMemoryAllocationThenSystemMemoryAllocationWithoutBufferObjectIsCreated) {
    VariableBackup<uint32_t> madviseCalledBackup(&SysCalls::madviseHugePageFuncCalled, 0u);
    VariableBackup<void *> madviseAddrBackup(&SysCalls::madviseHugePageAddrPassed, nullptr);
    VariableBackup<size_t> madviseSizeBackup(&SysCalls::madviseHugePageSizePassed, 0u);
    VariableBackup<uint32_t> madvisePopulateWriteCalledBackup(&SysCalls::madvisePopulateWriteFuncCalled, 0u);
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->setBindAvailable();
    mock->setSharedSystemAllocEnable(true);

    executionEnvironment->calculateMaxOsContextCount();
    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);

    ASSERT_NE(nullptr, ptr);
    auto allocation = static_cast<DrmAllocation *>(unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation());
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(nullptr, allocation->getBO());
    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize2M>(ptr));
    EXPECT_EQ(castToUint64(ptr), allocation->getGpuAddress());
    EXPECT_TRUE(ioctlHelper->createGemExtCalls.empty());

    EXPECT_EQ(1u, SysCalls::madviseHugePageFuncCalled);
    EXPECT_EQ(ptr, SysCalls::madviseHugePageAddrPassed);
    EXPECT_EQ(MemoryConstants::pageSize2M, SysCalls::madviseHugePageSizePassed);

    unifiedMemoryManager.freeSVMAlloc(ptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenUseKmdMigrationAndSharedSystemAllocEnabledWhenSharedUnifiedMemoryAllocationIsCreatedAndFreedThenItIsAccountedAsSystemMemory) {
    VariableBackup<uint32_t> madviseCalledBackup(&SysCalls::madviseHugePageFuncCalled, 0u);
    VariableBackup<uint32_t> madvisePopulateWriteCalledBackup(&SysCalls::madvisePopulateWriteFuncCalled, 0u);
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};
    mock->setBindAvailable();
    mock->setSharedSystemAllocEnable(true);

    executionEnvironment->calculateMaxOsContextCount();
    SVMAllocsManager unifiedMemoryManager(memoryManager);
    const auto usedSystemMemoryBefore = memoryManager->getUsedSystemMemorySize();
    const auto usedLocalMemoryBefore = memoryManager->getUsedLocalMemorySize(mockRootDeviceIndex);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);
    ASSERT_NE(nullptr, ptr);
    auto allocationSize = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBufferSize();

    EXPECT_EQ(usedSystemMemoryBefore + allocationSize, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(usedLocalMemoryBefore, memoryManager->getUsedLocalMemorySize(mockRootDeviceIndex));

    unifiedMemoryManager.freeSVMAlloc(ptr);

    EXPECT_EQ(usedSystemMemoryBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(usedLocalMemoryBefore, memoryManager->getUsedLocalMemorySize(mockRootDeviceIndex));
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenSharedSystemAllocEnabledAndAlignmentAbove2MBWhenCreateSharedUnifiedMemoryAllocationThenMappingIsAlignedAndUnmappedOnFree) {
    VariableBackup<uint32_t> madviseCalledBackup(&SysCalls::madviseHugePageFuncCalled, 0u);
    VariableBackup<size_t> madviseSizeBackup(&SysCalls::madviseHugePageSizePassed, 0u);
    VariableBackup<uint32_t> mmapCalledBackup(&SysCalls::mmapFuncCalled, 0u);
    VariableBackup<uint32_t> munmapCalledBackup(&SysCalls::munmapFuncCalled, 0u);
    mock->setBindAvailable();
    mock->setSharedSystemAllocEnable(true);

    constexpr size_t alignment = 2 * MemoryConstants::pageSize2M;
    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize2M + MemoryConstants::pageSize64k;
    allocData.alignment = alignment;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->createSharedUnifiedMemoryAllocation(allocData));

    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(1u, SysCalls::mmapFuncCalled);
    EXPECT_TRUE(isAligned<alignment>(allocation->getUnderlyingBuffer()));
    EXPECT_EQ(allocData.size, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getMmapPtr());
    EXPECT_EQ(2 * MemoryConstants::pageSize2M + alignment, allocation->getMmapSize());
    EXPECT_EQ(nullptr, allocation->getDriverAllocatedCpuPtr());
    EXPECT_EQ(1u, SysCalls::madviseHugePageFuncCalled);
    EXPECT_EQ(2 * MemoryConstants::pageSize2M, SysCalls::madviseHugePageSizePassed);

    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(1u, SysCalls::munmapFuncCalled);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenSharedSystemAllocEnabledAndMmapFailsWhenCreateSharedUnifiedMemoryAllocationThenNullptrIsReturned) {
    VariableBackup<uint32_t> madviseCalledBackup(&SysCalls::madviseHugePageFuncCalled, 0u);
    VariableBackup<bool> failMmapBackup(&SysCalls::failMmap, true);
    mock->setSharedSystemAllocEnable(true);

    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;

    EXPECT_EQ(nullptr, memoryManager->createSharedUnifiedMemoryAllocation(allocData));
    EXPECT_EQ(0u, SysCalls::madviseHugePageFuncCalled);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenSharedSystemAllocEnabledAndUsmInitialPlacementGpuWhenCreateSharedUnifiedMemoryAllocationThenAllocationIsPrefetchedAndNotPopulatedOnCpu) {
    VariableBackup<uint32_t> madviseHugePageCalledBackup(&SysCalls::madviseHugePageFuncCalled, 0u);
    VariableBackup<uint32_t> madvisePopulateWriteCalledBackup(&SysCalls::madvisePopulateWriteFuncCalled, 0u);
    mock->setBindAvailable();
    mock->setSharedSystemAllocEnable(true);

    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.usmInitialPlacement = GraphicsAllocation::UsmInitialPlacement::GPU;
    allocData.storageInfo.subDeviceBitfield = 0b1;

    auto allocation = memoryManager->createSharedUnifiedMemoryAllocation(allocData);

    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(1u, ioctlHelper->vmSharedSystemMemPrefetchCalls.size());
    EXPECT_EQ(castToUint64(allocation->getUnderlyingBuffer()), ioctlHelper->vmSharedSystemMemPrefetchCalls[0].start);
    EXPECT_EQ(MemoryConstants::pageSize2M, ioctlHelper->vmSharedSystemMemPrefetchCalls[0].length);
    EXPECT_EQ(0u, SysCalls::madvisePopulateWriteFuncCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenSharedSystemAllocEnabledAndUsmInitialPlacementCpuWhenCreateSharedUnifiedMemoryAllocationThenAllocationIsPopulatedOnCpuAndNotPrefetched) {
    VariableBackup<uint32_t> madviseHugePageCalledBackup(&SysCalls::madviseHugePageFuncCalled, 0u);
    VariableBackup<uint32_t> madvisePopulateWriteCalledBackup(&SysCalls::madvisePopulateWriteFuncCalled, 0u);
    VariableBackup<void *> madvisePopulateWriteAddrBackup(&SysCalls::madvisePopulateWriteAddrPassed, nullptr);
    VariableBackup<size_t> madvisePopulateWriteSizeBackup(&SysCalls::madvisePopulateWriteSizePassed, 0u);
    mock->setBindAvailable();
    mock->setSharedSystemAllocEnable(true);

    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.usmInitialPlacement = GraphicsAllocation::UsmInitialPlacement::CPU;
    allocData.storageInfo.subDeviceBitfield = 0b1;

    auto allocation = memoryManager->createSharedUnifiedMemoryAllocation(allocData);

    ASSERT_NE(nullptr, allocation);
    EXPECT_TRUE(ioctlHelper->vmSharedSystemMemPrefetchCalls.empty());
    EXPECT_EQ(1u, SysCalls::madvisePopulateWriteFuncCalled);
    EXPECT_EQ(allocation->getUnderlyingBuffer(), SysCalls::madvisePopulateWriteAddrPassed);
    EXPECT_EQ(MemoryConstants::pageSize2M, SysCalls::madvisePopulateWriteSizePassed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenSharedSystemAllocEnabledAndDefaultUsmInitialPlacementWhenCreateSharedUnifiedMemoryAllocationThenAllocationIsNeitherPopulatedNorPrefetched) {
    VariableBackup<uint32_t> madviseHugePageCalledBackup(&SysCalls::madviseHugePageFuncCalled, 0u);
    VariableBackup<uint32_t> madvisePopulateWriteCalledBackup(&SysCalls::madvisePopulateWriteFuncCalled, 0u);
    mock->setBindAvailable();
    mock->setSharedSystemAllocEnable(true);

    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.usmInitialPlacement = GraphicsAllocation::UsmInitialPlacement::DEFAULT;
    allocData.storageInfo.subDeviceBitfield = 0b1;

    auto allocation = memoryManager->createSharedUnifiedMemoryAllocation(allocData);

    ASSERT_NE(nullptr, allocation);
    EXPECT_TRUE(ioctlHelper->vmSharedSystemMemPrefetchCalls.empty());
    EXPECT_EQ(0u, SysCalls::madvisePopulateWriteFuncCalled);
    EXPECT_EQ(1u, SysCalls::madviseHugePageFuncCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenSharedSystemBackedAllocationWhenLockResourceIsCalledThenCpuPointerIsReturnedWithoutSettingCpuDomain) {
    mock->setBindAvailable();
    mock->setSharedSystemAllocEnable(true);

    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.subDeviceBitfield = 0b1;

    auto allocation = memoryManager->createSharedUnifiedMemoryAllocation(allocData);
    ASSERT_NE(nullptr, allocation);
    mock->ioctlCount.gemSetDomain = 0;

    EXPECT_EQ(allocation->getUnderlyingBuffer(), memoryManager->lockResource(allocation));
    EXPECT_EQ(0, mock->ioctlCount.gemSetDomain.load());
    memoryManager->unlockResource(allocation);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenVmAdviseAtomicAttributeNotSupportedWhenAllocatingUnifiedMemoryInDevicePoolThenNullptrIsReturned) {
    ioctlHelper->vmAdviseAtomicAttribute = 0u;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 18 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, whenCreateUnifiedMemoryAllocationThenGemCreateExtIsUsed) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->ioctlCallsCount = 0;

    AllocationProperties gpuProperties{0u,
                                       MemoryConstants::pageSize64k,
                                       AllocationType::unifiedSharedMemory,
                                       1u};
    gpuProperties.alignment = 2 * MemoryConstants::megaByte;
    gpuProperties.usmInitialPlacement = GraphicsAllocation::UsmInitialPlacement::CPU;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(gpuProperties);

    ASSERT_NE(allocation, nullptr);
    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapPtr(), nullptr);
    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapSize(), 0u);
    EXPECT_EQ(allocation->getAllocationOffset(), 0u);

    ASSERT_FALSE(ioctlHelper->createGemExtCalls.empty());
    const auto &memRegions = ioctlHelper->createGemExtCalls.back().memClassInstances;
    ASSERT_EQ(memRegions.size(), 2u);
    EXPECT_EQ(memRegions[0].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM);
    EXPECT_EQ(memRegions[0].memoryInstance, 1u);
    EXPECT_EQ(memRegions[1].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[1].memoryInstance, regionInfo[1].region.memoryInstance);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenUseKmdMigrationSetWhenCreateSharedUnifiedMemoryAllocationThenKmdMigratedAllocationIsCreated) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->ioctlCallsCount = 0;
    mock->setBindAvailable();

    executionEnvironment->calculateMaxOsContextCount();
    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);

    EXPECT_NE(ptr, nullptr);
    auto allocation = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation();
    EXPECT_NE(allocation, nullptr);

    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());

    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapPtr(), nullptr);
    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapSize(), 0u);
    EXPECT_EQ(allocation->getAllocationOffset(), 0u);

    ASSERT_FALSE(ioctlHelper->createGemExtCalls.empty());
    const auto &memRegions = ioctlHelper->createGemExtCalls.back().memClassInstances;
    EXPECT_EQ(memRegions.size(), 2u);
    EXPECT_EQ(memRegions[0].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM);
    EXPECT_EQ(memRegions[0].memoryInstance, 1u);
    EXPECT_EQ(memRegions[1].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[1].memoryInstance, regionInfo[1].region.memoryInstance);

    unifiedMemoryManager.freeSVMAlloc(ptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenDeferBackingWhenCreateSharedUnifiedMemoryAllocationThenBoIsBoundAtAllocationAddress) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    ioctlHelper->deferBackingEnabledForAllocation = true;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->setBindAvailable();
    ioctlHelper->vmBindAvailable = true;

    executionEnvironment->calculateMaxOsContextCount();
    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);
    ASSERT_NE(ptr, nullptr);
    auto allocation = static_cast<DrmAllocation *>(unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation());
    ASSERT_NE(allocation, nullptr);
    ASSERT_TRUE(allocation->getBO()->isDeferBackingUsed());

    EXPECT_EQ(1u, ioctlHelper->vmBindCalled);
    ASSERT_TRUE(ioctlHelper->receivedVmBind.has_value());
    EXPECT_EQ(castToUint64(allocation->getUnderlyingBuffer()), ioctlHelper->receivedVmBind->start);

    unifiedMemoryManager.freeSVMAlloc(ptr);
}

class DrmMemoryManagerSharedUsmDeferBackingTest : public DrmMemoryManagerDeferBackingTest {
  public:
    void SetUp() override {
        DrmMemoryManagerDeferBackingTest::SetUp();
        ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
        executionEnvironment->calculateMaxOsContextCount();

        allocationData.size = MemoryConstants::pageSize64k;
        allocationData.alignment = MemoryConstants::pageSize64k;
        allocationData.type = AllocationType::unifiedSharedMemory;
        allocationData.rootDeviceIndex = rootDeviceIndex;
        allocationData.useMmapObject = true;
    }

    AllocationData allocationData{};
};

TEST_F(DrmMemoryManagerSharedUsmDeferBackingTest, givenCacheRegionWhenCreateSharedUnifiedMemoryAllocationThenBoIsBoundWithItsPatIndex) {
    if (defaultHwInfo->caps.numCacheRegions == 0) {
        GTEST_SKIP();
    }
    setUpCacheRegions();
    allocationData.cacheRegion = static_cast<uint32_t>(CacheRegion::region1);

    auto allocation = static_cast<DrmAllocation *>(memoryManager->createSharedUnifiedMemoryAllocation(allocationData));
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(1u, ioctlHelper->vmBindCalled);
    ASSERT_TRUE(ioctlHelper->receivedVmBind.has_value());
    EXPECT_EQ(allocation->getBO()->peekPatIndex(), ioctlHelper->receivedVmBind->patIndex);
    EXPECT_EQ(CacheRegion::region1, allocation->getBO()->peekCacheRegion());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerSharedUsmDeferBackingTest, givenUnavailableCacheRegionWhenCreateSharedUnifiedMemoryAllocationThenBoIsNotBoundAndIsClosed) {
    mock->ioctlCount.gemClose = 0;
    allocationData.cacheRegion = static_cast<uint32_t>(CacheRegion::region1);

    auto allocation = memoryManager->createSharedUnifiedMemoryAllocation(allocationData);

    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(0u, ioctlHelper->vmBindCalled);
    EXPECT_EQ(1, mock->ioctlCount.gemClose.load());
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenNoVmBoAtomicAdviseWhenSetAtomicAccessOnKmdMigratedSharedAllocationThenBosAreBoundAndAtomicAccessIsSetOnAllocationRange) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->setBindAvailable();
    ioctlHelper->vmBindAvailable = true;

    executionEnvironment->calculateMaxOsContextCount();
    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);
    ASSERT_NE(ptr, nullptr);
    auto allocation = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(0u, ioctlHelper->vmBindCalled);
    EXPECT_TRUE(ioctlHelper->vmSharedSystemMemAdviseCalls.empty());

    std::pair<AtomicAccessMode, AtomicAccessMode> modes[] = {{AtomicAccessMode::system, AtomicAccessMode::system},
                                                             {AtomicAccessMode::host, AtomicAccessMode::system},
                                                             {AtomicAccessMode::device, AtomicAccessMode::none},
                                                             {AtomicAccessMode::none, AtomicAccessMode::none}};
    for (auto [mode, kmdMode] : modes) {
        ioctlHelper->vmSharedSystemMemAdviseCalls.clear();

        EXPECT_TRUE(memoryManager->setAtomicAccess(allocation, MemoryConstants::pageSize, mode, rootDeviceIndex));

        EXPECT_EQ(1u, ioctlHelper->vmBindCalled);
        ASSERT_EQ(1u, ioctlHelper->vmSharedSystemMemAdviseCalls.size());
        const auto &adviseCall = ioctlHelper->vmSharedSystemMemAdviseCalls[0];
        EXPECT_EQ(castToUint64(allocation->getUnderlyingBuffer()), adviseCall.handle);
        EXPECT_EQ(allocation->getUnderlyingBufferSize(), adviseCall.size);
        EXPECT_EQ(ioctlHelper->getAtomicAdvise(false), adviseCall.attribute);
        EXPECT_EQ(ioctlHelper->getAtomicAccess(kmdMode), adviseCall.param);
        ASSERT_EQ(1u, adviseCall.vmIds.size());
        EXPECT_EQ(mock->getVirtualMemoryAddressSpace(0u), adviseCall.vmIds[0]);
    }
    EXPECT_EQ(0u, ioctlHelper->vmBoAdviseCalled);

    ioctlHelper->vmSharedSystemMemAdviseResult = false;
    EXPECT_FALSE(memoryManager->setAtomicAccess(allocation, MemoryConstants::pageSize, AtomicAccessMode::system, rootDeviceIndex));

    unifiedMemoryManager.freeSVMAlloc(ptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenBindFailureWhenSetAtomicAccessOnKmdMigratedSharedAllocationThenFalseIsReturnedAndAtomicAccessIsNotSet) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->setBindAvailable();
    ioctlHelper->vmBindAvailable = true;

    executionEnvironment->calculateMaxOsContextCount();
    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);
    ASSERT_NE(ptr, nullptr);
    auto allocation = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation();
    ASSERT_NE(allocation, nullptr);

    ioctlHelper->vmBindResult = -1;
    EXPECT_FALSE(memoryManager->setAtomicAccess(allocation, MemoryConstants::pageSize, AtomicAccessMode::system, rootDeviceIndex));
    EXPECT_TRUE(ioctlHelper->vmSharedSystemMemAdviseCalls.empty());
    ioctlHelper->vmBindResult = 0;

    unifiedMemoryManager.freeSVMAlloc(ptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenVmBoAtomicAdviseOrAllocationNotKmdMigratedWhenSetAtomicAccessThenAtomicAccessIsSetPerBo) {
    BufferObject bo(rootDeviceIndex, mock, 3, 1, MemoryConstants::pageSize64k, 1);

    struct {
        std::optional<uint32_t> vmAdviseAtomicAttribute;
        AllocationType allocationType;
    } testCases[] = {{1u, AllocationType::unifiedSharedMemory}, {std::nullopt, AllocationType::svmGpu}};

    for (const auto &testCase : testCases) {
        ioctlHelper->vmAdviseAtomicAttribute = testCase.vmAdviseAtomicAttribute;
        ioctlHelper->vmBoAdviseCalled = 0u;
        DrmAllocation allocation(rootDeviceIndex, 1u /*num gmms*/, testCase.allocationType, &bo, nullptr, 0u, 0u, MemoryPool::localMemory);

        EXPECT_TRUE(memoryManager->setAtomicAccess(&allocation, MemoryConstants::pageSize, AtomicAccessMode::device, rootDeviceIndex));
        EXPECT_EQ(1u, ioctlHelper->vmBoAdviseCalled);
        EXPECT_TRUE(ioctlHelper->vmSharedSystemMemAdviseCalls.empty());
    }
}

TEST_F(DrmMemoryManagerLocalMemoryTest, MmapFailWhenCreateSharedUnifiedMemoryAllocationThenNullPtrReturned) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->ioctlCallsCount = 0;
    mock->setBindAvailable();

    memoryManager->mmapFunction = [](void *addr, size_t len, int prot,
                                     int flags, int fd, off_t offset) throw() {
        return MAP_FAILED;
    };

    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);

    EXPECT_EQ(ptr, nullptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenUseKmdMigrationSetWhenCreateSharedUnifiedMemoryAllocationFailsThenNullptrReturned) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    ioctlHelper->retrieveMmapOffsetResult = false;

    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);

    EXPECT_EQ(ptr, nullptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMmapOffsetFailureWhenCreateUnifiedMemoryAllocationThenNullptr) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    ioctlHelper->retrieveMmapOffsetResult = false;

    AllocationProperties gpuProperties{0u,
                                       MemoryConstants::pageSize64k,
                                       AllocationType::unifiedSharedMemory,
                                       1u};
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(gpuProperties);

    EXPECT_EQ(allocation, nullptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenGemCreateExtFailWhenCreateUnifiedMemoryAllocationThenNullptr) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    ioctlHelper->createGemExtResult = -1;

    AllocationProperties gpuProperties{0u,
                                       MemoryConstants::pageSize64k,
                                       AllocationType::unifiedSharedMemory,
                                       1u};
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(gpuProperties);

    EXPECT_EQ(allocation, nullptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultipleBosAndSecondGemCreateExtFailsWhenCreateSharedUnifiedMemoryAllocationThenNoBoIsBoundAndReservationIsReleased) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    ioctlHelper->deferBackingEnabledForAllocation = true;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(3);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    regionInfo[2].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(1, 0)};

    auto hwInfo = mock->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 2;

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->setBindAvailable();
    ioctlHelper->vmBindAvailable = true;
    ioctlHelper->createGemExtFailingCallIndex = 1u;
    executionEnvironment->calculateMaxOsContextCount();

    static constexpr uintptr_t reservedCpuRangeNotAlignedToAllocationAlignment = 0x10000000u + MemoryConstants::pageSize64k;
    static void *unmappedAddress;
    VariableBackup<void *> unmappedAddressBackup(&unmappedAddress, nullptr);
    VariableBackup<uint32_t> munmapCalledCountBackup(&munmapCalledCount, 0u);
    VariableBackup<decltype(memoryManager->mmapFunction)> mmapBackup(&memoryManager->mmapFunction, [](void *addr, size_t len, int prot, int flags, int fd, off_t offset) throw() { return prot == PROT_NONE ? reinterpret_cast<void *>(reservedCpuRangeNotAlignedToAllocationAlignment) : addr; });
    VariableBackup<decltype(memoryManager->munmapFunction)> munmapBackup(&memoryManager->munmapFunction, [](void *addr, size_t len) throw() {
        munmapCalledCount++;
        unmappedAddress = addr;
        return 0; });
    mock->ioctlCount.gemClose = 0;

    SVMAllocsManager unifiedMemoryManager(memoryManager);
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(2 * MemoryConstants::megaByte, unifiedMemoryProperties, nullptr);

    EXPECT_EQ(nullptr, ptr);
    EXPECT_EQ(2u, ioctlHelper->createGemExtCalls.size());
    EXPECT_EQ(0u, ioctlHelper->vmBindCalled);
    EXPECT_EQ(1u, munmapCalledCount);
    EXPECT_EQ(reinterpret_cast<void *>(reservedCpuRangeNotAlignedToAllocationAlignment), unmappedAddress);
    EXPECT_EQ(1, mock->ioctlCount.gemClose.load());
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenAllocationWithUnifiedMemoryAllocationWithoutUseMmapObjectThenReturnNullptr) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;

    auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
    auto alignmentSize = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    allocData.allFlags = 0;
    allocData.size = 18 * alignmentSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.useMmapObject = false;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenAllocationWithUnifiedMemoryAllocationWithoutMemoryInfoSetThenReturnNullptr) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;

    auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
    auto alignmentSize = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    allocData.allFlags = 0;
    allocData.size = 18 * alignmentSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::unifiedSharedMemory;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.useMmapObject = true;

    mock->memoryInfo.reset();

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, whenCreateUnifiedMemoryAllocationWithMultiMemoryRegionsThenGemCreateExtIsUsedWithSingleLmemRegions) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    std::vector<MemoryRegion> regionInfo(3);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    regionInfo[2].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(1, 0)};

    auto hwInfo = mock->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 3;

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->ioctlCallsCount = 0;
    DeviceBitfield devices = 0b11;
    auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
    auto alignmentSize = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    AllocationProperties gpuProperties{
        0u,
        true,
        MemoryConstants::megaByte,
        AllocationType::unifiedSharedMemory,
        false,
        devices};
    gpuProperties.alignment = alignmentSize;
    gpuProperties.usmInitialPlacement = GraphicsAllocation::UsmInitialPlacement::CPU;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(gpuProperties);

    ASSERT_NE(allocation, nullptr);
    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapPtr(), nullptr);
    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapSize(), 0u);
    EXPECT_EQ(allocation->getAllocationOffset(), 0u);

    ASSERT_FALSE(ioctlHelper->createGemExtCalls.empty());
    const auto &memRegions = ioctlHelper->createGemExtCalls.back().memClassInstances;
    ASSERT_EQ(memRegions.size(), 2u);
    EXPECT_EQ(memRegions[0].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM);
    EXPECT_EQ(memRegions[0].memoryInstance, 1u);
    EXPECT_EQ(memRegions[1].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[1].memoryInstance, regionInfo[2].region.memoryInstance);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenUseKmdMigrationAndUsmInitialPlacementSetToGpuWhenCreateUnifiedSharedMemoryWithOverriddenMultiStoragePlacementThenKmdMigratedAllocationIsCreatedWithCorrectRegionsOrder) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.UsmInitialPlacement.set(1);
    debugManager.flags.OverrideMultiStoragePlacement.set(0x1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(5);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    regionInfo[2].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(1, 0)};
    regionInfo[3].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(2, 0)};
    regionInfo[4].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(3, 0)};

    auto hwInfo = mock->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 4;

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    unifiedMemoryProperties.device = device.get();

    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);
    EXPECT_NE(ptr, nullptr);

    auto allocation = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation();
    EXPECT_NE(allocation, nullptr);

    ASSERT_FALSE(ioctlHelper->createGemExtCalls.empty());
    const auto memRegions = ioctlHelper->createGemExtCalls.back().memClassInstances;
    EXPECT_EQ(memRegions.size(), 2u);
    EXPECT_EQ(memRegions[0].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[0].memoryInstance, regionInfo[1].region.memoryInstance);
    EXPECT_EQ(memRegions[1].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM);
    EXPECT_EQ(memRegions[1].memoryInstance, 1u);

    unifiedMemoryManager.freeSVMAlloc(ptr);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenUseKmdMigrationSetWhenCreateSharedUnifiedMemoryAllocationIsCalledThenKmdMigratedAllocationWithMultipleBOsIsCreated) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(3);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    regionInfo[2].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(1, 0)};

    auto hwInfo = mock->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 2;

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    SVMAllocsManager unifiedMemoryManager(memoryManager);

    auto size = 2 * MemoryConstants::megaByte;
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(size, unifiedMemoryProperties, nullptr);
    auto freeSvmAlloc = [&unifiedMemoryManager](void *svmPtr) { unifiedMemoryManager.freeSVMAlloc(svmPtr); };
    std::unique_ptr<void, decltype(freeSvmAlloc)> svmAllocGuard(ptr, freeSvmAlloc);
    EXPECT_NE(ptr, nullptr);

    auto allocation = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation();
    EXPECT_NE(allocation, nullptr);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    EXPECT_EQ(ptr, alignUp(drmAllocation->getMmapPtr(), MemoryConstants::pageSize2M));
    EXPECT_EQ(size, drmAllocation->getMmapSize() - MemoryConstants::pageSize2M);

    auto &bos = drmAllocation->getBOs();
    EXPECT_EQ(2u, bos.size());

    auto gpuAddress = castToUint64(ptr);
    for (auto bo : bos) {
        EXPECT_NE(0, bo->getHandle());
        EXPECT_EQ(gpuAddress, bo->peekAddress());
        EXPECT_EQ(size / 2, bo->peekSize());
        gpuAddress += size / 2;
    }

    const auto &rootDeviceEnvironment = mock->getRootDeviceEnvironment();
    const auto expectedUsage = CacheSettingsHelper::getGmmUsageType(drmAllocation->getAllocationType(), false, rootDeviceEnvironment.getProductHelper(), *rootDeviceEnvironment.getHardwareInfo());
    ASSERT_EQ(bos.size(), drmAllocation->getNumGmms());
    for (auto handleId = 0u; handleId < drmAllocation->getNumGmms(); handleId++) {
        const auto gmm = drmAllocation->getGmm(handleId);
        ASSERT_NE(nullptr, gmm);
        EXPECT_EQ(expectedUsage, gmm->getResourceUsageType());
        EXPECT_EQ(bos[handleId]->peekSize(), gmm->gmmResourceInfo->getSizeAllocation());
    }
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenCreateKmdMigratedSharedAllocationWithMultipleBOsClearedWhenCreateSharedUnifiedMemoryAllocationIsCalledThenKmdMigratedAllocationWithSingleBOsIsCreated) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.CreateKmdMigratedSharedAllocationWithMultipleBOs.set(0);
    mock->vmBindPatIndexProgrammingSupported = true;
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(3);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    regionInfo[2].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(1, 0)};

    auto hwInfo = mock->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 2;

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    SVMAllocsManager unifiedMemoryManager(memoryManager);

    auto size = 2 * MemoryConstants::megaByte;
    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(size, unifiedMemoryProperties, nullptr);
    auto freeSvmAlloc = [&unifiedMemoryManager](void *svmPtr) { unifiedMemoryManager.freeSVMAlloc(svmPtr); };
    std::unique_ptr<void, decltype(freeSvmAlloc)> svmAllocGuard(ptr, freeSvmAlloc);
    EXPECT_NE(ptr, nullptr);

    auto allocation = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation();
    EXPECT_NE(allocation, nullptr);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    EXPECT_EQ(ptr, alignUp(drmAllocation->getMmapPtr(), MemoryConstants::pageSize2M));
    EXPECT_EQ(size, drmAllocation->getMmapSize() - MemoryConstants::pageSize2M);

    auto &bos = drmAllocation->getBOs();
    EXPECT_EQ(1u, bos.size());

    EXPECT_NE(0, bos[0]->getHandle());
    EXPECT_EQ(castToUint64(ptr), bos[0]->peekAddress());
    EXPECT_EQ(size, bos[0]->peekSize());

    ASSERT_EQ(1u, drmAllocation->getNumGmms());
    const auto gmm = drmAllocation->getDefaultGmm();
    ASSERT_NE(nullptr, gmm);
    EXPECT_EQ(bos[0]->peekSize(), gmm->gmmResourceInfo->getSizeAllocation());

    const auto mockClientContext = static_cast<MockGmmClientContextBase *>(mock->getRootDeviceEnvironment().getGmmClientContext());
    EXPECT_EQ(gmm->gmmResourceInfo->peekGmmResourceInfo(), mockClientContext->passedResourceInfoForGetPatIndexQuery);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenKMDSupportForCrossTileMigrationPolicyWhenCreateUnifiedMemoryAllocationWithMultiMemoryRegionsThenGemCreateExtIsUsedWithAllRegions) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.KMDSupportForCrossTileMigrationPolicy.set(1);

    std::vector<MemoryRegion> regionInfo(4);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    regionInfo[2].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(1, 0)};
    regionInfo[3].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(2, 0)};

    auto hwInfo = mock->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 3;

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    mock->ioctlCallsCount = 0;
    DeviceBitfield devices = 0b101;
    AllocationProperties gpuProperties{
        0u,
        true,
        MemoryConstants::pageSize64k,
        AllocationType::unifiedSharedMemory,
        false,
        devices};
    gpuProperties.alignment = 2 * MemoryConstants::megaByte;
    gpuProperties.usmInitialPlacement = GraphicsAllocation::UsmInitialPlacement::CPU;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(gpuProperties);

    ASSERT_NE(allocation, nullptr);
    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapPtr(), nullptr);
    EXPECT_NE(static_cast<DrmAllocation *>(allocation)->getMmapSize(), 0u);
    EXPECT_EQ(allocation->getAllocationOffset(), 0u);

    ASSERT_FALSE(ioctlHelper->createGemExtCalls.empty());
    const auto &memRegions = ioctlHelper->createGemExtCalls.back().memClassInstances;
    ASSERT_EQ(memRegions.size(), 3u);
    EXPECT_EQ(memRegions[0].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM);
    EXPECT_EQ(memRegions[0].memoryInstance, 1u);
    EXPECT_EQ(memRegions[1].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[1].memoryInstance, regionInfo[1].region.memoryInstance);
    EXPECT_EQ(memRegions[2].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[2].memoryInstance, regionInfo[3].region.memoryInstance);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenKMDSupportForCrossTileMigrationPolicyAndUsmInitialPlacementSetToGpuWhenCreateSharedUnifiedMemoryAllocationOnMultiTileArchitectureThenKmdMigratedAllocationIsCreatedWithCorrectRegionsOrder) {
    ioctlHelper->vmAdviseAtomicAttribute = std::nullopt;
    DebugManagerStateRestore restorer;
    debugManager.flags.UseKmdMigration.set(1);
    debugManager.flags.KMDSupportForCrossTileMigrationPolicy.set(1);
    debugManager.flags.UsmInitialPlacement.set(1);
    RootDeviceIndicesContainer rootDeviceIndices = {mockRootDeviceIndex};
    std::map<uint32_t, DeviceBitfield> deviceBitfields{{mockRootDeviceIndex, mockDeviceBitfield}};

    std::vector<MemoryRegion> regionInfo(5);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 1};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    regionInfo[2].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(1, 0)};
    regionInfo[3].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(2, 0)};
    regionInfo[4].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(3, 0)};

    auto hwInfo = mock->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 4;

    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    SVMAllocsManager unifiedMemoryManager(memoryManager);

    UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::sharedUnifiedMemory, 1, rootDeviceIndices, deviceBitfields);
    unifiedMemoryProperties.device = device.get();

    auto ptr = unifiedMemoryManager.createSharedUnifiedMemoryAllocation(MemoryConstants::pageSize64k, unifiedMemoryProperties, nullptr);
    EXPECT_NE(ptr, nullptr);

    auto allocation = unifiedMemoryManager.getSVMAlloc(ptr)->gpuAllocations.getDefaultGraphicsAllocation();
    EXPECT_NE(allocation, nullptr);

    ASSERT_FALSE(ioctlHelper->createGemExtCalls.empty());
    const auto memRegions = ioctlHelper->createGemExtCalls.back().memClassInstances;
    EXPECT_EQ(memRegions.size(), 5u);
    EXPECT_EQ(memRegions[0].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[0].memoryInstance, regionInfo[1].region.memoryInstance);
    EXPECT_EQ(memRegions[1].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[1].memoryInstance, regionInfo[2].region.memoryInstance);
    EXPECT_EQ(memRegions[2].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[2].memoryInstance, regionInfo[3].region.memoryInstance);
    EXPECT_EQ(memRegions[3].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE);
    EXPECT_EQ(memRegions[3].memoryInstance, regionInfo[4].region.memoryInstance);
    EXPECT_EQ(memRegions[4].memoryClass, drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM);
    EXPECT_EQ(memRegions[4].memoryInstance, 1u);

    unifiedMemoryManager.freeSVMAlloc(ptr);
}

} // namespace NEO
