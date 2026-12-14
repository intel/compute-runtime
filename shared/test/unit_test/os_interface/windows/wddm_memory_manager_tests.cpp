/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/app_resource_defines.h"
#include "shared/source/helpers/array_count.h"
#include "shared/source/memory_manager/external_memory_type.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/memory_manager/local_memory_usage.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/os_interface/windows/dxgi_wrapper.h"
#include "shared/source/os_interface/windows/wddm/um_km_data_translator.h"
#include "shared/source/os_interface/windows/windows_wrapper.h"
#include "shared/source/utilities/heap_allocator.h"
#include "shared/source/utilities/tag_allocator.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/execution_environment_helper.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/libult/create_command_stream.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_cache_settings_helper.h"
#include "shared/test/common/mocks/mock_deferred_deleter.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_gfx_partition.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_client_context_base.h"
#include "shared/test/common/mocks/mock_gmm_page_table_mngr.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_memory_operations_handler.h"
#include "shared/test/common/mocks/mock_os_context_win.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_release_helper.h"
#include "shared/test/common/mocks/windows/mock_shared_section.h"
#include "shared/test/common/mocks/windows/mock_wddm_allocation.h"
#include "shared/test/common/os_interface/windows/mock_pdh_interface.h"
#include "shared/test/common/os_interface/windows/mock_wddm_memory_manager.h"
#include "shared/test/common/os_interface/windows/wddm_fixture.h"
#include "shared/test/common/test_macros/hw_test.h"

#include <memory>
#include <span>

using namespace NEO;

namespace NEO {
extern bool returnEmptyFilesVector;
}

class MockAllocateGraphicsMemoryWithAlignmentWddm : public MemoryManagerCreate<WddmMemoryManager> {
  public:
    using WddmMemoryManager::allocateGraphicsMemory64kb;
    using WddmMemoryManager::allocateGraphicsMemoryWithAlignment;
    using WddmMemoryManager::allocateHugeGraphicsMemory;
    using WddmMemoryManager::getPreferredAllocationMethod;

    MockAllocateGraphicsMemoryWithAlignmentWddm(ExecutionEnvironment &executionEnvironment) : MemoryManagerCreate(false, false, executionEnvironment) {}
    bool allocateSystemMemoryAndCreateGraphicsAllocationFromItCalled = false;
    bool allocateGraphicsMemoryUsingKmdAndMapItToCpuVACalled = false;
    bool callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = false;
    bool mapGpuVirtualAddressWithCpuPtr = false;
    bool callBaseAllocateSystemMemoryAndCreateGraphicsAllocationFromIt = false;
    std::vector<size_t> allocateSystemMemoryAlignments;

    void *allocateSystemMemory(size_t size, size_t alignment) override {
        allocateSystemMemoryAlignments.push_back(alignment);
        return WddmMemoryManager::allocateSystemMemory(size, alignment);
    }

    GraphicsAllocation *allocateSystemMemoryAndCreateGraphicsAllocationFromIt(const AllocationData &allocationData) override {
        allocateSystemMemoryAndCreateGraphicsAllocationFromItCalled = true;
        if (callBaseAllocateSystemMemoryAndCreateGraphicsAllocationFromIt) {
            return WddmMemoryManager::allocateSystemMemoryAndCreateGraphicsAllocationFromIt(allocationData);
        }

        return nullptr;
    }
    GraphicsAllocation *allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(const AllocationData &allocationData, bool allowLargePages) override {
        allocateGraphicsMemoryUsingKmdAndMapItToCpuVACalled = true;
        if (callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA) {
            return WddmMemoryManager::allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocationData, allowLargePages);
        }

        return nullptr;
    }
    bool mapGpuVirtualAddress(WddmAllocation *graphicsAllocation, const void *requiredGpuPtr, const MemoryFlags *flags, size_t offset) override {
        if (requiredGpuPtr != nullptr) {
            mapGpuVirtualAddressWithCpuPtr = true;
        } else {
            mapGpuVirtualAddressWithCpuPtr = false;
        }
        graphicsAllocation->getGpuAddressToModify() = requiredGpuPtr ? castToUint64(requiredGpuPtr) : MemoryConstants::pageSize64k;

        return true;
    }
    size_t getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod allocationMethod, bool isLocalMemory) const override {
        return hugeGfxMemoryChunkSize;
    }
    size_t hugeGfxMemoryChunkSize = WddmMemoryManager::getHugeGfxMemoryChunkSize(preferredAllocationMethod, false);
};

class WddmMemoryManagerTests : public ::testing::Test {
  public:
    static constexpr uint32_t rootDeviceIndex{0U};

    std::unique_ptr<VariableBackup<bool>> returnEmptyFilesVectorBackup;

    MockAllocateGraphicsMemoryWithAlignmentWddm *memoryManager = nullptr;
    WddmMock *wddm = nullptr;
    ExecutionEnvironment *executionEnvironment = nullptr;

    void SetUp() override {
        returnEmptyFilesVectorBackup = std::make_unique<VariableBackup<bool>>(&NEO::returnEmptyFilesVector, true);
        HardwareInfo *hwInfo = nullptr;
        executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 1);

        memoryManager = new MockAllocateGraphicsMemoryWithAlignmentWddm(*executionEnvironment);
        executionEnvironment->memoryManager.reset(memoryManager);
        wddm = static_cast<WddmMock *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Wddm>());
    }

    void TearDown() override {
        delete executionEnvironment;
    }
};

TEST_F(WddmMemoryManagerTests, GivenLocalMemoryAllocationModeReleaseKeyWhenWddmMemoryManagerConstructedThenUsmDeviceAllocationModeProperlySet) {
    DebugManagerStateRestore restorer;

    for (const int32_t releaseKeyVal : std::array{0, 1, 2}) {
        debugManager.flags.NEO_LOCAL_MEMORY_ALLOCATION_MODE.set(releaseKeyVal);
        WddmMemoryManager memoryManager{*executionEnvironment};
        EXPECT_EQ(memoryManager.usmDeviceAllocationMode, toLocalMemAllocationMode(releaseKeyVal));
        EXPECT_EQ(memoryManager.isLocalOnlyAllocationMode(), memoryManager.getGmmHelper(rootDeviceIndex)->isLocalOnlyAllocationMode());

        memoryManager.getGmmHelper(rootDeviceIndex)->setLocalOnlyAllocationMode(false);
    }
}

TEST_F(WddmMemoryManagerTests, GivenAllocDataWithSVMCPUSetWhenAllocateGraphicsMemoryWithAlignmentThenProperFunctionIsUsed) {
    AllocationProperties allocationProperties{0u, 0u, NEO::AllocationType::svmCpu, {}};
    NEO::AllocationData allocData = {};
    allocData.rootDeviceIndex = allocationProperties.rootDeviceIndex;
    allocData.type = allocationProperties.allocationType;
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;
    allocData.allocationMethod = memoryManager->getPreferredAllocationMethod(allocationProperties);
    memoryManager->allocateGraphicsMemoryWithAlignment(allocData);

    if (allocData.allocationMethod == GfxMemoryAllocationMethod::allocateByKmd) {
        EXPECT_TRUE(memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVACalled);
    } else {
        EXPECT_TRUE(memoryManager->allocateSystemMemoryAndCreateGraphicsAllocationFromItCalled);
    }
}

TEST_F(WddmMemoryManagerTests, GivenNotCompressedAndNotLockableAllocationTypeWhenAllocateUsingKmdAndMapToCpuVaThenSetResourceLockable) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::buffer;

    EXPECT_FALSE(GraphicsAllocation::isLockable(allocData.type));
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;

    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    EXPECT_NE(nullptr, graphicsAllocation);

    EXPECT_TRUE(graphicsAllocation->isAllocationLockable());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerTests, GivenoverrideAllocationCpuCacheableWhenAllocateUsingKmdAndMapToCpuVaThenoverrideAllocationCpuCacheable) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::commandBuffer;
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->overrideAllocationCpuCacheableResult = true;
    executionEnvironment->rootDeviceEnvironments[0]->productHelper.reset(mockProductHelper.release());

    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    ASSERT_NE(nullptr, graphicsAllocation);

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(graphicsAllocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerTests, GivenCompressedAndNotLockableAllocationTypeWhenAllocateUsingKmdAndMapToCpuVaThenSetResourceNotLockable) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::buffer;

    EXPECT_FALSE(GraphicsAllocation::isLockable(allocData.type));
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;
    allocData.flags.preferCompressed = true;

    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    EXPECT_NE(nullptr, graphicsAllocation);

    EXPECT_FALSE(graphicsAllocation->isAllocationLockable());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerTests, givenPageSize64kAlignmentWhenAllocateUsingKmdAndMapToCpuVaWithLargePagesThenAllocationIsAlignedTo64Kb) {
    AllocationData allocationData;
    allocationData.size = 5;
    allocationData.type = AllocationType::fillPattern;
    allocationData.alignment = MemoryConstants::pageSize64k;

    const size_t expectedAllignedAllocSize = alignUp(allocationData.size, MemoryConstants::pageSize64k);

    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto allocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocationData, true);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(expectedAllignedAllocSize, allocation->getUnderlyingBufferSize());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTests, givenPageSize64kAlignmentWhenAllocateUsingKmdAndMapToCpuVaWithoutLargePagesThenAllocationIsAlignedTo4Kb) {
    AllocationData allocationData;
    allocationData.size = 5;
    allocationData.type = AllocationType::fillPattern;
    allocationData.alignment = MemoryConstants::pageSize64k;

    const size_t expectedAllignedAllocSize = alignUp(allocationData.size, MemoryConstants::pageSize);

    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto allocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocationData, false);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(expectedAllignedAllocSize, allocation->getUnderlyingBufferSize());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTests, givenPageSizeAlignmentWhenAllocateUsingKmdAndMapToCpuVaWithLargePagesThenAllocationIsAlignedTo4Kb) {
    AllocationData allocationData;
    allocationData.size = 5;
    allocationData.type = AllocationType::fillPattern;
    allocationData.alignment = MemoryConstants::pageSize;

    const size_t expectedAllignedAllocSize = alignUp(allocationData.size, MemoryConstants::pageSize);

    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto allocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocationData, true);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(expectedAllignedAllocSize, allocation->getUnderlyingBufferSize());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTests, givenWddmMemoryManagerWithoutLocalMemoryWhenGettingGlobalMemoryPercentThenCorrectValueIsReturned) {
    MockWddmMemoryManager memoryManager(true, false, *executionEnvironment);
    uint32_t rootDeviceIndex = 0u;
    EXPECT_EQ(0.94, memoryManager.getPercentOfGlobalMemoryAvailable(rootDeviceIndex));
}

TEST_F(WddmMemoryManagerTests, givenWddmMemoryManagerWithLocalMemoryWhenGettingGlobalMemoryPercentThenCorrectValueIsReturned) {
    MockWddmMemoryManager memoryManager(true, true, *executionEnvironment);
    uint32_t rootDeviceIndex = 0u;
    EXPECT_EQ(0.98, memoryManager.getPercentOfGlobalMemoryAvailable(rootDeviceIndex));
}

TEST_F(WddmMemoryManagerTests, givenAllocateGraphicsMemory64kbWhen32bitThenAddressIsProper) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    MockWddmMemoryManager memoryManager(false, false, *executionEnvironment);
    AllocationData allocationData;
    allocationData.size = 4096u;
    auto allocation = memoryManager.allocateGraphicsMemory64kb(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_LT(allocation->getGpuAddress(), MemoryConstants::max32BitAddress);

    memoryManager.freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTests, givenMemoryManagerWith64KBPagesEnabledWhenAllocateGraphicsMemoryWith128kbAlignmentThenGmmObjectHasCorrectAlignment) {
    MockWddmMemoryManager memoryManager(false, false, *executionEnvironment);
    AllocationData allocationData;
    allocationData.size = 4096u;
    allocationData.alignment = 2 * MemoryConstants::pageSize64k;
    auto allocation = memoryManager.allocateGraphicsMemory64kb(allocationData);

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(gmmResourceParams->BaseAlignment, allocationData.alignment);
    memoryManager.freeGraphicsMemory(allocation);
}

struct WddmMemoryManager64kbLargeAlignmentTests : public WddmMemoryManagerTests {
    void SetUp() override {
        WddmMemoryManagerTests::SetUp();
        memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
        memoryManager->callBaseAllocateSystemMemoryAndCreateGraphicsAllocationFromIt = true;
        allocationData.type = AllocationType::bufferHostMemory;
        allocationData.size = 4096u;
        allocationData.alignment = largeAlignment;
    }

    static constexpr size_t largeAlignment = 2 * MemoryConstants::pageSize64k;
    AllocationData allocationData;
};

TEST_F(WddmMemoryManager64kbLargeAlignmentTests, givenHostMemoryWithAlignmentAbove64KBWhenAllocatingGraphicsMemory64kbThenAlignedSystemMemoryAllocationIsReturned) {
    auto allocation = memoryManager->allocateGraphicsMemory64kb(allocationData);
    ASSERT_NE(nullptr, allocation);

    EXPECT_TRUE(memoryManager->allocateSystemMemoryAndCreateGraphicsAllocationFromItCalled);
    EXPECT_FALSE(memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVACalled);
    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    EXPECT_TRUE(isAligned(castToUint64(allocation->getUnderlyingBuffer()), largeAlignment));
    EXPECT_EQ(castToUint64(allocation->getUnderlyingBuffer()), allocation->getGpuAddress());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManager64kbLargeAlignmentTests, givenHostMemoryWithAlignmentUpTo64KBOrShareableOrNonHostTypeWhenAllocatingGraphicsMemory64kbThenKmdAllocationIsReturned) {
    AllocationData noAlignmentHostMemory = allocationData;
    noAlignmentHostMemory.alignment = 0u;
    AllocationData alignment64KBHostMemory = allocationData;
    alignment64KBHostMemory.alignment = MemoryConstants::pageSize64k;
    AllocationData shareableHostMemory = allocationData;
    shareableHostMemory.flags.shareable = true;
    AllocationData bufferMemory = allocationData;
    bufferMemory.type = AllocationType::buffer;
    AllocationData preemptionMemory = allocationData;
    preemptionMemory.type = AllocationType::preemption;

    for (const auto &kmdAllocationData : {noAlignmentHostMemory, alignment64KBHostMemory, shareableHostMemory, bufferMemory, preemptionMemory}) {
        memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVACalled = false;

        auto allocation = memoryManager->allocateGraphicsMemory64kb(kmdAllocationData);
        ASSERT_NE(nullptr, allocation);

        EXPECT_TRUE(memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVACalled);
        EXPECT_FALSE(memoryManager->allocateSystemMemoryAndCreateGraphicsAllocationFromItCalled);
        EXPECT_EQ(MemoryPool::system64KBPages, allocation->getMemoryPool());
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(WddmMemoryManagerTests, givenAlignmentWhenAllocatingHugeGraphicsMemoryThenSystemMemoryIsAllocatedWithAtLeast2MBAlignment) {
    for (const auto &[alignment, expectedAlignment] : {std::pair<size_t, size_t>{MemoryConstants::pageSize64k, MemoryConstants::pageSize2M}, {2 * MemoryConstants::pageSize2M, 2 * MemoryConstants::pageSize2M}}) {
        AllocationData allocationData;
        allocationData.size = MemoryConstants::pageSize64k;
        allocationData.alignment = alignment;
        memoryManager->allocateSystemMemoryAlignments.clear();

        auto allocation = memoryManager->allocateHugeGraphicsMemory(allocationData, false);
        ASSERT_NE(nullptr, allocation);

        EXPECT_EQ(std::vector<size_t>{expectedAlignment}, memoryManager->allocateSystemMemoryAlignments);
        EXPECT_TRUE(isAligned(castToUint64(allocation->getUnderlyingBuffer()), expectedAlignment));
        memoryManager->freeGraphicsMemory(allocation);
    }
}
class MockAllocateGraphicsMemoryUsingKmdAndMapItToCpuVAWddm : public MemoryManagerCreate<WddmMemoryManager> {
  public:
    using WddmMemoryManager::adjustGpuPtrToHostAddressSpace;
    using WddmMemoryManager::allocateGraphicsMemoryUsingKmdAndMapItToCpuVA;
    using WddmMemoryManager::allocateMemoryByKMD;
    using WddmMemoryManager::getPreferredAllocationMethod;
    using WddmMemoryManager::mapGpuVirtualAddress;
    MockAllocateGraphicsMemoryUsingKmdAndMapItToCpuVAWddm(ExecutionEnvironment &executionEnvironment) : MemoryManagerCreate(false, false, executionEnvironment) {}

    bool mapGpuVirtualAddressWithCpuPtr = false;

    bool mapGpuVirtualAddress(WddmAllocation *graphicsAllocation, const void *requiredGpuPtr, const MemoryFlags *flags, size_t offset) override {
        if (requiredGpuPtr != nullptr) {
            mapGpuVirtualAddressWithCpuPtr = true;
        } else {
            mapGpuVirtualAddressWithCpuPtr = false;
        }

        return true;
    }
    NTSTATUS createInternalNTHandle(D3DKMT_HANDLE *resourceHandle, HANDLE *ntHandle, uint32_t rootDeviceIndex) override {
        if (failCreateInternalNTHandle) {
            return 1;
        } else if (createNullInternalNTHandle) {
            *ntHandle = nullptr;
            return STATUS_SUCCESS;
        } else {
            return WddmMemoryManager::createInternalNTHandle(resourceHandle, ntHandle, rootDeviceIndex);
        }
    }
    bool failCreateInternalNTHandle = false;
    bool createNullInternalNTHandle = false;
};

class WddmMemoryManagerAllocPathTests : public ::testing::Test {
  public:
    std::unique_ptr<VariableBackup<bool>> returnEmptyFilesVectorBackup;
    MockAllocateGraphicsMemoryUsingKmdAndMapItToCpuVAWddm *memoryManager = nullptr;
    WddmMock *wddm = nullptr;
    ExecutionEnvironment *executionEnvironment = nullptr;

    void SetUp() override {
        returnEmptyFilesVectorBackup = std::make_unique<VariableBackup<bool>>(&NEO::returnEmptyFilesVector, true);
        HardwareInfo *hwInfo = nullptr;
        executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 1);

        memoryManager = new MockAllocateGraphicsMemoryUsingKmdAndMapItToCpuVAWddm(*executionEnvironment);
        executionEnvironment->memoryManager.reset(memoryManager);
        wddm = static_cast<WddmMock *>(executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<Wddm>());
    }

    void TearDown() override {
        delete executionEnvironment;
    }
};

TEST_F(WddmMemoryManagerAllocPathTests, givenAllocateGraphicsMemoryUsingKmdAndMapItToCpuVAWhenPreferedAllocationMethodThenProperArgumentsAreSet) {
    {
        AllocationProperties allocationProperties{0u, 0u, NEO::AllocationType::svmCpu, {}};
        NEO::AllocationData allocData = {};
        allocData.rootDeviceIndex = allocationProperties.rootDeviceIndex;
        allocData.type = allocationProperties.allocationType;
        allocData.forceKMDAllocation = true;
        allocData.makeGPUVaDifferentThanCPUPtr = true;
        allocData.allocationMethod = memoryManager->getPreferredAllocationMethod(allocationProperties);
        auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

        if (allocData.allocationMethod == GfxMemoryAllocationMethod::allocateByKmd && is64bit) {
            EXPECT_FALSE(memoryManager->mapGpuVirtualAddressWithCpuPtr);
        } else {
            EXPECT_TRUE(memoryManager->mapGpuVirtualAddressWithCpuPtr);
        }

        memoryManager->freeGraphicsMemory(graphicsAllocation);
    }
    {
        NEO::AllocationData allocData = {};
        allocData.type = NEO::AllocationType::externalHostPtr;
        auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

        EXPECT_TRUE(memoryManager->mapGpuVirtualAddressWithCpuPtr);

        memoryManager->freeGraphicsMemory(graphicsAllocation);
    }
}

TEST_F(WddmMemoryManagerAllocPathTests, GivenValidAllocationThenCreateInternalHandleSucceeds) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::svmCpu;
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    uint64_t handle = 0;
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));

    memoryManager->closeInternalHandle(handle, 0u, graphicsAllocation);

    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerAllocPathTests, GivenNoAllocationThenCreateInternalHandleSucceeds) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::svmCpu;
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    uint64_t handle = 0;
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));

    memoryManager->closeInternalHandle(handle, 0u, nullptr);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerAllocPathTests, GivenValidAllocationThenCreateInternalHandleSucceedsAfterMultipleCallsToCreate) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::svmCpu;
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    uint64_t handle = 0;
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));

    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));

    memoryManager->closeInternalHandle(handle, 0u, graphicsAllocation);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerAllocPathTests, GivenValidAllocationWithFailingCreateInternalHandleThenErrorReturned) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::svmCpu;
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    uint64_t handle = 0;
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));

    memoryManager->closeInternalHandle(handle, 0u, graphicsAllocation);

    memoryManager->failCreateInternalNTHandle = true;
    EXPECT_EQ(-1, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerAllocPathTests, GivenValidAllocationWhenCreatedInternalNTHandleIsNullThenCreateInternalHandleReturnsError) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::svmCpu;
    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    memoryManager->createNullInternalNTHandle = true;
    uint64_t handle = 0;
    EXPECT_EQ(-1, graphicsAllocation->createInternalHandle(memoryManager, 0u, handle, nullptr));
    EXPECT_EQ(0u, handle);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerTests, GivenAllocationWhenAllocationIsFreeThenFreeToGmmClientContextCalled) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::buffer;

    allocData.forceKMDAllocation = true;
    allocData.makeGPUVaDifferentThanCPUPtr = true;

    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);
    auto gmmHelper = executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper();

    memoryManager->freeGraphicsMemory(graphicsAllocation);
    EXPECT_GT(reinterpret_cast<MockGmmClientContextBase *>(gmmHelper->getClientContext())->freeGpuVirtualAddressCalled, 0u);
}

TEST_F(WddmMemoryManagerTests, givenAllocateGraphicsMemoryUsingKmdAndMapItToCpuVAWhenCreatingHostAllocationThenGpuAndCpuAddressesAreEqual) {
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::bufferHostMemory;
    allocData.size = 2ULL * MemoryConstants::pageSize64k;
    allocData.forceKMDAllocation = false;
    allocData.makeGPUVaDifferentThanCPUPtr = false;
    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, true);
    auto gmmHelper = executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper();
    EXPECT_EQ(graphicsAllocation->getGpuAddress(), reinterpret_cast<uintptr_t>(graphicsAllocation->getUnderlyingBuffer()));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
    EXPECT_GT(reinterpret_cast<MockGmmClientContextBase *>(gmmHelper->getClientContext())->freeGpuVirtualAddressCalled, 0u);
}

TEST_F(WddmMemoryManagerTests, givenShareableHostAllocationWhenAllocateUsingKmdAndMapToCpuVAThenNtHandleIsCreated) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::bufferHostMemory;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.flags.isUSMHostAllocation = true;
    allocData.flags.shareable = true;
    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;

    auto wddmAllocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, true));
    ASSERT_NE(nullptr, wddmAllocation);

    EXPECT_NE(0u, wddmAllocation->getResourceHandle());
    uint64_t ntHandle = 0u;
    EXPECT_EQ(0, wddmAllocation->peekInternalHandle(memoryManager, ntHandle, nullptr));
    EXPECT_NE(0u, ntHandle);

    memoryManager->freeGraphicsMemory(wddmAllocation);
}

TEST_F(WddmMemoryManagerTests, givenNonShareableHostAllocationWhenAllocateUsingKmdAndMapToCpuVAThenNoSharedResourceIsCreated) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::bufferHostMemory;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.flags.isUSMHostAllocation = true;
    allocData.flags.shareable = false;
    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;

    auto wddmAllocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, true));
    ASSERT_NE(nullptr, wddmAllocation);

    EXPECT_EQ(0u, wddmAllocation->getResourceHandle());
    uint64_t ntHandle = 0u;
    EXPECT_NE(0, wddmAllocation->peekInternalHandle(memoryManager, ntHandle, nullptr));
    EXPECT_NE(nullptr, wddmAllocation->getUnderlyingBuffer());

    memoryManager->freeGraphicsMemory(wddmAllocation);
}

TEST_F(WddmMemoryManagerTests, givenShareableHostAllocationSupportingIpcByDefaultWhenAllocateUsingKmdAndMapToCpuVAThenResourceIsCreatedWithoutNtHandle) {
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::bufferHostMemory;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.flags.isUSMHostAllocation = true;
    allocData.flags.shareable = true;
    allocData.flags.ipcSupportedAllocationByDefault = true;
    memoryManager->callBaseAllocateGraphicsMemoryUsingKmdAndMapItToCpuVA = true;

    auto wddmAllocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, true));
    ASSERT_NE(nullptr, wddmAllocation);

    EXPECT_NE(0u, wddmAllocation->getResourceHandle());
    uint64_t ntHandle = 0u;
    EXPECT_NE(0, wddmAllocation->peekInternalHandle(memoryManager, ntHandle, nullptr));
    EXPECT_EQ(0, wddmAllocation->createInternalHandle(memoryManager, 0u, ntHandle, nullptr));
    EXPECT_NE(0u, ntHandle);

    memoryManager->freeGraphicsMemory(wddmAllocation);
}

TEST_F(WddmMemoryManagerAllocPathTests, givenAllocateGraphicsMemoryUsingKmdAndMapItToCpuVAWhen32bitThenProperAddressSet) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::buffer;

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocData, false);

    EXPECT_NE(nullptr, graphicsAllocation);
    EXPECT_LT(graphicsAllocation->getGpuAddress(), MemoryConstants::max32BitAddress);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerAllocPathTests, givenAllocateMemoryByKMDWhen32bitAndIsStatelessAccessRequiredThenProperAddressSet) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    NEO::AllocationData allocData = {};
    allocData.type = NEO::AllocationType::constantSurface;

    auto graphicsAllocation = memoryManager->allocateMemoryByKMD(allocData);

    EXPECT_NE(nullptr, graphicsAllocation);
    EXPECT_LT(graphicsAllocation->getGpuAddress(), MemoryConstants::max32BitAddress);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

class MockWddmReserveValidAddressRange : public WddmMock {
  public:
    MockWddmReserveValidAddressRange(RootDeviceEnvironment &rootDeviceEnvironment) : WddmMock(rootDeviceEnvironment) {};
    bool reserveValidAddressRange(size_t size, void *&reservedMem) override {
        reserveValidAddressRangeResult.called++;
        reservedMem = dummyAddress;
        return true;
    }
    void *dummyAddress = reinterpret_cast<void *>(0x43211111);
};

TEST_F(WddmMemoryManagerAllocPathTests, givenLocalMemoryWhen32bitAndCallAdjustGpuPtrToHostAddressSpaceThenProperAlignmentIsApplied) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    auto mockWddm = std::make_unique<MockWddmReserveValidAddressRange>(*executionEnvironment->rootDeviceEnvironments[0].get());
    auto addressWithoutAligment = reinterpret_cast<uint64_t>(mockWddm->dummyAddress);
    uint32_t rootDeviceIndex = 0u;
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::move(mockWddm));
    size_t size = 10;

    auto wddmAllocation = std::make_unique<WddmAllocation>(rootDeviceIndex,
                                                           1u, // numGmms
                                                           NEO::AllocationType::buffer, nullptr, 0,
                                                           size, nullptr, MemoryPool::localMemory,
                                                           0u, // shareable
                                                           0u);
    void *addressPtr;
    auto result = memoryManager->adjustGpuPtrToHostAddressSpace(*wddmAllocation.get(), addressPtr);

    EXPECT_TRUE(result);
    EXPECT_NE(nullptr, addressPtr);
    auto address = reinterpret_cast<uint64_t>(addressPtr);
    uint64_t alignmentMask = 2 * MemoryConstants::megaByte - 1;
    EXPECT_FALSE(address & alignmentMask);
    EXPECT_NE(addressWithoutAligment, address);
}

TEST_F(WddmMemoryManagerAllocPathTests, givenSystemMemoryWhen32bitAndCallAdjustGpuPtrToHostAddressSpaceThenThereIsNoExtraAlignment) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    auto mockWddm = std::make_unique<MockWddmReserveValidAddressRange>(*executionEnvironment->rootDeviceEnvironments[0].get());
    auto expectedAddress = reinterpret_cast<uint64_t>(mockWddm->dummyAddress);
    uint32_t rootDeviceIndex = 0u;
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::move(mockWddm));
    size_t size = 10;

    auto wddmAllocation = std::make_unique<WddmAllocation>(rootDeviceIndex,
                                                           1u, // numGmms
                                                           NEO::AllocationType::buffer, nullptr, 0,
                                                           size, nullptr, MemoryPool::system64KBPages,
                                                           0u, // shareable
                                                           0u);
    void *addressPtr;
    auto result = memoryManager->adjustGpuPtrToHostAddressSpace(*wddmAllocation.get(), addressPtr);

    EXPECT_TRUE(result);
    EXPECT_NE(nullptr, addressPtr);
    auto address = reinterpret_cast<uint64_t>(addressPtr);

    EXPECT_EQ(expectedAddress, address);
}

TEST_F(WddmMemoryManagerTests, givenTypeWhenCallIsStatelessAccessRequiredThenProperValueIsReturned) {

    auto wddmMemoryManager = std::make_unique<MockWddmMemoryManager>(*executionEnvironment);

    for (auto type : {AllocationType::buffer,
                      AllocationType::sharedBuffer,
                      AllocationType::scratchSurface,
                      AllocationType::linearStream,
                      AllocationType::privateSurface,
                      AllocationType::constantSurface,
                      AllocationType::globalSurface,
                      AllocationType::printfSurface}) {
        EXPECT_TRUE(wddmMemoryManager->isStatelessAccessRequired(type));
    }
    for (auto type : {AllocationType::bufferHostMemory,
                      AllocationType::commandBuffer,
                      AllocationType::externalHostPtr,
                      AllocationType::fillPattern,
                      AllocationType::image,
                      AllocationType::indirectObjectHeap,
                      AllocationType::instructionHeap,
                      AllocationType::internalHeap,
                      AllocationType::internalHostMemory,
                      AllocationType::kernelArgsBuffer,
                      AllocationType::kernelIsa,
                      AllocationType::kernelIsaInternal,
                      AllocationType::mapAllocation,
                      AllocationType::mcs,
                      AllocationType::preemption,
                      AllocationType::profilingTagBuffer,
                      AllocationType::sharedImage,
                      AllocationType::sharedResourceCopy,
                      AllocationType::surfaceStateHeap,
                      AllocationType::svmCpu,
                      AllocationType::svmGpu,
                      AllocationType::svmZeroCopy,
                      AllocationType::syncBuffer,
                      AllocationType::tagBuffer,
                      AllocationType::globalFence,
                      AllocationType::timestampPacketTagBuffer,
                      AllocationType::writeCombined,
                      AllocationType::ringBuffer,
                      AllocationType::semaphoreBuffer,
                      AllocationType::debugContextSaveArea,
                      AllocationType::debugSbaTrackingBuffer,
                      AllocationType::debugModuleArea,
                      AllocationType::unifiedSharedMemory,
                      AllocationType::workPartitionSurface,
                      AllocationType::gpuTimestampDeviceBuffer,
                      AllocationType::swTagBuffer,
                      AllocationType::deferredTasksList,
                      AllocationType::assertBuffer,
                      AllocationType::syncDispatchToken,
                      AllocationType::hostFunction}) {
        EXPECT_FALSE(wddmMemoryManager->isStatelessAccessRequired(type));
    }
}

TEST_F(WddmMemoryManagerTests, givenForcePreferredAllocationMethodFlagSetWhenGettingPreferredAllocationMethodThenValueFlagIsReturned) {
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getProductHelper();
    for (auto i = 0; i < static_cast<int>(AllocationType::count); i++) {
        AllocationProperties allocationProperties{0u, 0u, static_cast<AllocationType>(i), {}};
        if (productHelper.getPreferredAllocationMethod(allocationProperties.allocationType)) {
            EXPECT_EQ(productHelper.getPreferredAllocationMethod(allocationProperties.allocationType), memoryManager->getPreferredAllocationMethod(allocationProperties));
        } else {
            EXPECT_EQ(preferredAllocationMethod, memoryManager->getPreferredAllocationMethod(allocationProperties));
        }

        DebugManagerStateRestore restorer;
        for (const auto &allocationMethod : {GfxMemoryAllocationMethod::useUmdSystemPtr, GfxMemoryAllocationMethod::allocateByKmd}) {
            debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(allocationMethod));
            EXPECT_EQ(allocationMethod, memoryManager->getPreferredAllocationMethod(allocationProperties));
        }
    }
}

class WddmMemoryManagerSimpleTest : public ::testing::Test {
  public:
    void SetUp() override {
        auto osEnvironment = new OsEnvironmentWin();
        gdi = new MockGdi();
        osEnvironment->gdi.reset(gdi);
        executionEnvironment.osEnvironment.reset(osEnvironment);

        executionEnvironment.prepareRootDeviceEnvironments(2u);
        for (auto i = 0u; i < executionEnvironment.rootDeviceEnvironments.size(); i++) {
            executionEnvironment.rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
            executionEnvironment.rootDeviceEnvironments[i]->initGmm();
            auto wddmTemp = static_cast<WddmMock *>(Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[i]));
            constexpr uint64_t heap32Base = (is32bit) ? 0x1000 : 0x800000000000;
            wddmTemp->setHeap32(heap32Base, 1000 * MemoryConstants::pageSize - 1);
            wddmTemp->init();
            wddm = wddmTemp;
        }
        rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[0].get();
        wddm = static_cast<WddmMock *>(rootDeviceEnvironment->osInterface->getDriverModel()->as<Wddm>());
        rootDeviceEnvironment->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
        executionEnvironment.initializeMemoryManager();

        memoryManager = std::make_unique<MockWddmMemoryManager>(executionEnvironment);
        csr.reset(createCommandStream(executionEnvironment, 0u, 1));
        auto hwInfo = rootDeviceEnvironment->getHardwareInfo();
        auto &gfxCoreHelper = rootDeviceEnvironment->getHelper<GfxCoreHelper>();
        osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*rootDeviceEnvironment)[0],
                                                                                                                      PreemptionHelper::getDefaultPreemptionMode(*hwInfo)));
        osContext->ensureContextInitialized();

        osContext->incRefInternal();
        mockTemporaryResources = reinterpret_cast<MockWddmResidentAllocationsContainer *>(wddm->getTemporaryResourcesContainer());
    }

    void TearDown() override {
        osContext->decRefInternal();
    }

    MockGmmClientContextBase *getMockGmmClientContext(uint32_t rootDeviceIndex) {
        return static_cast<MockGmmClientContextBase *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());
    }

    void testAlignment(uint32_t allocationSize, uint32_t expectedAlignment) {
        const bool enable64kbPages = false;
        const bool localMemoryEnabled = true;
        memoryManager = std::make_unique<MockWddmMemoryManager>(enable64kbPages, localMemoryEnabled, executionEnvironment);

        MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
        AllocationData allocData;
        allocData.allFlags = 0;
        allocData.size = allocationSize;
        allocData.flags.allocateMemory = true;
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);

        EXPECT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
        EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);
        EXPECT_EQ(alignUp(allocationSize, expectedAlignment), allocation->getUnderlyingBufferSize());
        EXPECT_EQ(expectedAlignment, gmmResourceParams->BaseAlignment);

        memoryManager->freeGraphicsMemory(allocation);
    }

    template <bool using32Bit>
    void givenLocalMemoryAllocationAndRequestedSizeIsHugeThenResultAllocationIsSplit() {
        if constexpr (using32Bit) {
            GTEST_SKIP();
        } else {

            DebugManagerStateRestore dbgRestore;
            debugManager.flags.RenderCompressedBuffersEnabled.set(1);
            wddm->init();
            wddm->mapGpuVaStatus = true;
            VariableBackup<bool> restorer{&wddm->callBaseMapGpuVa, false};

            memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
            AllocationData allocData;
            allocData.allFlags = 0;
            allocData.size = static_cast<size_t>(MemoryConstants::gigaByte * 13);
            allocData.flags.allocateMemory = true;
            allocData.flags.preferCompressed = true;

            MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
            memoryManager->callBaseGetHugeGfxMemoryChunkSize = true;
            auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
            EXPECT_NE(nullptr, allocation);
            EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
            EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
            EXPECT_EQ(52u, allocation->getNumGmms());
            EXPECT_EQ(52u, wddm->createAllocationResult.called);

            uint64_t totalSizeFromGmms = 0u;
            for (uint32_t gmmId = 0u; gmmId < allocation->getNumGmms(); ++gmmId) {
                Gmm *gmm = allocation->getGmm(gmmId);
                auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
                EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);
                EXPECT_EQ(2 * MemoryConstants::megaByte, gmmResourceParams->BaseAlignment);
                EXPECT_TRUE(isAligned(gmmResourceParams->BaseWidth64, gmmResourceParams->BaseAlignment));
                EXPECT_TRUE(gmm->isCompressionEnabled());

                totalSizeFromGmms += gmmResourceParams->BaseWidth64;
            }
            EXPECT_EQ(static_cast<uint64_t>(allocData.size), totalSizeFromGmms);

            memoryManager->freeGraphicsMemory(allocation);
        }
    }

    template <bool using32Bit>
    void givenImageAllocationAndRequestedSizeIsHugeThenResultAllocationIsNotSplit() {
        if constexpr (using32Bit) {
            GTEST_SKIP();
        } else {

            DebugManagerStateRestore dbgRestore;
            debugManager.flags.RenderCompressedBuffersEnabled.set(1);
            wddm->init();
            wddm->mapGpuVaStatus = true;
            VariableBackup<bool> restorer{&wddm->callBaseMapGpuVa, false};

            memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
            ImageDescriptor imgDesc = {};
            imgDesc.imageWidth = 1;
            imgDesc.imageHeight = 1;
            imgDesc.imageType = ImageType::image2D;
            auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

            AllocationData allocData;
            allocData.allFlags = 0;
            allocData.size = static_cast<size_t>(MemoryConstants::gigaByte * 13);
            allocData.flags.allocateMemory = true;
            allocData.flags.preferCompressed = true;
            allocData.type = AllocationType::image;
            allocData.imgInfo = &imgInfo;

            MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
            auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
            EXPECT_NE(nullptr, allocation);
            EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
            EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
            EXPECT_EQ(1u, allocation->getNumGmms());
            EXPECT_EQ(1u, wddm->createAllocationResult.called);
            memoryManager->freeGraphicsMemory(allocation);
        }
    }

    DebugManagerStateRestore restore{};
    MockExecutionEnvironment executionEnvironment{};

    RootDeviceEnvironment *rootDeviceEnvironment = nullptr;
    std::unique_ptr<MockWddmMemoryManager> memoryManager;
    std::unique_ptr<CommandStreamReceiver> csr;

    WddmMock *wddm = nullptr;
    MockWddmResidentAllocationsContainer *mockTemporaryResources;
    OsContext *osContext = nullptr;
    MockGdi *gdi = nullptr;
};

TEST_F(WddmMemoryManagerSimpleTest, givenAllocateGraphicsMemoryWithPropertiesCalledWithDebugSurfaceTypeThenDebugSurfaceIsCreatedAndZeroed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    AllocationProperties debugSurfaceProperties{0, true, MemoryConstants::pageSize, AllocationType::debugContextSaveArea, false, false, 0b1011};
    auto debugSurface = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(debugSurfaceProperties));
    EXPECT_NE(nullptr, debugSurface);

    auto mem = debugSurface->getUnderlyingBuffer();
    auto size = debugSurface->getUnderlyingBufferSize();

    EXPECT_TRUE(memoryZeroed(mem, size));
    memoryManager->freeGraphicsMemory(debugSurface);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenAllocateGraphicsMemoryIsCalledThenMemoryPoolIsSystem4KBPages) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(executionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo()->featureTable.flags.ftrLocalMemory,
              gmmResourceParams->Flags.Info.NonLocalOnly);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenAllocateGraphicsMemoryIsCalledThenAllocationSizeIsRegistered) {
    memoryManager.reset(new MockWddmMemoryManager(false, true, executionEnvironment));

    const auto allocationSize = MemoryConstants::pageSize;
    auto allocationProperties = MockAllocationProperties{csr->getRootDeviceIndex(), allocationSize};
    allocationProperties.allocationType = AllocationType::buffer;
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(csr->getRootDeviceIndex()));
    EXPECT_EQ(0u, memoryManager->getUsedSystemMemorySize());
    auto localAllocation = memoryManager->allocateGraphicsMemoryWithProperties(allocationProperties);
    EXPECT_NE(nullptr, localAllocation);
    EXPECT_EQ(localAllocation->getUnderlyingBufferSize(), memoryManager->getUsedLocalMemorySize(csr->getRootDeviceIndex()));
    EXPECT_EQ(0u, memoryManager->getUsedSystemMemorySize());

    allocationProperties.allocationType = AllocationType::bufferHostMemory;
    auto systemAllocation = memoryManager->allocateGraphicsMemoryWithProperties(allocationProperties);
    EXPECT_NE(nullptr, systemAllocation);
    EXPECT_EQ(localAllocation->getUnderlyingBufferSize(), memoryManager->getUsedLocalMemorySize(csr->getRootDeviceIndex()));
    EXPECT_EQ(systemAllocation->getUnderlyingBufferSize(), memoryManager->getUsedSystemMemorySize());

    memoryManager->freeGraphicsMemory(localAllocation);
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(csr->getRootDeviceIndex()));
    EXPECT_EQ(systemAllocation->getUnderlyingBufferSize(), memoryManager->getUsedSystemMemorySize());

    memoryManager->freeGraphicsMemory(systemAllocation);
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(csr->getRootDeviceIndex()));
    EXPECT_EQ(0u, memoryManager->getUsedSystemMemorySize());
}

TEST_F(WddmMemoryManagerSimpleTest, givenShareableFlagWhenAllocatingImageInSystemMemoryThenAllocationIsShareableOnlyIfRequested) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    ImageDescriptor imgDesc = {};
    imgDesc.imageWidth = 16;
    imgDesc.imageHeight = 16;
    imgDesc.imageType = ImageType::image2D;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    for (const bool shareable : {false, true}) {
        AllocationProperties properties{csr->getRootDeviceIndex(), true, &imgInfo, AllocationType::image, mockDeviceBitfield};
        properties.flags.shareable = shareable;

        auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation->getMemoryPool());
        EXPECT_EQ(shareable, allocation->isShareable());
        memoryManager->freeGraphicsMemory(allocation);
    }
}

class MockCreateWddmAllocationMemoryManager : public MockWddmMemoryManager {
  public:
    MockCreateWddmAllocationMemoryManager(NEO::ExecutionEnvironment &execEnv) : MockWddmMemoryManager(execEnv) {}
    bool createWddmAllocation(WddmAllocation *allocation, void *requiredGpuPtr) override {
        return false;
    }
    bool createPhysicalAllocation(WddmAllocation *allocation) override {
        return false;
    }
};

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenAllocateGraphicsMemoryFailedThenNullptrFromAllocateMemoryByKMDIsReturned) {
    memoryManager.reset(new MockCreateWddmAllocationMemoryManager(executionEnvironment));
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenAllocateGraphicsMemoryFailedThenNullptrFromAllocatePhysicalDeviceMemoryIsReturned) {
    memoryManager.reset(new MockCreateWddmAllocationMemoryManager(executionEnvironment));
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalDeviceMemory(allocationData, status);
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenAllocateGraphicsMemoryFailedThenNullptrFromAllocatePhysicalLocalDeviceMemoryIsReturned) {
    memoryManager.reset(new MockCreateWddmAllocationMemoryManager(executionEnvironment));
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWith64KBPagesEnabledWhenAllocateGraphicsMemory64kbIsCalledThenMemoryPoolIsSystem64KBPages) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    AllocationData allocationData;
    allocationData.size = 4096u;
    auto allocation = memoryManager->allocateGraphicsMemory64kb(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::system64KBPages, allocation->getMemoryPool());

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(executionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo()->featureTable.flags.ftrLocalMemory,
              gmmResourceParams->Flags.Info.NonLocalOnly);

    memoryManager->freeGraphicsMemory(allocation);
}

template <typename GmmResourceParams>
inline int compareResourceTag(GmmResourceParams *params, const char *expectedTag) {
    if constexpr (AppResourceDefines::hasResourceTag<std::decay_t<decltype(*params)>>) {
        return memcmp(params->ResourceTag, expectedTag, strlen(expectedTag) + 1);
    } else {
        return 0;
    }
}

auto compareStorageInfo = [](const StorageInfo &left, const StorageInfo &right) -> void {
    EXPECT_EQ(left.memoryBanks, right.memoryBanks);
    EXPECT_EQ(left.pageTablesVisibility, right.pageTablesVisibility);
    EXPECT_EQ(left.subDeviceBitfield, right.subDeviceBitfield);
    EXPECT_EQ(left.cloningOfPageTables, right.cloningOfPageTables);
    EXPECT_EQ(left.tileInstanced, right.tileInstanced);
    EXPECT_EQ(left.multiStorage, right.multiStorage);
    EXPECT_EQ(left.colouringPolicy, right.colouringPolicy);
    EXPECT_EQ(left.colouringGranularity, right.colouringGranularity);
    EXPECT_EQ(left.cpuVisibleSegment, right.cpuVisibleSegment);
    EXPECT_EQ(left.isLockable, right.isLockable);
    EXPECT_EQ(left.localOnlyRequired, right.localOnlyRequired);
    EXPECT_EQ(left.systemMemoryPlacement, right.systemMemoryPlacement);
    EXPECT_EQ(left.systemMemoryForced, right.systemMemoryForced);
    EXPECT_EQ(0, memcmp(left.resourceTag, right.resourceTag, StorageInfo::maxResourceTagLength + 1));
    EXPECT_EQ(left.isChunked, right.isChunked);
    EXPECT_EQ(left.numOfChunks, right.numOfChunks);
};

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationDataWithStorageInfoWhenAllocateGraphicsMemory64kbThenStorageInfoInAllocationIsSetCorrectly) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    AllocationData allocationData{};
    allocationData.type = AllocationType::buffer;
    allocationData.storageInfo = {};
    allocationData.storageInfo.isLockable = true;

    auto allocation = memoryManager->allocateGraphicsMemory64kb(allocationData);
    EXPECT_NE(nullptr, allocation);
    compareStorageInfo(allocationData.storageInfo, allocation->storageInfo);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationWhenCallingSetLockedMemoryThenFlagIsSetCorrectly) {
    class MockGraphicsAllocation : public GraphicsAllocation {
      public:
        using GraphicsAllocation::allocationInfo;
    };
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    AllocationData allocationData;
    auto allocation = static_cast<MockGraphicsAllocation *>(memoryManager->allocateGraphicsMemory64kb(allocationData));
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->allocationInfo.flags.lockedMemory);
    allocation->setLockedMemory(true);
    EXPECT_TRUE(allocation->allocationInfo.flags.lockedMemory);
    EXPECT_TRUE(allocation->isLockedMemory());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenAllocateGraphicsMemoryWithPtrIsCalledThenMemoryPoolIsSystem4KBPages) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    void *ptr = reinterpret_cast<void *>(0x1001);
    auto size = 4096u;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), false, size}, ptr);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    for (size_t i = 0; i < allocation->getFragmentCount(); i++) {
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(static_cast<OsHandleWin *>(allocation->fragmentsStorage->fragmentStorageData[i].osHandleStorage)->gmm->resourceParamsData.data());
        EXPECT_EQ(1u, gmmResourceParams->Flags.Info.NonLocalOnly);
    }
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenAllocate32BitGraphicsMemoryWithPtrIsCalledThenMemoryPoolIsSystem4KBPagesWith32BitGpuAddressing) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    void *ptr = reinterpret_cast<void *>(0x1001);
    auto size = MemoryConstants::pageSize;

    auto allocation = memoryManager->allocate32BitGraphicsMemory(csr->getRootDeviceIndex(), size, ptr, AllocationType::buffer);

    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::system4KBPagesWith32BitGpuAddressing, allocation->getMemoryPool());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(executionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo()->featureTable.flags.ftrLocalMemory,
              gmmResourceParams->Flags.Info.NonLocalOnly);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWith64KBPagesDisabledWhenAllocateGraphicsMemoryForSVMThen4KBGraphicsAllocationIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    auto size = MemoryConstants::pageSize;

    auto svmAllocation = memoryManager->allocateGraphicsMemoryWithProperties({csr->getRootDeviceIndex(), size, AllocationType::svmZeroCopy, mockDeviceBitfield});
    EXPECT_NE(nullptr, svmAllocation);
    EXPECT_EQ(MemoryPool::system4KBPages, svmAllocation->getMemoryPool());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(svmAllocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(executionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo()->featureTable.flags.ftrLocalMemory,
              gmmResourceParams->Flags.Info.NonLocalOnly);
    memoryManager->freeGraphicsMemory(svmAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWith64KBPagesEnabledWhenAllocateGraphicsMemoryForSVMThenMemoryPoolIsSystem64KBPages) {
    memoryManager.reset(new MockWddmMemoryManager(true, false, executionEnvironment));
    auto size = MemoryConstants::pageSize;

    auto svmAllocation = memoryManager->allocateGraphicsMemoryWithProperties({csr->getRootDeviceIndex(), size, AllocationType::svmZeroCopy, mockDeviceBitfield});
    EXPECT_NE(nullptr, svmAllocation);
    EXPECT_EQ(MemoryPool::system64KBPages, svmAllocation->getMemoryPool());
    memoryManager->freeGraphicsMemory(svmAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenCreateAllocationFromHandleIsCalledThenMemoryPoolIsSystemCpuInaccessible) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    gdi->getQueryResourceInfoArgOut().NumAllocations = 1;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    D3DDDI_OPENALLOCATIONINFO allocationInfo;
    allocationInfo.pPrivateDriverData = gmm->gmmResourceInfo->peekHandle();
    allocationInfo.hAllocation = ALLOCATION_HANDLE;
    allocationInfo.PrivateDriverDataSize = sizeof(GMM_RESOURCE_INFO);

    VariableBackup<D3DDDI_OPENALLOCATIONINFO *> openResourceBackup(&gdi->getOpenResourceArgOut().pOpenAllocationInfo, &allocationInfo);

    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    auto allocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation->getMemoryPool());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenReservingCpuRangeFailsWhenCreatingAllocationFromSharedHandleIn32BitThenNullptrIsReturnedAndOpenedAllocationIsDestroyed) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    VariableBackup<UINT> numAllocationsBackup(&gdi->getQueryResourceInfoArgOut().NumAllocations, 1u);
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, GmmRequirements{});
    D3DDDI_OPENALLOCATIONINFO allocationInfo = {};
    allocationInfo.pPrivateDriverData = gmm->gmmResourceInfo->peekHandle();
    allocationInfo.hAllocation = ALLOCATION_HANDLE;
    allocationInfo.PrivateDriverDataSize = sizeof(GMM_RESOURCE_INFO);
    VariableBackup<D3DDDI_OPENALLOCATIONINFO *> openResourceBackup(&gdi->getOpenResourceArgOut().pOpenAllocationInfo, &allocationInfo);
    wddm->failReserveValidAddressRange = true;
    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    const auto usedSystemMemoryBefore = memoryManager->getUsedSystemMemorySize();

    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    EXPECT_EQ(nullptr, memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr));
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
    EXPECT_EQ(usedSystemMemoryBefore, memoryManager->getUsedSystemMemorySize());
}

TEST_F(WddmMemoryManagerSimpleTest, givenNameWhenCreatingAllocationFromSharedNameThenHandleOpenedByNameIsImported) {
    wddm->openNTHandleFromNameCallBase = false;
    wddm->openNTHandleFromNameResult = reinterpret_cast<HANDLE>(0x4321);
    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    auto status = MemoryManager::AllocationStatus::Success;
    VariableBackup<UINT> numAllocationsBackup(&gdi->getQueryResourceInfoArgOut().NumAllocations, 1u);
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, GmmRequirements{});
    D3DDDI_OPENALLOCATIONINFO allocationInfo = {};
    allocationInfo.pPrivateDriverData = gmm->gmmResourceInfo->peekHandle();
    allocationInfo.hAllocation = ALLOCATION_HANDLE;
    allocationInfo.PrivateDriverDataSize = sizeof(GMM_RESOURCE_INFO);
    VariableBackup<D3DDDI_OPENALLOCATIONINFO *> openResourceBackup(&gdi->getOpenResourceArgOut().pOpenAllocationInfo, &allocationInfo);

    auto allocation = memoryManager->createGraphicsAllocationFromSharedName(L"myMemory", ExternalMemoryType::opaqueWin32, MemoryManager::OsHandleData{0u}, properties, true, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    auto [openedName, forceGlobal] = wddm->openNTHandleFromNameLastArgs;
    EXPECT_STREQ(L"myMemory", static_cast<const wchar_t *>(openedName));
    EXPECT_TRUE(forceGlobal);
    EXPECT_EQ(toOsHandle(wddm->openNTHandleFromNameResult), static_cast<WddmAllocation *>(allocation)->peekSharedHandle());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenD3DExternalMemoryTypeWhenCreatingAllocationFromSharedNameThenNameIsNotLookedUpGlobally) {
    wddm->openNTHandleFromNameCallBase = false;
    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    auto status = MemoryManager::AllocationStatus::Success;

    for (auto type : {ExternalMemoryType::d3d11Texture, ExternalMemoryType::d3d12Heap, ExternalMemoryType::d3d12Resource}) {
        EXPECT_EQ(nullptr, memoryManager->createGraphicsAllocationFromSharedName(L"myMemory", type, MemoryManager::OsHandleData{0u}, properties, true, status));
        auto [openedName, forceGlobal] = wddm->openNTHandleFromNameLastArgs;
        EXPECT_FALSE(forceGlobal);
    }
    EXPECT_EQ(3u, wddm->openNTHandleFromNameCalled);
}

TEST_F(WddmMemoryManagerSimpleTest, givenOpeningByNameFailsWhenCreatingAllocationFromSharedNameThenInvalidNameIsReturned) {
    wddm->openNTHandleFromNameCallBase = false;
    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    auto status = MemoryManager::AllocationStatus::Success;

    EXPECT_EQ(nullptr, memoryManager->createGraphicsAllocationFromSharedName(L"myMemory", ExternalMemoryType::d3d12Resource, MemoryManager::OsHandleData{0u}, properties, true, status));
    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidName, status);
}

TEST_F(WddmMemoryManagerSimpleTest, givenImportFailsWhenCreatingAllocationFromSharedNameThenErrorIsReturned) {
    wddm->openNTHandleFromNameCallBase = false;
    wddm->openNTHandleFromNameResult = reinterpret_cast<HANDLE>(0x4321);
    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    auto status = MemoryManager::AllocationStatus::Success;
    VariableBackup<UINT> numAllocationsBackup(&gdi->getQueryResourceInfoArgOut().NumAllocations, 0u);

    EXPECT_EQ(nullptr, memoryManager->createGraphicsAllocationFromSharedName(L"myMemory", ExternalMemoryType::d3d12Resource, MemoryManager::OsHandleData{0u}, properties, true, status));
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST_F(WddmMemoryManagerSimpleTest, givenSharedHandleWhenCreateGraphicsAllocationFromMultipleSharedHandlesIsCalledThenNullptrIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    auto handle = 1u;
    gdi->getQueryResourceInfoArgOut().NumAllocations = 1;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    D3DDDI_OPENALLOCATIONINFO allocationInfo;
    allocationInfo.pPrivateDriverData = gmm->gmmResourceInfo->peekHandle();
    allocationInfo.hAllocation = ALLOCATION_HANDLE;
    allocationInfo.PrivateDriverDataSize = sizeof(GMM_RESOURCE_INFO);

    VariableBackup<D3DDDI_OPENALLOCATIONINFO *> openResourceBackup(&gdi->getOpenResourceArgOut().pOpenAllocationInfo, &allocationInfo);

    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    std::vector<osHandle> handles{handle};
    auto allocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationPropertiesWhenCreateAllocationFromHandleIsCalledThenCorrectAllocationTypeIsSet) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    MockMemoryManager::OsHandleData osHandleData{1u};
    gdi->getQueryResourceInfoArgOut().NumAllocations = 1;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    D3DDDI_OPENALLOCATIONINFO allocationInfo;
    allocationInfo.pPrivateDriverData = gmm->gmmResourceInfo->peekHandle();
    allocationInfo.hAllocation = ALLOCATION_HANDLE;
    allocationInfo.PrivateDriverDataSize = sizeof(GMM_RESOURCE_INFO);

    VariableBackup<D3DDDI_OPENALLOCATIONINFO *> openResourceBackup(&gdi->getOpenResourceArgOut().pOpenAllocationInfo, &allocationInfo);

    AllocationProperties propertiesBuffer(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    AllocationProperties propertiesImage(0, false, 0, AllocationType::sharedImage, false, false, 0);

    AllocationProperties *propertiesArray[2] = {&propertiesBuffer, &propertiesImage};

    for (auto properties : propertiesArray) {
        auto allocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, *properties, false, false, true, nullptr);
        EXPECT_NE(nullptr, allocation);
        EXPECT_EQ(properties->allocationType, allocation->getAllocationType());
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, whenCreateAllocationFromHandleAndMapCallFailsThenFreeGraphicsMemoryIsCalled) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    gdi->getQueryResourceInfoArgOut().NumAllocations = 1;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);

    D3DDDI_OPENALLOCATIONINFO allocationInfo;
    allocationInfo.pPrivateDriverData = gmm->gmmResourceInfo->peekHandle();
    allocationInfo.hAllocation = ALLOCATION_HANDLE;
    allocationInfo.PrivateDriverDataSize = sizeof(GMM_RESOURCE_INFO);
    wddm->mapGpuVaStatus = false;
    wddm->callBaseMapGpuVa = false;

    VariableBackup<D3DDDI_OPENALLOCATIONINFO *> openResourceBackup(&gdi->getOpenResourceArgOut().pOpenAllocationInfo, &allocationInfo);
    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    VariableBackup<bool> failDestroyAllocationsBackup(&wddm->failDestroyAllocations);

    for (const auto failDestroyAllocations : {false, true}) {
        wddm->failDestroyAllocations = failDestroyAllocations;
        const auto freeCalledBefore = memoryManager->freeGraphicsMemoryImplCalled;
        const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
        const auto expectedDestroyCalls = failDestroyAllocations ? 2u : 1u;

        EXPECT_EQ(nullptr, memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr));
        EXPECT_EQ(freeCalledBefore + 1u, memoryManager->freeGraphicsMemoryImplCalled);
        EXPECT_EQ(destroyCalledBefore + expectedDestroyCalls, wddm->destroyAllocationResult.called);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenMappingFailsWhenAllocatingGraphicsMemory64kbThenNullptrIsReturnedAndLockedResourceIsReleased) {
    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize64k;
    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    const auto usedSystemMemoryBefore = memoryManager->getUsedSystemMemorySize();

    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory64kb(allocationData));
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
    EXPECT_EQ(usedSystemMemoryBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_TRUE(mockTemporaryResources->resourceHandles.empty());
}

TEST_F(WddmMemoryManagerSimpleTest, givenMappingFailsWhenAllocatingShareableGraphicsMemory64kbThenNtHandleIsClosed) {
    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;
    VariableBackup<bool> failDestroyAllocationsBackup(&wddm->failDestroyAllocations);
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.shareable = true;

    for (const auto failDestroyAllocations : {false, true}) {
        wddm->failDestroyAllocations = failDestroyAllocations;
        const auto closeInternalHandleCalledBefore = memoryManager->closeInternalHandleCalled;

        EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory64kb(allocationData));
        EXPECT_EQ(closeInternalHandleCalledBefore + 1u, memoryManager->closeInternalHandleCalled);
    }
}

namespace {
NTSTATUS APIENTRY failingLock2(D3DKMT_LOCK2 *lock2) {
    return STATUS_INVALID_PARAMETER;
}
} // namespace

TEST_F(WddmMemoryManagerSimpleTest, givenReservingCpuRangeOrMappingFailsWhenAllocatingShareableGraphicsMemory64kbOn32BitThenAllocationIsReleased) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    VariableBackup<bool> failReserveBackup(&wddm->failReserveValidAddressRange);
    gdi->lock2 = failingLock2;
    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;
    AllocationData allocationData;
    allocationData.type = AllocationType::buffer;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.shareable = true;
    const auto usedSystemMemoryBefore = memoryManager->getUsedSystemMemorySize();

    for (const auto failReserve : {false, true}) {
        wddm->failReserveValidAddressRange = failReserve;
        const auto reserveCalledBefore = wddm->reserveValidAddressRangeResult.called;
        const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
        const auto closeInternalHandleCalledBefore = memoryManager->closeInternalHandleCalled;

        EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory64kb(allocationData));
        EXPECT_EQ(reserveCalledBefore + 1u, wddm->reserveValidAddressRangeResult.called);
        EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
        EXPECT_EQ(closeInternalHandleCalledBefore + 1u, memoryManager->closeInternalHandleCalled);
        EXPECT_TRUE(wddm->reservedAddresses.empty());
        EXPECT_EQ(usedSystemMemoryBefore, memoryManager->getUsedSystemMemorySize());
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenOpenedAllocationWithoutGpuVirtualAddressWhenFreeingItThenGpuVirtualAddressIsNotFreed) {
    auto allocation = std::make_unique<WddmAllocation>(0u, 1u /*num gmms*/, AllocationType::sharedBuffer, nullptr, 0u, 0u, nullptr, MemoryPool::systemCpuInaccessible, 0u, 1u);
    allocation->getHandleToModify(0u) = ALLOCATION_HANDLE;
    allocation->setDefaultGmm(std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), nullptr, MemoryConstants::pageSize, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, GmmRequirements{}));
    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmClientContext());
    const auto freeGpuVirtualAddressCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;

    memoryManager->freeGraphicsMemoryImpl(allocation.release());

    EXPECT_EQ(freeGpuVirtualAddressCalledBefore, gmmClientContext->freeGpuVirtualAddressCalled);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledWhenNotAlignedPtrIsPassedAndFlushL3RequiredThenSetCorrectGmmResource) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    auto size = 13u;
    auto hostPtr = reinterpret_cast<const void *>(0x10001);

    AllocationData allocationData;
    allocationData.size = size;
    allocationData.hostPtr = hostPtr;
    allocationData.flags.flushL3 = true;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(hostPtr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(1u, allocation->getAllocationOffset());

    const auto &hwInfo = *rootDeviceEnvironment->getHardwareInfo();
    const auto &releaseHelper = rootDeviceEnvironment->getReleaseHelper();
    auto expectedUsage = GmmResourceUsageType::oclSystemMemoryBuffer;
    if (releaseHelper.isAppTransientCoherentPatRequired()) {
        expectedUsage = GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned;
    } else if (hwInfo.caps.misalignedUserPtr2WayCoherent) {
        expectedUsage = GmmResourceUsageType::hwContext;
    }
    EXPECT_EQ(expectedUsage, allocation->getGmm(0)->getResourceUsageType());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAppTransientCoherentPatRequiredWhenImportedMisalignedHostPtrSpansMoreThanTwoPagesThenOnlyFirstAndLastPageAreUncachedAndGpuVaIsInStandardHeap) {
    auto releaseHelper = std::make_unique<MockReleaseHelper>();
    releaseHelper->isAppTransientCoherentPatRequiredResult = true;
    rootDeviceEnvironment->releaseHelper = std::move(releaseHelper);
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));

    auto alignedPtr = reinterpret_cast<uint8_t *>(0x100000);
    AllocationData allocationData;
    allocationData.hostPtr = alignedPtr + 4;
    allocationData.size = 3 * MemoryConstants::pageSize - 8;
    allocationData.flags.flushL3 = true;
    allocationData.flags.isImportedHostPtr = true;
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(allocationData.hostPtr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(4u, allocation->getAllocationOffset());
    ASSERT_EQ(3u, allocation->getNumGmms());

    const GmmResourceUsageType expectedUsages[] = {GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned,
                                                   GmmResourceUsageType::oclSystemMemoryBuffer,
                                                   GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned};
    for (auto gmmId = 0u; gmmId < 3u; gmmId++) {
        auto gmm = allocation->getGmm(gmmId);
        EXPECT_EQ(expectedUsages[gmmId], gmm->getResourceUsageType());
        EXPECT_EQ(alignedPtr + gmmId * MemoryConstants::pageSize, gmm->gmmResourceInfo->getSystemMemPointer());
        EXPECT_EQ(MemoryConstants::pageSize, gmm->gmmResourceInfo->getSizeAllocation());
    }
    EXPECT_EQ(memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard), allocation->getReservedGpuVirtualAddress());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenImportedMisalignedHostPtrSplitIntoPagesWhenGpuVaReservationFailsThenNullptrIsReturned) {
    auto releaseHelper = std::make_unique<MockReleaseHelper>();
    releaseHelper->isAppTransientCoherentPatRequiredResult = true;
    rootDeviceEnvironment->releaseHelper = std::move(releaseHelper);
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    wddm->failReserveGpuVirtualAddress = true;

    AllocationData allocationData;
    allocationData.hostPtr = reinterpret_cast<void *>(0x100004);
    allocationData.size = 3 * MemoryConstants::pageSize - 8;
    allocationData.flags.flushL3 = true;
    allocationData.flags.isImportedHostPtr = true;
    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAppTransientCoherentPatRequiredWhenImportedMisalignedHostPtrSpansTwoPagesThenWholeAllocationIsUncached) {
    auto releaseHelper = std::make_unique<MockReleaseHelper>();
    releaseHelper->isAppTransientCoherentPatRequiredResult = true;
    rootDeviceEnvironment->releaseHelper = std::move(releaseHelper);
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));

    AllocationData allocationData;
    allocationData.hostPtr = reinterpret_cast<void *>(0x100004);
    allocationData.size = 2 * MemoryConstants::pageSize - 8;
    allocationData.flags.flushL3 = true;
    allocationData.flags.isImportedHostPtr = true;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(1u, allocation->getNumGmms());
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, allocation->getDefaultGmm()->getResourceUsageType());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAppTransientCoherentPatRequiredWhenImportedHostPtrIsCachelineAlignedThenWholeAllocationIsCached) {
    auto releaseHelper = std::make_unique<MockReleaseHelper>();
    releaseHelper->isAppTransientCoherentPatRequiredResult = true;
    rootDeviceEnvironment->releaseHelper = std::move(releaseHelper);
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));

    AllocationData allocationData;
    allocationData.hostPtr = reinterpret_cast<void *>(0x100000);
    allocationData.size = 3 * MemoryConstants::pageSize;
    allocationData.flags.flushL3 = true;
    allocationData.flags.isImportedHostPtr = true;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(1u, allocation->getNumGmms());
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, allocation->getDefaultGmm()->getResourceUsageType());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAppTransientCoherentPatRequiredWhenMisalignedHostPtrDestinationIsNotImportedThenWholeAllocationIsUncached) {
    auto releaseHelper = std::make_unique<MockReleaseHelper>();
    releaseHelper->isAppTransientCoherentPatRequiredResult = true;
    rootDeviceEnvironment->releaseHelper = std::move(releaseHelper);
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));

    AllocationData allocationData;
    allocationData.hostPtr = reinterpret_cast<void *>(0x100004);
    allocationData.size = 3 * MemoryConstants::pageSize - 8;
    allocationData.flags.flushL3 = true;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(1u, allocation->getNumGmms());
    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned, allocation->getDefaultGmm()->getResourceUsageType());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenDebugFlagSetWhenNotAlignedPtrIsPassedAndFlushL3RequiredThenSetCorrectGmmResource) {
    DebugManagerStateRestore restorer;
    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    auto size = 13u;
    auto hostPtr = reinterpret_cast<const void *>(0x10001);

    AllocationData allocationData;
    allocationData.size = size;
    allocationData.hostPtr = hostPtr;
    allocationData.flags.flushL3 = true;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(hostPtr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(1u, allocation->getAllocationOffset());

    auto expectedUsage = GmmResourceUsageType::oclSystemMemoryBuffer;
    EXPECT_EQ(expectedUsage, allocation->getGmm(0)->getResourceUsageType());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledWhenNotAlignedPtrIsPassedAndFlushL3NotRequiredThenSetCorrectGmmResource) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    auto size = 13u;
    auto hostPtr = reinterpret_cast<const void *>(0x10001);

    AllocationData allocationData;
    allocationData.size = size;
    allocationData.hostPtr = hostPtr;
    allocationData.flags.flushL3 = false;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);

    EXPECT_EQ(GmmResourceUsageType::oclSystemMemoryBuffer, allocation->getGmm(0)->getResourceUsageType());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledWhenNotAlignedPtrIsPassedAndImportedAllocationIsFalseThenAlignedGraphicsAllocationIsFreed) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    auto size = 13u;
    auto hostPtr = reinterpret_cast<const void *>(0x10001);

    AllocationData allocationData;
    allocationData.size = size;
    allocationData.hostPtr = hostPtr;
    allocationData.flags.flushL3 = true;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(hostPtr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(1u, allocation->getAllocationOffset());
    memoryManager->freeGraphicsMemoryImpl(allocation, false);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenShareableEnabledAndSmallSizeWhenAskedToCreateGrahicsAllocationThenValidAllocationIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 4096u;
    allocationData.flags.shareable = true;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(memoryManager->allocateHugeGraphicsMemoryCalled);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenRenderCompressBufferEnabledAndPrefferCompressionIsTrueThenGmmHasCompressionEnabled) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 4096u;
    allocationData.flags.preferCompressed = true;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_TRUE(allocation->getDefaultGmm()->isCompressionEnabled());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMemoryManagerWhenRenderCompressBufferEnabledAndPrefferCompressionIsFalseThenGmmHasCompressionDisabled) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 4096u;
    allocationData.flags.preferCompressed = false;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_FALSE(allocation->getDefaultGmm()->isCompressionEnabled());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenShareableEnabledAndHugeSizeWhenAskedToCreateGrahicsAllocationThenValidAllocationIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    allocationData.flags.shareable = true;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_TRUE(memoryManager->allocateHugeGraphicsMemoryCalled);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenHostUsmWithHostPtrWhenAllocatingGraphicsMemoryThenGpuVaIsSameAsHostPtr) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    allocationData.flags.isUSMHostAllocation = true;
    auto memory = alignedMalloc(allocationData.size, MemoryConstants::pageSize);
    allocationData.hostPtr = memory;

    auto allocation = memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(reinterpret_cast<uint64_t>(memory), allocation->getGpuAddress());
    EXPECT_EQ(NEO::MemoryPool::system4KBPages, allocation->getMemoryPool());
    memoryManager->freeGraphicsMemory(allocation);
    alignedFree(memory);
}

TEST_F(WddmMemoryManagerSimpleTest, givenHostPtrFragmentsWhenAllocatingGraphicsMemoryWithHostPtrThenAllocationHasBufferGmm) {
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.type = AllocationType::bufferHostMemory;
    auto memory = alignedMalloc(allocationData.size, MemoryConstants::pageSize);
    allocationData.hostPtr = memory;

    auto allocation = memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData);
    ASSERT_NE(nullptr, allocation);
    EXPECT_NE(0u, allocation->getFragmentCount());
    auto gmm = allocation->getDefaultGmm();
    ASSERT_NE(nullptr, gmm);
    const auto expectedUsage = CacheSettingsHelper::getGmmUsageType(allocationData.type, false, rootDeviceEnvironment->getProductHelper(), *rootDeviceEnvironment->getHardwareInfo());
    EXPECT_EQ(expectedUsage, gmm->getResourceUsageType());
    auto resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_EQ(allocationData.size, resourceParams->BaseWidth64);

    memoryManager->freeGraphicsMemory(allocation);
    alignedFree(memory);
}

TEST_F(WddmMemoryManagerSimpleTest, givenHostPtrFragmentsAllocationWhenFreeingThenGpuVirtualAddressIsNotFreedThroughAllocationGmm) {
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.type = AllocationType::bufferHostMemory;
    auto memory = alignedMalloc(allocationData.size, MemoryConstants::pageSize);
    allocationData.hostPtr = memory;

    auto allocation = memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData);
    ASSERT_NE(nullptr, allocation);
    EXPECT_NE(0u, allocation->getFragmentCount());
    ASSERT_NE(nullptr, allocation->getDefaultGmm());
    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;

    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(gmmFreeCalledBefore, gmmClientContext->freeGpuVirtualAddressCalled);
    alignedFree(memory);
}

TEST_F(WddmMemoryManagerSimpleTest, givenHostUsmWithHostPtrOverlappingAndBiggerThanStoredFragmentWhenAllocatingUsmHostGraphicsMemoryThenNullptrIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    constexpr size_t biggerRangeSize = 4 * MemoryConstants::pageSize;
    auto memory = alignedMalloc(biggerRangeSize, MemoryConstants::pageSize);
    AllocationData allocationData;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(memory, MemoryConstants::pageSize);
    allocationData.size = MemoryConstants::pageSize;

    auto storedAllocation = memoryManager->allocateUSMHostGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, storedAllocation);

    allocationData.hostPtr = memory;
    allocationData.size = biggerRangeSize;
    EXPECT_EQ(nullptr, memoryManager->allocateUSMHostGraphicsMemory(allocationData));

    memoryManager->freeGraphicsMemory(storedAllocation);
    alignedFree(memory);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMemoryManagerWhenAllocateByKmdThenAlignmentIsCorrect) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    allocationData.flags.shareable = true;
    allocationData.alignment = 8 * MemoryConstants::megaByte;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(static_cast<WddmMock *>(&memoryManager->getWddm(0u))->mapGpuVirtualAddressResult.alignment, allocationData.alignment);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenShareableEnabledAndSmallSizeWhenAskedToCreatePhysicalGraphicsAllocationThenValidAllocationIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 4096u;
    allocationData.flags.shareable = true;
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalDeviceMemory(allocationData, status);
    EXPECT_NE(nullptr, allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenShareableEnabledAndHugeSizeWhenAskedToCreatePhysicalLocalGraphicsAllocationThenValidAllocationIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    allocationData.flags.shareable = true;
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    EXPECT_NE(nullptr, allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalLocalAllocationSplitIntoManyGmmsWhenCreatingItFailsThenNullptrIsReturnedAndAllGmmsAreFreed) {
    constexpr size_t chunkSize = MemoryConstants::pageSize64k;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, false, executionEnvironment);
    memoryManager->hugeGfxMemoryChunkSize = chunkSize;
    AllocationData allocationData;
    allocationData.size = 2 * chunkSize;
    wddm->failCreateAllocation = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    EXPECT_EQ(nullptr, memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST_F(WddmMemoryManagerSimpleTest, givenDevicePoolAllocationSplitIntoManyGmmsWhenCreatingItFailsThenNullptrIsReturnedAndAllGmmsAreFreed) {
    constexpr size_t chunkSize = MemoryConstants::pageSize64k;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    memoryManager->hugeGfxMemoryChunkSize = chunkSize;
    AllocationData allocationData;
    allocationData.size = 2 * chunkSize;
    wddm->failCreateAllocation = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, status));
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenPhysicalDeviceMemoryAndVirtualMemoryThenMapSucceeds) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    uint64_t gpuRange = 0x100000;
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    EXPECT_NE(nullptr, allocation);
    MultiGraphicsAllocation multiGraphicsAllocation(allocation->getRootDeviceIndex());
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocationData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocationData.size, osContext));
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalDeviceMemoryWhenUnmappingWithoutMappedAllocationThenFalseIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;

    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);

    MultiGraphicsAllocation emptyMapping(allocation->getRootDeviceIndex());
    EXPECT_FALSE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(emptyMapping, allocation, 0x1234, allocationData.size, osContext));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenPhysicalDeviceMemoryWhenMappedToVirtualMemoryThenOnlyMappingAllocationIsMarkedAsMappedReservation) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    EXPECT_FALSE(static_cast<WddmAllocation *>(physicalAllocation)->isMappedPhysicalMemoryReservation());

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation mapping(physicalAllocation->getRootDeviceIndex());
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mapping, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));

    auto mappedAllocation = static_cast<WddmAllocation *>(mapping.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex()));
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_NE(physicalAllocation, mappedAllocation);
    EXPECT_TRUE(mappedAllocation->isMappedPhysicalMemoryReservation());
    EXPECT_FALSE(static_cast<WddmAllocation *>(physicalAllocation)->isMappedPhysicalMemoryReservation());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mapping, physicalAllocation, gpuRange, allocationData.size, osContext));

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenPhysicalDeviceMemoryWhenMappedToMultipleVirtualRangesThenEachMappingCanBeUnmappedIndependently) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);

    uint64_t firstGpuRange = 0x100000;
    uint64_t secondGpuRange = 0x200000;

    MultiGraphicsAllocation firstMapping(physicalAllocation->getRootDeviceIndex());
    MultiGraphicsAllocation secondMapping(physicalAllocation->getRootDeviceIndex());

    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMapping, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMapping, physicalAllocation, secondGpuRange, allocationData.size, nullptr, 0u));

    auto mappedAllocationA = firstMapping.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    auto mappedAllocationB = secondMapping.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    EXPECT_NE(nullptr, mappedAllocationA);
    EXPECT_NE(nullptr, mappedAllocationB);
    EXPECT_NE(physicalAllocation, mappedAllocationA);
    EXPECT_NE(physicalAllocation, mappedAllocationB);
    EXPECT_NE(mappedAllocationA, mappedAllocationB);

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMapping, physicalAllocation, firstGpuRange, allocationData.size, osContext));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMapping, physicalAllocation, secondGpuRange, allocationData.size, osContext));

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenDedicatedMappingAllocationPassedAsPhysicalAllocationWhenUnmappingPhysicalDeviceMemoryThenMappingIsParkedOnPhysicalAllocation) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);

    MultiGraphicsAllocation multiGraphicsAllocation(physicalAllocation->getRootDeviceIndex());

    const uint64_t gpuRange = 0x100000;
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));

    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_NE(physicalAllocation, mappedAllocation);
    EXPECT_FALSE(static_cast<WddmAllocation *>(mappedAllocation)->isPhysicalMemoryReservation());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex()));
    EXPECT_EQ(0u, physicalAllocation->getPhysicalMappingsInfo().liveMappingsCount);
    const auto &parkedMappings = physicalAllocation->getPhysicalMappingsInfo().parkedMappings;
    ASSERT_EQ(1u, parkedMappings.size());
    EXPECT_EQ(mappedAllocation, parkedMappings[0].mappedAllocation);
    EXPECT_EQ(gpuRange, parkedMappings[0].gpuRange);

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappedDeviceMemoryMadeResidentWhenUnmappingThenMappingIsReleasedFromMemoryOperationsInterface) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);

    MultiGraphicsAllocation multiGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    const uint64_t gpuRange = 0x100000;
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));

    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_FALSE(static_cast<WddmAllocation *>(mappedAllocation)->isPhysicalMemoryReservation());

    auto memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[physicalAllocation->getRootDeviceIndex()]->memoryOperationsInterface.get();
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&mappedAllocation, 1), false, true));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->isResident(nullptr, *physicalAllocation));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));

    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, memoryOperationsInterface->isResident(nullptr, *physicalAllocation));

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenNoMemoryOperationsInterfaceWhenUnmappingDedicatedMappingThenMappingIsParkedAndUnmapSucceeds) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);

    MultiGraphicsAllocation multiGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    const uint64_t gpuRange = 0x100000;
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));

    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_FALSE(static_cast<WddmAllocation *>(mappedAllocation)->isPhysicalMemoryReservation());

    executionEnvironment.rootDeviceEnvironments[physicalAllocation->getRootDeviceIndex()]->memoryOperationsInterface.reset();

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex()));
    EXPECT_EQ(0u, physicalAllocation->getPhysicalMappingsInfo().liveMappingsCount);
    const auto &parkedMappings = physicalAllocation->getPhysicalMappingsInfo().parkedMappings;
    ASSERT_EQ(1u, parkedMappings.size());
    EXPECT_EQ(mappedAllocation, parkedMappings[0].mappedAllocation);
    EXPECT_EQ(gpuRange, parkedMappings[0].gpuRange);

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenTwoResidentMappingsOfPhysicalDeviceMemoryWhenOneIsUnmappedThenTheOtherStaysResident) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    MultiGraphicsAllocation firstMapping(rootDeviceIndex);
    MultiGraphicsAllocation secondMapping(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMapping, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMapping, physicalAllocation, secondGpuRange, allocationData.size, nullptr, 0u));
    auto firstMappedAllocation = firstMapping.getGraphicsAllocation(rootDeviceIndex);
    auto secondMappedAllocation = secondMapping.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, firstMappedAllocation);
    ASSERT_NE(nullptr, secondMappedAllocation);

    auto memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get();
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&firstMappedAllocation, 1), false, true));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&secondMappedAllocation, 1), false, true));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMapping, firstMappedAllocation, firstGpuRange, allocationData.size, osContext));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->isResident(nullptr, *secondMappedAllocation));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMapping, secondMappedAllocation, secondGpuRange, allocationData.size, osContext));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, memoryOperationsInterface->isResident(nullptr, *physicalAllocation));

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenTwoResidentMappingsOfPhysicalDeviceMemoryWhenOneIsUnmappedThenItIsReleasedFromMemoryOperationsInterface) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    auto mockMemoryOperations = new MockMemoryOperations();
    mockMemoryOperations->captureGfxAllocationsForMakeResident = true;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.reset(mockMemoryOperations);

    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    MultiGraphicsAllocation firstMapping(rootDeviceIndex);
    MultiGraphicsAllocation secondMapping(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMapping, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMapping, physicalAllocation, secondGpuRange, allocationData.size, nullptr, 0u));
    auto firstMappedAllocation = firstMapping.getGraphicsAllocation(rootDeviceIndex);
    auto secondMappedAllocation = secondMapping.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, firstMappedAllocation);
    ASSERT_NE(nullptr, secondMappedAllocation);
    EXPECT_EQ(MemoryOperationsStatus::success, mockMemoryOperations->makeResident(nullptr, std::span<GraphicsAllocation *>(&firstMappedAllocation, 1), false, true));
    EXPECT_EQ(MemoryOperationsStatus::success, mockMemoryOperations->makeResident(nullptr, std::span<GraphicsAllocation *>(&secondMappedAllocation, 1), false, true));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMapping, firstMappedAllocation, firstGpuRange, allocationData.size, osContext));
    ASSERT_EQ(1u, mockMemoryOperations->gfxAllocationsForMakeResident.size());
    EXPECT_EQ(secondMappedAllocation, mockMemoryOperations->gfxAllocationsForMakeResident[0]);

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMapping, secondMappedAllocation, secondGpuRange, allocationData.size, osContext));
    EXPECT_TRUE(mockMemoryOperations->gfxAllocationsForMakeResident.empty());

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenResidentMappingOfPhysicalDeviceMemoryWhenSecondMappingIsRepeatedlyMappedAndUnmappedThenEvictingTheFirstMappingLeavesNoResidency) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();
    auto memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get();

    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    MultiGraphicsAllocation firstMapping(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMapping, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    auto firstMappedAllocation = firstMapping.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, firstMappedAllocation);
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&firstMappedAllocation, 1), false, true));

    for (uint32_t iteration = 0; iteration < 3u; iteration++) {
        MultiGraphicsAllocation secondMapping(rootDeviceIndex);
        EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMapping, physicalAllocation, secondGpuRange, allocationData.size, nullptr, 0u));
        auto secondMappedAllocation = secondMapping.getGraphicsAllocation(rootDeviceIndex);
        ASSERT_NE(nullptr, secondMappedAllocation);
        EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&secondMappedAllocation, 1), false, true));
        EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMapping, secondMappedAllocation, secondGpuRange, allocationData.size, osContext));
        EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->isResident(nullptr, *firstMappedAllocation));
    }

    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->evict(nullptr, *firstMappedAllocation));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, memoryOperationsInterface->isResident(nullptr, *physicalAllocation));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMapping, firstMappedAllocation, firstGpuRange, allocationData.size, osContext));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappingMadeResidentTwiceAndEvictedSiblingWhenBothMappingsAreUnmappedThenSharedHandlesAreNoLongerResident) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();
    auto memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get();

    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    MultiGraphicsAllocation firstMapping(rootDeviceIndex);
    MultiGraphicsAllocation secondMapping(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMapping, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMapping, physicalAllocation, secondGpuRange, allocationData.size, nullptr, 0u));
    auto firstMappedAllocation = firstMapping.getGraphicsAllocation(rootDeviceIndex);
    auto secondMappedAllocation = secondMapping.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, firstMappedAllocation);
    ASSERT_NE(nullptr, secondMappedAllocation);

    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&firstMappedAllocation, 1), false, true));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&secondMappedAllocation, 1), false, true));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&firstMappedAllocation, 1), false, true));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->evict(nullptr, *secondMappedAllocation));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMapping, firstMappedAllocation, firstGpuRange, allocationData.size, osContext));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->isResident(nullptr, *physicalAllocation));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMapping, secondMappedAllocation, secondGpuRange, allocationData.size, osContext));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, memoryOperationsInterface->isResident(nullptr, *physicalAllocation));

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenParkedMappingMadeResidentWhenPhysicalDeviceMemoryIsReleasedThenItsHandlesAreNoLongerResident) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();
    auto memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation mapping(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mapping, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = mapping.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mapping, mappedAllocation, gpuRange, allocationData.size, osContext));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&mappedAllocation, 1), false, true));
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->makeResident(nullptr, std::span<GraphicsAllocation *>(&mappedAllocation, 1), false, true));

    MockWddmAllocation handleProbe(rootDeviceEnvironment->getGmmHelper());
    handleProbe.setHandle(physicalAllocation->getDefaultHandle(), 0u);
    EXPECT_EQ(MemoryOperationsStatus::success, memoryOperationsInterface->isResident(nullptr, handleProbe));

    memoryManager->freeGraphicsMemory(physicalAllocation);
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, memoryOperationsInterface->isResident(nullptr, handleProbe));
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappingOfPhysicalDeviceMemoryAtCanonicalUpperHalfAddressWhenUnmappingThenReservationIsNeitherFreedNorReReserved) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();
    auto gmmHelper = memoryManager->getGmmHelper(rootDeviceIndex);

    const uint64_t decanonizedGpuRange = (1ull << (gmmHelper->getAddressWidth() - 1)) + 0x100000;
    const uint64_t gpuRange = gmmHelper->canonize(decanonizedGpuRange);
    ASSERT_NE(decanonizedGpuRange, gpuRange);
    VariableBackup<bool> callBaseMapGpuVaBackup(&wddm->callBaseMapGpuVa, false);
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);

    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    const auto freeCalledBefore = wddm->freeGpuVirtualAddressResult.called;
    const auto reserveCalledBefore = wddm->reserveGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    EXPECT_EQ(gmmFreeCalledBefore, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(freeCalledBefore, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(reserveCalledBefore, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappingOfPhysicalDeviceMemoryInEvictionContainerWhenUnmappedThenItIsRemovedFromEvictionContainer) {
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);

    auto &residencyController = static_cast<OsContextWin *>(osContext)->getResidencyController();
    auto &evictionAllocations = residencyController.getEvictionAllocations();
    evictionAllocations.push_back(mappedAllocation);

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    EXPECT_EQ(evictionAllocations.end(), std::find(evictionAllocations.begin(), evictionAllocations.end(), mappedAllocation));

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappedPhysicalDeviceMemoryWhenPhysicalAllocationIsFreedFirstThenItsResourcesAreReleasedWithTheLastMapping) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();
    const auto physicalHandle = physicalAllocation->getDefaultHandle();

    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    MultiGraphicsAllocation firstMapping(rootDeviceIndex);
    MultiGraphicsAllocation secondMapping(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMapping, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMapping, physicalAllocation, secondGpuRange, allocationData.size, nullptr, 0u));
    auto firstMappedAllocation = firstMapping.getGraphicsAllocation(rootDeviceIndex);
    auto secondMappedAllocation = static_cast<WddmAllocation *>(secondMapping.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, firstMappedAllocation);
    ASSERT_NE(nullptr, secondMappedAllocation);

    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    memoryManager->freeGraphicsMemory(physicalAllocation);
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMapping, firstMappedAllocation, firstGpuRange, allocationData.size, osContext));
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);
    EXPECT_NE(nullptr, secondMappedAllocation->getDefaultGmm());
    EXPECT_EQ(physicalHandle, secondMappedAllocation->getDefaultHandle());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMapping, secondMappedAllocation, secondGpuRange, allocationData.size, osContext));
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
}

class NtHandleRecordingWddmMemoryManager : public MockWddmMemoryManager {
  public:
    using MockWddmMemoryManager::MockWddmMemoryManager;

    NTSTATUS createInternalNTHandle(D3DKMT_HANDLE *resourceHandle, HANDLE *ntHandle, uint32_t rootDeviceIndex) override {
        exportedResourceHandles.push_back(*resourceHandle);
        *ntHandle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(++lastCreatedNtHandle));
        return STATUS_SUCCESS;
    }

    void closeInternalHandle(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation) override {
        closedHandles.push_back(handle);
        MockWddmMemoryManager::closeInternalHandle(handle, handleId, graphicsAllocation);
    }

    std::vector<uint64_t> closedHandles;
    std::vector<D3DKMT_HANDLE> exportedResourceHandles;
    uint64_t lastCreatedNtHandle = 0x1000u;
};

TEST_F(WddmMemoryManagerSimpleTest, GivenTwoMappingsOfPhysicalDeviceMemoryWhenCreatingInternalHandlesThenEachMappingOwnsItsHandleToThePhysicalResource) {
    auto recordingMemoryManager = new NtHandleRecordingWddmMemoryManager(false, false, executionEnvironment);
    memoryManager.reset(recordingMemoryManager);
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = firstGpuRange + allocationData.size;
    MultiGraphicsAllocation firstMultiGraphicsAllocation(rootDeviceIndex);
    MultiGraphicsAllocation secondMultiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMultiGraphicsAllocation, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMultiGraphicsAllocation, physicalAllocation, secondGpuRange, allocationData.size, nullptr, 0u));
    auto firstMapping = firstMultiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    auto secondMapping = secondMultiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, firstMapping);
    ASSERT_NE(nullptr, secondMapping);

    uint64_t physicalHandleBefore = 0u;
    physicalAllocation->peekInternalHandle(memoryManager.get(), physicalHandleBefore, nullptr);

    uint64_t firstHandle = 0u;
    uint64_t secondHandle = 0u;
    EXPECT_EQ(0, firstMapping->createInternalHandle(memoryManager.get(), 0u, firstHandle, nullptr));
    EXPECT_EQ(0, secondMapping->createInternalHandle(memoryManager.get(), 0u, secondHandle, nullptr));
    EXPECT_NE(0u, firstHandle);
    EXPECT_NE(0u, secondHandle);
    EXPECT_NE(firstHandle, secondHandle);
    EXPECT_NE(physicalHandleBefore, firstHandle);
    EXPECT_NE(physicalHandleBefore, secondHandle);
    ASSERT_EQ(2u, recordingMemoryManager->exportedResourceHandles.size());
    EXPECT_EQ(physicalAllocation->getResourceHandle(), recordingMemoryManager->exportedResourceHandles[0]);
    EXPECT_EQ(physicalAllocation->getResourceHandle(), recordingMemoryManager->exportedResourceHandles[1]);

    memoryManager->closeInternalHandle(firstHandle, 0u, firstMapping);

    uint64_t secondHandleAfterClose = 0u;
    EXPECT_EQ(0, secondMapping->createInternalHandle(memoryManager.get(), 0u, secondHandleAfterClose, nullptr));
    EXPECT_EQ(secondHandle, secondHandleAfterClose);
    uint64_t physicalHandleAfter = 0u;
    physicalAllocation->peekInternalHandle(memoryManager.get(), physicalHandleAfter, nullptr);
    EXPECT_EQ(physicalHandleBefore, physicalHandleAfter);
    EXPECT_EQ(2u, recordingMemoryManager->exportedResourceHandles.size());

    uint64_t firstHandleAfterClose = 0u;
    EXPECT_EQ(0, firstMapping->createInternalHandle(memoryManager.get(), 0u, firstHandleAfterClose, nullptr));
    EXPECT_NE(0u, firstHandleAfterClose);
    EXPECT_EQ(3u, recordingMemoryManager->exportedResourceHandles.size());

    memoryManager->closeInternalHandle(firstHandleAfterClose, 0u, firstMapping);
    memoryManager->closeInternalHandle(secondHandle, 0u, secondMapping);
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMultiGraphicsAllocation, firstMapping, firstGpuRange, allocationData.size, osContext));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMultiGraphicsAllocation, secondMapping, secondGpuRange, allocationData.size, osContext));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappingOfPhysicalDeviceMemoryWhenItsPeekedHandleIsClosedThenPhysicalHandleIsKeptAndHandleLeftOpenIsClosedOnUnmap) {
    auto recordingMemoryManager = new NtHandleRecordingWddmMemoryManager(false, false, executionEnvironment);
    memoryManager.reset(recordingMemoryManager);
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);

    uint64_t physicalHandleBefore = 0u;
    physicalAllocation->peekInternalHandle(memoryManager.get(), physicalHandleBefore, nullptr);

    uint64_t peekedHandle = 0u;
    EXPECT_EQ(0, mappedAllocation->peekInternalHandle(memoryManager.get(), peekedHandle, nullptr));
    EXPECT_NE(0u, peekedHandle);
    EXPECT_NE(physicalHandleBefore, peekedHandle);
    ASSERT_EQ(1u, recordingMemoryManager->exportedResourceHandles.size());
    EXPECT_EQ(physicalAllocation->getResourceHandle(), recordingMemoryManager->exportedResourceHandles[0]);

    memoryManager->closeInternalHandle(peekedHandle, 0u, mappedAllocation);
    uint64_t physicalHandleAfter = 0u;
    physicalAllocation->peekInternalHandle(memoryManager.get(), physicalHandleAfter, nullptr);
    EXPECT_EQ(physicalHandleBefore, physicalHandleAfter);

    uint64_t handleLeftOpen = 0u;
    EXPECT_EQ(0, mappedAllocation->peekInternalHandle(memoryManager.get(), handleLeftOpen, nullptr));
    EXPECT_EQ(2u, recordingMemoryManager->exportedResourceHandles.size());

    recordingMemoryManager->closedHandles.clear();
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    ASSERT_EQ(1u, recordingMemoryManager->closedHandles.size());
    EXPECT_EQ(handleLeftOpen, recordingMemoryManager->closedHandles[0]);
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappingOfPhysicalDeviceMemoryWhenUnmappingThenCallerReservationIsNeitherFreedNorReReserved) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);

    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    const auto freeCalledBefore = wddm->freeGpuVirtualAddressResult.called;
    const auto reserveCalledBefore = wddm->reserveGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    EXPECT_EQ(gmmFreeCalledBefore, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(freeCalledBefore, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(reserveCalledBefore, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenUnmappedMappingOfPhysicalDeviceMemoryWhenSameRangeIsMappedAgainThenMappingAllocationIsReusedWithSharedHandles) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = static_cast<WddmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));

    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    EXPECT_EQ(mappedAllocation, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(gpuRange, mappedAllocation->getGpuAddress());
    EXPECT_TRUE(mappedAllocation->isSharedPhysicalMemoryMapping());
    ASSERT_EQ(physicalAllocation->getNumGmms(), mappedAllocation->getNumGmms());
    for (uint32_t handleId = 0; handleId < physicalAllocation->getNumGmms(); handleId++) {
        EXPECT_EQ(physicalAllocation->getHandle(handleId), mappedAllocation->getHandle(handleId));
    }
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenUnmappedMappingOfPhysicalDeviceMemoryWhenAnotherRangeWithAnotherSizeIsMappedThenParkedMappingIsReusedThere) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x400000;
    const size_t secondSize = MemoryConstants::pageSize64k;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, firstGpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = static_cast<WddmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, firstGpuRange, allocationData.size, osContext));

    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, secondGpuRange, secondSize, nullptr, 0u));
    EXPECT_EQ(mappedAllocation, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(secondGpuRange, mappedAllocation->getGpuAddress());
    EXPECT_EQ(secondSize, mappedAllocation->getUnderlyingBufferSize());
    EXPECT_EQ(secondGpuRange, castToUint64(mappedAllocation->getReservedAddressPtr()));
    EXPECT_EQ(secondSize, mappedAllocation->getReservedAddressSize());
    EXPECT_TRUE(physicalAllocation->getPhysicalMappingsInfo().parkedMappings.empty());
    EXPECT_EQ(1u, physicalAllocation->getPhysicalMappingsInfo().liveMappingsCount);
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, secondGpuRange, secondSize, osContext));
    ASSERT_EQ(1u, physicalAllocation->getPhysicalMappingsInfo().parkedMappings.size());
    EXPECT_EQ(secondGpuRange, physicalAllocation->getPhysicalMappingsInfo().parkedMappings[0].gpuRange);
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenUnmappedMappingOfPhysicalDeviceMemoryWhenMappingSameRangeAgainFailsThenMappingStaysParkedWithSharedHandlesKept) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = static_cast<WddmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));

    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;
    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);
    EXPECT_EQ(0u, physicalAllocation->getPhysicalMappingsInfo().liveMappingsCount);
    ASSERT_EQ(1u, physicalAllocation->getPhysicalMappingsInfo().parkedMappings.size());
    EXPECT_EQ(mappedAllocation, physicalAllocation->getPhysicalMappingsInfo().parkedMappings[0].mappedAllocation);
    for (uint32_t handleId = 0; handleId < physicalAllocation->getNumGmms(); handleId++) {
        EXPECT_EQ(physicalAllocation->getHandle(handleId), mappedAllocation->getHandle(handleId));
    }

    wddm->callBaseMapGpuVa = true;
    wddm->mapGpuVaStatus = true;
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    EXPECT_EQ(mappedAllocation, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMappingOfPhysicalDeviceMemoryWhenUpdatingItsAccessThenTheSameMappingIsMappedAgainAtItsAddressWithNewFlags) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);

    MemoryFlags readOnlyFlags{};
    readOnlyFlags.readOnly = true;
    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    const auto freeCalledBefore = wddm->freeGpuVirtualAddressResult.called;
    const auto reserveCalledBefore = wddm->reserveGpuVirtualAddressResult.called;
    const auto mapCalledBefore = wddm->mapGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->updatePhysicalDeviceMemoryMappingAccess(*mappedAllocation, gpuRange, &readOnlyFlags, 0u));

    EXPECT_EQ(gmmFreeCalledBefore, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(freeCalledBefore, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(reserveCalledBefore, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(mapCalledBefore + mappedAllocation->getNumGmms(), wddm->mapGpuVirtualAddressResult.called);
    EXPECT_EQ(mappedAllocation, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(gpuRange, mappedAllocation->getGpuAddress());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenMapFailureWhenUpdatingAccessOfMappingOfPhysicalDeviceMemoryThenFalseIsReturnedAndSharedHandlesAreKept) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = static_cast<WddmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);

    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;
    MemoryFlags readOnlyFlags{};
    readOnlyFlags.readOnly = true;
    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    EXPECT_FALSE(memoryManager->updatePhysicalDeviceMemoryMappingAccess(*mappedAllocation, gpuRange, &readOnlyFlags, 0u));
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);
    EXPECT_TRUE(mappedAllocation->isMappedPhysicalMemoryReservation());
    EXPECT_EQ(gpuRange, mappedAllocation->getGpuAddress());

    wddm->callBaseMapGpuVa = true;
    wddm->mapGpuVaStatus = true;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenReservingWouldFailWhenUpdatingAccessOfMappingOfPhysicalDeviceMemoryThenMappingIsUpdatedWithoutReserving) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData;
    allocationData.size = 2ULL * MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);
    const auto rootDeviceIndex = physicalAllocation->getRootDeviceIndex();

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, allocationData.size, nullptr, 0u));
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);

    wddm->failReserveGpuVirtualAddress = true;
    MemoryFlags readOnlyFlags{};
    readOnlyFlags.readOnly = true;
    const auto reserveCalledBefore = wddm->reserveGpuVirtualAddressResult.called;
    const auto mapCalledBefore = wddm->mapGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->updatePhysicalDeviceMemoryMappingAccess(*mappedAllocation, gpuRange, &readOnlyFlags, 0u));
    EXPECT_EQ(reserveCalledBefore, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(mapCalledBefore + mappedAllocation->getNumGmms(), wddm->mapGpuVirtualAddressResult.called);

    wddm->failReserveGpuVirtualAddress = false;
    memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocationData.size, osContext);
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, GivenPhysicalHostMemoryAndVirtualMemoryThenMapSucceeds) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    auto requestedGpuAddress = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    uint64_t gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(requestedGpuAddress);
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, false));
    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, allocationData.size, false));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenCreatePhysicalAllocationFailureWhenAllocatingPhysicalHostMemoryThenNullptrIsReturned) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    wddm->failCreateAllocation = true;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryAndGpuRangeAboveHeapLimitWhenMapThenMapFails) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    auto gfxPartition = memoryManager->getGfxPartition(0);
    auto heapLimit = std::max(wddm->getGfxPartition().Standard64KB.Limit, gfxPartition->getHeapLimit(HeapIndex::heapSvm));
    auto outOfRangeGpuAddress = heapLimit + MemoryConstants::pageSize64k;
    auto gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(outOfRangeGpuAddress);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, true));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryAndGpuRangeBelowHeapMinimumWhenMapThenMapFails) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    auto heapBase = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB);
    if (heapBase <= MemoryConstants::pageSize64k) {
        GTEST_SKIP();
    }
    auto outOfRangeGpuAddress = heapBase - MemoryConstants::pageSize64k;
    auto gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(outOfRangeGpuAddress);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    auto heapStandard64KBBase = memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapStandard64KB);
    auto heapStandard64KBSize = memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard64KB) - heapStandard64KBBase + 1;
    auto gfxPartition = new MockGfxPartition();
    gfxPartition->initHeap(HeapIndex::heapStandard64KB, heapStandard64KBBase, heapStandard64KBSize, MemoryConstants::pageSize64k);
    gfxPartition->callBaseGetHeapIndexAndPageSizeBasedOnAddress = false;
    gfxPartition->getHeapIndexAndPageSizeBasedOnAddressReturnTrue = false;
    memoryManager->gfxPartitions[0].reset(gfxPartition);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, true));
    EXPECT_EQ(1u, gfxPartition->getHeapIndexAndPageSizeBasedOnAddressCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryAndGpuRangeInsideHeapWhenMapThenBaseAddressMatchesRequestedAddress) {
    if (is32bit) {
        GTEST_SKIP();
    }

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    auto heapBase = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB);
    auto heapLimit = memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard64KB);
    if (heapLimit <= heapBase || (heapLimit - heapBase) < MemoryConstants::pageSize64k) {
        GTEST_SKIP();
    }

    auto inRangeGpuAddress = heapBase + MemoryConstants::pageSize64k;
    auto gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(inRangeGpuAddress);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, false));

    auto mapGpuVaArg = getLastCallMapGpuVaArg();
    ASSERT_NE(nullptr, mapGpuVaArg);
    EXPECT_EQ(inRangeGpuAddress, mapGpuVaArg->BaseAddress);
    EXPECT_NE(0u, mapGpuVaArg->BaseAddress);

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, allocationData.size, false));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryAndGpuRangeInSvmHeapWhenMapAndUnmapThenSvmHeapBoundsAreUsedAndGpuVaIsNeitherFreedNorReserved) {
    auto gfxPartition = memoryManager->getGfxPartition(0);
    auto svmHeapBase = gfxPartition->getHeapMinimalAddress(HeapIndex::heapSvm);
    auto svmHeapLimit = gfxPartition->getHeapLimit(HeapIndex::heapSvm);
    auto svmGpuAddress = svmHeapBase + MemoryConstants::pageSize2M;

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    auto gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(svmGpuAddress);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, true));

    auto mapGpuVaArg = getLastCallMapGpuVaArg();
    ASSERT_NE(nullptr, mapGpuVaArg);
    EXPECT_EQ(svmGpuAddress, mapGpuVaArg->BaseAddress);
    EXPECT_EQ(svmHeapBase, mapGpuVaArg->MinimumAddress);
    EXPECT_EQ(svmHeapLimit, mapGpuVaArg->MaximumAddress);
    ASSERT_NE(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));
    EXPECT_EQ(gpuRange, multiGraphicsAllocations.getGraphicsAllocation(0)->getGpuAddress());

    auto gmmClientContext = reinterpret_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    auto gmmFreeCallsBeforeUnmap = gmmClientContext->freeGpuVirtualAddressCalled;
    auto freeCallsBeforeUnmap = wddm->freeGpuVirtualAddressResult.called;
    auto reserveCallsBeforeUnmap = wddm->reserveGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, allocationData.size, true));
    EXPECT_EQ(gmmFreeCallsBeforeUnmap, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(freeCallsBeforeUnmap, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(reserveCallsBeforeUnmap, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMappedPhysicalHostMemoryWhenPhysicalAllocationIsFreedFirstThenItIsReleasedWithTheLastMapping) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    const auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    const auto heapBase = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB);
    const uint64_t firstGpuRange = gmmHelper->canonize(heapBase + MemoryConstants::pageSize64k);
    const uint64_t secondGpuRange = gmmHelper->canonize(heapBase + 2 * MemoryConstants::pageSize64k);

    MemoryManager::AllocationStatus status;
    auto physicalAllocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation firstMapping{1};
    MultiGraphicsAllocation secondMapping{1};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, firstMapping, physicalAllocation, firstGpuRange, allocationData.size, 0u, false));
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, secondMapping, physicalAllocation, secondGpuRange, allocationData.size, 0u, false));

    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    memoryManager->freeGraphicsMemory(physicalAllocation);
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(firstMapping, firstMapping.getGraphicsAllocation(0), firstGpuRange, allocationData.size, false));
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(secondMapping, secondMapping.getGraphicsAllocation(0), secondGpuRange, allocationData.size, false));
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMappingOfPhysicalHostMemoryInEvictionContainerWhenUnmappedThenItIsRemovedFromEvictionContainer) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    const auto requestedGpuAddress = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    const uint64_t gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(requestedGpuAddress);

    MemoryManager::AllocationStatus status;
    std::unique_ptr<GraphicsAllocation, std::function<void(GraphicsAllocation *)>> physicalAllocation(
        memoryManager->allocatePhysicalHostMemory(allocationData, status),
        [this](GraphicsAllocation *allocation) { memoryManager->freeGraphicsMemory(allocation); });
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, physicalAllocation.get(), gpuRange, allocationData.size, 0u, false));
    auto mappedAllocation = multiGraphicsAllocations.getGraphicsAllocation(0);
    ASSERT_NE(nullptr, mappedAllocation);

    auto &evictionAllocations = static_cast<OsContextWin *>(osContext)->getResidencyController().getEvictionAllocations();
    evictionAllocations.push_back(mappedAllocation);

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, mappedAllocation, gpuRange, allocationData.size, false));
    EXPECT_EQ(evictionAllocations.end(), std::find(evictionAllocations.begin(), evictionAllocations.end(), mappedAllocation));
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryFromRootDevice0MappedOnRootDevice1WhenUnmapThenGpuVaIsFreedThroughGmmClientContextOfRootDevice1) {
    constexpr uint32_t mappingRootDeviceIndex = 1u;
    auto mappingRootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[mappingRootDeviceIndex].get();
    auto mappingWddm = static_cast<WddmMock *>(mappingRootDeviceEnvironment->osInterface->getDriverModel()->as<Wddm>());
    auto gfxPartition = memoryManager->getGfxPartition(mappingRootDeviceIndex);
    auto requestedGpuAddress = gfxPartition->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.rootDeviceIndex = 0u;

    auto gpuRange = mappingRootDeviceEnvironment->getGmmHelper()->canonize(requestedGpuAddress);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(mappingRootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocations{mappingRootDeviceIndex};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, false));

    auto physicalGmmClientContext = reinterpret_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    auto mappingGmmClientContext = reinterpret_cast<MockGmmClientContextBase *>(mappingRootDeviceEnvironment->getGmmHelper()->getClientContext());
    ASSERT_NE(physicalGmmClientContext, mappingGmmClientContext);
    auto physicalGmmFreeCallsBeforeUnmap = physicalGmmClientContext->freeGpuVirtualAddressCalled;
    auto mappingGmmFreeCallsBeforeUnmap = mappingGmmClientContext->freeGpuVirtualAddressCalled;
    auto mappingFreeCallsBeforeUnmap = mappingWddm->freeGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, multiGraphicsAllocations.getGraphicsAllocation(mappingRootDeviceIndex), gpuRange, allocationData.size, false));
    EXPECT_EQ(mappingFreeCallsBeforeUnmap, mappingWddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(physicalGmmFreeCallsBeforeUnmap, physicalGmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(mappingGmmFreeCallsBeforeUnmap + 1, mappingGmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(requestedGpuAddress, mappingGmmClientContext->freeGpuVirtualAddressBaseAddressPassed);
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(mappingRootDeviceIndex));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenNonSvmReservationInSvmHeapWhenUnmapPhysicalHostMemoryThenGpuVaIsFreedAndPlaceholderIsReservedWithinSvmHeap) {
    auto gfxPartition = memoryManager->getGfxPartition(0);
    auto svmHeapBase = gfxPartition->getHeapMinimalAddress(HeapIndex::heapSvm);
    auto svmHeapLimit = gfxPartition->getHeapLimit(HeapIndex::heapSvm);
    auto svmGpuAddress = svmHeapBase + MemoryConstants::pageSize2M;

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    auto gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(svmGpuAddress);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, false));

    auto gmmClientContext = reinterpret_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    auto gmmFreeCallsBeforeUnmap = gmmClientContext->freeGpuVirtualAddressCalled;
    auto freeCallsBeforeUnmap = wddm->freeGpuVirtualAddressResult.called;
    auto reserveCallsBeforeUnmap = wddm->reserveGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, allocationData.size, false));
    EXPECT_EQ(gmmFreeCallsBeforeUnmap + 1, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(freeCallsBeforeUnmap, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(reserveCallsBeforeUnmap + 1, wddm->reserveGpuVirtualAddressResult.called);

    auto reserveGpuVaArg = getLastCallReserveGpuVaArg();
    ASSERT_NE(nullptr, reserveGpuVaArg);
    EXPECT_EQ(svmGpuAddress, reserveGpuVaArg->BaseAddress);
    EXPECT_EQ(svmHeapBase, reserveGpuVaArg->MinimumAddress);
    EXPECT_EQ(svmHeapLimit, reserveGpuVaArg->MaximumAddress);
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryAndGpuRangeInStandardHeapWhenMapAndUnmapThenStandardHeapBoundsAreUsed) {
    auto gfxPartition = memoryManager->getGfxPartition(0);
    auto standardHeapBase = gfxPartition->getHeapMinimalAddress(HeapIndex::heapStandard);
    auto standardHeapLimit = gfxPartition->getHeapLimit(HeapIndex::heapStandard);
    auto standardGpuAddress = standardHeapBase + MemoryConstants::pageSize64k;

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    auto gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(standardGpuAddress);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, false));

    auto mapGpuVaArg = getLastCallMapGpuVaArg();
    ASSERT_NE(nullptr, mapGpuVaArg);
    EXPECT_EQ(standardGpuAddress, mapGpuVaArg->BaseAddress);
    EXPECT_EQ(standardHeapBase, mapGpuVaArg->MinimumAddress);
    EXPECT_EQ(standardHeapLimit, mapGpuVaArg->MaximumAddress);

    auto reserveCallsBeforeUnmap = wddm->reserveGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, allocationData.size, false));
    EXPECT_EQ(reserveCallsBeforeUnmap + 1, wddm->reserveGpuVirtualAddressResult.called);

    auto reserveGpuVaArg = getLastCallReserveGpuVaArg();
    ASSERT_NE(nullptr, reserveGpuVaArg);
    EXPECT_EQ(standardGpuAddress, reserveGpuVaArg->BaseAddress);
    EXPECT_EQ(standardHeapBase, reserveGpuVaArg->MinimumAddress);
    EXPECT_EQ(standardHeapLimit, reserveGpuVaArg->MaximumAddress);
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenSvmReservationInStandard64KBHeapWhenUnmapPhysicalHostMemoryThenGpuVaIsNeitherFreedNorReserved) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    auto requestedGpuAddress = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    uint64_t gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(requestedGpuAddress);
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, true));

    auto gmmClientContext = reinterpret_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    auto gmmFreeCallsBeforeUnmap = gmmClientContext->freeGpuVirtualAddressCalled;
    auto freeCallsBeforeUnmap = wddm->freeGpuVirtualAddressResult.called;
    auto reserveCallsBeforeUnmap = wddm->reserveGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, allocationData.size, true));
    EXPECT_EQ(gmmFreeCallsBeforeUnmap, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(freeCallsBeforeUnmap, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(reserveCallsBeforeUnmap, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));

    memoryManager->freeGraphicsMemory(allocation);
}

using MapGpuVirtualAddressFunc = NTSTATUS(APIENTRY *)(D3DDDI_MAPGPUVIRTUALADDRESS *);
MapGpuVirtualAddressFunc originalMapGpuVirtualAddressForHostMap = nullptr;

NTSTATUS __stdcall mapGpuVirtualAddressAtShiftedAddressMock(D3DDDI_MAPGPUVIRTUALADDRESS *mapGpuVa) {
    auto status = originalMapGpuVirtualAddressForHostMap(mapGpuVa);
    mapGpuVa->VirtualAddress += MemoryConstants::pageSize64k;
    return status;
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryMappedAtDifferentAddressThanRequestedWhenMapThenAbortIsCalled) {
    if (is32bit) {
        GTEST_SKIP();
    }

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;

    auto heapBase = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB);
    auto heapLimit = memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard64KB);
    if (heapLimit <= heapBase || (heapLimit - heapBase) < 2 * MemoryConstants::pageSize64k) {
        GTEST_SKIP();
    }

    auto gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(heapBase + MemoryConstants::pageSize64k);

    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);

    auto &mapGpuVirtualAddressFunc = wddm->getGdi()->mapGpuVirtualAddress.mFunc;
    VariableBackup<MapGpuVirtualAddressFunc> originalBackup(&originalMapGpuVirtualAddressForHostMap, mapGpuVirtualAddressFunc);
    VariableBackup<MapGpuVirtualAddressFunc> gdiBackup(&mapGpuVirtualAddressFunc, &mapGpuVirtualAddressAtShiftedAddressMock);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_THROW(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, true), std::exception);

    memoryManager->freeGraphicsMemory(allocation);
}

constexpr D3DKMT_HANDLE peerPagingQueueHandleForHostMap = 0x300;
D3DDDI_MAPGPUVIRTUALADDRESS primaryMapCallForHostMap = {};
std::vector<D3DDDI_MAPGPUVIRTUALADDRESS> peerMapCallsForHostMap;
bool failPeerMapForHostMap = false;

NTSTATUS __stdcall mapGpuVirtualAddressWithPeerPagingQueueMock(D3DDDI_MAPGPUVIRTUALADDRESS *mapGpuVa) {
    if (mapGpuVa->hPagingQueue != peerPagingQueueHandleForHostMap) {
        primaryMapCallForHostMap = *mapGpuVa;
        return originalMapGpuVirtualAddressForHostMap(mapGpuVa);
    }
    peerMapCallsForHostMap.push_back(*mapGpuVa);
    if (failPeerMapForHostMap) {
        return STATUS_UNSUCCESSFUL;
    }
    mapGpuVa->VirtualAddress = mapGpuVa->BaseAddress;
    return STATUS_SUCCESS;
}

struct WddmMemoryManagerPeerPagingQueueHostMapTest : public WddmMemoryManagerSimpleTest {
    void SetUp() override {
        WddmMemoryManagerSimpleTest::SetUp();
        primaryMapCallForHostMap = {};
    }

    void TearDown() override {
        peerMapCallsForHostMap = decltype(peerMapCallsForHostMap){};
        WddmMemoryManagerSimpleTest::TearDown();
    }

    bool mapPhysicalHostMemory(GraphicsAllocation *&allocation, MultiGraphicsAllocation &multiGraphicsAllocations, uint64_t &gpuRange) {
        return mapPhysicalHostMemory(allocation, multiGraphicsAllocations, gpuRange, 0u);
    }

    bool mapPhysicalHostMemory(GraphicsAllocation *&allocation, MultiGraphicsAllocation &multiGraphicsAllocations, uint64_t &gpuRange, uint32_t physicalRootDeviceIndex) {
        return mapPhysicalHostMemory(allocation, multiGraphicsAllocations, gpuRange, physicalRootDeviceIndex, false);
    }

    bool mapPhysicalHostMemory(GraphicsAllocation *&allocation, MultiGraphicsAllocation &multiGraphicsAllocations, uint64_t &gpuRange, uint32_t physicalRootDeviceIndex, bool isSvmReservation) {
        AllocationData allocationData;
        allocationData.allFlags = 0;
        allocationData.rootDeviceIndex = physicalRootDeviceIndex;
        allocationData.size = MemoryConstants::pageSize64k;
        allocationData.flags.allocateMemory = true;
        allocationData.flags.useSystemMemory = true;
        allocationData.flags.isUSMHostAllocation = true;

        auto gfxPartition = memoryManager->getGfxPartition(0);
        auto gpuAddress = isSvmReservation ? gfxPartition->getHeapMinimalAddress(HeapIndex::heapSvm) + MemoryConstants::pageSize2M
                                           : gfxPartition->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
        gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(gpuAddress);

        MemoryManager::AllocationStatus status;
        allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
        EXPECT_NE(nullptr, allocation);

        auto &mapGpuVirtualAddressFunc = wddm->getGdi()->mapGpuVirtualAddress.mFunc;
        VariableBackup<MapGpuVirtualAddressFunc> originalBackup(&originalMapGpuVirtualAddressForHostMap, mapGpuVirtualAddressFunc);
        VariableBackup<MapGpuVirtualAddressFunc> gdiBackup(&mapGpuVirtualAddressFunc, &mapGpuVirtualAddressWithPeerPagingQueueMock);

        wddm->peerPagingQueues = decltype(wddm->peerPagingQueues)(1);
        wddm->peerPagingQueues[0].handle = peerPagingQueueHandleForHostMap;

        for (uint32_t rootDeviceIndex = 0u; rootDeviceIndex < 2u; rootDeviceIndex++) {
            clientContextMapCallsBeforeMap[rootDeviceIndex] = getMockGmmClientContext(rootDeviceIndex)->mapGpuVirtualAddressCalled;
        }

        RootDeviceIndicesContainer rootDeviceIndices;
        rootDeviceIndices.pushUnique(0);
        auto mapped = memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, isSvmReservation);
        wddm->peerPagingQueues = decltype(wddm->peerPagingQueues){};
        return mapped;
    }

    uint32_t clientContextMapCallsBeforeMap[2] = {};
};

TEST_F(WddmMemoryManagerPeerPagingQueueHostMapTest, givenPhysicalHostMemoryOfOtherRootDeviceWhenMappingOnPeerThenClientContextOfTargetRootDeviceIsUsed) {
    GraphicsAllocation *allocation = nullptr;
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    uint64_t gpuRange = 0u;
    EXPECT_TRUE(mapPhysicalHostMemory(allocation, multiGraphicsAllocations, gpuRange, 1u));

    EXPECT_EQ(1u, peerMapCallsForHostMap.size());
    EXPECT_EQ(clientContextMapCallsBeforeMap[0] + 2u, getMockGmmClientContext(0u)->mapGpuVirtualAddressCalled);
    EXPECT_EQ(clientContextMapCallsBeforeMap[1], getMockGmmClientContext(1u)->mapGpuVirtualAddressCalled);

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, MemoryConstants::pageSize64k, false));
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerPeerPagingQueueHostMapTest, givenPeerPagingQueueWhenMappingPhysicalHostMemoryThenRangeIsMappedOnPeerAtSameAddress) {
    GraphicsAllocation *allocation = nullptr;
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    uint64_t gpuRange = 0u;
    EXPECT_TRUE(mapPhysicalHostMemory(allocation, multiGraphicsAllocations, gpuRange));

    ASSERT_EQ(1u, peerMapCallsForHostMap.size());
    EXPECT_EQ(rootDeviceEnvironment->getGmmHelper()->decanonize(gpuRange), peerMapCallsForHostMap[0].BaseAddress);
    EXPECT_EQ(primaryMapCallForHostMap.SizeInPages, peerMapCallsForHostMap[0].SizeInPages);
    EXPECT_EQ(primaryMapCallForHostMap.hAllocation, peerMapCallsForHostMap[0].hAllocation);

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, MemoryConstants::pageSize64k, false));
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerPeerPagingQueueHostMapTest, givenPeerPagingQueueWhenMappingOnPeerFailsThenMappingIsFreedAndMapFails) {
    VariableBackup<bool> failPeerMapBackup(&failPeerMapForHostMap, true);
    auto freeGpuVirtualAddressCalledBefore = wddm->freeGpuVirtualAddressResult.called;
    auto gmmFreeGpuVirtualAddressCalledBefore = getMockGmmClientContext(0u)->freeGpuVirtualAddressCalled;
    auto reserveGpuVirtualAddressCalledBefore = wddm->reserveGpuVirtualAddressResult.called;

    GraphicsAllocation *allocation = nullptr;
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    uint64_t gpuRange = 0u;
    EXPECT_FALSE(mapPhysicalHostMemory(allocation, multiGraphicsAllocations, gpuRange));

    EXPECT_EQ(1u, peerMapCallsForHostMap.size());
    EXPECT_EQ(freeGpuVirtualAddressCalledBefore, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(gmmFreeGpuVirtualAddressCalledBefore + 1u, getMockGmmClientContext(0u)->freeGpuVirtualAddressCalled);
    EXPECT_TRUE(getMockGmmClientContext(0u)->freeGpuVirtualAddressExplicitFreeRequiredPassed);
    EXPECT_EQ(reserveGpuVirtualAddressCalledBefore + 1u, wddm->reserveGpuVirtualAddressResult.called);
    auto reserveArg = getLastCallReserveGpuVaArg();
    ASSERT_NE(nullptr, reserveArg);
    EXPECT_EQ(rootDeviceEnvironment->getGmmHelper()->decanonize(gpuRange), reserveArg->BaseAddress);
    EXPECT_EQ(MemoryConstants::pageSize64k, reserveArg->Size);
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));
    EXPECT_EQ(0u, allocation->getPhysicalMappingsInfo().liveMappingsCount);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerPeerPagingQueueHostMapTest, givenPeerPagingQueueAndSvmReservationWhenMappingOnPeerFailsThenGpuVirtualAddressIsNeitherFreedNorReserved) {
    VariableBackup<bool> failPeerMapBackup(&failPeerMapForHostMap, true);
    auto freeGpuVirtualAddressCalledBefore = wddm->freeGpuVirtualAddressResult.called;
    auto gmmFreeGpuVirtualAddressCalledBefore = getMockGmmClientContext(0u)->freeGpuVirtualAddressCalled;
    auto reserveGpuVirtualAddressCalledBefore = wddm->reserveGpuVirtualAddressResult.called;

    GraphicsAllocation *allocation = nullptr;
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    uint64_t gpuRange = 0u;
    EXPECT_FALSE(mapPhysicalHostMemory(allocation, multiGraphicsAllocations, gpuRange, 0u, true));

    EXPECT_EQ(1u, peerMapCallsForHostMap.size());
    EXPECT_EQ(freeGpuVirtualAddressCalledBefore, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(gmmFreeGpuVirtualAddressCalledBefore, getMockGmmClientContext(0u)->freeGpuVirtualAddressCalled);
    EXPECT_EQ(reserveGpuVirtualAddressCalledBefore, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));
    EXPECT_EQ(0u, allocation->getPhysicalMappingsInfo().liveMappingsCount);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenHostPtrFragmentMappedAtDifferentGpuVaThanHostPtrWhenMappingThenAbortIsCalled) {
    auto &mapGpuVirtualAddressFunc = wddm->getGdi()->mapGpuVirtualAddress.mFunc;
    VariableBackup<MapGpuVirtualAddressFunc> originalBackup(&originalMapGpuVirtualAddressForHostMap, mapGpuVirtualAddressFunc);
    VariableBackup<MapGpuVirtualAddressFunc> gdiBackup(&mapGpuVirtualAddressFunc, &mapGpuVirtualAddressAtShiftedAddressMock);

    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), nullptr, MemoryConstants::pageSize, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, GmmRequirements{});
    OsHandleWin osHandle;
    osHandle.gmm = gmm.get();
    osHandle.handle = ALLOCATION_HANDLE;
    AllocationStorageData allocationStorageData;
    allocationStorageData.cpuPtr = reinterpret_cast<void *>(MemoryConstants::pageSize64k);
    allocationStorageData.osHandleStorage = &osHandle;

    EXPECT_THROW(wddm->mapGpuVirtualAddress(&allocationStorageData), std::exception);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryAndVirtualMemoryWhenUnmapReserveFailsThenUnmapFails) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    auto requestedGpuAddress = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    uint64_t gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(requestedGpuAddress);
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, false));

    wddm->failReserveGpuVirtualAddress = true;
    EXPECT_FALSE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, allocation, gpuRange, allocationData.size, false));
    wddm->failReserveGpuVirtualAddress = false;

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalHostMemoryAndVirtualMemoryWhenUnmapFreeFailsThenUnmapFails) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    auto requestedGpuAddress = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    uint64_t gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(requestedGpuAddress);
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, false));

    auto gmmClientContext = reinterpret_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    VariableBackup<uint64_t> gmmFreeStatusBackup(&gmmClientContext->freeGpuVirtualAddressStatusToReturn, static_cast<uint64_t>(STATUS_UNSUCCESSFUL));
    EXPECT_FALSE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocations, multiGraphicsAllocations.getGraphicsAllocation(0), gpuRange, allocationData.size, false));
    EXPECT_EQ(1u, wddm->reserveGpuVirtualAddressResult.called);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenZeroFenceValueOnSingleEngineRegisteredWhenHandleFenceCompletionIsCalledThenDoNotWaitOnCpu) {
    ASSERT_EQ(1u, memoryManager->getRegisteredEngines(0).size());

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties({0, 32, AllocationType::buffer, mockDeviceBitfield}));
    allocation->getResidencyData().updateCompletionData(0u, 0u);

    memoryManager->handleFenceCompletion(allocation);
    EXPECT_EQ(0u, wddm->waitFromCpuResult.called);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenNonZeroFenceValueOnSingleEngineRegisteredWhenHandleFenceCompletionIsCalledThenWaitOnCpuOnce) {
    ASSERT_EQ(1u, memoryManager->getRegisteredEngines(0).size());

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties({0, 32, AllocationType::buffer, mockDeviceBitfield}));
    auto fence = &static_cast<OsContextWin *>(memoryManager->getRegisteredEngines(0)[0].osContext)->getMonitoredFence();
    allocation->getResidencyData().updateCompletionData(129u, 0u);

    memoryManager->handleFenceCompletion(allocation);
    EXPECT_EQ(1u, wddm->waitFromCpuResult.called);
    EXPECT_EQ(129u, wddm->waitFromCpuResult.uint64ParamPassed);
    EXPECT_EQ(fence, wddm->waitFromCpuResult.monitoredFence);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenNonZeroFenceValuesOnMultipleEnginesRegisteredWhenHandleFenceCompletionIsCalledThenWaitOnCpuForEachEngineFromRootDevice) {
    const uint32_t rootDeviceIndex = 1;
    DeviceBitfield deviceBitfield(2);
    std::unique_ptr<CommandStreamReceiver> csr(createCommandStream(executionEnvironment, rootDeviceIndex, deviceBitfield));

    auto wddm2 = static_cast<WddmMock *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Wddm>());
    wddm2->callBaseWaitFromCpu = false;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm2);

    auto hwInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    auto &gfxCoreHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<GfxCoreHelper>();
    OsContext *osContext = memoryManager->createAndRegisterOsContext(csr.get(),
                                                                     EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment.rootDeviceEnvironments[rootDeviceIndex])[1],
                                                                                                                  PreemptionHelper::getDefaultPreemptionMode(*hwInfo), deviceBitfield));
    osContext->ensureContextInitialized();
    ASSERT_EQ(1u, memoryManager->getRegisteredEngines(rootDeviceIndex).size());

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties({0u, 32, AllocationType::buffer, mockDeviceBitfield}));
    auto lastEngineFence = &static_cast<OsContextWin *>(memoryManager->getRegisteredEngines(0)[0].osContext)->getMonitoredFence();
    allocation->getResidencyData().updateCompletionData(129u, 0u);
    allocation->getResidencyData().updateCompletionData(152u, 1u);

    memoryManager->handleFenceCompletion(allocation);
    EXPECT_EQ(1u, wddm->waitFromCpuResult.called);
    EXPECT_EQ(0u, wddm2->waitFromCpuResult.called);
    EXPECT_EQ(129u, wddm->waitFromCpuResult.uint64ParamPassed);
    EXPECT_EQ(lastEngineFence, wddm->waitFromCpuResult.monitoredFence);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenNonZeroFenceValueOnSomeOfMultipleEnginesRegisteredWhenHandleFenceCompletionIsCalledThenWaitOnCpuForTheseEngines) {
    const uint32_t rootDeviceIndex = 1;

    DeviceBitfield deviceBitfield(2);
    std::unique_ptr<CommandStreamReceiver> csr(createCommandStream(executionEnvironment, rootDeviceIndex, deviceBitfield));
    std::unique_ptr<CommandStreamReceiver> csr2(createCommandStream(executionEnvironment, rootDeviceIndex, deviceBitfield));

    auto wddm2 = static_cast<WddmMock *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Wddm>());
    wddm2->callBaseWaitFromCpu = false;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm2);
    auto &gfxCoreHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<GfxCoreHelper>();
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment.rootDeviceEnvironments[rootDeviceIndex])[1],
                                                                                                      PreemptionHelper::getDefaultPreemptionMode(*hwInfo), deviceBitfield));
    memoryManager->createAndRegisterOsContext(csr2.get(), EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment.rootDeviceEnvironments[rootDeviceIndex])[1],
                                                                                                       PreemptionHelper::getDefaultPreemptionMode(*hwInfo), deviceBitfield));
    ASSERT_EQ(2u, memoryManager->getRegisteredEngines(rootDeviceIndex).size());

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties({1u, 32, AllocationType::buffer, mockDeviceBitfield}));
    auto lastEngineFence = &static_cast<OsContextWin *>(memoryManager->getRegisteredEngines(1)[0].osContext)->getMonitoredFence();
    allocation->getResidencyData().updateCompletionData(129u, 1u);
    allocation->getResidencyData().updateCompletionData(0, 2u);

    memoryManager->handleFenceCompletion(allocation);
    EXPECT_EQ(1u, wddm2->waitFromCpuResult.called);
    EXPECT_EQ(129u, wddm2->waitFromCpuResult.uint64ParamPassed);
    EXPECT_EQ(lastEngineFence, wddm2->waitFromCpuResult.monitoredFence);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationInEvictionListAndMultipleEnginesRegisteredWhenAllocationIsFreedThenItIsRemovedFromWddmResidencyControllerOnce) {
    const uint32_t rootDeviceIndex = 1;

    DeviceBitfield deviceBitfield(2);
    std::unique_ptr<CommandStreamReceiver> csr(createCommandStream(executionEnvironment, rootDeviceIndex, deviceBitfield));
    std::unique_ptr<CommandStreamReceiver> csr2(createCommandStream(executionEnvironment, rootDeviceIndex, deviceBitfield));

    auto wddm2 = static_cast<WddmMock *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Wddm>());
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm2);
    auto &gfxCoreHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<GfxCoreHelper>();
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment.rootDeviceEnvironments[rootDeviceIndex])[1],
                                                                                                      PreemptionHelper::getDefaultPreemptionMode(*hwInfo), deviceBitfield));
    memoryManager->createAndRegisterOsContext(csr2.get(), EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment.rootDeviceEnvironments[rootDeviceIndex])[1],
                                                                                                       PreemptionHelper::getDefaultPreemptionMode(*hwInfo), deviceBitfield));
    ASSERT_EQ(2u, memoryManager->getRegisteredEngines(rootDeviceIndex).size());

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties({rootDeviceIndex, 32, AllocationType::buffer, deviceBitfield});
    ASSERT_NE(nullptr, allocation);
    auto &evictionAllocations = wddm2->getResidencyController().getEvictionAllocations();
    evictionAllocations.push_back(allocation);
    evictionAllocations.push_back(allocation);

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(1u, evictionAllocations.size());
    evictionAllocations.clear();
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultipleEnginesRegisteredOnRootDeviceWhenCheckingMemoryBudgetThenWddmResidencyControllerIsCheckedWithoutQueryingEngines) {
    const uint32_t rootDeviceIndex = 1;

    std::unique_ptr<CommandStreamReceiver> csr(createCommandStream(executionEnvironment, rootDeviceIndex, DeviceBitfield(2)));
    auto wddm2 = static_cast<WddmMock *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Wddm>());
    std::vector<MockOsContextWin *> mockOsContexts;
    for (auto contextId : {1u, 2u}) {
        auto mockOsContext = new MockOsContextWin(*wddm2, rootDeviceIndex, contextId, EngineDescriptorHelper::getDefaultDescriptor());
        mockOsContext->incRefInternal();
        memoryManager->allRegisteredEngines[rootDeviceIndex].emplace_back(csr.get(), mockOsContext);
        mockOsContexts.push_back(mockOsContext);
    }

    EXPECT_FALSE(memoryManager->isMemoryBudgetExhausted());

    wddm2->getResidencyController().setMemoryBudgetExhausted();
    EXPECT_TRUE(memoryManager->isMemoryBudgetExhausted());

    for (auto mockOsContext : mockOsContexts) {
        EXPECT_EQ(0u, mockOsContext->getResidencyControllerCalledTimes);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenSelectAlignmentAndHeapCalledThenCorrectHeapReturned) {
    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(MemoryConstants::pageSize64k, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);
}

TEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenGpuAddressIsReservedAndFreedThenAddressRangeIsNonZero) {
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;
    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(MemoryConstants::pageSize64k, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, MemoryConstants::pageSize64k, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    auto gmmHelper = memoryManager->getGmmHelper(0);
    EXPECT_EQ(0u, rootDeviceIndexReserved);
    EXPECT_NE(0u, gmmHelper->decanonize(addressRange.address));
    EXPECT_EQ(MemoryConstants::pageSize64k, addressRange.size);

    memoryManager->freeGpuAddress(addressRange, 0);

    addressRange = memoryManager->reserveGpuAddress(0ull, MemoryConstants::pageSize64k, rootDeviceIndices, &rootDeviceIndexReserved);
    EXPECT_EQ(0u, rootDeviceIndexReserved);
    EXPECT_NE(0u, gmmHelper->decanonize(addressRange.address));
    EXPECT_EQ(MemoryConstants::pageSize64k, addressRange.size);

    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenSelectAlignmentAndHeapCalledWithAddressInHeapStandardThenCorrectAlignment4KBReturned) {
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    const auto &gfxPartition = memoryManager->getGfxPartition(rootDeviceIndices[0]);
    HeapIndex heap = HeapIndex::heapStandard;
    auto heapBase = gfxPartition->getHeapBase(heap);
    auto heapLimit = gfxPartition->getHeapLimit(heap);
    uint64_t requiredStartAddress = heapBase + (2 * MemoryConstants::pageSize64k);

    if (requiredStartAddress >= heapLimit) {
        GTEST_SKIP();
    }

    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard);
    EXPECT_EQ(alignment, MemoryConstants::pageSize);
}

TEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenSelectAlignmentAndHeapCalledWithInvalidAddressThenAlignmentBasedOnSizeReturned) {

    auto gfxPartition = new MockGfxPartition();
    gfxPartition->getHeapIndexAndPageSizeBasedOnAddressCalled = 0u;
    gfxPartition->callBaseGetHeapIndexAndPageSizeBasedOnAddress = false;
    gfxPartition->getHeapIndexAndPageSizeBasedOnAddressReturnTrue = false;

    memoryManager->gfxPartitions[0].reset(gfxPartition);

    HeapIndex heap = HeapIndex::heapStandard;
    uint64_t requiredStartAddress = 1234u;

    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize, &heap);
    EXPECT_EQ(1u, gfxPartition->getHeapIndexAndPageSizeBasedOnAddressCalled);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(alignment, MemoryConstants::pageSize64k);
}

TEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenGpuAddressIsReservedAndFreedThenRequestingTheSameAddressButCanonizedReturnedRequestedAddress) {
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;
    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(MemoryConstants::pageSize64k, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, MemoryConstants::pageSize64k, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    auto gmmHelper = memoryManager->getGmmHelper(0);
    EXPECT_EQ(0u, rootDeviceIndexReserved);
    EXPECT_NE(0u, gmmHelper->decanonize(addressRange.address));
    EXPECT_EQ(MemoryConstants::pageSize64k, addressRange.size);

    const auto addressRangeOriginal = addressRange;
    memoryManager->freeGpuAddress(addressRange, 0);

    addressRange = memoryManager->reserveGpuAddressOnHeap(gmmHelper->canonize(addressRangeOriginal.address), MemoryConstants::pageSize64k, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(0u, rootDeviceIndexReserved);
    EXPECT_EQ(addressRangeOriginal.address, addressRange.address);
    EXPECT_EQ(MemoryConstants::pageSize64k, addressRange.size);

    memoryManager->freeGpuAddress(addressRange, 0);
}

struct WddmMemoryManagerReserveOnRootDevicesTest : public WddmMemoryManagerSimpleTest {
    void SetUp() override {
        WddmMemoryManagerSimpleTest::SetUp();
        this->wddm1 = static_cast<WddmMock *>(this->executionEnvironment.rootDeviceEnvironments[1]->osInterface->getDriverModel()->as<Wddm>());
        this->rootDeviceIndices.pushUnique(0);
        this->rootDeviceIndices.pushUnique(1);
    }

    AddressRange reserveOnRootDevices(HeapIndex heap) {
        return this->memoryManager->reserveGpuAddressOnRootDevices(0ull, MemoryConstants::pageSize64k, this->rootDeviceIndices, this->reservedOnRootDeviceIndices, heap, MemoryConstants::pageSize64k);
    }

    WddmMock *wddm1 = nullptr;
    RootDeviceIndicesContainer rootDeviceIndices;
    RootDeviceIndicesContainer reservedOnRootDeviceIndices;
};

TEST_F(WddmMemoryManagerReserveOnRootDevicesTest, givenSvmHeapOverlappingStandard64KBHeapWhenSelectingAlignmentAndHeapForAddressOfOtherRootDeviceThenStandard64KBHeapAndAlignmentBasedOnSizeAreReturned) {
    auto gfxPartition = std::make_unique<MockGfxPartition>();
    gfxPartition->callBaseGetHeapIndexAndPageSizeBasedOnAddress = true;
    gfxPartition->initHeap(HeapIndex::heapSvm, 0ull, this->wddm->getGfxPartition().Standard64KB.Limit + 1, MemoryConstants::pageSize);
    this->memoryManager->gfxPartitions[0] = std::move(gfxPartition);

    const auto requiredStartAddress = this->memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    HeapIndex heap = HeapIndex::heapStandard;
    const auto alignment = this->memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize64k, &heap);
    EXPECT_EQ(HeapIndex::heapStandard64KB, heap);
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);
}

TEST_F(WddmMemoryManagerReserveOnRootDevicesTest, givenAddressInOwnStandard64KBHeapWhenSelectingAlignmentAndHeapThenStandard64KBHeapAndItsAllocationAlignmentAreReturned) {
    const auto requiredStartAddress = this->memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    HeapIndex heap = HeapIndex::heapStandard;
    const auto alignment = this->memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize64k, &heap);
    EXPECT_EQ(HeapIndex::heapStandard64KB, heap);
    EXPECT_EQ(MemoryConstants::pageSize, alignment);
}

TEST_F(WddmMemoryManagerReserveOnRootDevicesTest, givenRootDevicesWhenReservingGpuAddressOnRootDevicesThenOtherRootDeviceReservesSameAddressWithinAdapterStandard64KBLimits) {
    const auto addressRange = this->reserveOnRootDevices(HeapIndex::heapStandard64KB);
    ASSERT_NE(0u, addressRange.address);
    EXPECT_EQ(MemoryConstants::pageSize64k, addressRange.size);
    ASSERT_EQ(2u, this->reservedOnRootDeviceIndices.size());
    EXPECT_EQ(0u, this->reservedOnRootDeviceIndices[0]);
    EXPECT_EQ(1u, this->reservedOnRootDeviceIndices[1]);
    EXPECT_EQ(1u, this->wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(1u, this->wddm1->reserveGpuVirtualAddressResult.called);

    const auto *reserveArg = getLastCallReserveGpuVaArg();
    ASSERT_NE(nullptr, reserveArg);
    const auto &adapterStandard64KB = this->wddm1->getGfxPartition().Standard64KB;
    EXPECT_EQ(this->memoryManager->getGmmHelper(0)->decanonize(addressRange.address), reserveArg->BaseAddress);
    EXPECT_EQ(adapterStandard64KB.Base, reserveArg->MinimumAddress);
    EXPECT_EQ(adapterStandard64KB.Limit, reserveArg->MaximumAddress);

    this->memoryManager->freeGpuAddressOnRootDevices(addressRange, this->reservedOnRootDeviceIndices);
}

TEST_F(WddmMemoryManagerReserveOnRootDevicesTest, givenHeapSharedByRootDevicesWhenReservingGpuAddressOnRootDevicesThenOtherRootDeviceReservesSameAddressWithinItsHeapLimits) {
    const auto addressRange = this->reserveOnRootDevices(HeapIndex::heapStandard);
    ASSERT_NE(0u, addressRange.address);
    ASSERT_EQ(2u, this->reservedOnRootDeviceIndices.size());
    EXPECT_EQ(1u, this->wddm1->reserveGpuVirtualAddressResult.called);

    const auto *reserveArg = getLastCallReserveGpuVaArg();
    ASSERT_NE(nullptr, reserveArg);
    auto *const gfxPartition = this->memoryManager->getGfxPartition(1);
    EXPECT_EQ(gfxPartition->getHeapMinimalAddress(HeapIndex::heapStandard), reserveArg->MinimumAddress);
    EXPECT_EQ(gfxPartition->getHeapLimit(HeapIndex::heapStandard), reserveArg->MaximumAddress);

    this->memoryManager->freeGpuAddressOnRootDevices(addressRange, this->reservedOnRootDeviceIndices);
}

TEST_F(WddmMemoryManagerReserveOnRootDevicesTest, givenOtherRootDeviceFailingToReserveWhenReservingGpuAddressOnRootDevicesThenFirstReservationIsFreedAndNoAddressIsReturned) {
    this->wddm1->failReserveGpuVirtualAddress = true;

    const auto addressRange = this->reserveOnRootDevices(HeapIndex::heapStandard64KB);
    EXPECT_EQ(0u, addressRange.address);
    EXPECT_EQ(0u, this->reservedOnRootDeviceIndices.size());
    EXPECT_EQ(1u, this->wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(0u, this->wddm1->freeGpuVirtualAddressResult.called);
}

TEST_F(WddmMemoryManagerReserveOnRootDevicesTest, givenHintTakenOnOtherRootDeviceWhenReservingGpuAddressOnRootDevicesThenAddressWithoutHintIsReservedOnAllRootDevices) {
    auto *const gfxPartition = this->memoryManager->getGfxPartition(0);
    const auto hint = gfxPartition->getHeapMinimalAddress(HeapIndex::heapStandard) + MemoryConstants::pageSize64k;
    this->wddm1->failReserveGpuVirtualAddressAtBase = hint;

    const auto addressRange = this->memoryManager->reserveGpuAddressOnRootDevices(hint, MemoryConstants::pageSize64k, this->rootDeviceIndices, this->reservedOnRootDeviceIndices, HeapIndex::heapStandard, MemoryConstants::pageSize64k);
    ASSERT_NE(0u, addressRange.address);
    const auto decanonizedAddress = this->memoryManager->getGmmHelper(0)->decanonize(addressRange.address);
    EXPECT_NE(hint, decanonizedAddress);
    EXPECT_EQ(gfxPartition->getHeapMinimalAddress(HeapIndex::heapStandard64KB), decanonizedAddress);
    ASSERT_EQ(2u, this->reservedOnRootDeviceIndices.size());
    EXPECT_EQ(2u, this->wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(2u, this->wddm1->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(1u, this->wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(0u, this->wddm1->freeGpuVirtualAddressResult.called);

    this->memoryManager->freeGpuAddressOnRootDevices(addressRange, this->reservedOnRootDeviceIndices);
}

TEST_F(WddmMemoryManagerReserveOnRootDevicesTest, givenNoRootDeviceAbleToReserveWhenReservingGpuAddressOnRootDevicesThenNoAddressIsReturnedAndNothingIsFreed) {
    this->wddm->failReserveGpuVirtualAddress = true;
    this->wddm1->failReserveGpuVirtualAddress = true;

    const auto addressRange = this->reserveOnRootDevices(HeapIndex::heapStandard64KB);
    EXPECT_EQ(0u, addressRange.address);
    EXPECT_EQ(0u, this->reservedOnRootDeviceIndices.size());
    EXPECT_EQ(0u, this->wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(0u, this->wddm1->freeGpuVirtualAddressResult.called);
}

struct WddmMemoryManagerMapPhysicalHostMemoryOnRootDevicesTest : public WddmMemoryManagerReserveOnRootDevicesTest {
    void SetUp() override {
        WddmMemoryManagerReserveOnRootDevicesTest::SetUp();
        AllocationData allocationData;
        allocationData.allFlags = 0;
        allocationData.size = MemoryConstants::pageSize64k;
        allocationData.flags.allocateMemory = true;
        allocationData.flags.useSystemMemory = true;
        allocationData.flags.isUSMHostAllocation = true;
        MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
        this->physicalAllocation = this->memoryManager->allocatePhysicalHostMemory(allocationData, status);
        ASSERT_NE(nullptr, this->physicalAllocation);
        this->requestedGpuAddress = this->memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
        this->gpuRange = this->memoryManager->getGmmHelper(0)->canonize(this->requestedGpuAddress);
    }

    void TearDown() override {
        this->memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(this->mappings, this->physicalAllocation, this->gpuRange, MemoryConstants::pageSize64k, false);
        this->memoryManager->freeGraphicsMemory(this->physicalAllocation);
        WddmMemoryManagerReserveOnRootDevicesTest::TearDown();
    }

    bool mapOnRootDevices() {
        return this->memoryManager->mapPhysicalHostMemoryToVirtualMemory(this->rootDeviceIndices, this->mappings, this->physicalAllocation, this->gpuRange, MemoryConstants::pageSize64k, 0u, false);
    }

    GraphicsAllocation *physicalAllocation = nullptr;
    MultiGraphicsAllocation mappings{1u};
    D3DGPU_VIRTUAL_ADDRESS requestedGpuAddress = 0u;
    uint64_t gpuRange = 0u;
};

TEST_F(WddmMemoryManagerMapPhysicalHostMemoryOnRootDevicesTest, givenAddressInStandard64KBHeapOfFirstRootDeviceWhenMappingPhysicalHostMemoryOnRootDevicesThenOtherRootDeviceMapsItAtThatAddressWithinLimitsContainingIt) {
    ASSERT_LT(this->requestedGpuAddress, this->memoryManager->getGfxPartition(1)->getHeapMinimalAddress(HeapIndex::heapStandard64KB));

    ASSERT_TRUE(this->mapOnRootDevices());
    EXPECT_NE(nullptr, this->mappings.getGraphicsAllocation(0));
    EXPECT_NE(nullptr, this->mappings.getGraphicsAllocation(1));

    const auto *mapGpuVaArg = getLastCallMapGpuVaArg();
    ASSERT_NE(nullptr, mapGpuVaArg);
    const auto &adapterStandard64KB = this->wddm1->getGfxPartition().Standard64KB;
    EXPECT_EQ(this->requestedGpuAddress, mapGpuVaArg->BaseAddress);
    EXPECT_EQ(adapterStandard64KB.Base, mapGpuVaArg->MinimumAddress);
    EXPECT_EQ(adapterStandard64KB.Limit, mapGpuVaArg->MaximumAddress);
}

TEST_F(WddmMemoryManagerMapPhysicalHostMemoryOnRootDevicesTest, givenPhysicalHostMemoryMappedOnRootDevicesWhenUnmappingThenOtherRootDeviceReservesAddressAgainWithinLimitsContainingIt) {
    ASSERT_TRUE(this->mapOnRootDevices());

    EXPECT_TRUE(this->memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(this->mappings, this->physicalAllocation, this->gpuRange, MemoryConstants::pageSize64k, false));
    EXPECT_EQ(1u, this->wddm1->reserveGpuVirtualAddressResult.called);

    const auto *reserveArg = getLastCallReserveGpuVaArg();
    ASSERT_NE(nullptr, reserveArg);
    const auto &adapterStandard64KB = this->wddm1->getGfxPartition().Standard64KB;
    EXPECT_EQ(this->requestedGpuAddress, reserveArg->BaseAddress);
    EXPECT_EQ(adapterStandard64KB.Base, reserveArg->MinimumAddress);
    EXPECT_EQ(adapterStandard64KB.Limit, reserveArg->MaximumAddress);
}

TEST_F(WddmMemoryManagerMapPhysicalHostMemoryOnRootDevicesTest, givenOtherRootDeviceFailingToMapPhysicalHostMemoryWhenMappingOnRootDevicesThenFirstRootDeviceReservesAddressAgain) {
    VariableBackup<bool> failMapBackup(&this->getMockGmmClientContext(1u)->failMapGpuVirtualAddress, true);

    EXPECT_FALSE(this->mapOnRootDevices());
    EXPECT_EQ(nullptr, this->mappings.getGraphicsAllocation(0));
    EXPECT_EQ(nullptr, this->mappings.getGraphicsAllocation(1));
    EXPECT_EQ(1u, this->wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(0u, this->wddm1->reserveGpuVirtualAddressResult.called);

    const auto *reserveArg = getLastCallReserveGpuVaArg();
    ASSERT_NE(nullptr, reserveArg);
    EXPECT_EQ(this->requestedGpuAddress, reserveArg->BaseAddress);
}

TEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenCpuAddressIsReservedAndFreedThenAddressRangeIsNonZero) {
    auto addressRange = memoryManager->reserveCpuAddress(0, 1234);
    EXPECT_NE(0u, addressRange.address);
    EXPECT_EQ(1234u, addressRange.size);
    memoryManager->freeCpuAddress(addressRange);
}

TEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenAllocatingWithGpuVaThenNullptrIsReturned) {
    AllocationData allocationData;

    allocationData.size = 0x1000;
    allocationData.gpuAddress = 0x2000;
    allocationData.osContext = osContext;

    auto allocation = memoryManager->allocateGraphicsMemoryWithGpuVa(allocationData);
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, whenAllocationCreatedFromSharedHandleIsDestroyedThenDestroyAllocationFromGdiIsNotInvoked) {
    gdi->getQueryResourceInfoArgOut().NumAllocations = 1;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), nullptr, 0, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    D3DDDI_OPENALLOCATIONINFO allocationInfo;
    allocationInfo.pPrivateDriverData = gmm->gmmResourceInfo->peekHandle();
    allocationInfo.hAllocation = ALLOCATION_HANDLE;
    allocationInfo.PrivateDriverDataSize = sizeof(GMM_RESOURCE_INFO);

    VariableBackup<D3DDDI_OPENALLOCATIONINFO *> openResourceBackup(&gdi->getOpenResourceArgOut().pOpenAllocationInfo, &allocationInfo);

    AllocationProperties properties(0, false, 0, AllocationType::sharedBuffer, false, false, 0);
    MockWddmMemoryManager::OsHandleData osHandleData{1u};

    auto allocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_NE(nullptr, allocation);

    memoryManager->setDeferredDeleter(nullptr);
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(1u, memoryManager->freeGraphicsMemoryImplCalled);

    gdi->getDestroyArg().AllocationCount = 7;
    auto destroyArg = gdi->getDestroyArg();
    EXPECT_EQ(7u, destroyArg.AllocationCount);
    gdi->getDestroyArg().AllocationCount = 0;
}
TEST_F(WddmMemoryManagerSimpleTest, whenDestroyingLockedAllocationIfDeviceRequiresMakeResidentPriorToLockThenCallEvictDoNotCallOtherwise) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize}));
    memoryManager->lockResource(allocation);
    auto makeResidentPriorToLockRequired = memoryManager->peekExecutionEnvironment().rootDeviceEnvironments[0u]->getHelper<GfxCoreHelper>().makeResidentBeforeLockNeeded(allocation->needsMakeResidentBeforeLock());
    EXPECT_EQ(makeResidentPriorToLockRequired, allocation->needsMakeResidentBeforeLock());
    memoryManager->freeGraphicsMemory(allocation);
    if (makeResidentPriorToLockRequired) {
        EXPECT_EQ(1u, mockTemporaryResources->removeResourceResult.called);
    } else {
        EXPECT_EQ(0u, mockTemporaryResources->removeResourceResult.called);
    }
    EXPECT_EQ(0u, mockTemporaryResources->evictResourceResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenLocalMemoryKernelIsaWithMemoryCopiedWhenDestroyingAllocationIfDeviceRequiresMakeResidentPriorToLockThenRemoveFromTemporaryResources) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);
    char data{};
    AllocationProperties properties{0, true, sizeof(data), AllocationType::kernelIsa, false, false, 0};
    properties.subDevicesBitfield.set(0);
    memoryManager->localMemorySupported[properties.rootDeviceIndex] = true;
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
    ASSERT_NE(nullptr, allocation);
    memoryManager->copyMemoryToAllocation(allocation, 0, &data, sizeof(data));

    auto makeResidentPriorToLockRequired = memoryManager->peekExecutionEnvironment().rootDeviceEnvironments[0u]->getHelper<GfxCoreHelper>().makeResidentBeforeLockNeeded(allocation->needsMakeResidentBeforeLock());
    EXPECT_EQ(makeResidentPriorToLockRequired, allocation->needsMakeResidentBeforeLock());
    EXPECT_EQ(makeResidentPriorToLockRequired, allocation->isExplicitlyMadeResident());
    memoryManager->freeGraphicsMemory(allocation);
    if (makeResidentPriorToLockRequired) {
        EXPECT_EQ(1u, mockTemporaryResources->removeResourceResult.called);
        EXPECT_EQ(1u, mockTemporaryResources->evictResourceResult.called);
    } else {
        EXPECT_EQ(0u, mockTemporaryResources->removeResourceResult.called);
        EXPECT_EQ(0u, mockTemporaryResources->evictResourceResult.called);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenLocalMemoryKernelIsaWithMemorySetWhenDestroyingAllocationIfDeviceRequiresMakeResidentPriorToLockThenRemoveFromTemporaryResources) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(1);
    AllocationProperties properties{0, true, MemoryConstants::pageSize, AllocationType::kernelIsa, false, false, 0};
    properties.subDevicesBitfield.set(0);
    memoryManager->localMemorySupported[properties.rootDeviceIndex] = true;
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
    ASSERT_NE(nullptr, allocation);

    int value = 0x42;
    memoryManager->memsetAllocation(allocation, 0, value, MemoryConstants::pageSize);

    auto makeResidentPriorToLockRequired = memoryManager->peekExecutionEnvironment().rootDeviceEnvironments[0u]->getHelper<GfxCoreHelper>().makeResidentBeforeLockNeeded(allocation->needsMakeResidentBeforeLock());
    EXPECT_EQ(makeResidentPriorToLockRequired, allocation->needsMakeResidentBeforeLock());
    EXPECT_EQ(makeResidentPriorToLockRequired, allocation->isExplicitlyMadeResident());
    memoryManager->freeGraphicsMemory(allocation);
    if (makeResidentPriorToLockRequired) {
        EXPECT_EQ(1u, mockTemporaryResources->removeResourceResult.called);
        EXPECT_EQ(1u, mockTemporaryResources->evictResourceResult.called);
    } else {
        EXPECT_EQ(0u, mockTemporaryResources->removeResourceResult.called);
        EXPECT_EQ(0u, mockTemporaryResources->evictResourceResult.called);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, whenDestroyingNotLockedAllocationThatDoesntNeedMakeResidentBeforeLockThenDontEvictAllocationFromWddmTemporaryResources) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize}));
    EXPECT_FALSE(allocation->isLocked());
    EXPECT_FALSE(allocation->needsMakeResidentBeforeLock());
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(0u, mockTemporaryResources->evictResourceResult.called);
}
TEST_F(WddmMemoryManagerSimpleTest, whenDestroyingLockedAllocationThatNeedsMakeResidentBeforeLockThenRemoveTemporaryResource) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize}));
    allocation->setMakeResidentBeforeLockRequired(true);
    memoryManager->lockResource(allocation);
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(1u, mockTemporaryResources->removeResourceResult.called);
}
TEST_F(WddmMemoryManagerSimpleTest, whenDestroyingNotLockedAllocationThatNeedsMakeResidentBeforeLockThenDontEvictAllocationFromWddmTemporaryResources) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize}));
    allocation->setMakeResidentBeforeLockRequired(true);
    EXPECT_FALSE(allocation->isLocked());
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(0u, mockTemporaryResources->evictResourceResult.called);
}
TEST_F(WddmMemoryManagerSimpleTest, whenDestroyingAllocationWithReservedGpuVirtualAddressThenReleaseTheAddress) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize}));
    uint64_t gpuAddress = 0x123;
    uint64_t sizeForFree = 0x1234;
    allocation->setReservedGpuVirtualAddress(gpuAddress);
    allocation->setReservedSizeForGpuVirtualAddress(sizeForFree);
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(1u, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(gpuAddress, wddm->freeGpuVirtualAddressResult.uint64ParamPassed);
    EXPECT_EQ(sizeForFree, wddm->freeGpuVirtualAddressResult.sizePassed);
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalAllocationWhenCheckingIfVirtualMemoryAccessFlagsAreAppliedThenOnlyDeviceBufferReturnsTrue) {
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 1);
    allocation.setAllocationType(AllocationType::buffer);
    EXPECT_TRUE(memoryManager->appliesVirtualMemoryAccessFlags(allocation));
    allocation.setAllocationType(AllocationType::bufferHostMemory);
    EXPECT_FALSE(memoryManager->appliesVirtualMemoryAccessFlags(allocation));
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationWithReservedGpuVirtualAddressWhenMapCallFailsDuringCreateWddmAllocationThenReleasePreferredAddress) {
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 1);
    allocation.setAllocationType(AllocationType::kernelIsa);
    uint64_t gpuAddress = 0x123;
    uint64_t sizeForFree = 0x1234;
    allocation.setReservedGpuVirtualAddress(gpuAddress);
    allocation.setReservedSizeForGpuVirtualAddress(sizeForFree);

    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;

    memoryManager->createWddmAllocation(&allocation, nullptr);
    EXPECT_EQ(1u, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(gpuAddress, wddm->freeGpuVirtualAddressResult.uint64ParamPassed);
    EXPECT_EQ(sizeForFree, wddm->freeGpuVirtualAddressResult.sizePassed);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiHandleAllocationAndPreferredGpuVaIsSpecifiedWhenCreateAllocationIsCalledThenAllocationHasProperGpuAddressAndHeapSvmIsUsed) {
    uint32_t numGmms = 10;
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), numGmms);
    allocation.setAllocationType(AllocationType::buffer);
    allocation.storageInfo.multiStorage = true;

    wddm->callBaseMapGpuVa = true;

    uint64_t gpuPreferredVa = 0x20000ull;

    memoryManager->createWddmAllocation(&allocation, reinterpret_cast<void *>(gpuPreferredVa));
    EXPECT_EQ(gpuPreferredVa, allocation.getGpuAddress());
    EXPECT_EQ(numGmms, wddm->mapGpuVirtualAddressResult.called);

    auto gmmSize = allocation.getDefaultGmm()->gmmResourceInfo->getSizeAllocation();
    auto lastRequiredAddress = (numGmms - 1) * gmmSize + gpuPreferredVa;
    EXPECT_EQ(lastRequiredAddress, wddm->mapGpuVirtualAddressResult.uint64ParamPassed);
    EXPECT_GT(lastRequiredAddress, memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapSvm));
    EXPECT_LT(lastRequiredAddress, memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapSvm));

    wddm->destroyAllocation(&allocation, nullptr);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiHandleAllocationWhenFreeingItThenGpuVirtualAddressOfEachHandleIsFreedWhereItWasMapped) {
    constexpr uint32_t numGmms = 3u;
    constexpr uint64_t gpuPreferredVa = 0x20000ull;
    auto allocation = std::make_unique<MockWddmAllocation>(rootDeviceEnvironment->getGmmHelper(), numGmms);
    allocation->setAllocationType(AllocationType::buffer);
    allocation->storageInfo.multiStorage = true;
    ASSERT_TRUE(memoryManager->createWddmAllocation(allocation.get(), reinterpret_cast<void *>(gpuPreferredVa)));

    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    const auto gmmSize = allocation->getDefaultGmm()->gmmResourceInfo->getSizeAllocation();
    memoryManager->freeGraphicsMemory(allocation.release());

    EXPECT_EQ(gmmFreeCalledBefore + numGmms, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(gpuPreferredVa + (numGmms - 1) * gmmSize, gmmClientContext->freeGpuVirtualAddressBaseAddressPassed);
    EXPECT_FALSE(gmmClientContext->freeGpuVirtualAddressExplicitFreeRequiredPassed);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationMappedThroughDefaultHandleWhenFreeingItThenOnlyGpuVirtualAddressOfDefaultGmmIsFreedAtMappedAddress) {
    constexpr uint32_t numGmms = 3u;
    auto allocation = std::make_unique<MockWddmAllocation>(rootDeviceEnvironment->getGmmHelper(), numGmms);
    allocation->setAllocationType(AllocationType::buffer);
    ASSERT_TRUE(memoryManager->createWddmAllocation(allocation.get(), nullptr));
    allocation->setAllocationOffset(MemoryConstants::cacheLineSize);

    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    const auto mappedAddress = rootDeviceEnvironment->getGmmHelper()->decanonize(allocation->getGpuAddressWithoutOffset());
    memoryManager->freeGraphicsMemory(allocation.release());

    EXPECT_EQ(gmmFreeCalledBefore + 1u, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(mappedAddress, gmmClientContext->freeGpuVirtualAddressBaseAddressPassed);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiHandleAllocationWhenCreatePhysicalAllocationIsCalledThenAllocationSuccess) {
    uint32_t numGmms = 10;
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), numGmms);
    allocation.setAllocationType(AllocationType::buffer);
    allocation.storageInfo.multiStorage = true;

    wddm->callBaseMapGpuVa = true;

    memoryManager->createPhysicalAllocation(&allocation);
    EXPECT_EQ(0ull, allocation.getGpuAddress());
    EXPECT_EQ(0u, wddm->mapGpuVirtualAddressResult.called);
    wddm->destroyAllocation(&allocation, nullptr);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiHandleAllocationWhenCreatePhysicalAllocationIsCalledThenFailureReturned) {
    uint32_t numGmms = 10;
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), numGmms);
    allocation.setAllocationType(AllocationType::buffer);
    allocation.storageInfo.multiStorage = true;

    wddm->callBaseMapGpuVa = true;

    wddm->failCreateAllocation = true;
    auto ret = memoryManager->createPhysicalAllocation(&allocation);
    EXPECT_FALSE(ret);
}

TEST_F(WddmMemoryManagerSimpleTest, givenSvmCpuAllocationWhenSizeAndAlignmentProvidedThenAllocateMemoryReserveGpuVa) {
    size_t size = 2 * MemoryConstants::megaByte;
    MockAllocationProperties properties{csr->getRootDeviceIndex(), true, size, AllocationType::svmCpu, mockDeviceBitfield};
    properties.alignment = size;
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(allocation->getUnderlyingBuffer(), allocation->getDriverAllocatedCpuPtr());
    EXPECT_EQ(alignUp(allocation->getReservedAddressPtr(), size), reinterpret_cast<void *>(allocation->getGpuAddress()));
    EXPECT_EQ((2 * size), allocation->getReservedAddressSize());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenWriteCombinedAllocationThenCpuAddressIsEqualToGpuAddress) {
    if (is32bit) {
        GTEST_SKIP();
    }
    memoryManager.reset(new MockWddmMemoryManager(true, true, executionEnvironment));
    size_t size = 2 * MemoryConstants::megaByte;
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties({0, size, AllocationType::writeCombined, mockDeviceBitfield}));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_NE(nullptr, reinterpret_cast<void *>(allocation->getGpuAddress()));

    EXPECT_EQ(allocation->getUnderlyingBuffer(), reinterpret_cast<void *>(allocation->getGpuAddress()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationWithMultipleGmmsAndNotMultiStorageWhenMapGpuVirtualAddressThenSingleHandlePathIsUsed) {
    wddm->callBaseMapGpuVa = false;

    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    allocation.setAllocationType(AllocationType::buffer);
    allocation.storageInfo.multiStorage = false;

    uint32_t calledBefore = wddm->mapGpuVirtualAddressResult.called;
    memoryManager->createWddmAllocation(&allocation, nullptr);
    EXPECT_EQ(calledBefore + 1u, wddm->mapGpuVirtualAddressResult.called);
    wddm->destroyAllocation(&allocation, nullptr);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiStorageAllocationWhenMappingPhysicalDeviceMemoryWithNonZeroOffsetThenMappingIsRejected) {
    wddm->callBaseMapGpuVa = false;

    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    allocation.setAllocationType(AllocationType::buffer);
    allocation.storageInfo.multiStorage = true;

    uint64_t gpuRange = 0x1000;
    size_t size = 2 * MemoryConstants::pageSize;
    size_t offset = MemoryConstants::pageSize;

    uint32_t calledBefore = wddm->mapGpuVirtualAddressResult.called;
    MultiGraphicsAllocation multiGraphicsAllocation(allocation.getRootDeviceIndex());
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, &allocation, gpuRange, size, nullptr, offset));
    EXPECT_EQ(calledBefore, wddm->mapGpuVirtualAddressResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenSingleHandleAllocationWhenMapGpuVirtualAddressFailsThenHandlesAreDestroyedOnlyIfNotSharedWithPhysicalAllocation) {
    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;
    uint64_t gpuRange = 0x1234;
    size_t size = MemoryConstants::pageSize64k;

    MockWddmAllocation physicalAllocation(rootDeviceEnvironment->getGmmHelper(), 1u);
    physicalAllocation.setAllocationType(AllocationType::buffer);
    physicalAllocation.setPhysicalMemoryReservation(true);
    auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    MultiGraphicsAllocation physicalMultiGraphicsAllocation(physicalAllocation.getRootDeviceIndex());
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(physicalMultiGraphicsAllocation, &physicalAllocation, gpuRange, size, nullptr, 0u));
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);
    EXPECT_EQ(nullptr, physicalMultiGraphicsAllocation.getGraphicsAllocation(physicalAllocation.getRootDeviceIndex()));

    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 1u);
    allocation.setAllocationType(AllocationType::buffer);
    EXPECT_FALSE(memoryManager->mapGpuVirtualAddress(&allocation, reinterpret_cast<void *>(gpuRange), nullptr, 0u));
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiHandleAllocationWhenMapGpuVirtualAddressFailsThenHandlesAreDestroyedOnlyIfNotSharedWithPhysicalAllocation) {
    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;
    uint64_t gpuRange = 0x10000;
    size_t size = 2 * MemoryConstants::pageSize64k;

    MockWddmAllocation physicalAllocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    physicalAllocation.setAllocationType(AllocationType::buffer);
    physicalAllocation.storageInfo.multiStorage = true;
    physicalAllocation.setPhysicalMemoryReservation(true);
    auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    MultiGraphicsAllocation physicalMultiGraphicsAllocation(physicalAllocation.getRootDeviceIndex());
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(physicalMultiGraphicsAllocation, &physicalAllocation, gpuRange, size, nullptr, 0u));
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);
    EXPECT_EQ(nullptr, physicalMultiGraphicsAllocation.getGraphicsAllocation(physicalAllocation.getRootDeviceIndex()));

    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    allocation.setAllocationType(AllocationType::buffer);
    allocation.storageInfo.multiStorage = true;
    EXPECT_FALSE(memoryManager->mapGpuVirtualAddress(&allocation, reinterpret_cast<void *>(gpuRange), nullptr, 0u));
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiHandleAllocationWhenMappingSecondHandleFailsThenGpuVirtualAddressOfFirstHandleIsFreedThroughGmmClientContextAndHandlesAreDestroyed) {
    wddm->callBaseMapGpuVa = false;
    const uint64_t gpuRange = 0x10000;

    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    allocation.setAllocationType(AllocationType::buffer);
    allocation.storageInfo.multiStorage = true;

    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    VariableBackup<uint32_t> mapGpuVaFailFromCallBackup(&wddm->mapGpuVaFailFromCall, wddm->mapGpuVirtualAddressResult.called + 2u);

    EXPECT_FALSE(memoryManager->mapGpuVirtualAddress(&allocation, reinterpret_cast<void *>(gpuRange), nullptr, 0u));

    EXPECT_EQ(gmmFreeCalledBefore + 1u, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(gpuRange, gmmClientContext->freeGpuVirtualAddressBaseAddressPassed);
    EXPECT_FALSE(gmmClientContext->freeGpuVirtualAddressExplicitFreeRequiredPassed);
    EXPECT_EQ(destroyCalledBefore + 1u, wddm->destroyAllocationResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenMultiHandlePhysicalAllocationWhenMappingSecondHandleFailsThenCallerReservationIsKeptWithoutDestroyingHandles) {
    wddm->callBaseMapGpuVa = false;
    const uint64_t gpuRange = 0x10000;
    size_t size = 2 * MemoryConstants::pageSize64k;

    MockWddmAllocation physicalAllocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    physicalAllocation.setAllocationType(AllocationType::buffer);
    physicalAllocation.storageInfo.multiStorage = true;
    physicalAllocation.setPhysicalMemoryReservation(true);

    const auto mapCalledBefore = wddm->mapGpuVirtualAddressResult.called;
    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto gmmFreeCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    const auto freeCalledBefore = wddm->freeGpuVirtualAddressResult.called;
    const auto reserveCalledBefore = wddm->reserveGpuVirtualAddressResult.called;
    const auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    wddm->mapGpuVaFailFromCall = mapCalledBefore + 2u;

    MultiGraphicsAllocation multiGraphicsAllocation(physicalAllocation.getRootDeviceIndex());
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, &physicalAllocation, gpuRange, size, nullptr, 0u));
    wddm->mapGpuVaFailFromCall = 0u;

    EXPECT_EQ(mapCalledBefore + 3u, wddm->mapGpuVirtualAddressResult.called);
    EXPECT_EQ(gmmFreeCalledBefore, gmmClientContext->freeGpuVirtualAddressCalled);
    EXPECT_EQ(freeCalledBefore, wddm->freeGpuVirtualAddressResult.called);
    EXPECT_EQ(reserveCalledBefore, wddm->reserveGpuVirtualAddressResult.called);
    EXPECT_EQ(destroyCalledBefore, wddm->destroyAllocationResult.called);
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation.getRootDeviceIndex()));
}

TEST_F(WddmMemoryManagerSimpleTest, givenPhysicalAllocationWithMultipleHandlesWhenMappingToVirtualMemoryThenMappingAllocationTakesOverEveryPhysicalHandle) {
    wddm->callBaseMapGpuVa = false;

    constexpr uint32_t numGmms = 2u;
    MockWddmAllocation physicalAllocation(rootDeviceEnvironment->getGmmHelper(), numGmms);
    physicalAllocation.setAllocationType(AllocationType::buffer);
    physicalAllocation.storageInfo.multiStorage = false;
    physicalAllocation.setHandle(0x1234u, 0u);
    physicalAllocation.setHandle(0x5678u, 1u);

    uint64_t gpuRange = 0x1000;
    size_t size = 2 * MemoryConstants::pageSize;

    MultiGraphicsAllocation multiGraphicsAllocation(physicalAllocation.getRootDeviceIndex());
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, &physicalAllocation, gpuRange, size, nullptr, 0u));

    auto mappedAllocation = static_cast<WddmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation.getRootDeviceIndex()));
    ASSERT_NE(nullptr, mappedAllocation);
    ASSERT_EQ(numGmms, mappedAllocation->getNumGmms());
    for (uint32_t handleId = 0; handleId < numGmms; handleId++) {
        EXPECT_EQ(physicalAllocation.getHandle(handleId), mappedAllocation->getHandle(handleId));
        EXPECT_EQ(physicalAllocation.getGmm(handleId), mappedAllocation->getGmm(handleId));
    }

    multiGraphicsAllocation.removeAllocation(physicalAllocation.getRootDeviceIndex());
    delete mappedAllocation;
}

TEST_F(WddmMemoryManagerSimpleTest, givenDebugVariableWhenCreatingWddmMemoryManagerThenSetSupportForMultiStorageResources) {
    DebugManagerStateRestore restore;
    EXPECT_TRUE(memoryManager->supportsMultiStorageResources);

    {
        debugManager.flags.EnableMultiStorageResources.set(0);
        MockWddmMemoryManager memoryManager(true, true, executionEnvironment);
        EXPECT_FALSE(memoryManager.supportsMultiStorageResources);
    }

    {
        debugManager.flags.EnableMultiStorageResources.set(1);
        MockWddmMemoryManager memoryManager(true, true, executionEnvironment);
        EXPECT_TRUE(memoryManager.supportsMultiStorageResources);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenIsaTypeAnd32BitFrontWindowWhenFrontWindowMemoryAllocatedAndFreedThenFrontWindowHeapAllocatorIsUsed) {
    size_t size = 1 * MemoryConstants::kiloByte + 512;

    auto gfxPartition = new MockGfxPartition();
    gfxPartition->callHeapAllocate = false;

    memoryManager->gfxPartitions[0].reset(gfxPartition);
    AllocationProperties props{0, size, AllocationType::kernelIsa, mockDeviceBitfield};
    props.flags.use32BitFrontWindow = 1;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(props));
    ASSERT_NE(nullptr, allocation);

    EXPECT_LE(size, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_TRUE(allocation->isAllocInFrontWindowPool());

    uint64_t gpuAddress = allocation->getGpuAddress();
    EXPECT_NE(0ULL, gpuAddress);
    EXPECT_EQ(gfxPartition->mockGpuVa, gpuAddress);

    gfxPartition->heapFreePtr = 0;
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(gpuAddress, gfxPartition->heapFreePtr);
}

HWTEST_F(WddmMemoryManagerSimpleTest, givenLocalMemoryIsaTypeAnd32BitFrontWindowWhenFrontWindowMemoryAllocatedAndFreedThenFrontWindowHeapAllocatorIsUsed) {
    DebugManagerStateRestore restore{};
    debugManager.flags.ForceLocalMemoryAccessMode.set(0);

    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    hwInfo.featureTable.flags.ftrLocalMemory = true;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&hwInfo);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    const auto localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    size_t size = 1 * MemoryConstants::kiloByte + 512;

    auto gfxPartition = new MockGfxPartition();
    gfxPartition->callHeapAllocate = false;

    memoryManager->gfxPartitions[0].reset(gfxPartition);
    AllocationProperties props{0, size, AllocationType::kernelIsa, mockDeviceBitfield};
    props.flags.use32BitFrontWindow = 1;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(props));
    ASSERT_NE(nullptr, allocation);

    EXPECT_LE(alignUp(size, MemoryConstants::pageSize64k), allocation->getUnderlyingBufferSize());
    EXPECT_TRUE(allocation->isAllocInFrontWindowPool());

    uint64_t gpuAddress = allocation->getGpuAddress();
    EXPECT_NE(0ULL, gpuAddress);
    EXPECT_EQ(gfxPartition->mockGpuVa, gpuAddress);

    gfxPartition->heapFreePtr = 0;
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(gpuAddress, gfxPartition->heapFreePtr);
}

TEST_F(WddmMemoryManagerSimpleTest, givenDebugModuleAreaTypeWhenCreatingAllocationThen32BitAllocationWithFrontWindowGpuVaIsReturned) {
    const auto size = MemoryConstants::pageSize64k;

    NEO::AllocationProperties properties{0, true, size,
                                         NEO::AllocationType::debugModuleArea,
                                         false,
                                         mockDeviceBitfield};

    auto moduleDebugArea = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_NE(nullptr, moduleDebugArea);
    EXPECT_NE(nullptr, moduleDebugArea->getUnderlyingBuffer());
    EXPECT_GE(moduleDebugArea->getUnderlyingBufferSize(), size);

    auto address64bit = moduleDebugArea->getGpuAddressToPatch();
    EXPECT_LT(address64bit, MemoryConstants::max32BitAddress);
    EXPECT_TRUE(moduleDebugArea->is32BitAllocation());

    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    auto frontWindowBase = gmmHelper->canonize(memoryManager->getGfxPartition(moduleDebugArea->getRootDeviceIndex())->getHeapBase(memoryManager->selectInternalHeap(moduleDebugArea->isAllocatedInLocalMemoryPool())));
    EXPECT_EQ(frontWindowBase, moduleDebugArea->getGpuBaseAddress());
    EXPECT_EQ(frontWindowBase, moduleDebugArea->getGpuAddress());

    memoryManager->freeGraphicsMemory(moduleDebugArea);
}

HWTEST_F(WddmMemoryManagerSimpleTest, givenEnabledLocalMemoryWhenAllocatingDebugAreaThenHeapInternalDeviceFrontWindowIsUsed) {
    DebugManagerStateRestore restore{};
    debugManager.flags.ForceLocalMemoryAccessMode.set(0);
    const auto size = MemoryConstants::pageSize64k;
    const auto localMemoryEnabled = true;

    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    hwInfo.featureTable.flags.ftrLocalMemory = true;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&hwInfo);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);
    NEO::AllocationProperties properties{0, true, size,
                                         NEO::AllocationType::debugModuleArea,
                                         false,
                                         mockDeviceBitfield};

    auto moduleDebugArea = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_NE(nullptr, moduleDebugArea);
    EXPECT_NE(nullptr, moduleDebugArea->getUnderlyingBuffer());
    EXPECT_GE(moduleDebugArea->getUnderlyingBufferSize(), size);

    auto address64bit = moduleDebugArea->getGpuAddressToPatch();
    EXPECT_LT(address64bit, MemoryConstants::max32BitAddress);
    EXPECT_TRUE(moduleDebugArea->isAllocatedInLocalMemoryPool());

    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    auto frontWindowBase = gmmHelper->canonize(memoryManager->getGfxPartition(moduleDebugArea->getRootDeviceIndex())->getHeapBase(memoryManager->selectInternalHeap(moduleDebugArea->isAllocatedInLocalMemoryPool())));
    EXPECT_EQ(frontWindowBase, moduleDebugArea->getGpuBaseAddress());
    EXPECT_EQ(frontWindowBase, moduleDebugArea->getGpuAddress());

    memoryManager->freeGraphicsMemory(moduleDebugArea);
}

TEST_F(WddmMemoryManagerSimpleTest, givenEnabledLocalMemoryWhenAllocatingMemoryInFrontWindowThenCorrectHeapIsUsedForGpuVa) {
    DebugManagerStateRestore restore{};
    debugManager.flags.ForceLocalMemoryAccessMode.set(0);
    const auto size = MemoryConstants::pageSize64k;
    const auto localMemoryEnabled = true;

    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    hwInfo.featureTable.flags.ftrLocalMemory = true;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&hwInfo);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);
    NEO::AllocationProperties properties{0, true, size,
                                         NEO::AllocationType::buffer,
                                         false,
                                         mockDeviceBitfield};
    properties.flags.use32BitFrontWindow = true;

    auto buffer = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_NE(nullptr, buffer);
    EXPECT_GE(buffer->getUnderlyingBufferSize(), size);

    auto address64bit = buffer->getGpuAddressToPatch();
    EXPECT_NE(0u, address64bit);
    EXPECT_TRUE(buffer->isAllocatedInLocalMemoryPool());

    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    auto heapBase = gmmHelper->canonize(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapStandard64KB));
    auto heapLimit = gmmHelper->canonize(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard64KB));

    EXPECT_NE(0u, buffer->getGpuAddress());

    if constexpr (is64bit) {
        EXPECT_LE(heapBase, buffer->getGpuAddress());
        EXPECT_GT(heapLimit, buffer->getGpuAddress());
    }

    memoryManager->freeGraphicsMemory(buffer);
}

TEST_F(WddmMemoryManagerSimpleTest, whenWddmMemoryManagerIsCreatedThenAlignmentSelectorHasExpectedAlignments) {
    std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
        {MemoryConstants::pageSize2M, false, 0.1f, HeapIndex::totalHeaps},
        {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::totalHeaps},
    };

    MockWddmMemoryManager memoryManager(true, true, executionEnvironment);
    EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
}

TEST_F(WddmMemoryManagerSimpleTest, given2MbPagesDisabledWhenWddmMemoryManagerIsCreatedThenAlignmentSelectorHasExpectedAlignments) {
    DebugManagerStateRestore restore{};
    debugManager.flags.AlignLocalMemoryVaTo2MB.set(0);

    std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
        {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::totalHeaps},
    };

    MockWddmMemoryManager memoryManager(true, true, executionEnvironment);
    EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
}

TEST_F(WddmMemoryManagerSimpleTest, givenCustomAlignmentWhenWddmMemoryManagerIsCreatedThenAlignmentSelectorHasExpectedAlignments) {
    DebugManagerStateRestore restore{};

    {
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(MemoryConstants::megaByte);
        std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
            {MemoryConstants::pageSize2M, false, 0.1f, HeapIndex::totalHeaps},
            {MemoryConstants::megaByte, false, AlignmentSelector::anyWastage, HeapIndex::totalHeaps},
            {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::totalHeaps},
        };
        MockWddmMemoryManager memoryManager(true, true, executionEnvironment);
        EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
    }

    {
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(2 * MemoryConstants::pageSize2M);
        std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
            {2 * MemoryConstants::pageSize2M, false, AlignmentSelector::anyWastage, HeapIndex::totalHeaps},
            {MemoryConstants::pageSize2M, false, 0.1f, HeapIndex::totalHeaps},
            {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::totalHeaps},
        };
        MockWddmMemoryManager memoryManager(true, true, executionEnvironment);
        EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
    }
}

TEST_F(WddmMemoryManagerSimpleTest, whenAlignmentRequirementExceedsPageSizeThenAllocateGraphicsMemoryFromSystemPtr) {
    struct MockWddmMemoryManagerAllocateWithAlignment : MockWddmMemoryManager {
        using MockWddmMemoryManager::MockWddmMemoryManager;

        GraphicsAllocation *allocateSystemMemoryAndCreateGraphicsAllocationFromIt(const AllocationData &allocationData) override {
            ++callCount.allocateSystemMemoryAndCreateGraphicsAllocationFromIt;
            return nullptr;
        }
        GraphicsAllocation *allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(const AllocationData &allocationData, bool allowLargePages) override {
            ++callCount.allocateGraphicsMemoryUsingKmdAndMapItToCpuVA;
            return nullptr;
        }

        struct {
            int allocateSystemMemoryAndCreateGraphicsAllocationFromIt = 0;
            int allocateGraphicsMemoryUsingKmdAndMapItToCpuVA = 0;
        } callCount;
    };

    MockWddmMemoryManagerAllocateWithAlignment memoryManager(true, true, executionEnvironment);

    AllocationProperties allocationProperties{0u, 1024, NEO::AllocationType::buffer, {}};
    NEO::AllocationData allocData = {};
    allocData.rootDeviceIndex = allocationProperties.rootDeviceIndex;
    allocData.type = allocationProperties.allocationType;
    allocData.size = allocationProperties.size;
    allocData.allocationMethod = memoryManager.getPreferredAllocationMethod(allocationProperties);
    allocData.alignment = MemoryConstants::pageSize64k * 4;
    memoryManager.allocateGraphicsMemoryWithAlignment(allocData);
    EXPECT_EQ(1, memoryManager.callCount.allocateSystemMemoryAndCreateGraphicsAllocationFromIt);
    EXPECT_EQ(0, memoryManager.callCount.allocateGraphicsMemoryUsingKmdAndMapItToCpuVA);

    memoryManager.callCount.allocateSystemMemoryAndCreateGraphicsAllocationFromIt = 0;
    memoryManager.callCount.allocateGraphicsMemoryUsingKmdAndMapItToCpuVA = 0;

    allocData.size = 1024;
    allocData.alignment = MemoryConstants::pageSize;
    memoryManager.allocateGraphicsMemoryWithAlignment(allocData);
    if (allocData.allocationMethod == GfxMemoryAllocationMethod::allocateByKmd) {
        EXPECT_EQ(0, memoryManager.callCount.allocateSystemMemoryAndCreateGraphicsAllocationFromIt);
        EXPECT_EQ(1, memoryManager.callCount.allocateGraphicsMemoryUsingKmdAndMapItToCpuVA);
    } else {
        EXPECT_EQ(1, memoryManager.callCount.allocateSystemMemoryAndCreateGraphicsAllocationFromIt);
        EXPECT_EQ(0, memoryManager.callCount.allocateGraphicsMemoryUsingKmdAndMapItToCpuVA);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenUseSystemMemorySetToTrueWhenAllocateInDevicePoolIsCalledThenNullptrIsReturned) {
    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.useSystemMemory = true;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::RetryInNonDevicePool, status);
}

TEST_F(WddmMemoryManagerSimpleTest, givenNotSetUseSystemMemoryWhenGraphicsAllocationInDevicePoolIsAllocatedThenLocalMemoryAllocationIsReturned) {
    const bool localMemoryEnabled = true;

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationDataAlignmentLargerThanSelectedAlignmentWhenAllocateInDevicePoolThenAllocationDataAlignmentIsRespected) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.alignment = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(alignUp(allocData.size, MemoryConstants::pageSize2M), allocation->getUnderlyingBufferSize());
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize2M>(allocation->getUnderlyingBufferSize()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationDataAlignmentSmallerThanSelectedAlignmentWhenAllocateInDevicePoolThenSelectedAlignmentIsUsed) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.alignment = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize64k>(allocation->getUnderlyingBufferSize()));
    EXPECT_GE(allocation->getUnderlyingBufferSize(), MemoryConstants::pageSize64k);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenZeroAllocationDataAlignmentWhenAllocateInDevicePoolThenSelectedAlignmentIsUsed) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.alignment = 0;
    allocData.type = AllocationType::buffer;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize64k>(allocation->getUnderlyingBufferSize()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenSvmGpuAllocationWithNonZeroAlignmentLargerThanSelectorLimitWhenAllocateInDevicePoolThenAllocationDataAlignmentIsRespected) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.alignment = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::svmGpu;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(alignUp(allocData.size, MemoryConstants::pageSize2M), allocation->getUnderlyingBufferSize());
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize2M>(allocation->getUnderlyingBufferSize()));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenShareableAllocationWhenAllocateInDevicePoolThenMemoryIsNotLocableAndLocalOnlyIsSet) {
    const bool localMemoryEnabled = true;

    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    hwInfo.featureTable.flags.ftrLocalMemory = true;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&hwInfo);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.type = AllocationType::svmGpu;
    allocData.storageInfo.localOnlyRequired = true;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.shareable = true;
    allocData.storageInfo.memoryBanks = 2;
    allocData.storageInfo.systemMemoryPlacement = false;
    allocData.alignment = MemoryConstants::pageSize64k;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize64k>(allocation->getUnderlyingBufferSize()));
    uint64_t handle = 0;
    allocation->peekInternalHandle(memoryManager.get(), handle, nullptr);
    EXPECT_NE(handle, 0u);

    EXPECT_EQ(1u, gmmResourceParams->Flags.Info.LocalOnly);
    EXPECT_EQ(1u, gmmResourceParams->Flags.Info.NotLockable);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenShareableAllocationWhenAllocateGraphicsMemoryInPreferredPoolThenMemoryIsNotLockableAndLocalOnlyIsSetCorrectly) {
    const bool localMemoryEnabled = true;

    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    hwInfo.featureTable.flags.ftrLocalMemory = true;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&hwInfo);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);
    auto &memoryManagerHwInfo = *memoryManager->executionEnvironment.rootDeviceEnvironments[mockRootDeviceIndex]->getMutableHardwareInfo();
    memoryManagerHwInfo.caps.localOnlyAllowed = true;
    AllocationProperties properties{mockRootDeviceIndex, MemoryConstants::pageSize, AllocationType::svmGpu, mockDeviceBitfield};
    properties.allFlags = 0;
    properties.size = MemoryConstants::pageSize;
    properties.flags.allocateMemory = true;
    properties.flags.shareable = true;
    properties.alignment = MemoryConstants::pageSize64k;

    auto allocation = memoryManager->allocateGraphicsMemoryInPreferredPool(properties, nullptr);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);
    uint64_t handle = 0;
    allocation->peekInternalHandle(memoryManager.get(), handle, nullptr);
    EXPECT_NE(handle, 0u);

    EXPECT_EQ(!memoryManagerHwInfo.caps.useLocalPreferredForCacheableBuffers, gmmResourceParams->Flags.Info.LocalOnly);
    EXPECT_EQ(1u, gmmResourceParams->Flags.Info.NotLockable);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenLocalOnlyModeWhenAllocatingInternalAllocationInPreferredPoolThenLocalOnlyIsRequiredAndGmmLocalOnlyIsSetForNotLockableAllocation) {
    DebugManagerStateRestore restorer;
    debugManager.flags.NEO_LOCAL_MEMORY_ALLOCATION_MODE.set(static_cast<int32_t>(LocalMemAllocationMode::localOnly));
    const bool localMemoryEnabled = true;

    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    hwInfo.featureTable.flags.ftrLocalMemory = true;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&hwInfo);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);
    ASSERT_TRUE(memoryManager->isLocalOnlyAllocationMode());

    for (const auto allocationType : {AllocationType::scratchSurface, AllocationType::kernelIsaInternal}) {
        AllocationProperties properties{mockRootDeviceIndex, MemoryConstants::pageSize, allocationType, mockDeviceBitfield};

        auto allocation = memoryManager->allocateGraphicsMemoryInPreferredPool(properties, nullptr);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
        EXPECT_TRUE(allocation->storageInfo.localOnlyRequired);
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
        EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);
        EXPECT_EQ(allocation->storageInfo.isLockable ? 0u : 1u, gmmResourceParams->Flags.Info.LocalOnly);

        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenCustomAlignmentAndAllocationAsBigAsTheAlignmentWhenAllocationInDevicePoolIsCreatedThenUseCustomAlignment) {
    const uint32_t customAlignment = 4 * MemoryConstants::pageSize64k;
    const uint32_t expectedAlignment = customAlignment;
    const uint32_t size = 4 * MemoryConstants::pageSize64k;
    debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(customAlignment);
    testAlignment(size, expectedAlignment);
    testAlignment(size + 1, expectedAlignment);
}

TEST_F(WddmMemoryManagerSimpleTest, givenCustomAlignmentAndAllocationNotAsBigAsTheAlignmentWhenAllocationInDevicePoolIsCreatedThenDoNotUseCustomAlignment) {
    const uint32_t customAlignment = 4 * MemoryConstants::pageSize64k;
    const uint32_t expectedAlignment = MemoryConstants::pageSize64k;
    const uint32_t size = 3 * MemoryConstants::pageSize64k;
    debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(customAlignment);
    testAlignment(size, expectedAlignment);
}

TEST_F(WddmMemoryManagerSimpleTest, givenCustomAlignmentBiggerThan2MbAndAllocationBiggerThanCustomAlignmentWhenAllocationInDevicePoolIsCreatedThenUseCustomAlignment) {
    const uint32_t customAlignment = 4 * MemoryConstants::megaByte;
    const uint32_t expectedAlignment = customAlignment;
    const uint32_t size = 4 * MemoryConstants::megaByte;
    debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(customAlignment);
    testAlignment(size, expectedAlignment);
    testAlignment(size + 1, expectedAlignment);
}

TEST_F(WddmMemoryManagerSimpleTest, givenCustomAlignmentBiggerThan2MbAndAllocationLessThanCustomAlignmentWhenAllocationInDevicePoolIsCreatedThenDoNotUseCustomAlignment) {
    const uint32_t customAlignment = 4 * MemoryConstants::megaByte;
    const uint32_t expectedAlignment = 2 * MemoryConstants::megaByte;
    const uint32_t size = 4 * MemoryConstants::megaByte - 1;
    debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(customAlignment);
    testAlignment(size, expectedAlignment);
}

TEST_F(WddmMemoryManagerSimpleTest, givenForced2MBSizeAlignmentWhenAllocationInDevicePoolIsCreatedThenUseProperAlignment) {
    debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.set(true);

    uint32_t size = 1;
    uint32_t expectedAlignment = MemoryConstants::pageSize2M;
    testAlignment(size, expectedAlignment);

    size = 1 + MemoryConstants::pageSize2M;
    testAlignment(size, expectedAlignment);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationLessThen2MbWhenAllocationInDevicePoolIsCreatedThenUse64KbAlignment) {
    const uint32_t expectedAlignment = MemoryConstants::pageSize64k;
    const uint32_t size = 2 * MemoryConstants::megaByte - 1;
    testAlignment(size, expectedAlignment);
}

TEST_F(WddmMemoryManagerSimpleTest, givenTooMuchMemoryWastedOn2MbAlignmentWhenAllocationInDevicePoolIsCreatedThenUse64kbAlignment) {
    const float threshold = 0.1f;

    {
        const uint32_t alignedSize = 4 * MemoryConstants::megaByte;
        const uint32_t maxAmountOfWastedMemory = static_cast<uint32_t>(alignedSize * threshold);
        testAlignment(alignedSize, MemoryConstants::pageSize2M);
        testAlignment(alignedSize - maxAmountOfWastedMemory + 1, MemoryConstants::pageSize2M);
        testAlignment(alignedSize - maxAmountOfWastedMemory - 1, MemoryConstants::pageSize64k);
    }

    {
        const uint32_t alignedSize = 8 * MemoryConstants::megaByte;
        const uint32_t maxAmountOfWastedMemory = static_cast<uint32_t>(alignedSize * threshold);
        testAlignment(alignedSize, MemoryConstants::pageSize2M);
        testAlignment(alignedSize - maxAmountOfWastedMemory + 1, MemoryConstants::pageSize2M);
        testAlignment(alignedSize - maxAmountOfWastedMemory - 1, MemoryConstants::pageSize64k);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenBigAllocationWastingMaximumPossibleAmountOfMemorytWhenAllocationInDevicePoolIsCreatedThenStillUse2MbAlignment) {
    const uint32_t size = 200 * MemoryConstants::megaByte + 1; // almost entire 2MB page will be wasted
    testAlignment(size, MemoryConstants::pageSize2M);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAtLeast2MbAllocationWhenAllocationInDevicePoolIsCreatedThenUse2MbAlignment) {
    const uint32_t size = 2 * MemoryConstants::megaByte;

    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(-1);
        const uint32_t expectedAlignment = 2 * MemoryConstants::megaByte;
        testAlignment(size, expectedAlignment);
        testAlignment(2 * size, expectedAlignment);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(0);
        const uint32_t expectedAlignment = MemoryConstants::pageSize64k;
        testAlignment(size, expectedAlignment);
        testAlignment(2 * size, expectedAlignment);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(1);
        const uint32_t expectedAlignment = 2 * MemoryConstants::megaByte;
        testAlignment(size, expectedAlignment);
        testAlignment(2 * size, expectedAlignment);
    }
}

HWTEST_F(WddmMemoryManagerSimpleTest, givenLinearStreamWhenItIsAllocatedThenItIsInLocalMemoryHasCpuPointerAndHasStandardHeap64kbAsGpuAddress) {
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties({mockRootDeviceIndex, 4096u, AllocationType::linearStream, mockDeviceBitfield});

    ASSERT_NE(nullptr, graphicsAllocation);
    EXPECT_EQ(MemoryPool::localMemory, graphicsAllocation->getMemoryPool());
    EXPECT_NE(nullptr, graphicsAllocation->getUnderlyingBuffer());
    EXPECT_TRUE(graphicsAllocation->isLocked());
    auto gpuAddress = graphicsAllocation->getGpuAddress();
    auto gpuAddressEnd = gpuAddress + 4096u;
    auto &partition = wddm->getGfxPartition();

    if (is64bit) {
        auto gmmHelper = memoryManager->getGmmHelper(graphicsAllocation->getRootDeviceIndex());
        EXPECT_GE(gpuAddress, gmmHelper->canonize(partition.Standard64KB.Base));
        EXPECT_LE(gpuAddressEnd, gmmHelper->canonize(partition.Standard64KB.Limit));
    } else {
        EXPECT_GE(gpuAddress, 0ull);
        EXPECT_LE(gpuAddress, UINT32_MAX);

        EXPECT_GE(gpuAddressEnd, 0ull);
        EXPECT_LE(gpuAddressEnd, UINT32_MAX);
    }

    EXPECT_EQ(graphicsAllocation->getAllocationType(), AllocationType::linearStream);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenNotSetUseSystemMemoryWhenGraphicsAllocationInDevicePoolIsAllocatedThenLocalMemoryAllocationHasCorrectStorageInfo) {
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.memoryBanks = 0x1;
    allocData.storageInfo.pageTablesVisibility = 0x2;
    allocData.storageInfo.cloningOfPageTables = false;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);

    EXPECT_EQ(allocData.storageInfo.memoryBanks, allocation->storageInfo.memoryBanks);
    EXPECT_EQ(allocData.storageInfo.pageTablesVisibility, allocation->storageInfo.pageTablesVisibility);
    EXPECT_FALSE(allocation->storageInfo.cloningOfPageTables);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenEnabledLocalMemoryAndUseSytemMemoryWhenGraphicsAllocationInDevicePoolIsAllocatedThenNullptrIsReturned) {
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.useSystemMemory = true;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::RetryInNonDevicePool, status);
}

TEST_F(WddmMemoryManagerSimpleTest, givenEnabledLocalMemoryAndAllowed32BitWhen32BitIsNotForcedThenGraphicsAllocationInDevicePoolReturnsLocalMemoryAllocation) {
    const bool localMemoryEnabled = true;

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allow32Bit = true;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenEnabledLocalMemoryWhenAllocateFailsThenGraphicsAllocationInDevicePoolReturnsError) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;

    wddm->callBaseDestroyAllocations = false;
    wddm->createAllocationStatus = STATUS_NO_MEMORY;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenEnabledLocalMemoryWhenAllocateFailsThenGraphicsAllocationInPhysicalLocalDeviceMemoryReturnsError) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;

    wddm->callBaseDestroyAllocations = false;
    wddm->createAllocationStatus = STATUS_NO_MEMORY;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocatePhysicalLocalDeviceMemoryThenLocalMemoryAllocationHasCorrectStorageInfoAndNoGpuAddress) {
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.memoryBanks = 0x1;
    allocData.storageInfo.pageTablesVisibility = 0x2;
    allocData.storageInfo.cloningOfPageTables = false;
    allocData.flags.flushL3 = true;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_NE(nullptr, allocation);

    EXPECT_EQ(allocData.storageInfo.memoryBanks, allocation->storageInfo.memoryBanks);
    EXPECT_EQ(allocData.storageInfo.pageTablesVisibility, allocation->storageInfo.pageTablesVisibility);
    EXPECT_FALSE(allocation->storageInfo.cloningOfPageTables);
    EXPECT_EQ(0u, allocation->getGpuAddress());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocatePhysicalLocalDeviceMemoryWithMultiStorageThenLocalMemoryAllocationHasCorrectStorageInfoAndNoGpuAddress) {
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize64k * 4;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.memoryBanks = 0b11;
    allocData.storageInfo.pageTablesVisibility = 0x2;
    allocData.storageInfo.cloningOfPageTables = false;
    allocData.flags.flushL3 = true;
    allocData.storageInfo.multiStorage = true;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_NE(nullptr, allocation);

    EXPECT_EQ(allocData.storageInfo.memoryBanks, allocation->storageInfo.memoryBanks);
    EXPECT_EQ(allocData.storageInfo.pageTablesVisibility, allocation->storageInfo.pageTablesVisibility);
    EXPECT_FALSE(allocation->storageInfo.cloningOfPageTables);
    EXPECT_EQ(0u, allocation->getGpuAddress());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocatePhysicalLocalDeviceMemoryWithMultiBanksThenLocalMemoryAllocationHasCorrectStorageInfoAndNoGpuAddress) {
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize64k * 4;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.memoryBanks = 0b11;
    allocData.storageInfo.pageTablesVisibility = 0x2;
    allocData.storageInfo.cloningOfPageTables = false;
    allocData.flags.flushL3 = true;
    allocData.storageInfo.multiStorage = false;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_NE(nullptr, allocation);

    EXPECT_EQ(allocData.storageInfo.memoryBanks, allocation->storageInfo.memoryBanks);
    EXPECT_EQ(allocData.storageInfo.pageTablesVisibility, allocation->storageInfo.pageTablesVisibility);
    EXPECT_FALSE(allocation->storageInfo.cloningOfPageTables);
    EXPECT_EQ(0u, allocation->getGpuAddress());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenResourceTagInStorageInfoWhenAllocatePhysicalDeviceMemoryThenResourceTagIsPropagated) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableResourceTags.set(1);

    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    AllocationData allocationData{};
    allocationData.size = MemoryConstants::pageSize;
    allocationData.type = AllocationType::buffer;
    strcpy_s(allocationData.storageInfo.resourceTag, sizeof(allocationData.storageInfo.resourceTag), "TESTBUF");

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocatePhysicalDeviceMemory(allocationData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_STREQ("TESTBUF", allocation->storageInfo.resourceTag);

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0, compareResourceTag(gmmResourceParams, "TESTBUF"));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenResourceTagInStorageInfoWhenAllocateMemoryByKMDThenResourceTagIsPropagated) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableResourceTags.set(1);

    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    AllocationData allocationData{};
    allocationData.size = MemoryConstants::pageSize;
    allocationData.type = AllocationType::buffer;
    strcpy_s(allocationData.storageInfo.resourceTag, sizeof(allocationData.storageInfo.resourceTag), "TESTBUF");

    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);

    EXPECT_STREQ("TESTBUF", allocation->storageInfo.resourceTag);

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0, compareResourceTag(gmmResourceParams, "TESTBUF"));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenResourceTagInStorageInfoWhenAllocateHugeGraphicsMemoryThenResourceTagIsPropagated) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableResourceTags.set(1);

    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocationData{};
    allocationData.size = 4 * memoryManager->hugeGfxMemoryChunkSize;
    allocationData.type = AllocationType::buffer;
    strcpy_s(allocationData.storageInfo.resourceTag, sizeof(allocationData.storageInfo.resourceTag), "HUGEBUF");

    auto allocation = memoryManager->allocateHugeGraphicsMemory(allocationData, false);
    EXPECT_NE(nullptr, allocation);

    EXPECT_EQ(4u, allocation->getNumGmms());
    EXPECT_STREQ("HUGEBUF", allocation->storageInfo.resourceTag);

    for (auto gmmId = 0u; gmmId < allocation->getNumGmms(); ++gmmId) {
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getGmm(gmmId)->resourceParamsData.data());
        EXPECT_EQ(0, compareResourceTag(gmmResourceParams, "HUGEBUF")) << "GMM index " << gmmId;
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenResourceTagInStorageInfoWhenAllocateGraphicsMemoryForNonSvmHostPtrThenResourceTagIsPropagated) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableResourceTags.set(1);

    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    void *hostPtr = reinterpret_cast<void *>(0x10000);
    AllocationData allocationData{};
    allocationData.size = MemoryConstants::pageSize;
    allocationData.hostPtr = hostPtr;
    allocationData.type = AllocationType::externalHostPtr;
    strcpy_s(allocationData.storageInfo.resourceTag, sizeof(allocationData.storageInfo.resourceTag), "HOSTPTR");

    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);

    EXPECT_STREQ("HOSTPTR", allocation->storageInfo.resourceTag);

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0, compareResourceTag(gmmResourceParams, "HOSTPTR"));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenResourceTagInStorageInfoWhenAllocateGraphicsMemoryWithHostPtrThenResourceTagIsPropagated) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableResourceTags.set(1);

    memoryManager.reset(new MockWddmMemoryManager(false, false, executionEnvironment));
    void *hostPtr = reinterpret_cast<void *>(0x1000);
    AllocationData allocationData{};
    allocationData.size = MemoryConstants::pageSize;
    allocationData.hostPtr = hostPtr;
    allocationData.type = AllocationType::externalHostPtr;
    strcpy_s(allocationData.storageInfo.resourceTag, sizeof(allocationData.storageInfo.resourceTag), "HSTMEM");

    auto allocation = memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);

    EXPECT_STREQ("HSTMEM", allocation->storageInfo.resourceTag);

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0, compareResourceTag(gmmResourceParams, "HSTMEM"));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenResourceTagInStorageInfoWhenAllocate32BitGraphicsMemoryImplThenResourceTagIsPropagated) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableResourceTags.set(1);

    class MockWddmMemoryManagerWith32Bit : public MockWddmMemoryManager {
      public:
        using MockWddmMemoryManager::allocate32BitGraphicsMemoryImpl;
        using MockWddmMemoryManager::MockWddmMemoryManager;
    };

    auto mockMemoryManager = std::make_unique<MockWddmMemoryManagerWith32Bit>(false, false, executionEnvironment);
    AllocationData allocationData{};
    allocationData.size = MemoryConstants::pageSize;
    allocationData.type = AllocationType::kernelIsa;
    strcpy_s(allocationData.storageInfo.resourceTag, sizeof(allocationData.storageInfo.resourceTag), "KERNLISA");

    auto allocation = mockMemoryManager->allocate32BitGraphicsMemoryImpl(allocationData);
    EXPECT_NE(nullptr, allocation);

    EXPECT_STREQ("KERNLISA", allocation->storageInfo.resourceTag);

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0, compareResourceTag(gmmResourceParams, "KERNLISA"));

    mockMemoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, whenMemoryIsAllocatedInLocalMemoryThenTheAllocationNeedsMakeResidentBeforeLock) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_TRUE(allocation->needsMakeResidentBeforeLock());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationWithHighPriorityWhenMemoryIsAllocatedInLocalMemoryThenSetAllocationPriorityIsCalledWithHighPriority) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    AllocationType highPriorityTypes[] = {
        AllocationType::kernelIsa,
        AllocationType::kernelIsaInternal,
        AllocationType::commandBuffer,
        AllocationType::internalHeap,
        AllocationType::linearStream

    };
    for (auto &allocationType : highPriorityTypes) {

        MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
        AllocationData allocData;
        allocData.allFlags = 0;
        allocData.size = MemoryConstants::pageSize;
        allocData.flags.allocateMemory = true;
        allocData.type = allocationType;

        auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status));
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        EXPECT_EQ(1u, wddm->setAllocationPriorityResult.called);
        EXPECT_EQ(DXGI_RESOURCE_PRIORITY_HIGH, wddm->setAllocationPriorityResult.uint64ParamPassed);

        wddm->setAllocationPriorityResult.called = 0u;
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenAllocationWithoutHighPriorityWhenMemoryIsAllocatedInLocalMemoryThenSetAllocationPriorityIsCalledWithNormalPriority) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(1u, wddm->setAllocationPriorityResult.called);
    EXPECT_EQ(static_cast<uint64_t>(DXGI_RESOURCE_PRIORITY_NORMAL), wddm->setAllocationPriorityResult.uint64ParamPassed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenSetAllocationPriorityFailureWhenMemoryIsAllocatedInLocalMemoryThenNullptrIsReturned) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.memoryBanks = 1u;

    wddm->callBaseSetAllocationPriority = false;
    wddm->setAllocationPriorityResult.success = false;

    auto *const bankSelector = memoryManager->getLocalMemoryUsageBankSelector(allocData.type, mockRootDeviceIndex);
    const auto usedLocalMemoryBefore = memoryManager->getUsedLocalMemorySize(mockRootDeviceIndex);
    const auto occupiedBankMemoryBefore = bankSelector->getOccupiedMemorySizeForBank(0u);

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status));
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
    EXPECT_EQ(usedLocalMemoryBefore, memoryManager->getUsedLocalMemorySize(mockRootDeviceIndex));
    EXPECT_EQ(occupiedBankMemoryBefore, bankSelector->getOccupiedMemorySizeForBank(0u));
}

TEST_F(WddmMemoryManagerSimpleTest, givenSetAllocationPriorityFailureWhenMemoryIsAllocatedInLocalPhysicalMemoryThenNullptrIsReturned) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.memoryBanks = 1u;

    wddm->callBaseSetAllocationPriority = false;
    wddm->setAllocationPriorityResult.success = false;

    auto *const bankSelector = memoryManager->getLocalMemoryUsageBankSelector(allocData.type, mockRootDeviceIndex);
    const auto usedLocalMemoryBefore = memoryManager->getUsedLocalMemorySize(mockRootDeviceIndex);
    const auto occupiedBankMemoryBefore = bankSelector->getOccupiedMemorySizeForBank(0u);

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
    EXPECT_EQ(usedLocalMemoryBefore, memoryManager->getUsedLocalMemorySize(mockRootDeviceIndex));
    EXPECT_EQ(occupiedBankMemoryBefore, bankSelector->getOccupiedMemorySizeForBank(0u));
}

TEST_F(WddmMemoryManagerSimpleTest, givenSvmGpuAllocationWhenHostPtrProvidedThenUseHostPtrAsGpuVa) {
    size_t size = 2 * MemoryConstants::megaByte;
    AllocationProperties properties{mockRootDeviceIndex, false, size, AllocationType::svmGpu, false, mockDeviceBitfield};
    properties.alignment = size;
    void *svmPtr = reinterpret_cast<void *>(2 * size);
    memoryManager->localMemorySupported[properties.rootDeviceIndex] = true;
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties, svmPtr));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(nullptr, allocation->getDriverAllocatedCpuPtr());
    EXPECT_EQ(svmPtr, reinterpret_cast<void *>(allocation->getGpuAddress()));
    EXPECT_EQ(nullptr, allocation->getReservedAddressPtr());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, given32BitAllocationOfBufferWhenItIsAllocatedThenItHas32BitGpuPointer) {
    if constexpr (is64bit) {
        GTEST_SKIP();
    }
    AllocationType allocationTypes[] = {AllocationType::buffer,
                                        AllocationType::sharedBuffer,
                                        AllocationType::scratchSurface,
                                        AllocationType::privateSurface};

    for (auto &allocationType : allocationTypes) {
        size_t size = 2 * MemoryConstants::kiloByte;
        auto alignedSize = alignUp(size, MemoryConstants::pageSize64k);
        AllocationProperties properties{mockRootDeviceIndex, size, allocationType, mockDeviceBitfield};
        memoryManager->localMemorySupported[properties.rootDeviceIndex] = true;
        auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties, nullptr));
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(alignedSize, allocation->getUnderlyingBufferSize());
        EXPECT_EQ(nullptr, allocation->getUnderlyingBuffer());
        EXPECT_EQ(nullptr, allocation->getDriverAllocatedCpuPtr());

        EXPECT_NE(nullptr, allocation->getReservedAddressPtr());
        EXPECT_EQ(alignedSize + 2 * MemoryConstants::megaByte, allocation->getReservedAddressSize());
        EXPECT_EQ(castToUint64(allocation->getReservedAddressPtr()), allocation->getGpuAddress());
        EXPECT_EQ(0u, allocation->getGpuAddress() % 2 * MemoryConstants::megaByte);

        EXPECT_GE(allocation->getGpuAddress(), 0u);
        EXPECT_LE(allocation->getGpuAddress(), MemoryConstants::max32BitAddress);

        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(WddmMemoryManagerSimpleTest, givenLocalMemoryAllocationAndRequestedSizeIsHugeThenResultAllocationIsSplit) {
    givenLocalMemoryAllocationAndRequestedSizeIsHugeThenResultAllocationIsSplit<is32bit>();
}

TEST_F(WddmMemoryManagerSimpleTest, givenLockableLocalMemoryAllocationSplitIntoManyGmmsWhenLockingItThenNullptrIsReturnedAndNoHandleIsLocked) {
    wddm->init();
    wddm->mapGpuVaStatus = true;
    VariableBackup<bool> restorer{&wddm->callBaseMapGpuVa, false};

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    memoryManager->hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.isLockable = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_EQ(2u, allocation->getNumGmms());
    EXPECT_EQ(1u, allocation->storageInfo.getNumBanks());

    auto lockCallsBefore = wddm->lockResult.called;
    EXPECT_EQ(nullptr, memoryManager->lockResource(allocation));
    EXPECT_EQ(lockCallsBefore, wddm->lockResult.called);
    EXPECT_FALSE(allocation->isLocked());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenLocalMemoryAllocationColouredAcrossBanksWhenLockingItThenNullptrIsReturnedAndNoHandleIsLocked) {
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    allocation.memoryPool = MemoryPool::localMemory;
    allocation.storageInfo.memoryBanks = 0b11;
    allocation.storageInfo.multiStorage = true;
    allocation.storageInfo.isLockable = true;

    auto lockCallsBefore = wddm->lockResult.called;
    EXPECT_EQ(nullptr, memoryManager->lockResource(&allocation));
    EXPECT_EQ(lockCallsBefore, wddm->lockResult.called);
    EXPECT_FALSE(allocation.isLocked());
}

TEST_F(WddmMemoryManagerSimpleTest, givenLocalMemoryAllocationReplicatedAcrossBanksWhenLockingItThenWddmLockIsCalled) {
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper(), 2u);
    allocation.memoryPool = MemoryPool::localMemory;
    allocation.storageInfo.memoryBanks = 0b11;
    allocation.storageInfo.multiStorage = false;
    allocation.storageInfo.isLockable = true;

    auto lockCallsBefore = wddm->lockResult.called;
    memoryManager->lockResource(&allocation);
    EXPECT_EQ(lockCallsBefore + 1, wddm->lockResult.called);
}

TEST_F(WddmMemoryManagerSimpleTest, givenLockableLocalMemoryAllocationOfOneGigabyteWhenAllocatingInDevicePoolThenItIsNotSplit) {
    if (is32bit) {
        GTEST_SKIP();
    }
    wddm->init();
    wddm->mapGpuVaStatus = true;
    VariableBackup<bool> restorer{&wddm->callBaseMapGpuVa, false};

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    memoryManager->callBaseGetHugeGfxMemoryChunkSize = true;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = static_cast<size_t>(MemoryConstants::gigaByte);
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.isLockable = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_EQ(1u, allocation->getNumGmms());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenLockableLocalMemoryAllocationAboveSystemMemoryChunkSizeWhenAllocatingInDevicePoolThenItIsSplitAtSystemMemoryChunkSize) {
    if (is32bit) {
        GTEST_SKIP();
    }
    wddm->init();
    wddm->mapGpuVaStatus = true;
    VariableBackup<bool> restorer{&wddm->callBaseMapGpuVa, false};

    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    memoryManager->callBaseGetHugeGfxMemoryChunkSize = true;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = static_cast<size_t>(MemoryConstants::gigaByte * 13);
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.isLockable = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_EQ(4u, allocation->getNumGmms());

    const auto maxChunkSize = memoryManager->getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, false);
    uint64_t totalSizeFromGmms = 0u;
    for (uint32_t gmmId = 0u; gmmId < allocation->getNumGmms(); ++gmmId) {
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getGmm(gmmId)->resourceParamsData.data());
        EXPECT_LE(gmmResourceParams->BaseWidth64, maxChunkSize);
        totalSizeFromGmms += gmmResourceParams->BaseWidth64;
    }
    EXPECT_EQ(static_cast<uint64_t>(allocData.size), totalSizeFromGmms);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenImageAllocationAndRequestedSizeIsHugeThenResultAllocationIsNotSplit) {
    givenImageAllocationAndRequestedSizeIsHugeThenResultAllocationIsNotSplit<is32bit>();
}

HWTEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenCopyDebugSurfaceToMultiTileAllocationThenCallCopyMemoryToAllocation) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    size_t sourceAllocationSize = MemoryConstants::pageSize;

    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    AllocationType debugSurfaces[] = {AllocationType::debugContextSaveArea, AllocationType::debugSbaTrackingBuffer};

    for (auto type : debugSurfaces) {
        AllocationProperties debugSurfaceProperties{0, true, sourceAllocationSize, type, false, false, 0b11};
        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(debugSurfaceProperties);
        ASSERT_NE(nullptr, allocation);

        auto ret = memoryManager->copyMemoryToAllocation(allocation, 0, dataToCopy.data(), dataToCopy.size());
        EXPECT_TRUE(ret);
        EXPECT_EQ(0u, memoryManager->copyMemoryToAllocationBanksCalled);
        memoryManager->freeGraphicsMemory(allocation);
    }
}

HWTEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenCopyNotDebugSurfaceToMultiTileAllocationThenCallCopyMemoryToAllocationBanks) {
    size_t sourceAllocationSize = MemoryConstants::pageSize;
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    AllocationProperties props{0, true, sourceAllocationSize, AllocationType::kernelIsa, false, false, 0};
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(props);
    ASSERT_NE(nullptr, allocation);
    allocation->storageInfo.memoryBanks = 0b11;
    memoryManager->copyMemoryToAllocation(allocation, 0, dataToCopy.data(), dataToCopy.size());
    EXPECT_EQ(1u, memoryManager->copyMemoryToAllocationBanksCalled);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenMemsetMultiTileDebugSurfaceAllocationThenCallMemsetAllocation) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    size_t allocationSize = MemoryConstants::pageSize;
    int value = 0x42;

    AllocationType debugSurfaces[] = {AllocationType::debugContextSaveArea, AllocationType::debugSbaTrackingBuffer};

    for (auto type : debugSurfaces) {
        AllocationProperties debugSurfaceProperties{0, true, allocationSize, type, false, false, 0b11};
        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(debugSurfaceProperties);
        ASSERT_NE(nullptr, allocation);

        auto ret = memoryManager->memsetAllocation(allocation, 0, value, allocationSize);
        EXPECT_TRUE(ret);
        EXPECT_EQ(0u, memoryManager->memsetAllocationBanksCalled);
        memoryManager->freeGraphicsMemory(allocation);
    }
}

HWTEST_F(WddmMemoryManagerSimpleTest, givenWddmMemoryManagerWhenMemsetNotDebugSurfaceMultiTileAllocationThenCallMemsetAllocationBanks) {
    size_t allocationSize = MemoryConstants::pageSize;
    int value = 0x42;

    AllocationProperties props{0, true, allocationSize, AllocationType::kernelIsa, false, false, 0};
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(props);
    ASSERT_NE(nullptr, allocation);
    allocation->storageInfo.memoryBanks = 0b11;
    memoryManager->memsetAllocation(allocation, 0, value, allocationSize);
    EXPECT_EQ(1u, memoryManager->memsetAllocationBanksCalled);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST2_F(WddmMemoryManagerSimpleTest, givenPreferCompressionFlagWhenAllocating64kbAllocationThenCreateGmmWithAuxFlags, IsAtMostXeHpgCore) {
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();
    hwInfo->capabilityTable.ftrRenderCompressedBuffers = true;

    csr->pageTableManager = std::make_unique<MockGmmPageTableMngr>();
    auto nonCompressedAllocation = memoryManager->allocateGraphicsMemoryWithProperties({mockRootDeviceIndex, 1u, AllocationType::buffer, mockDeviceBitfield});
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(nonCompressedAllocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.RenderCompressed);

    AllocationProperties properties = {mockRootDeviceIndex, 1u, AllocationType::buffer, mockDeviceBitfield};
    properties.flags.preferCompressed = true;
    auto compressedAllocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);
    gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(compressedAllocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(1u, gmmResourceParams->Flags.Info.RenderCompressed);

    memoryManager->freeGraphicsMemory(nonCompressedAllocation);
    memoryManager->freeGraphicsMemory(compressedAllocation);
}

struct WddmWithMockedLock : public WddmMock {
    using WddmMock::WddmMock;

    void *lockResource(const D3DKMT_HANDLE &handle, bool applyMakeResidentPriorToLock, size_t size) override {
        if (handle < storageLocked.size()) {
            storageLocked.set(handle);
        }
        if (handleToFail == handle) {
            return nullptr;
        }
        return storages[handle];
    }
    std::bitset<4> storageLocked{};
    uint8_t storages[EngineLimits::maxHandleCount][MemoryConstants::pageSize64k] = {};
    D3DKMT_HANDLE handleToFail = std::numeric_limits<D3DKMT_HANDLE>::max();
};

TEST(WddmMemoryManagerCopyMemoryToAllocationBanksTest, givenAllocationWithMultiTilePlacementWhenCopyDataSpecificMemoryBanksThenLockOnlySpecificStorages) {
    uint8_t sourceData[32]{};
    size_t offset = 3;
    size_t sourceAllocationSize = sizeof(sourceData);
    auto hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrLocalMemory = true;

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.initGmm();
    auto wddm = new WddmWithMockedLock(*executionEnvironment.rootDeviceEnvironments[0]);
    wddm->init();
    MemoryManagerCreate<WddmMemoryManager> memoryManager(true, true, executionEnvironment);

    MockWddmAllocation mockAllocation(executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper());

    mockAllocation.storageInfo.memoryBanks = 0b1111;
    DeviceBitfield memoryBanksToCopy = 0b1010;
    mockAllocation.handles.resize(4);
    for (auto index = 0u; index < 4; index++) {
        wddm->storageLocked.set(index, false);
        if (mockAllocation.storageInfo.memoryBanks.test(index)) {
            mockAllocation.handles[index] = index;
        }
    }
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);
    auto ret = memoryManager.copyMemoryToAllocationBanks(&mockAllocation, offset, dataToCopy.data(), dataToCopy.size(), memoryBanksToCopy);
    EXPECT_TRUE(ret);

    EXPECT_FALSE(wddm->storageLocked.test(0));
    ASSERT_TRUE(wddm->storageLocked.test(1));
    EXPECT_FALSE(wddm->storageLocked.test(2));
    ASSERT_TRUE(wddm->storageLocked.test(3));
    EXPECT_EQ(0, memcmp(ptrOffset(wddm->storages[1], offset), dataToCopy.data(), dataToCopy.size()));
    EXPECT_EQ(0, memcmp(ptrOffset(wddm->storages[3], offset), dataToCopy.data(), dataToCopy.size()));
}

TEST(WddmMemoryManagerMemsetAllocationBanksTest, givenAllocationWithMultiTilePlacementWhenMemsetSpecificMemoryBanksThenLockOnlySpecificStorages) {
    size_t offset = 3;
    size_t allocationSize = 32;
    int value = 0x42;
    auto hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrLocalMemory = true;

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.initGmm();
    auto wddm = new WddmWithMockedLock(*executionEnvironment.rootDeviceEnvironments[0]);
    wddm->init();
    MemoryManagerCreate<WddmMemoryManager> memoryManager(true, true, executionEnvironment);

    MockWddmAllocation mockAllocation(executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper());

    mockAllocation.storageInfo.memoryBanks = 0b1111;
    DeviceBitfield memoryBanksToSet = 0b1010;
    mockAllocation.handles.resize(4);
    for (auto index = 0u; index < 4; index++) {
        wddm->storageLocked.set(index, false);
        if (mockAllocation.storageInfo.memoryBanks.test(index)) {
            mockAllocation.handles[index] = index;
        }
    }

    auto ret = memoryManager.memsetAllocationBanks(&mockAllocation, offset, value, allocationSize, memoryBanksToSet);
    EXPECT_TRUE(ret);

    EXPECT_FALSE(wddm->storageLocked.test(0));
    ASSERT_TRUE(wddm->storageLocked.test(1));
    EXPECT_FALSE(wddm->storageLocked.test(2));
    ASSERT_TRUE(wddm->storageLocked.test(3));

    auto ptr1 = ptrOffset(wddm->storages[1], offset);
    for (size_t i = 0; i < allocationSize; i++) {
        EXPECT_EQ(value, static_cast<uint8_t *>(ptr1)[i]) << "Bank 1, byte at index " << i << " mismatch";
    }

    auto ptr3 = ptrOffset(wddm->storages[3], offset);
    for (size_t i = 0; i < allocationSize; i++) {
        EXPECT_EQ(value, static_cast<uint8_t *>(ptr3)[i]) << "Bank 3, byte at index " << i << " mismatch";
    }
}

TEST(WddmMemoryManagerMemsetAllocationBanksTest, givenAllocationWhenLockResourceFailsThenMemsetAllocationBanksReturnsFalse) {
    size_t offset = 3;
    size_t allocationSize = 32;
    int value = 0x42;
    auto hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrLocalMemory = true;

    MockExecutionEnvironment executionEnvironment(&hwInfo);
    executionEnvironment.initGmm();
    auto wddm = new WddmWithMockedLock(*executionEnvironment.rootDeviceEnvironments[0]);
    wddm->init();
    MemoryManagerCreate<WddmMemoryManager> memoryManager(true, true, executionEnvironment);

    MockWddmAllocation mockAllocation(executionEnvironment.rootDeviceEnvironments[0]->getGmmHelper());

    mockAllocation.storageInfo.memoryBanks = 0b1111;
    DeviceBitfield memoryBanksToSet = 0b1111;
    mockAllocation.handles.resize(4);
    for (auto index = 0u; index < 4; index++) {
        wddm->storageLocked.set(index, false);
        if (mockAllocation.storageInfo.memoryBanks.test(index)) {
            mockAllocation.handles[index] = index;
        }
    }

    wddm->handleToFail = 2;

    auto ret = memoryManager.memsetAllocationBanks(&mockAllocation, offset, value, allocationSize, memoryBanksToSet);
    EXPECT_FALSE(ret);

    EXPECT_TRUE(wddm->storageLocked.test(0));
    EXPECT_TRUE(wddm->storageLocked.test(1));
    EXPECT_TRUE(wddm->storageLocked.test(2));  // Attempted to lock but failed
    EXPECT_FALSE(wddm->storageLocked.test(3)); // Never reached due to early return
}

class WddmMemoryManagerTest : public ::Test<GdiDllFixture> {
  public:
    void SetUp() override {
        ::Test<GdiDllFixture>::SetUp();
        rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex].get();
        wddm = static_cast<WddmMock *>(Wddm::createWddm(nullptr, *rootDeviceEnvironment));
        if (defaultHwInfo->capabilityTable.ftrRenderCompressedBuffers || defaultHwInfo->capabilityTable.ftrRenderCompressedImages) {
            GMM_TRANSLATIONTABLE_CALLBACKS dummyTTCallbacks = {};

            auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
            auto hwInfo = *defaultHwInfo;
            EngineInstancesContainer regularEngines = {
                {aub_stream::ENGINE_CCS, EngineUsage::regular}};

            memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                              PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

            for (auto engine : memoryManager->getRegisteredEngines(rootDeviceIndex)) {
                if (engine.getEngineUsage() == EngineUsage::regular) {
                    engine.commandStreamReceiver->pageTableManager.reset(GmmPageTableMngr::create(nullptr, 0, &dummyTTCallbacks, nullptr));
                }
            }
        }
        wddm->init();
        constexpr uint64_t heap32Base = (is32bit) ? 0x1000 : 0x800000000000;
        wddm->setHeap32(heap32Base, 1000 * MemoryConstants::pageSize - 1);

        rootDeviceEnvironment->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);

        memoryManager = std::make_unique<MockWddmMemoryManager>(executionEnvironment);
    }

    void TearDown() override {
        ::Test<GdiDllFixture>::TearDown();
    }

    MockExecutionEnvironment executionEnvironment{};
    RootDeviceEnvironment *rootDeviceEnvironment = nullptr;
    std::unique_ptr<MockWddmMemoryManager> memoryManager;
    WddmMock *wddm = nullptr;
    const uint32_t rootDeviceIndex = 0u;
};

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenSelectAlignmentWithInvalidStartAddressHintThenDefaultHeapAndAlignmentBasedOnSizeReturned) {
    const auto &gfxPartition = memoryManager->getGfxPartition(rootDeviceIndex);
    uint64_t maxHeapLimit = 0;
    for (uint32_t heapIndex = static_cast<uint32_t>(HeapIndex::heapInternalDeviceMemory); heapIndex < static_cast<uint32_t>(HeapIndex::totalHeaps); ++heapIndex) {
        maxHeapLimit = std::max(maxHeapLimit, gfxPartition->getHeapLimit(static_cast<HeapIndex>(heapIndex)));
    }

    uint64_t requiredStartAddress = maxHeapLimit + 64;

    size_t size = 16 * MemoryConstants::megaByte;
    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(MemoryConstants::pageSize2M, alignment);

    size = MemoryConstants::pageSize64k;
    heap = HeapIndex::heapStandard;
    alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);

    size = MemoryConstants::pageSize;
    heap = HeapIndex::heapStandard;
    alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenSelectAlignmentAndHeapWithValidStartAddressHintThenCorrectHeapAndAlignmentSizeReturned) {

    auto gfxPartition = new MockGfxPartition();
    gfxPartition->getHeapIndexAndPageSizeBasedOnAddressCalled = 0u;
    gfxPartition->callBaseGetHeapIndexAndPageSizeBasedOnAddress = false;
    gfxPartition->getHeapIndexAndPageSizeBasedOnAddressReturnTrue = true;

    memoryManager->gfxPartitions[0].reset(gfxPartition);

    HeapIndex heap = HeapIndex::heapStandard;
    uint64_t requiredStartAddress = 1234u;

    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize, &heap);
    EXPECT_EQ(1u, gfxPartition->getHeapIndexAndPageSizeBasedOnAddressCalled);
    EXPECT_EQ(heap, HeapIndex::heapStandard);
    EXPECT_EQ(alignment, MemoryConstants::pageSize);
}

TEST_F(WddmMemoryManagerTest, givenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledWhencreateWddmAllocationFailsThenGraphicsAllocationIsNotCreated) {
    char hostPtr[64];
    memoryManager->setDeferredDeleter(nullptr);
    setMapGpuVaFailConfigFcn(0, 1);

    AllocationData allocationData;
    allocationData.size = sizeof(hostPtr);
    allocationData.hostPtr = hostPtr;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_EQ(nullptr, allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTest, givenPhysicalHostMemoryMappingFailureWhenMultiGraphicsAllocationHasMappingsThenCleanupLoopRemovesThemAndPhysicalAllocationHasNoLiveMappings) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.flags.allocateMemory = true;
    allocationData.flags.useSystemMemory = true;
    allocationData.flags.isUSMHostAllocation = true;
    auto requestedGpuAddress = memoryManager->getGfxPartition(0)->getHeapMinimalAddress(HeapIndex::heapStandard64KB) + MemoryConstants::pageSize64k;
    uint64_t gpuRange = rootDeviceEnvironment->getGmmHelper()->canonize(requestedGpuAddress);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;

    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    ASSERT_NE(nullptr, allocation);
    ASSERT_EQ(MemoryManager::AllocationStatus::Success, status);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    MultiGraphicsAllocation multiGraphicsAllocations{1};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, true));
    EXPECT_NE(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));

    setMapGpuVaFailConfigFcn(0, 1);
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocations, allocation, gpuRange, allocationData.size, 0u, true));
    EXPECT_EQ(nullptr, multiGraphicsAllocations.getGraphicsAllocation(0));
    EXPECT_EQ(0u, allocation->getPhysicalMappingsInfo().liveMappingsCount);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTest, GivenGraphicsAllocationWhenAddAndRemoveAllocationToHostPtrManagerThenFragmentHasCorrectValues) {
    void *cpuPtr = (void *)0x30000;
    size_t size = 0x1000;
    uint64_t gpuPtr = 0x123;

    MockWddmAllocation gfxAllocation(rootDeviceEnvironment->getGmmHelper());
    HostPtrEntryKey key{cpuPtr, gfxAllocation.getRootDeviceIndex()};
    gfxAllocation.cpuPtr = cpuPtr;
    gfxAllocation.size = size;
    gfxAllocation.gpuPtr = gpuPtr;
    memoryManager->addAllocationToHostPtrManager(&gfxAllocation);
    auto fragment = memoryManager->getHostPtrManager()->getFragment(key);
    EXPECT_NE(fragment, nullptr);
    EXPECT_TRUE(fragment->driverAllocation);
    EXPECT_EQ(fragment->refCount, 1);
    EXPECT_EQ(fragment->fragmentCpuPointer, cpuPtr);
    EXPECT_EQ(fragment->fragmentSize, size);
    EXPECT_NE(fragment->osInternalStorage, nullptr);
    auto osHandle = static_cast<OsHandleWin *>(fragment->osInternalStorage);
    EXPECT_EQ(osHandle->gmm, gfxAllocation.getDefaultGmm());
    EXPECT_EQ(osHandle->gpuPtr, gpuPtr);
    EXPECT_EQ(osHandle->handle, gfxAllocation.handle);
    EXPECT_NE(fragment->residency, nullptr);

    FragmentStorage fragmentStorage = {};
    fragmentStorage.fragmentCpuPointer = cpuPtr;
    memoryManager->getHostPtrManager()->storeFragment(gfxAllocation.getRootDeviceIndex(), fragmentStorage);
    fragment = memoryManager->getHostPtrManager()->getFragment(key);
    EXPECT_EQ(fragment->refCount, 2);

    fragment->driverAllocation = false;
    memoryManager->removeAllocationFromHostPtrManager(&gfxAllocation);
    fragment = memoryManager->getHostPtrManager()->getFragment(key);
    EXPECT_EQ(fragment->refCount, 2);
    fragment->driverAllocation = true;

    memoryManager->removeAllocationFromHostPtrManager(&gfxAllocation);
    fragment = memoryManager->getHostPtrManager()->getFragment(key);
    EXPECT_EQ(fragment->refCount, 1);

    memoryManager->removeAllocationFromHostPtrManager(&gfxAllocation);
    fragment = memoryManager->getHostPtrManager()->getFragment(key);
    EXPECT_EQ(fragment, nullptr);
}

TEST_F(WddmMemoryManagerTest, WhenAllocatingGpuMemHostPtrThenCpuPtrAndGpuPtrAreSame) {
    // three pages
    void *ptr = alignedMalloc(3 * 4096, 4096);
    ASSERT_NE(nullptr, ptr);

    auto *gpuAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, MemoryConstants::pageSize}, ptr);
    // Should be same cpu ptr and gpu ptr
    EXPECT_EQ(ptr, gpuAllocation->getUnderlyingBuffer());

    memoryManager->freeGraphicsMemory(gpuAllocation);
    alignedFree(ptr);
}

TEST_F(WddmMemoryManagerTest, givenDefaultMemoryManagerWhenAllocateWithSizeIsCalledThenSharedHandleIsZero) {
    auto *gpuAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});

    auto wddmAllocation = static_cast<WddmAllocation *>(gpuAllocation);

    EXPECT_EQ(0u, wddmAllocation->peekSharedHandle());

    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenCreateFromSharedHandleIsCalledThenNonNullGraphicsAllocationIsReturned) {
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    void *gmmPtrArray[]{gmm->gmmResourceInfo.get()};
    setSizesFcn(gmmPtrArray, 1u, 1024u, 1u);

    AllocationProperties properties(0, false, 4096u, AllocationType::sharedBuffer, false, false, mockDeviceBitfield);

    auto *gpuAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    auto wddmAlloc = static_cast<WddmAllocation *>(gpuAllocation);
    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_EQ(RESOURCE_HANDLE, wddmAlloc->getResourceHandle());
    EXPECT_EQ(ALLOCATION_HANDLE, wddmAlloc->getDefaultHandle());

    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenCreateFromSharedHandleIsCalledThenNonNullGraphicsAllocationsAreReturned) {
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    std::unique_ptr<Gmm> gmm2(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, 4096u, 0, GmmResourceUsageType::oclImage, {}, gmmRequirements));
    void *gmmPtrArray[]{gmm->gmmResourceInfo.get(), gmm2->gmmResourceInfo.get()};
    setSizesFcn(gmmPtrArray, 2u, 1024u, 1u);

    for (uint32_t i = 0; i < 3; i++) {
        MockWddmMemoryManager::OsHandleData osHandleData{NT_ALLOCATION_HANDLE, i};
        AllocationProperties properties(0, false, 0u, AllocationType::sharedImage, false, 0);
        auto *gpuAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
        auto wddmAlloc = static_cast<WddmAllocation *>(gpuAllocation);
        ASSERT_NE(nullptr, gpuAllocation);
        EXPECT_EQ(NT_RESOURCE_HANDLE, wddmAlloc->getResourceHandle());
        EXPECT_EQ(NT_ALLOCATION_HANDLE, wddmAlloc->getDefaultHandle());
        EXPECT_EQ(AllocationType::sharedImage, wddmAlloc->getAllocationType());

        if (i % 2) {
            EXPECT_EQ(GMM_RESOURCE_USAGE_OCL_IMAGE, reinterpret_cast<MockGmmResourceInfo *>(wddmAlloc->getDefaultGmm()->gmmResourceInfo.get())->getResourceUsage());
        } else {
            EXPECT_EQ(GMM_RESOURCE_USAGE_OCL_BUFFER, reinterpret_cast<MockGmmResourceInfo *>(wddmAlloc->getDefaultGmm()->gmmResourceInfo.get())->getResourceUsage());
        }

        memoryManager->freeGraphicsMemory(gpuAllocation);
    }
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenCreateFromSharedHandleIsCalledWithUmKmDataTranslatorEnabledThenNonNullGraphicsAllocationIsReturned) {
    struct MockUmKmDataTranslator : UmKmDataTranslator {
        using UmKmDataTranslator::isEnabled;
    };

    std::unique_ptr<MockUmKmDataTranslator> translator = std::make_unique<MockUmKmDataTranslator>();
    translator->isEnabled = true;
    std::unique_ptr<NEO::HwDeviceIdWddm> hwDeviceId = std::make_unique<NEO::HwDeviceIdWddm>(wddm->hwDeviceId->getAdapter(),
                                                                                            wddm->hwDeviceId->getAdapterLuid(),
                                                                                            1u,
                                                                                            executionEnvironment.osEnvironment.get(),
                                                                                            std::move(translator));
    wddm->hwDeviceId.reset(hwDeviceId.release());

    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    void *gmmPtrArray[]{gmm->gmmResourceInfo.get()};
    setSizesFcn(gmmPtrArray, 1u, 1024u, 1u);

    MockWddmMemoryManager::OsHandleData osHandleData{NT_ALLOCATION_HANDLE};
    AllocationProperties properties(0, false, 0u, AllocationType::sharedImage, false, 0);
    auto *gpuAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    auto wddmAlloc = static_cast<WddmAllocation *>(gpuAllocation);
    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_EQ(NT_RESOURCE_HANDLE, wddmAlloc->getResourceHandle());
    EXPECT_EQ(NT_ALLOCATION_HANDLE, wddmAlloc->getDefaultHandle());
    EXPECT_EQ(AllocationType::sharedImage, wddmAlloc->getAllocationType());

    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenLockUnlockIsCalledThenReturnPtr) {
    auto alloc = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});

    auto ptr = memoryManager->lockResource(alloc);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(1u, wddm->lockResult.called);
    EXPECT_TRUE(wddm->lockResult.success);

    memoryManager->unlockResource(alloc);
    EXPECT_EQ(1u, wddm->unlockResult.called);
    EXPECT_TRUE(wddm->unlockResult.success);

    memoryManager->freeGraphicsMemory(alloc);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenFreeAllocFromSharedHandleIsCalledThenDestroyResourceHandle) {
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    void *gmmPtrArray[]{gmm->gmmResourceInfo.get()};
    setSizesFcn(gmmPtrArray, 1u, 1024u, 1u);

    AllocationProperties properties(0, false, 4096u, AllocationType::sharedBuffer, false, false, 0);
    auto gpuAllocation = (WddmAllocation *)memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_NE(nullptr, gpuAllocation);
    auto expectedDestroyHandle = gpuAllocation->getResourceHandle();
    EXPECT_NE(0u, expectedDestroyHandle);

    auto lastDestroyed = getMockLastDestroyedResHandleFcn();
    EXPECT_EQ(0u, lastDestroyed);

    memoryManager->freeGraphicsMemory(gpuAllocation);
    lastDestroyed = getMockLastDestroyedResHandleFcn();
    EXPECT_EQ(lastDestroyed, expectedDestroyHandle);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenAllocFromHostPtrIsCalledThenResourceHandleIsNotCreated) {
    auto size = 13u;
    auto hostPtr = reinterpret_cast<const void *>(0x10001);

    AllocationData allocationData{};
    allocationData.size = size;
    allocationData.hostPtr = hostPtr;
    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_EQ(0u, allocation->getResourceHandle());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerSizeZeroWhenCreateFromSharedHandleIsCalledThenUpdateSize) {
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    auto size = 4096u;
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, size, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    void *gmmPtrArray[]{gmm->gmmResourceInfo.get()};
    setSizesFcn(gmmPtrArray, 1u, 1024u, 1u);

    AllocationProperties properties(0, false, size, AllocationType::sharedBuffer, false, false, 0);
    auto *gpuAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_EQ(size, gpuAllocation->getUnderlyingBufferSize());
    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, whenOpenSharedHandleThenRegisterAllocationSize) {
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    auto size = 4096u;
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, size, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    void *gmmPtrArray[]{gmm->gmmResourceInfo.get()};
    setSizesFcn(gmmPtrArray, 1u, 1024u, 1u);

    auto usedSystemMemorySize = memoryManager->getUsedSystemMemorySize();
    AllocationProperties properties(0, false, size, AllocationType::sharedBuffer, false, false, 0);

    auto *gpuAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);

    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_EQ(size, gpuAllocation->getUnderlyingBufferSize());
    EXPECT_EQ(usedSystemMemorySize + size, memoryManager->getUsedSystemMemorySize());

    memoryManager->freeGraphicsMemory(gpuAllocation);
}

HWTEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenAllocateGraphicsMemoryWithSetAllocattionPropertisWithAllocationTypeBufferCompressedIsCalledThenIsRendeCompressedTrueAndGpuMappingIsSetWithGoodAddressRange) {
    void *ptr = reinterpret_cast<void *>(0x1001);
    auto size = MemoryConstants::pageSize;
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.ftrRenderCompressedBuffers = true;
    rootDeviceEnvironment->setHwInfoAndInitHelpers(&hwInfo);

    auto memoryManager = std::make_unique<MockWddmMemoryManager>(true, false, executionEnvironment);
    rootDeviceEnvironment->executionEnvironment.initializeMemoryManager();
    memoryManager->allocateGraphicsMemoryInNonDevicePool = true;

    MockAllocationProperties properties = {mockRootDeviceIndex, true, size, AllocationType::buffer, mockDeviceBitfield};
    properties.flags.preferCompressed = true;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties, ptr);

    ASSERT_NE(nullptr, allocation);
    EXPECT_TRUE(memoryManager->allocationGraphicsMemory64kbCreated);
    EXPECT_TRUE(allocation->getDefaultGmm()->isCompressionEnabled());
    if (is32bit && allocation->getDefaultGmm()->gmmResourceInfo->is64KBPageSuitable()) {
        auto gmmHelper = memoryManager->getGmmHelper(0);

        EXPECT_LE(gmmHelper->decanonize(allocation->getGpuAddress()), MemoryConstants::max32BitAddress);
    }

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(WddmMemoryManagerTest, givenInternalHeapOrLinearStreamTypeWhenAllocatingThenSetCorrectUsage) {
    auto memoryManager = std::make_unique<MockWddmMemoryManager>(true, false, executionEnvironment);

    rootDeviceEnvironment->executionEnvironment.initializeMemoryManager();

    {
        MockAllocationProperties properties = {mockRootDeviceIndex, true, 1, AllocationType::internalHeap, mockDeviceBitfield};

        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties, nullptr);

        ASSERT_NE(nullptr, allocation);
        EXPECT_TRUE(allocation->getDefaultGmm()->getResourceUsageType() == GmmResourceUsageType::oclStateHeapBuffer);

        memoryManager->freeGraphicsMemory(allocation);
    }

    {
        MockAllocationProperties properties = {mockRootDeviceIndex, true, 1, AllocationType::linearStream, mockDeviceBitfield};

        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties, nullptr);

        ASSERT_NE(nullptr, allocation);
        EXPECT_TRUE(allocation->getDefaultGmm()->getResourceUsageType() == GmmResourceUsageType::oclStateHeapBuffer);

        memoryManager->freeGraphicsMemory(allocation);
    }
}

HWTEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenAllocateGraphicsMemoryWithSetAllocattionPropertisWithAllocationTypeBufferIsCalledThenIsRendeCompressedFalseAndCorrectAddressRange) {
    void *ptr = reinterpret_cast<void *>(0x1001);
    auto size = MemoryConstants::pageSize;
    HardwareInfo hwInfo = *defaultHwInfo;
    hwInfo.capabilityTable.ftrRenderCompressedBuffers = true;
    rootDeviceEnvironment->setHwInfoAndInitHelpers(&hwInfo);

    auto memoryManager = std::make_unique<MockWddmMemoryManager>(false, false, executionEnvironment);
    memoryManager->allocateGraphicsMemoryInNonDevicePool = true;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockRootDeviceIndex, true, size, AllocationType::buffer, mockDeviceBitfield}, ptr);

    auto gfxPartition = memoryManager->getGfxPartition(mockRootDeviceIndex);
    D3DGPU_VIRTUAL_ADDRESS svmRangeMinimumAddress = gfxPartition->getHeapMinimalAddress(HeapIndex::heapSvm);
    D3DGPU_VIRTUAL_ADDRESS svmRangeMaximumAddress = gfxPartition->getHeapLimit(HeapIndex::heapSvm);

    ASSERT_NE(nullptr, allocation);
    EXPECT_FALSE(memoryManager->allocationGraphicsMemory64kbCreated);
    EXPECT_FALSE(allocation->getDefaultGmm()->isCompressionEnabled());
    auto gmmHelper = memoryManager->getGmmHelper(0);
    EXPECT_GE(gmmHelper->decanonize(allocation->getGpuAddress()), svmRangeMinimumAddress);
    EXPECT_LE(gmmHelper->decanonize(allocation->getGpuAddress()), svmRangeMaximumAddress);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenCreateFromSharedHandleFailsThenReturnNull) {
    MockWddmMemoryManager::OsHandleData osHandleData{1u};
    auto size = 4096u;
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, size, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    void *gmmPtrArray[]{gmm->gmmResourceInfo.get()};
    setSizesFcn(gmmPtrArray, 1u, 1024u, 1u);

    wddm->failOpenSharedHandle = true;

    AllocationProperties properties(0, false, size, AllocationType::sharedBuffer, false, false, 0);
    auto *gpuAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(nullptr, gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, GivenOffsetsWhenAllocatingGpuMemHostThenAllocatedOnlyIfInBounds) {
    MockWddmAllocation alloc(rootDeviceEnvironment->getGmmHelper()), allocOffset(rootDeviceEnvironment->getGmmHelper());
    // three pages
    void *ptr = reinterpret_cast<void *>(0x200000);

    size_t baseOffset = 1024;
    // misaligned buffer spanning across 3 pages
    auto *gpuAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, 2 * MemoryConstants::pageSize}, ptrOffset(ptr, baseOffset));
    // Should be same cpu ptr and gpu ptr
    EXPECT_EQ(ptrOffset(ptr, baseOffset), gpuAllocation->getUnderlyingBuffer());

    auto hostPtrManager = memoryManager->getHostPtrManager();

    auto fragment = hostPtrManager->getFragment({ptr, rootDeviceIndex});
    ASSERT_NE(nullptr, fragment);
    EXPECT_TRUE(fragment->refCount == 1);
    EXPECT_NE(fragment->osInternalStorage, nullptr);

    // offset by 3 pages, not in boundary
    auto fragment2 = hostPtrManager->getFragment({ptrOffset(ptr, 3 * MemoryConstants::pageSize), rootDeviceIndex});

    EXPECT_EQ(nullptr, fragment2);

    // offset by one page, still in boundary
    void *offsetPtr = ptrOffset(ptr, MemoryConstants::pageSize);
    auto *gpuAllocation2 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, MemoryConstants::pageSize}, offsetPtr);
    // Should be same cpu ptr and gpu ptr
    EXPECT_EQ(offsetPtr, gpuAllocation2->getUnderlyingBuffer());

    auto fragment3 = hostPtrManager->getFragment({offsetPtr, rootDeviceIndex});
    ASSERT_NE(nullptr, fragment3);

    EXPECT_TRUE(fragment3->refCount == 2);
    EXPECT_EQ(alloc.handle, allocOffset.handle);
    EXPECT_EQ(alloc.getUnderlyingBufferSize(), allocOffset.getUnderlyingBufferSize());
    EXPECT_EQ(alloc.getAlignedCpuPtr(), allocOffset.getAlignedCpuPtr());

    memoryManager->freeGraphicsMemory(gpuAllocation2);

    auto fragment4 = hostPtrManager->getFragment({ptr, rootDeviceIndex});
    ASSERT_NE(nullptr, fragment4);

    EXPECT_TRUE(fragment4->refCount == 1);

    memoryManager->freeGraphicsMemory(gpuAllocation);

    fragment4 = hostPtrManager->getFragment({ptr, rootDeviceIndex});
    EXPECT_EQ(nullptr, fragment4);
}

TEST_F(WddmMemoryManagerTest, WhenAllocatingGpuMemThenOsInternalStorageIsPopulatedCorrectly) {
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper());
    // three pages
    void *ptr = reinterpret_cast<void *>(0x200000);
    auto *gpuAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, 3 * MemoryConstants::pageSize}, ptr);
    // Should be same cpu ptr and gpu ptr
    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_EQ(ptr, gpuAllocation->getUnderlyingBuffer());

    auto fragment = memoryManager->getHostPtrManager()->getFragment({ptr, rootDeviceIndex});
    ASSERT_NE(nullptr, fragment);
    EXPECT_TRUE(fragment->refCount == 1);
    EXPECT_NE(static_cast<OsHandleWin *>(fragment->osInternalStorage)->handle, 0u);
    EXPECT_NE(static_cast<OsHandleWin *>(fragment->osInternalStorage)->gmm, nullptr);
    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, GivenAlignedPointerWhenAllocate32BitMemoryThenGmmCalledWithCorrectPointerAndSize) {
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper());
    uint32_t size = 4096;
    void *ptr = reinterpret_cast<void *>(4096);
    auto *gpuAllocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, size, ptr, AllocationType::buffer);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gpuAllocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(ptr, reinterpret_cast<void *>(gmmResourceParams->pExistingSysMem));
    EXPECT_EQ(size, gmmResourceParams->ExistingSysMemSize);
    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, GivenUnAlignedPointerAndSizeWhenAllocate32BitMemoryThenGmmCalledWithCorrectPointerAndSize) {
    MockWddmAllocation allocation(rootDeviceEnvironment->getGmmHelper());
    uint32_t size = 0x1001;
    void *ptr = reinterpret_cast<void *>(0x1001);
    auto *gpuAllocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, size, ptr, AllocationType::buffer);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gpuAllocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(reinterpret_cast<void *>(0x1000), reinterpret_cast<void *>(gmmResourceParams->pExistingSysMem));
    EXPECT_EQ(0x2000u, gmmResourceParams->ExistingSysMemSize);
    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, WhenInitializingWddmThenSystemSharedMemoryIsCorrect) {
    executionEnvironment.prepareRootDeviceEnvironments(4u);
    for (auto i = 0u; i < 4u; i++) {
        executionEnvironment.rootDeviceEnvironments[i]->osInterface.reset();
        auto mockWddm = Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[i].get());
        mockWddm->init();

        int64_t mem = memoryManager->getSystemSharedMemory(i);
        EXPECT_EQ(mem, 4249540608);
    }
}

TEST_F(WddmMemoryManagerTest, GivenBitnessWhenGettingMaxAddressThenCorrectAddressIsReturned) {
    uint64_t maxAddr = memoryManager->getMaxApplicationAddress();
    if (is32bit) {
        EXPECT_EQ(maxAddr, MemoryConstants::max32BitAppAddress);
    } else {
        EXPECT_EQ(maxAddr, MemoryConstants::max64BitAppAddress);
    }
}

TEST_F(WddmMemoryManagerTest, GivenNullptrWhenAllocating32BitMemoryThenAddressIsCorrect) {
    auto *gpuAllocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, 3 * MemoryConstants::pageSize, nullptr, AllocationType::buffer);

    ASSERT_NE(nullptr, gpuAllocation);

    auto gmmHelper = memoryManager->getGmmHelper(gpuAllocation->getRootDeviceIndex());
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapExternal)), gpuAllocation->getGpuAddress());
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapExternal)), gpuAllocation->getGpuAddress() + gpuAllocation->getUnderlyingBufferSize());

    EXPECT_EQ(0u, gpuAllocation->getFragmentCount());
    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, given32BitAllocationWhenItIsCreatedThenItHasNonZeroGpuAddressToPatch) {
    auto *gpuAllocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, 3 * MemoryConstants::pageSize, nullptr, AllocationType::buffer);

    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_NE(0llu, gpuAllocation->getGpuAddressToPatch());

    auto gmmHelper = memoryManager->getGmmHelper(gpuAllocation->getRootDeviceIndex());
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapExternal)), gpuAllocation->getGpuAddress());
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapExternal)), gpuAllocation->getGpuAddress() + gpuAllocation->getUnderlyingBufferSize());
    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, GivenMisalignedHostPtrWhenAllocating32BitMemoryThenTripleAllocationDoesNotOccur) {
    size_t misalignedSize = 0x2500;
    void *misalignedPtr = reinterpret_cast<void *>(0x12500);

    auto *gpuAllocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, misalignedSize, misalignedPtr, AllocationType::buffer);

    ASSERT_NE(nullptr, gpuAllocation);

    EXPECT_EQ(alignSizeWholePage(misalignedPtr, misalignedSize), gpuAllocation->getUnderlyingBufferSize());

    auto gmmHelper = memoryManager->getGmmHelper(gpuAllocation->getRootDeviceIndex());
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapExternal)), gpuAllocation->getGpuAddress());
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExternal)), gpuAllocation->getGpuAddress() + gpuAllocation->getUnderlyingBufferSize());

    EXPECT_EQ(0u, gpuAllocation->getFragmentCount());

    void *alignedPtr = alignDown(misalignedPtr, MemoryConstants::allocationAlignment);
    uint64_t offset = ptrDiff(misalignedPtr, alignedPtr);

    EXPECT_EQ(offset, gpuAllocation->getAllocationOffset());
    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, WhenAllocating32BitMemoryThenGpuBaseAddressIsCannonized) {
    auto *gpuAllocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, 3 * MemoryConstants::pageSize, nullptr, AllocationType::buffer);

    ASSERT_NE(nullptr, gpuAllocation);

    auto gmmHelper = memoryManager->getGmmHelper(gpuAllocation->getRootDeviceIndex());
    uint64_t cannonizedAddress = gmmHelper->canonize(memoryManager->getGfxPartition(0)->getHeapBase(MemoryManager::selectExternalHeap(gpuAllocation->isAllocatedInLocalMemoryPool())));
    EXPECT_EQ(cannonizedAddress, gpuAllocation->getGpuBaseAddress());

    memoryManager->freeGraphicsMemory(gpuAllocation);
}

TEST_F(WddmMemoryManagerTest, GivenThreeOsHandlesWhenAskedForDestroyAllocationsThenAllMarkedAllocationsAreDestroyed) {
    OsHandleStorage storage;
    void *pSysMem = reinterpret_cast<void *>(0x1000);
    uint32_t maxOsContextCount = 1u;

    auto osHandle0 = new OsHandleWin();
    auto osHandle1 = new OsHandleWin();
    auto osHandle2 = new OsHandleWin();

    storage.fragmentStorageData[0].osHandleStorage = osHandle0;
    storage.fragmentStorageData[0].residency = new ResidencyData(maxOsContextCount);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    osHandle0->handle = ALLOCATION_HANDLE;
    storage.fragmentStorageData[0].freeTheFragment = true;
    osHandle0->gmm = new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);

    storage.fragmentStorageData[1].osHandleStorage = osHandle1;
    osHandle1->handle = ALLOCATION_HANDLE;
    storage.fragmentStorageData[1].residency = new ResidencyData(maxOsContextCount);

    storage.fragmentStorageData[1].freeTheFragment = false;

    storage.fragmentStorageData[2].osHandleStorage = osHandle2;
    osHandle2->handle = ALLOCATION_HANDLE;
    storage.fragmentStorageData[2].freeTheFragment = true;
    osHandle2->gmm = new Gmm(rootDeviceEnvironment->getGmmHelper(), pSysMem, 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements);
    storage.fragmentStorageData[2].residency = new ResidencyData(maxOsContextCount);

    memoryManager->cleanOsHandles(storage, 0);

    auto destroyWithResourceHandleCalled = 0u;
    D3DKMT_DESTROYALLOCATION2 *ptrToDestroyAlloc2 = nullptr;

    getSizesFcn(destroyWithResourceHandleCalled, ptrToDestroyAlloc2);

    EXPECT_EQ(0u, ptrToDestroyAlloc2->Flags.SynchronousDestroy);
    EXPECT_EQ(1u, ptrToDestroyAlloc2->Flags.AssumeNotInUse);

    EXPECT_EQ(ALLOCATION_HANDLE, osHandle1->handle);

    delete storage.fragmentStorageData[1].osHandleStorage;
    delete storage.fragmentStorageData[1].residency;
}

TEST_F(WddmMemoryManagerTest, GivenNullptrWhenFreeingAllocationThenCrashDoesNotOccur) {
    EXPECT_NO_THROW(memoryManager->freeGraphicsMemory(nullptr));
}

TEST_F(WddmMemoryManagerTest, givenDefaultWddmMemoryManagerWhenAskedForAlignedMallocRestrictionsThenValueIsReturned) {
    AlignedMallocRestrictions *mallocRestrictions = memoryManager->getAlignedMallocRestrictions();
    ASSERT_NE(nullptr, mallocRestrictions);
    EXPECT_EQ(NEO::windowsMinAddress, mallocRestrictions->minAddress);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWhenCpuMemNotMeetRestrictionsThenReserveMemRangeForMap) {
    void *cpuPtr = reinterpret_cast<void *>(memoryManager->getAlignedMallocRestrictions()->minAddress - 0x1000);
    size_t size = 0x1000;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{0, false, size}, cpuPtr));

    void *expectReserve = reinterpret_cast<void *>(wddm->virtualAllocAddress);

    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(expectReserve, allocation->getReservedAddressPtr());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerTest, givenCpuMemNotMeetingRestrictionsWhenCreatingAllocationFailsThenUsedSystemMemoryIsUnchanged) {
    void *const cpuPtr = reinterpret_cast<void *>(memoryManager->getAlignedMallocRestrictions()->minAddress - 0x1000);
    const size_t size = 0x1000;
    const auto usedSystemMemoryBefore = memoryManager->getUsedSystemMemorySize();
    wddm->failCreateAllocation = true;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{0, false, size}, cpuPtr);

    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(usedSystemMemoryBefore, memoryManager->getUsedSystemMemorySize());
}

TEST_F(WddmMemoryManagerTest, givenManagerWithDisabledDeferredDeleterWhenMapGpuVaFailThenFailToCreateAllocation) {
    void *ptr = reinterpret_cast<void *>(0x1000);
    size_t size = 0x1000;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), ptr, size, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    memoryManager->setDeferredDeleter(nullptr);
    setMapGpuVaFailConfigFcn(0, 1);

    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(ptr)));
    WddmAllocation allocation(0, 1u /*num gmms*/, AllocationType::buffer, ptr, canonizedAddress, size, nullptr, MemoryPool::memoryNull, 0u, 1u);
    allocation.setDefaultGmm(std::move(gmm));
    bool ret = memoryManager->createWddmAllocation(&allocation, allocation.getAlignedCpuPtr());
    EXPECT_FALSE(ret);
}

TEST_F(WddmMemoryManagerTest, givenManagerWithEnabledDeferredDeleterWhenFirstMapGpuVaFailSecondAfterDrainSuccessThenCreateAllocation) {
    void *ptr = reinterpret_cast<void *>(0x10000);
    size_t size = 0x1000;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), ptr, size, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    MockDeferredDeleter *deleter = new MockDeferredDeleter;
    memoryManager->setDeferredDeleter(deleter);

    setMapGpuVaFailConfigFcn(0, 1);

    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(ptr)));
    WddmAllocation allocation(0, 1u /*num gmms*/, AllocationType::buffer, ptr, canonizedAddress, size, nullptr, MemoryPool::memoryNull, 0u, 1u);
    allocation.setDefaultGmm(std::move(gmm));
    bool ret = memoryManager->createWddmAllocation(&allocation, allocation.getAlignedCpuPtr());
    EXPECT_TRUE(ret);
    wddm->destroyAllocation(&allocation, nullptr);
}

TEST_F(WddmMemoryManagerTest, givenManagerWithEnabledDeferredDeleterWhenFirstAndMapGpuVaFailSecondAfterDrainFailThenFailToCreateAllocation) {
    void *ptr = reinterpret_cast<void *>(0x1000);
    size_t size = 0x1000;
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), ptr, size, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));

    MockDeferredDeleter *deleter = new MockDeferredDeleter;
    memoryManager->setDeferredDeleter(deleter);

    setMapGpuVaFailConfigFcn(0, 2);

    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(ptr)));
    WddmAllocation allocation(0, 1u /*num gmms*/, AllocationType::buffer, ptr, canonizedAddress, size, nullptr, MemoryPool::memoryNull, 0u, 1u);
    allocation.setDefaultGmm(std::move(gmm));
    bool ret = memoryManager->createWddmAllocation(&allocation, allocation.getAlignedCpuPtr());
    EXPECT_FALSE(ret);
}

TEST_F(WddmMemoryManagerTest, givenNullPtrAndSizePassedToCreateInternalAllocationWhenCallIsMadeThenAllocationIsCreatedIn32BitHeapInternal) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    auto wddmAllocation = static_cast<WddmAllocation *>(memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, MemoryConstants::pageSize, nullptr, AllocationType::internalHeap));
    ASSERT_NE(nullptr, wddmAllocation);
    auto gmmHelper = memoryManager->getGmmHelper(wddmAllocation->getRootDeviceIndex());
    EXPECT_EQ(wddmAllocation->getGpuBaseAddress(), gmmHelper->canonize(memoryManager->getInternalHeapBaseAddress(wddmAllocation->getRootDeviceIndex(), wddmAllocation->isAllocatedInLocalMemoryPool())));
    EXPECT_NE(nullptr, wddmAllocation->getUnderlyingBuffer());
    EXPECT_EQ(4096u, wddmAllocation->getUnderlyingBufferSize());
    EXPECT_NE((uint64_t)wddmAllocation->getUnderlyingBuffer(), wddmAllocation->getGpuAddress());
    auto cannonizedHeapBase = gmmHelper->canonize(memoryManager->getInternalHeapBaseAddress(rootDeviceIndex, wddmAllocation->isAllocatedInLocalMemoryPool()));
    auto cannonizedHeapEnd = gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(MemoryManager::selectInternalHeap(wddmAllocation->isAllocatedInLocalMemoryPool())));

    EXPECT_GT(wddmAllocation->getGpuAddress(), cannonizedHeapBase);
    EXPECT_LT(wddmAllocation->getGpuAddress() + wddmAllocation->getUnderlyingBufferSize(), cannonizedHeapEnd);

    EXPECT_NE(nullptr, wddmAllocation->getDriverAllocatedCpuPtr());
    EXPECT_TRUE(wddmAllocation->is32BitAllocation());
    memoryManager->freeGraphicsMemory(wddmAllocation);
}

TEST_F(WddmMemoryManagerTest, givenPtrAndSizePassedToCreateInternalAllocationWhenCallIsMadeThenAllocationIsCreatedIn32BitHeapInternal) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    auto ptr = reinterpret_cast<void *>(0x1000000);
    auto wddmAllocation = static_cast<WddmAllocation *>(memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, MemoryConstants::pageSize, ptr, AllocationType::internalHeap));
    ASSERT_NE(nullptr, wddmAllocation);
    auto gmmHelper = memoryManager->getGmmHelper(wddmAllocation->getRootDeviceIndex());
    EXPECT_EQ(wddmAllocation->getGpuBaseAddress(), gmmHelper->canonize(memoryManager->getInternalHeapBaseAddress(rootDeviceIndex, wddmAllocation->isAllocatedInLocalMemoryPool())));
    EXPECT_EQ(ptr, wddmAllocation->getUnderlyingBuffer());
    EXPECT_EQ(4096u, wddmAllocation->getUnderlyingBufferSize());
    EXPECT_NE((uint64_t)wddmAllocation->getUnderlyingBuffer(), wddmAllocation->getGpuAddress());

    auto cannonizedHeapBase = gmmHelper->canonize(memoryManager->getInternalHeapBaseAddress(rootDeviceIndex, wddmAllocation->isAllocatedInLocalMemoryPool()));
    auto cannonizedHeapEnd = gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(MemoryManager::selectInternalHeap(wddmAllocation->isAllocatedInLocalMemoryPool())));
    EXPECT_GT(wddmAllocation->getGpuAddress(), cannonizedHeapBase);
    EXPECT_LT(wddmAllocation->getGpuAddress() + wddmAllocation->getUnderlyingBufferSize(), cannonizedHeapEnd);

    EXPECT_EQ(nullptr, wddmAllocation->getDriverAllocatedCpuPtr());
    EXPECT_TRUE(wddmAllocation->is32BitAllocation());
    memoryManager->freeGraphicsMemory(wddmAllocation);
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWithNoRegisteredOsContextsWhenCallingIsMemoryBudgetExhaustedThenReturnFalse) {
    EXPECT_FALSE(memoryManager->isMemoryBudgetExhausted());
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerAnd32bitBuildThenSvmPartitionIsAlwaysInitialized) {
    if (is32bit) {
        EXPECT_EQ(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapSvm), MemoryConstants::max32BitAddress);
    }
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWithRegisteredOsContextWhenCallingIsMemoryBudgetExhaustedThenReturnFalse) {
    executionEnvironment.prepareRootDeviceEnvironments(3u);
    for (auto i = 0u; i < executionEnvironment.rootDeviceEnvironments.size(); i++) {
        executionEnvironment.rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment.rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment.initializeMemoryManager();
    memoryManager->allRegisteredEngines.resize(3);
    for (auto i = 0u; i < executionEnvironment.rootDeviceEnvironments.size(); i++) {
        executionEnvironment.rootDeviceEnvironments[i]->osInterface.reset();
        auto wddm = static_cast<WddmMock *>(Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[i].get()));
        wddm->init();
        executionEnvironment.rootDeviceEnvironments[i]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
    }
    std::unique_ptr<CommandStreamReceiver> csr(createCommandStream(executionEnvironment, 0u, 1));
    std::unique_ptr<CommandStreamReceiver> csr1(createCommandStream(executionEnvironment, 1u, 2));
    std::unique_ptr<CommandStreamReceiver> csr2(createCommandStream(executionEnvironment, 2u, 3));
    memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_RCS, EngineUsage::regular},
                                                                                                      PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo), 1));
    memoryManager->createAndRegisterOsContext(csr1.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_RCS, EngineUsage::regular},
                                                                                                       PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo), 2));
    memoryManager->createAndRegisterOsContext(csr2.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_RCS, EngineUsage::regular},
                                                                                                       PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo), 3));
    EXPECT_FALSE(memoryManager->isMemoryBudgetExhausted());
}

TEST_F(WddmMemoryManagerTest, givenWddmMemoryManagerWithRegisteredOsContextWithExhaustedMemoryBudgetWhenCallingIsMemoryBudgetExhaustedThenReturnTrue) {
    executionEnvironment.prepareRootDeviceEnvironments(3u);
    for (auto i = 0u; i < executionEnvironment.rootDeviceEnvironments.size(); i++) {
        executionEnvironment.rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment.rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment.initializeMemoryManager();
    memoryManager->allRegisteredEngines.resize(3);
    for (auto i = 0u; i < executionEnvironment.rootDeviceEnvironments.size(); i++) {
        executionEnvironment.rootDeviceEnvironments[i]->osInterface.reset();
        auto wddm = static_cast<WddmMock *>(Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[i].get()));
        wddm->init();
        executionEnvironment.rootDeviceEnvironments[i]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
    }
    std::unique_ptr<CommandStreamReceiver> csr(createCommandStream(executionEnvironment, 0u, 1));
    std::unique_ptr<CommandStreamReceiver> csr1(createCommandStream(executionEnvironment, 1u, 2));
    std::unique_ptr<CommandStreamReceiver> csr2(createCommandStream(executionEnvironment, 2u, 3));
    memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_RCS, EngineUsage::regular},
                                                                                                      PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo), 1));
    memoryManager->createAndRegisterOsContext(csr1.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_RCS, EngineUsage::regular},
                                                                                                       PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo), 2));
    memoryManager->createAndRegisterOsContext(csr2.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_RCS, EngineUsage::regular},
                                                                                                       PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo), 3));
    auto osContext = static_cast<OsContextWin *>(memoryManager->getRegisteredEngines(1)[0].osContext);
    osContext->getResidencyController().setMemoryBudgetExhausted();
    EXPECT_TRUE(memoryManager->isMemoryBudgetExhausted());
}

TEST_F(WddmMemoryManagerTest, givenLocalMemoryAllocationWhenCpuPointerNotMeetRestrictionsThenDontReserveMemRangeForMap) {
    const bool localMemoryEnabled = true;
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, localMemoryEnabled, executionEnvironment);
    void *cpuPtr = reinterpret_cast<void *>(memoryManager->getAlignedMallocRestrictions()->minAddress - 0x1000);
    size_t size = 0x1000;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties({mockRootDeviceIndex, size, AllocationType::buffer, mockDeviceBitfield}, cpuPtr));

    ASSERT_NE(nullptr, allocation);
    EXPECT_FALSE(MemoryPoolHelper::isSystemMemoryPool(allocation->getMemoryPool()));
    if (is32bit) {
        EXPECT_NE(nullptr, allocation->getReservedAddressPtr());
        EXPECT_EQ(alignUp(size, MemoryConstants::pageSize64k) + 2 * MemoryConstants::megaByte, allocation->getReservedAddressSize());
        EXPECT_EQ(allocation->getGpuAddress(), castToUint64(allocation->getReservedAddressPtr()));
    } else {
        EXPECT_EQ(nullptr, allocation->getReservedAddressPtr());
    }
    memoryManager->freeGraphicsMemory(allocation);
}

class WddmMemoryManagerSimpleTestWithLocalMemory : public WddmMemoryManagerTest {
  public:
    void SetUp() override {
        HardwareInfo localPlatformDevice = *defaultHwInfo;
        localPlatformDevice.featureTable.flags.ftrLocalMemory = true;
        executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(&localPlatformDevice);

        WddmMemoryManagerTest::SetUp();
        wddm->init();
    }
    void TearDown() override {
        WddmMemoryManagerTest::TearDown();
    }
    HardwareInfo localPlatformDevice = {};
    FeatureTable ftrTable = {};
};

TEST_F(WddmMemoryManagerSimpleTestWithLocalMemory, givenLocalMemoryAndImageOrSharedResourceWhenAllocateInDevicePoolIsCalledThenLocalMemoryAllocationAndAndStatusSuccessIsReturned) {
    memoryManager = std::make_unique<MockWddmMemoryManager>(false, true, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;

    ImageDescriptor imgDesc = {};
    imgDesc.imageWidth = 1;
    imgDesc.imageHeight = 1;
    imgDesc.imageType = ImageType::image2D;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    AllocationType types[] = {AllocationType::image,
                              AllocationType::sharedResourceCopy};

    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.preferCompressed = true;

    allocData.imgInfo = &imgInfo;

    for (uint32_t i = 0; i < arrayCount(types); i++) {
        allocData.type = types[i];
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        EXPECT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
        EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);
        EXPECT_TRUE(allocData.imgInfo->useLocalMemory);
        memoryManager->freeGraphicsMemory(allocation);
    }
}

class MockWddmMemoryManagerTest : public ::testing::Test {
  public:
    void SetUp() override {
        for (auto i = 0; i < 2; i++) {
            executionEnvironment.rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
            wddm = new WddmMock(*executionEnvironment.rootDeviceEnvironments[i].get());
            executionEnvironment.rootDeviceEnvironments[i]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
            executionEnvironment.rootDeviceEnvironments[i]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
        }
        executionEnvironment.initializeMemoryManager();
    }

    void TearDown() override {
    }

    WddmMock *wddm = nullptr;
    MockExecutionEnvironment executionEnvironment{nullptr, true, 2u};
    const uint32_t rootDeviceIndex = 1u;
};

TEST_F(MockWddmMemoryManagerTest, givenCreateOrReleaseDeviceSpecificMemResourcesWhenCreatingMemoryManagerObjectThenTheseMethodsAreEmpty) {
    wddm->init();
    MockWddmMemoryManager memoryManager(executionEnvironment);
    memoryManager.createDeviceSpecificMemResources(1);
    memoryManager.releaseDeviceSpecificMemResources(1);
}

TEST_F(MockWddmMemoryManagerTest, givenWddmMemoryManagerWhenVerifySharedHandleThenVerifySharedHandleIsCalled) {
    wddm->init();
    MockWddmMemoryManager memoryManager(executionEnvironment);
    osHandle handle = 1;
    memoryManager.verifyHandle(handle, rootDeviceIndex, false);
    EXPECT_EQ(0u, wddm->counterVerifyNTHandle);
    EXPECT_EQ(1u, wddm->counterVerifySharedHandle);
}

TEST_F(MockWddmMemoryManagerTest, givenWddmMemoryManagerWhenVerifyNTHandleThenVerifyNTHandleIsCalled) {
    wddm->init();
    MockWddmMemoryManager memoryManager(executionEnvironment);
    osHandle handle = 1;
    memoryManager.verifyHandle(handle, rootDeviceIndex, true);
    EXPECT_EQ(1u, wddm->counterVerifyNTHandle);
    EXPECT_EQ(0u, wddm->counterVerifySharedHandle);
}

TEST_F(MockWddmMemoryManagerTest, givenWddmMemoryManagerWhenIsNTHandleisCalledThenVerifyNTHandleisCalled) {
    wddm->init();
    MockWddmMemoryManager memoryManager(executionEnvironment);
    osHandle handle = 1;
    memoryManager.isNTHandle(handle, rootDeviceIndex);
    EXPECT_EQ(1u, wddm->counterVerifyNTHandle);
    EXPECT_EQ(0u, wddm->counterVerifySharedHandle);
}

TEST_F(MockWddmMemoryManagerTest, givenEnabled64kbpagesWhenCreatingGraphicsMemoryForBufferWithoutHostPtrThen64kbAddressIsAllocated) {
    DebugManagerStateRestore dbgRestore;
    wddm->init();
    debugManager.flags.Enable64kbpages.set(true);
    MemoryManagerCreate<WddmMemoryManager> memoryManager64k(true, false, executionEnvironment);
    EXPECT_EQ(0U, wddm->createAllocationResult.called);

    GraphicsAllocation *galloc = memoryManager64k.allocateGraphicsMemoryWithProperties({rootDeviceIndex, MemoryConstants::pageSize64k, AllocationType::bufferHostMemory, mockDeviceBitfield});
    EXPECT_NE(0U, wddm->createAllocationResult.called);
    EXPECT_NE(nullptr, galloc);
    EXPECT_EQ(true, galloc->isLocked());
    EXPECT_NE(nullptr, galloc->getUnderlyingBuffer());
    EXPECT_EQ(0u, (uintptr_t)galloc->getUnderlyingBuffer() % MemoryConstants::pageSize64k);
    EXPECT_EQ(0u, (uintptr_t)galloc->getGpuAddress() % MemoryConstants::pageSize64k);
    memoryManager64k.freeGraphicsMemory(galloc);
}

TEST_F(MockWddmMemoryManagerTest, givenWddmMemoryManagerWhenGettingLargeHostAllocationAlignmentThen64KbIsReturnedOnlyWhen64kbPagesAreEnabled) {
    wddm->init();
    MemoryManagerCreate<WddmMemoryManager> memoryManager64k(true, false, executionEnvironment);
    MemoryManagerCreate<WddmMemoryManager> memoryManager4k(false, false, executionEnvironment);
    EXPECT_EQ(MemoryConstants::pageSize64k, memoryManager64k.getLargeHostAllocationAlignment(rootDeviceIndex));
    EXPECT_EQ(MemoryConstants::pageSize2M, memoryManager4k.getLargeHostAllocationAlignment(rootDeviceIndex));
}

HWTEST_F(MockWddmMemoryManagerTest, givenEnabled64kbPagesWhenAllocationIsCreatedWithSizeSmallerThan64kbThenGraphicsAllocationsHas64kbAlignedUnderlyingSize) {
    DebugManagerStateRestore dbgRestore;
    wddm->init();
    debugManager.flags.Enable64kbpages.set(true);
    debugManager.flags.EnableCpuCacheForResources.set(0);
    MockWddmMemoryManager memoryManager(true, false, executionEnvironment);
    AllocationData allocationData;
    allocationData.size = 1u;
    allocationData.rootDeviceIndex = rootDeviceIndex;

    auto graphicsAllocation = memoryManager.allocateGraphicsMemory64kb(allocationData);

    EXPECT_NE(nullptr, graphicsAllocation);
    EXPECT_EQ(MemoryConstants::pageSize64k, graphicsAllocation->getUnderlyingBufferSize());
    EXPECT_NE(0llu, graphicsAllocation->getGpuAddress());
    EXPECT_NE(nullptr, graphicsAllocation->getUnderlyingBuffer());
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(graphicsAllocation->getDefaultGmm()->resourceParamsData.data());
    EXPECT_EQ(MockCacheSettingsHelper::isCpuCachingOfDeviceBuffersAllowed(*executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]), gmmResourceParams->Flags.Info.Cacheable);

    memoryManager.freeGraphicsMemory(graphicsAllocation);
}

TEST_F(MockWddmMemoryManagerTest, givenWddmWhenallocateGraphicsMemory64kbThenLockResultAndmapGpuVirtualAddressIsCalled) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.Enable64kbpages.set(true);
    wddm->init();
    MockWddmMemoryManager memoryManager64k(executionEnvironment);
    uint32_t lockCount = wddm->lockResult.called;
    uint32_t mapGpuVirtualAddressResult = wddm->mapGpuVirtualAddressResult.called;
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    GraphicsAllocation *galloc = memoryManager64k.allocateGraphicsMemory64kb(allocationData);
    EXPECT_EQ(lockCount + 1, wddm->lockResult.called);
    EXPECT_EQ(mapGpuVirtualAddressResult + 1, wddm->mapGpuVirtualAddressResult.called);

    EXPECT_NE(nullptr, wddm->mapGpuVirtualAddressResult.cpuPtrPassed);
    memoryManager64k.freeGraphicsMemory(galloc);
}

TEST_F(WddmMemoryManagerSimpleTest, givenNullPdhInterfaceWhenGettingCurrentUsedMemoryThenReturnsZero) {
    wddm->init();
    auto testMemoryManager = std::make_unique<MockWddmMemoryManager>(executionEnvironment);

    testMemoryManager->pdhInterface.reset();

    const uint32_t rootDeviceIndex = 0u;
    const uint32_t deviceBitfield = 1u;

    EXPECT_EQ(0u, testMemoryManager->getCurrentUsedLocalMemorySize(rootDeviceIndex, deviceBitfield));
    EXPECT_EQ(0u, testMemoryManager->getCurrentUsedSystemSharedMemorySize(rootDeviceIndex));
}

TEST_F(WddmMemoryManagerSimpleTest, givenMockPdhInterfaceWhenGettingCurrentUsedMemoryThenExpectValidResult) {
    wddm->init();
    auto testMemoryManager = std::make_unique<MockWddmMemoryManager>(executionEnvironment);

    auto mockPdh = std::make_unique<MockPdhInterface>();
    auto *mockPdhPtr = mockPdh.get();
    testMemoryManager->pdhInterface = std::move(mockPdh);

    const uint32_t rootDeviceIndex = 0u;
    const uint32_t deviceBitfield = 1u;

    mockPdhPtr->mockReturnValue = 4 * MemoryConstants::gigaByte;
    auto result = testMemoryManager->getCurrentUsedLocalMemorySize(rootDeviceIndex, deviceBitfield);

    EXPECT_EQ(4 * MemoryConstants::gigaByte, result);
    EXPECT_EQ(1u, mockPdhPtr->getCurrentMemoryUsageCallCount);
    EXPECT_EQ(rootDeviceIndex, mockPdhPtr->lastRootDeviceIndex);
    EXPECT_TRUE(mockPdhPtr->lastDedicatedCounter);

    mockPdhPtr->mockReturnValue = 2 * MemoryConstants::gigaByte;
    mockPdhPtr->getCurrentMemoryUsageCallCount = 0;

    result = testMemoryManager->getCurrentUsedSystemSharedMemorySize(rootDeviceIndex);
    EXPECT_EQ(2 * MemoryConstants::gigaByte, result);
    EXPECT_EQ(1u, mockPdhPtr->getCurrentMemoryUsageCallCount);
    EXPECT_EQ(rootDeviceIndex, mockPdhPtr->lastRootDeviceIndex);
    EXPECT_FALSE(mockPdhPtr->lastDedicatedCounter);
}

TEST_F(MockWddmMemoryManagerTest, givenAllocateGraphicsMemoryForBufferAndRequestedSizeIsHugeThenResultAllocationIsSplit) {
    DebugManagerStateRestore dbgRestore;

    wddm->init();
    wddm->mapGpuVaStatus = true;
    VariableBackup<bool> restorer{&wddm->callBaseMapGpuVa, false};

    for (bool enable64KBpages : {true, false}) {
        wddm->createAllocationResult.called = 0U;
        debugManager.flags.Enable64kbpages.set(enable64KBpages);
        MemoryManagerCreate<MockWddmMemoryManager> memoryManager(true, false, executionEnvironment);
        EXPECT_EQ(0u, wddm->createAllocationResult.called);

        memoryManager.hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k - MemoryConstants::pageSize;

        WddmAllocation *wddmAlloc = static_cast<WddmAllocation *>(memoryManager.allocateGraphicsMemoryWithProperties({rootDeviceIndex, MemoryConstants::pageSize64k * 3, AllocationType::buffer, mockDeviceBitfield}));
        EXPECT_NE(nullptr, wddmAlloc);
        EXPECT_EQ(4u, wddmAlloc->getNumGmms());
        EXPECT_EQ(4u, wddm->createAllocationResult.called);

        auto gmmHelper = executionEnvironment.rootDeviceEnvironments[wddmAlloc->getRootDeviceIndex()]->getGmmHelper();
        EXPECT_EQ(wddmAlloc->getGpuAddressToModify(), gmmHelper->canonize(wddmAlloc->getReservedGpuVirtualAddress()));

        memoryManager.freeGraphicsMemory(wddmAlloc);
    }
}

TEST_F(MockWddmMemoryManagerTest, givenDefaultMemoryManagerWhenItIsCreatedThenCorrectHugeGfxMemoryChunkIsSet) {
    MockWddmMemoryManager memoryManager(executionEnvironment);
    memoryManager.callBaseGetHugeGfxMemoryChunkSize = true;
    EXPECT_EQ(memoryManager.getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, false), 4 * MemoryConstants::gigaByte - MemoryConstants::pageSize64k);
    EXPECT_EQ(memoryManager.getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::useUmdSystemPtr, false), 4 * MemoryConstants::gigaByte - MemoryConstants::pageSize64k);

    EXPECT_EQ(memoryManager.getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, true), 256 * MemoryConstants::megaByte);
    EXPECT_EQ(memoryManager.getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::useUmdSystemPtr, true), 256 * MemoryConstants::megaByte);
}

TEST_F(MockWddmMemoryManagerTest, givenDebugOverrideWhenQueryIsDoneThenProperSizeIsReturned) {
    DebugManagerStateRestore dbgRestore;
    NEO::debugManager.flags.ForceWddmHugeChunkSizeMB.set(256);
    MockWddmMemoryManager memoryManager(executionEnvironment);
    EXPECT_EQ(256 * MemoryConstants::megaByte, memoryManager.getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, false));
}

TEST_F(MockWddmMemoryManagerTest, givenAllocateGraphicsMemoryForHostBufferAndRequestedSizeIsHugeThenResultAllocationIsSplit) {
    DebugManagerStateRestore dbgRestore;

    wddm->init();
    wddm->mapGpuVaStatus = true;
    VariableBackup<bool> restorer{&wddm->callBaseMapGpuVa, false};

    debugManager.flags.Enable64kbpages.set(true);
    MemoryManagerCreate<MockWddmMemoryManager> memoryManager(true, false, executionEnvironment);
    EXPECT_EQ(0u, wddm->createAllocationResult.called);

    memoryManager.hugeGfxMemoryChunkSize = MemoryConstants::pageSize64k - MemoryConstants::pageSize;

    std::vector<uint8_t> hostPtr(MemoryConstants::pageSize64k * 3);
    AllocationProperties allocProps{rootDeviceIndex, MemoryConstants::pageSize64k * 3, AllocationType::bufferHostMemory, mockDeviceBitfield};
    allocProps.flags.allocateMemory = false;
    WddmAllocation *wddmAlloc = static_cast<WddmAllocation *>(memoryManager.allocateGraphicsMemoryWithProperties(allocProps, hostPtr.data()));

    EXPECT_NE(nullptr, wddmAlloc);
    EXPECT_EQ(4u, wddmAlloc->getNumGmms());
    EXPECT_EQ(4u, wddm->createAllocationResult.called);

    auto gmmHelper = memoryManager.getGmmHelper(wddmAlloc->getRootDeviceIndex());
    EXPECT_EQ(wddmAlloc->getGpuAddressToModify(), gmmHelper->canonize(wddmAlloc->getReservedGpuVirtualAddress()));

    memoryManager.freeGraphicsMemory(wddmAlloc);
}

TEST_F(MockWddmMemoryManagerTest, givenDefaultMemoryManagerWhenItIsCreatedThenAsyncDeleterEnabledIsTrue) {
    wddm->init();
    WddmMemoryManager memoryManager(executionEnvironment);
    EXPECT_TRUE(memoryManager.isAsyncDeleterEnabled());
    EXPECT_NE(nullptr, memoryManager.getDeferredDeleter());
}

TEST_F(MockWddmMemoryManagerTest, givenEnabledAsyncDeleterFlagWhenMemoryManagerIsCreatedThenAsyncDeleterEnabledIsTrueAndDeleterIsNotNullptr) {
    wddm->init();
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDeferredDeleter.set(1);
    WddmMemoryManager memoryManager(executionEnvironment);
    EXPECT_TRUE(memoryManager.isAsyncDeleterEnabled());
    EXPECT_NE(nullptr, memoryManager.getDeferredDeleter());
}

TEST_F(MockWddmMemoryManagerTest, givenDisabledAsyncDeleterFlagWhenMemoryManagerIsCreatedThenAsyncDeleterEnabledIsFalseAndDeleterIsNullptr) {
    wddm->init();
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDeferredDeleter.set(0);
    WddmMemoryManager memoryManager(executionEnvironment);
    EXPECT_FALSE(memoryManager.isAsyncDeleterEnabled());
    EXPECT_EQ(nullptr, memoryManager.getDeferredDeleter());
}

TEST_F(MockWddmMemoryManagerTest, givenPageTableManagerWhenMapAuxGpuVaCalledThenUseWddmToMap) {
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (!productHelper.isPageTableManagerSupported(*defaultHwInfo)) {
        GTEST_SKIP();
    }
    wddm->init();
    WddmMemoryManager memoryManager(executionEnvironment);
    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, rootDeviceIndex, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    memoryManager.createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                     PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    for (auto engine : memoryManager.getRegisteredEngines(1u)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }

    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties(AllocationProperties(1, MemoryConstants::pageSize, AllocationType::internalHostMemory, mockDeviceBitfield));

    GMM_DDI_UPDATEAUXTABLE expectedDdiUpdateAuxTable = {};
    expectedDdiUpdateAuxTable.BaseGpuVA = allocation->getGpuAddress();
    expectedDdiUpdateAuxTable.BaseResInfo = allocation->getDefaultGmm()->gmmResourceInfo->peekGmmResourceInfo();
    expectedDdiUpdateAuxTable.DoNotWait = true;
    expectedDdiUpdateAuxTable.Map = true;

    auto expectedCallCount = static_cast<uint32_t>(regularEngines.size());

    auto result = memoryManager.mapAuxGpuVA(allocation);
    EXPECT_TRUE(result);
    EXPECT_TRUE(memcmp(&expectedDdiUpdateAuxTable, &mockMngr->updateAuxTableParamsPassed[0].ddiUpdateAuxTable, sizeof(GMM_DDI_UPDATEAUXTABLE)) == 0);
    memoryManager.freeGraphicsMemory(allocation);
    EXPECT_EQ(expectedCallCount, mockMngr->updateAuxTableCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenCompressedAllocationWhenMappedGpuVaAndPageTableNotSupportedThenMapAuxVa) {
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (!productHelper.isPageTableManagerSupported(*defaultHwInfo)) {
        GTEST_SKIP();
    }
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    gmm->setCompressionEnabled(true);
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;
    WddmMock wddm(*executionEnvironment.rootDeviceEnvironments[1].get());
    wddm.init();
    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    executionEnvironment.memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                                           PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    for (auto engine : executionEnvironment.memoryManager->getRegisteredEngines(1u)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }

    auto hwInfoMock = hardwareInfoTable[wddm.getGfxPlatform()->eProductFamily];
    ASSERT_NE(nullptr, hwInfoMock);
    auto result = wddm.mapGpuVirtualAddress(gmm.get(), ALLOCATION_HANDLE, wddm.getGfxPartition().Standard.Base, wddm.getGfxPartition().Standard.Limit, 0u, gpuVa, AllocationType::unknown, nullptr, 0u);
    ASSERT_TRUE(result);

    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    EXPECT_EQ(gmmHelper->canonize(wddm.getGfxPartition().Standard.Base), gpuVa);
    EXPECT_EQ(0u, mockMngr->updateAuxTableCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenCompressedAllocationWhenMappedGpuVaAndPageTableSupportedThenMapAuxVa) {
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (!productHelper.isPageTableManagerSupported(*defaultHwInfo)) {
        GTEST_SKIP();
    }
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    gmm->setCompressionEnabled(true);
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;
    WddmMock wddm(*executionEnvironment.rootDeviceEnvironments[1].get());
    wddm.init();
    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    executionEnvironment.memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                                           PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    for (auto engine : executionEnvironment.memoryManager->getRegisteredEngines(1)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }

    GMM_DDI_UPDATEAUXTABLE expectedDdiUpdateAuxTable = {};
    auto gmmHelper = rootDeviceEnvironment->getGmmHelper();
    expectedDdiUpdateAuxTable.BaseGpuVA = gmmHelper->canonize(wddm.getGfxPartition().Standard.Base);
    expectedDdiUpdateAuxTable.BaseResInfo = gmm->gmmResourceInfo->peekGmmResourceInfo();
    expectedDdiUpdateAuxTable.DoNotWait = true;
    expectedDdiUpdateAuxTable.Map = true;

    auto expectedCallCount = executionEnvironment.memoryManager->getRegisteredEngines(1).size();

    auto hwInfoMock = hardwareInfoTable[wddm.getGfxPlatform()->eProductFamily];
    ASSERT_NE(nullptr, hwInfoMock);
    auto result = wddm.mapGpuVirtualAddress(gmm.get(), ALLOCATION_HANDLE, wddm.getGfxPartition().Standard.Base, wddm.getGfxPartition().Standard.Limit, 0u, gpuVa, AllocationType::unknown, nullptr, 0u);
    ASSERT_TRUE(result);
    EXPECT_EQ(gmmHelper->canonize(wddm.getGfxPartition().Standard.Base), gpuVa);
    EXPECT_TRUE(memcmp(&expectedDdiUpdateAuxTable, &mockMngr->updateAuxTableParamsPassed[0].ddiUpdateAuxTable, sizeof(GMM_DDI_UPDATEAUXTABLE)) == 0);
    EXPECT_EQ(expectedCallCount, mockMngr->updateAuxTableCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenCompressedAllocationWhenUpdatingAuxTableFailsWhileMappingGpuVaThenMappingIsUndone) {
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, GmmRequirements{});
    gmm->setCompressionEnabled(true);
    WddmMock wddm(*rootDeviceEnvironment);
    wddm.init();
    const auto engineDescriptor = EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular}, PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo));
    auto updatedCsr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto failingCsr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto skippedCsr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    executionEnvironment.memoryManager->createAndRegisterOsContext(updatedCsr.get(), engineDescriptor);
    executionEnvironment.memoryManager->createAndRegisterOsContext(failingCsr.get(), engineDescriptor);
    executionEnvironment.memoryManager->createAndRegisterOsContext(skippedCsr.get(), engineDescriptor);
    auto updatedAuxTableOwner = std::make_unique<MockGmmPageTableMngr>();
    auto failingAuxTableOwner = std::make_unique<MockGmmPageTableMngr>();
    auto skippedAuxTableOwner = std::make_unique<MockGmmPageTableMngr>();
    auto updatedAuxTable = updatedAuxTableOwner.get();
    auto failingAuxTable = failingAuxTableOwner.get();
    auto skippedAuxTable = skippedAuxTableOwner.get();
    failingAuxTable->updateAuxTableResult = false;
    updatedCsr->pageTableManager = std::move(updatedAuxTableOwner);
    failingCsr->pageTableManager = std::move(failingAuxTableOwner);
    skippedCsr->pageTableManager = std::move(skippedAuxTableOwner);
    auto productHelper = std::make_unique<MockProductHelper>();
    productHelper->isPageTableManagerSupportedResult = true;
    rootDeviceEnvironment->productHelper = std::move(productHelper);
    auto gmmClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment->getGmmHelper()->getClientContext());
    const auto freeGpuVirtualAddressCalledBefore = gmmClientContext->freeGpuVirtualAddressCalled;
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;

    EXPECT_FALSE(wddm.mapGpuVirtualAddress(gmm.get(), ALLOCATION_HANDLE, wddm.getGfxPartition().Standard.Base, wddm.getGfxPartition().Standard.Limit, 0u, gpuVa, AllocationType::unknown, nullptr, 0u));
    EXPECT_EQ(0u, gpuVa);
    EXPECT_EQ(1u, failingAuxTable->updateAuxTableCalled);
    EXPECT_EQ(0u, skippedAuxTable->updateAuxTableCalled);
    ASSERT_EQ(2u, updatedAuxTable->updateAuxTableCalled);
    EXPECT_TRUE(updatedAuxTable->updateAuxTableParamsPassed[0].ddiUpdateAuxTable.Map);
    EXPECT_FALSE(updatedAuxTable->updateAuxTableParamsPassed[1].ddiUpdateAuxTable.Map);
    EXPECT_EQ(updatedAuxTable->updateAuxTableParamsPassed[0].ddiUpdateAuxTable.BaseGpuVA, updatedAuxTable->updateAuxTableParamsPassed[1].ddiUpdateAuxTable.BaseGpuVA);
    EXPECT_EQ(freeGpuVirtualAddressCalledBefore + 1u, gmmClientContext->freeGpuVirtualAddressCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenCompressedAllocationAndPageTableSupportedWhenReleaseingThenUnmapAuxVa) {
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (!productHelper.isPageTableManagerSupported(*defaultHwInfo)) {
        GTEST_SKIP();
    }
    wddm->init();
    WddmMemoryManager memoryManager(executionEnvironment);
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 123;

    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    memoryManager.createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                     PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    for (auto engine : memoryManager.getRegisteredEngines(1u)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }

    auto wddmAlloc = static_cast<WddmAllocation *>(memoryManager.allocateGraphicsMemoryWithProperties(AllocationProperties(1, MemoryConstants::pageSize, AllocationType::internalHostMemory, mockDeviceBitfield)));
    wddmAlloc->setGpuAddress(gpuVa);
    wddmAlloc->getDefaultGmm()->setCompressionEnabled(true);

    GMM_DDI_UPDATEAUXTABLE expectedDdiUpdateAuxTable = {};
    expectedDdiUpdateAuxTable.BaseGpuVA = gpuVa;
    expectedDdiUpdateAuxTable.BaseResInfo = wddmAlloc->getDefaultGmm()->gmmResourceInfo->peekGmmResourceInfo();
    expectedDdiUpdateAuxTable.DoNotWait = true;
    expectedDdiUpdateAuxTable.Map = false;

    auto expectedCallCount = memoryManager.getRegisteredEngines(1u).size();

    memoryManager.freeGraphicsMemory(wddmAlloc);

    EXPECT_TRUE(memcmp(&expectedDdiUpdateAuxTable, &mockMngr->updateAuxTableParamsPassed[0].ddiUpdateAuxTable, sizeof(GMM_DDI_UPDATEAUXTABLE)) == 0);
    EXPECT_EQ(expectedCallCount, mockMngr->updateAuxTableCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenCompressedAllocationAndContextWithoutPageTableManagerWhenReleasingThenAbortIsCalled) {
    wddm->init();
    WddmMemoryManager memoryManager(executionEnvironment);
    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    memoryManager.createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular}, PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo)));
    auto wddmAlloc = static_cast<WddmAllocation *>(memoryManager.allocateGraphicsMemoryWithProperties(AllocationProperties(1, MemoryConstants::pageSize, AllocationType::internalHostMemory, mockDeviceBitfield)));
    ASSERT_NE(nullptr, wddmAlloc);
    wddmAlloc->setGpuAddress(123);
    wddmAlloc->getDefaultGmm()->setCompressionEnabled(true);
    auto productHelper = std::make_unique<MockProductHelper>();
    productHelper->isPageTableManagerSupportedResult = true;
    executionEnvironment.rootDeviceEnvironments[1]->productHelper = std::move(productHelper);

    ASSERT_THROW(memoryManager.freeGraphicsMemoryImpl(wddmAlloc), std::exception);

    csr->pageTableManager = std::make_unique<MockGmmPageTableMngr>();
    memoryManager.freeGraphicsMemory(wddmAlloc);
}

TEST_F(MockWddmMemoryManagerTest, givenNonCompressedAllocationWhenReleaseingThenDontUnmapAuxVa) {
    wddm->init();
    WddmMemoryManager memoryManager(executionEnvironment);

    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    memoryManager.createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                     PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    for (auto engine : memoryManager.getRegisteredEngines(1u)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }

    auto wddmAlloc = static_cast<WddmAllocation *>(memoryManager.allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize}));
    wddmAlloc->getDefaultGmm()->setCompressionEnabled(false);

    memoryManager.freeGraphicsMemory(wddmAlloc);
    EXPECT_EQ(0u, mockMngr->updateAuxTableCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenNonCompressedAllocationWhenMappedGpuVaThenDontMapAuxVa) {
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    gmm->setCompressionEnabled(false);
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;
    WddmMock wddm(*rootDeviceEnvironment);
    wddm.init();

    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    executionEnvironment.memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                                           PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    for (auto engine : executionEnvironment.memoryManager->getRegisteredEngines(1u)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }

    auto result = wddm.mapGpuVirtualAddress(gmm.get(), ALLOCATION_HANDLE, wddm.getGfxPartition().Standard.Base, wddm.getGfxPartition().Standard.Limit, 0u, gpuVa, AllocationType::unknown, nullptr, 0u);
    ASSERT_TRUE(result);
    EXPECT_EQ(0u, mockMngr->updateAuxTableCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenFailingAllocationWhenMappedGpuVaThenReturnFalse) {
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    std::unique_ptr<Gmm> gmm(new Gmm(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, {}, gmmRequirements));
    gmm->setCompressionEnabled(false);
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;
    WddmMock wddm(*rootDeviceEnvironment);
    wddm.init();

    auto result = wddm.mapGpuVirtualAddress(gmm.get(), 0, 0, 0, 0, gpuVa, AllocationType::unknown, nullptr, 0u);
    ASSERT_FALSE(result);
}

TEST_F(MockWddmMemoryManagerTest, givenCompressedFlagSetWhenInternalIsUnsetThenDontUpdateAuxTable) {
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;
    wddm->init();
    WddmMemoryManager memoryManager(executionEnvironment);

    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    memoryManager.createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                     PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    for (auto engine : memoryManager.getRegisteredEngines(1u)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto myGmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    myGmm->setCompressionEnabled(false);
    static_cast<MockGmmResourceInfo *>(myGmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.RenderCompressed = 1;

    auto wddmAlloc = static_cast<WddmAllocation *>(memoryManager.allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize}));
    wddmAlloc->setDefaultGmm(std::move(myGmm));

    auto result = wddm->mapGpuVirtualAddress(wddmAlloc->getDefaultGmm(), ALLOCATION_HANDLE, wddm->getGfxPartition().Standard.Base, wddm->getGfxPartition().Standard.Limit, 0u, gpuVa, AllocationType::unknown, nullptr, 0u);
    EXPECT_TRUE(result);
    memoryManager.freeGraphicsMemory(wddmAlloc);
    EXPECT_EQ(0u, mockMngr->updateAuxTableCalled);
}

HWTEST_F(MockWddmMemoryManagerTest, givenCompressedFlagSetWhenInternalIsSetThenUpdateAuxTable) {
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (!productHelper.isPageTableManagerSupported(*defaultHwInfo)) {
        GTEST_SKIP();
    }
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;
    wddm->init();
    WddmMemoryManager memoryManager(executionEnvironment);

    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    auto hwInfo = *defaultHwInfo;
    EngineInstancesContainer regularEngines = {
        {aub_stream::ENGINE_CCS, EngineUsage::regular}};

    memoryManager.createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(regularEngines[0],
                                                                                                     PreemptionHelper::getDefaultPreemptionMode(hwInfo)));

    auto mockMngr = new MockGmmPageTableMngr();
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    rootDeviceEnvironment->executionEnvironment.initializeMemoryManager();
    for (auto engine : memoryManager.getRegisteredEngines(1u)) {
        engine.commandStreamReceiver->pageTableManager.reset(mockMngr);
    }
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto myGmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements);
    myGmm->setCompressionEnabled(true);
    static_cast<MockGmmResourceInfo *>(myGmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.RenderCompressed = 1;

    auto wddmAlloc = static_cast<WddmAllocation *>(memoryManager.allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize}));
    wddmAlloc->setDefaultGmm(std::move(myGmm));

    auto expectedCallCount = memoryManager.getRegisteredEngines(rootDeviceIndex).size();

    auto result = wddm->mapGpuVirtualAddress(wddmAlloc->getDefaultGmm(), ALLOCATION_HANDLE, wddm->getGfxPartition().Standard.Base, wddm->getGfxPartition().Standard.Limit, 0u, gpuVa, AllocationType::unknown, nullptr, 0u);
    EXPECT_TRUE(result);

    auto ultCsr = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(csr.get());
    ultCsr->directSubmissionAvailable = true;
    EXPECT_FALSE(ultCsr->stopDirectSubmissionCalled);

    memoryManager.freeGraphicsMemory(wddmAlloc);

    EXPECT_TRUE(ultCsr->stopDirectSubmissionCalled);
    EXPECT_EQ(expectedCallCount, mockMngr->updateAuxTableCalled);
}

TEST_F(MockWddmMemoryManagerTest, givenCompressedGmmAndContextWithoutPageTableManagerWhenMappingGpuVaThenAbortIsCalled) {
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[1].get();
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), reinterpret_cast<void *>(123), 4096u, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, GmmRequirements{});
    gmm->setCompressionEnabled(true);
    WddmMock wddm(*rootDeviceEnvironment);
    wddm.init();
    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 1u, 1));
    executionEnvironment.memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular}, PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo)));
    auto productHelper = std::make_unique<MockProductHelper>();
    productHelper->isPageTableManagerSupportedResult = true;
    rootDeviceEnvironment->productHelper = std::move(productHelper);
    D3DGPU_VIRTUAL_ADDRESS gpuVa = 0;

    EXPECT_THROW(wddm.mapGpuVirtualAddress(gmm.get(), ALLOCATION_HANDLE, wddm.getGfxPartition().Standard.Base, wddm.getGfxPartition().Standard.Limit, 0u, gpuVa, AllocationType::unknown, nullptr, 0u), std::exception);
}

struct WddmMemoryManagerWithAsyncDeleterTest : public ::testing::Test {
    void SetUp() override {
        wddm = new WddmMock(*executionEnvironment.rootDeviceEnvironments[0].get());
        executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
        executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
        wddm->resetGdi(new MockGdi());
        wddm->callBaseDestroyAllocations = false;
        wddm->init();
        deleter = new MockDeferredDeleter;
        memoryManager = std::make_unique<MockWddmMemoryManager>(executionEnvironment);
        memoryManager->setDeferredDeleter(deleter);
    }

    void TearDown() override {
    }

    MockExecutionEnvironment executionEnvironment{};
    MockDeferredDeleter *deleter = nullptr;
    std::unique_ptr<MockWddmMemoryManager> memoryManager;
    HardwareInfo *hwInfo;
    WddmMock *wddm;
};

TEST_F(WddmMemoryManagerWithAsyncDeleterTest, givenWddmWhenAsyncDeleterIsEnabledThenCanDeferDeletions) {
    deleter->addClient();
    EXPECT_EQ(0, deleter->deferDeletionCalled);
    memoryManager->tryDeferDeletions(nullptr, 0, 0, 0, AllocationType::unknown);
    EXPECT_EQ(1, deleter->deferDeletionCalled);
    EXPECT_EQ(1u, wddm->destroyAllocationResult.called);
    deleter->removeClient();
}

TEST_F(WddmMemoryManagerWithAsyncDeleterTest, givenAsyncDeleterWithoutClientsWhenTryDeferDeletionsThenAllocationsAreDestroyedImmediately) {
    memoryManager->tryDeferDeletions(nullptr, 0, 0, 0, AllocationType::unknown);
    EXPECT_EQ(0, deleter->deferDeletionCalled);
    EXPECT_EQ(1u, wddm->destroyAllocationResult.called);
}

TEST_F(WddmMemoryManagerWithAsyncDeleterTest, givenWddmWhenAsyncDeleterIsDisabledThenCannotDeferDeletions) {
    memoryManager->setDeferredDeleter(nullptr);
    memoryManager->tryDeferDeletions(nullptr, 0, 0, 0, AllocationType::unknown);
    EXPECT_EQ(1u, wddm->destroyAllocationResult.called);
}

class WddmMemoryManagerTest2 : public ::testing::Test {
  public:
    MockWddmMemoryManager *memoryManager = nullptr;

    void SetUp() override {
        // wddm is deleted by memory manager

        wddm = new WddmMock(*executionEnvironment.rootDeviceEnvironments[0]);
        auto preemptionMode = PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo);
        wddm->init();
        executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
        osInterface = executionEnvironment.rootDeviceEnvironments[0]->osInterface.get();
        memoryManager = new (std::nothrow) MockWddmMemoryManager(executionEnvironment);
        executionEnvironment.memoryManager.reset(memoryManager);
        // assert we have memory manager
        ASSERT_NE(nullptr, memoryManager);
        csr.reset(createCommandStream(executionEnvironment, 0u, 1));
        auto &gfxCoreHelper = executionEnvironment.rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>();
        osContext = memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment.rootDeviceEnvironments[0])[0],
                                                                                                                      preemptionMode));
        osContext->incRefInternal();
    }

    void TearDown() override {
        osContext->decRefInternal();
    }

    MockExecutionEnvironment executionEnvironment{};
    WddmMock *wddm = nullptr;
    std::unique_ptr<CommandStreamReceiver> csr;
    OSInterface *osInterface;
    OsContext *osContext;
};

TEST_F(WddmMemoryManagerTest2, givenReadOnlyMemoryWhenCreateAllocationFailsThenPopulateOsHandlesReturnsInvalidPointer) {
    OsHandleStorage handleStorage;
    handleStorage.fragmentCount = 1;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 0x1000;
    handleStorage.fragmentStorageData[0].freeTheFragment = false;

    wddm->callBaseCreateAllocationsAndMapGpuVa = false;
    wddm->createAllocationsAndMapGpuVaStatus = STATUS_GRAPHICS_NO_VIDEO_MEMORY;

    auto result = memoryManager->populateOsHandles(handleStorage, 0);

    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidHostPointer, result);
    EXPECT_TRUE(handleStorage.fragmentStorageData[0].freeTheFragment);
    memoryManager->cleanOsHandles(handleStorage, 0);
}

TEST_F(WddmMemoryManagerTest2, givenReadOnlyMemoryPassedToPopulateOsHandlesWhenCreateAllocationFailsThenAllocatedFragmentsAreNotStored) {
    OsHandleStorage handleStorage;
    OsHandleWin handle;
    handleStorage.fragmentCount = 2;
    handleStorage.fragmentStorageData[0].osHandleStorage = &handle;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 0x1000;

    handleStorage.fragmentStorageData[1].cpuPtr = reinterpret_cast<void *>(0x2000);
    handleStorage.fragmentStorageData[1].fragmentSize = 0x6000;

    wddm->callBaseCreateAllocationsAndMapGpuVa = false;
    wddm->createAllocationsAndMapGpuVaStatus = STATUS_GRAPHICS_NO_VIDEO_MEMORY;

    auto result = memoryManager->populateOsHandles(handleStorage, mockRootDeviceIndex);
    auto hostPtrManager = static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager());

    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidHostPointer, result);
    auto numberOfStoredFragments = hostPtrManager->getFragmentCount();
    EXPECT_EQ(0u, numberOfStoredFragments);
    EXPECT_EQ(nullptr, hostPtrManager->getFragment({handleStorage.fragmentStorageData[1].cpuPtr, mockRootDeviceIndex}));
    EXPECT_FALSE(handleStorage.fragmentStorageData[0].freeTheFragment);
    EXPECT_TRUE(handleStorage.fragmentStorageData[1].freeTheFragment);

    memoryManager->cleanOsHandles(handleStorage, mockRootDeviceIndex);
}

TEST_F(WddmMemoryManagerTest2, givenMapGpuVaFailingForFirstOfNewFragmentsWhenPopulateOsHandlesFailsThenAllocationsOfAllNewFragmentsAreDestroyed) {
    memoryManager->setDeferredDeleter(nullptr);
    wddm->callBaseMapGpuVa = false;
    wddm->mapGpuVaStatus = false;

    constexpr uint32_t newFragmentsCount = 3;
    OsHandleStorage handleStorage;
    handleStorage.fragmentCount = newFragmentsCount;
    for (auto fragmentId = 0u; fragmentId < newFragmentsCount; fragmentId++) {
        handleStorage.fragmentStorageData[fragmentId].cpuPtr = reinterpret_cast<void *>(0x1000 + fragmentId * MemoryConstants::pageSize);
        handleStorage.fragmentStorageData[fragmentId].fragmentSize = MemoryConstants::pageSize;
    }

    auto mapGpuVaCalledBefore = wddm->mapGpuVirtualAddressResult.called;
    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidHostPointer, memoryManager->populateOsHandles(handleStorage, mockRootDeviceIndex));
    EXPECT_EQ(mapGpuVaCalledBefore + 1, wddm->mapGpuVirtualAddressResult.called);
    for (auto fragmentId = 0u; fragmentId < newFragmentsCount; fragmentId++) {
        EXPECT_TRUE(handleStorage.fragmentStorageData[fragmentId].freeTheFragment);
        EXPECT_NE(0u, static_cast<OsHandleWin *>(handleStorage.fragmentStorageData[fragmentId].osHandleStorage)->handle);
    }

    auto destroyCalledBefore = wddm->destroyAllocationResult.called;
    wddm->destroyAllocationResult.success = false;
    memoryManager->cleanOsHandles(handleStorage, mockRootDeviceIndex);
    EXPECT_EQ(destroyCalledBefore + 1, wddm->destroyAllocationResult.called);
    EXPECT_TRUE(wddm->destroyAllocationResult.success);
}

TEST_F(WddmMemoryManagerTest2, givenCreateAllocationFailingWhenPopulateOsHandlesFailsThenCleanOsHandlesDestroysNoEmptyHandles) {
    memoryManager->setDeferredDeleter(nullptr);
    wddm->callBaseCreateAllocationsAndMapGpuVa = false;
    wddm->createAllocationsAndMapGpuVaStatus = STATUS_GRAPHICS_NO_VIDEO_MEMORY;

    OsHandleStorage handleStorage;
    handleStorage.fragmentCount = 2;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = MemoryConstants::pageSize;
    handleStorage.fragmentStorageData[1].cpuPtr = reinterpret_cast<void *>(0x2000);
    handleStorage.fragmentStorageData[1].fragmentSize = MemoryConstants::pageSize;

    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidHostPointer, memoryManager->populateOsHandles(handleStorage, mockRootDeviceIndex));
    EXPECT_TRUE(handleStorage.fragmentStorageData[0].freeTheFragment);
    EXPECT_TRUE(handleStorage.fragmentStorageData[1].freeTheFragment);

    wddm->destroyAllocationResult.success = false;
    memoryManager->cleanOsHandles(handleStorage, mockRootDeviceIndex);
    EXPECT_TRUE(wddm->destroyAllocationResult.success);
}

TEST(WddmMemoryManagerTest3, givenDefaultWddmMemoryManagerWhenItIsQueriedForInternalHeapBaseThenHeapInternalBaseIsReturned) {
    MockExecutionEnvironment executionEnvironment{};
    auto wddm = new WddmMock(*executionEnvironment.rootDeviceEnvironments[0].get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
    wddm->init();
    MockWddmMemoryManager memoryManager(executionEnvironment);
    auto heapBase = wddm->getGfxPartition().Heap32[static_cast<uint32_t>(HeapIndex::heapInternalDeviceMemory)].Base;
    heapBase = std::max(heapBase, static_cast<uint64_t>(wddm->getWddmMinAddress()));
    EXPECT_EQ(heapBase, memoryManager.getInternalHeapBaseAddress(0, true));
}

TEST(WddmMemoryManagerTest3, givenUsedTagAllocationInWddmMemoryManagerWhenCleanupMemoryManagerThenDontAccessCsr) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForcePreferredAllocationMethod.set(static_cast<int32_t>(GfxMemoryAllocationMethod::useUmdSystemPtr));
    MockExecutionEnvironment executionEnvironment{};
    auto csr = std::unique_ptr<CommandStreamReceiver>(createCommandStream(executionEnvironment, 0, 1));
    auto wddm = new WddmMock(*executionEnvironment.rootDeviceEnvironments[0].get());
    auto preemptionMode = PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo);
    wddm->init();

    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
    executionEnvironment.memoryManager = std::make_unique<WddmMemoryManager>(executionEnvironment);
    auto osContext = executionEnvironment.memoryManager->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_RCS, EngineUsage::regular},
                                                                                                                                            preemptionMode));
    csr->setupContext(*osContext);

    auto tagAllocator = csr->getEventPerfCountAllocator(100);
    auto allocation = tagAllocator->getTag()->getBaseGraphicsAllocation();
    allocation->getDefaultGraphicsAllocation()->updateTaskCount(1, csr->getOsContext().getContextId());
    csr.reset();
    EXPECT_NO_THROW(executionEnvironment.memoryManager.reset());
}

TEST(WddmMemoryManagerTest3, givenMultipleRootDeviceWhenMemoryManagerGetsWddmThenWddmIsFromCorrectRootDevice) {
    VariableBackup<bool> emptyFilesBackup(&NEO::returnEmptyFilesVector, true);
    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleRootDevices.set(4);
    VariableBackup<UltHwConfig> backup{&ultHwConfig};
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    MockExecutionEnvironment executionEnvironment{};
    prepareDeviceEnvironments(executionEnvironment);

    MockWddmMemoryManager wddmMemoryManager(executionEnvironment);
    for (auto i = 0u; i < executionEnvironment.rootDeviceEnvironments.size(); i++) {
        auto wddmFromRootDevice = executionEnvironment.rootDeviceEnvironments[i]->osInterface->getDriverModel()->as<Wddm>();
        EXPECT_EQ(wddmFromRootDevice, &wddmMemoryManager.getWddm(i));
    }
}

TEST(WddmMemoryManagerTest3, givenMultipleRootDeviceWhenCreateMemoryManagerThenTakeMaxMallocRestrictionAvailable) {
    uint32_t numRootDevices = 4u;
    VariableBackup<bool> emptyFilesBackup(&NEO::returnEmptyFilesVector, true);
    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleRootDevices.set(numRootDevices);
    VariableBackup<UltHwConfig> backup{&ultHwConfig};
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    MockExecutionEnvironment executionEnvironment{};
    prepareDeviceEnvironments(executionEnvironment);
    for (auto i = 0u; i < numRootDevices; i++) {
        auto wddm = static_cast<WddmMock *>(executionEnvironment.rootDeviceEnvironments[i]->osInterface->getDriverModel()->as<Wddm>());
        wddm->minAddress = i * (numRootDevices - i);
    }

    MockWddmMemoryManager wddmMemoryManager(executionEnvironment);

    EXPECT_EQ(4u, wddmMemoryManager.getAlignedMallocRestrictions()->minAddress);
}

TEST(WddmMemoryManagerTest3, givenNoLocalMemoryOnAnyDeviceWhenIsCpuCopyRequiredIsCalledThenFalseIsReturned) {
    VariableBackup<bool> emptyFilesBackup(&NEO::returnEmptyFilesVector, true);
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableLocalMemory.set(false);
    VariableBackup<UltHwConfig> backup{&ultHwConfig};
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    MockExecutionEnvironment executionEnvironment{};
    prepareDeviceEnvironments(executionEnvironment);
    MockWddmMemoryManager wddmMemoryManager(executionEnvironment);
    EXPECT_FALSE(wddmMemoryManager.isCpuCopyRequired(&restorer));
}

TEST(WddmMemoryManagerTest3, givenLocalPointerPassedToIsCpuCopyRequiredThenFalseIsReturned) {
    VariableBackup<bool> emptyFilesBackup(&NEO::returnEmptyFilesVector, true);
    MockExecutionEnvironment executionEnvironment{};
    VariableBackup<UltHwConfig> backup{&ultHwConfig};
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;
    prepareDeviceEnvironments(executionEnvironment);
    MockWddmMemoryManager wddmMemoryManager(executionEnvironment);
    EXPECT_FALSE(wddmMemoryManager.isCpuCopyRequired(&backup));
    // call multiple times to make sure that result is constant
    EXPECT_FALSE(wddmMemoryManager.isCpuCopyRequired(&backup));
    EXPECT_FALSE(wddmMemoryManager.isCpuCopyRequired(&backup));
    EXPECT_FALSE(wddmMemoryManager.isCpuCopyRequired(&backup));
    EXPECT_FALSE(wddmMemoryManager.isCpuCopyRequired(&backup));
}

TEST(WddmMemoryManagerTest3, givenWddmMemoryManagerWhenGetLocalMemoryIsCalledThenSizeOfLocalMemoryIsReturned) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(4u);

    for (auto i = 0u; i < 4u; i++) {
        executionEnvironment.rootDeviceEnvironments[i]->osInterface.reset();
        auto wddmMock = Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[i]);
        wddmMock->init();

        static_cast<WddmMock *>(wddmMock)->dedicatedVideoMemory = 32 * MemoryConstants::gigaByte;
    }

    MockWddmMemoryManager memoryManager(executionEnvironment);
    for (auto i = 0u; i < 4u; i++) {
        auto wddmMock = executionEnvironment.rootDeviceEnvironments[i]->osInterface->getDriverModel()->as<Wddm>();

        auto hwInfo = executionEnvironment.rootDeviceEnvironments[0]->getHardwareInfo();
        auto deviceMask = std::max(static_cast<uint32_t>(maxNBitValue(hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount)), 1u);

        EXPECT_EQ(wddmMock->getDedicatedVideoMemory(), memoryManager.getLocalMemorySize(i, deviceMask));
    }
}

TEST(WddmMemoryManagerTest3, givenMultipleTilesWhenGetLocalMemorySizeIsCalledThenReturnCorrectValue) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(1u);

    auto hwInfo = executionEnvironment.rootDeviceEnvironments[0]->getMutableHardwareInfo();

    executionEnvironment.rootDeviceEnvironments[0]->osInterface.reset();
    auto wddmMock = Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[0]);
    wddmMock->init();

    hwInfo->gtSystemInfo.MultiTileArchInfo.IsValid = 1;
    hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount = 4;

    static_cast<WddmMock *>(wddmMock)->dedicatedVideoMemory = 32 * MemoryConstants::gigaByte;

    MockWddmMemoryManager memoryManager(executionEnvironment);

    auto singleRegionSize = wddmMock->getDedicatedVideoMemory() / hwInfo->gtSystemInfo.MultiTileArchInfo.TileCount;

    EXPECT_EQ(singleRegionSize, memoryManager.getLocalMemorySize(0, 0b0001));
    EXPECT_EQ(singleRegionSize, memoryManager.getLocalMemorySize(0, 0b0010));
    EXPECT_EQ(singleRegionSize, memoryManager.getLocalMemorySize(0, 0b0100));
    EXPECT_EQ(singleRegionSize, memoryManager.getLocalMemorySize(0, 0b1000));

    EXPECT_EQ(singleRegionSize * 2, memoryManager.getLocalMemorySize(0, 0b0011));

    EXPECT_EQ(wddmMock->getDedicatedVideoMemory(), memoryManager.getLocalMemorySize(0, 0b1111));
}

TEST(WddmMemoryManagerTest3, givenNewlyConstructedResidencyDataThenItIsNotResidentOnAnyOsContext) {
    auto maxOsContextCount = 3u;
    ResidencyData residencyData(maxOsContextCount);
    EXPECT_FALSE(residencyData.resident);
}

TEST(WddmMemoryManagerTest3, WhenWddmMemoryManagerIsCreatedThenItIsNonCopyable) {
    EXPECT_FALSE(std::is_move_constructible<WddmMemoryManager>::value);
    EXPECT_FALSE(std::is_copy_constructible<WddmMemoryManager>::value);
}

TEST(WddmMemoryManagerTest3, WhenWddmMemoryManagerIsCreatedThenItIsNonAssignable) {
    EXPECT_FALSE(std::is_move_assignable<WddmMemoryManager>::value);
    EXPECT_FALSE(std::is_copy_assignable<WddmMemoryManager>::value);
}

TEST(WddmMemoryManagerTest3, givenAllocationTypeWhenPassedToWddmAllocationConstructorThenAllocationTypeIsStored) {
    WddmAllocation allocation{0, 1u /*num gmms*/, AllocationType::commandBuffer, nullptr, 0, 0, nullptr, MemoryPool::memoryNull, 0u, 1u};
    EXPECT_EQ(AllocationType::commandBuffer, allocation.getAllocationType());
}

TEST(WddmMemoryManagerTest3, givenMemoryPoolWhenPassedToWddmAllocationConstructorThenMemoryPoolIsStored) {
    WddmAllocation allocation{0, 1u /*num gmms*/, AllocationType::commandBuffer, nullptr, 0, 0, nullptr, MemoryPool::system64KBPages, 0u, 1u};
    EXPECT_EQ(MemoryPool::system64KBPages, allocation.getMemoryPool());

    WddmAllocation allocation2{0, 1u /*num gmms*/, AllocationType::commandBuffer, nullptr, 0, 0, 0u, MemoryPool::systemCpuInaccessible, 0u, 1u};
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation2.getMemoryPool());
}

TEST(WddmMemoryManagerTest3, WhenExternalHeapIsCreatedThenItHasCorrectBase) {
    MockExecutionEnvironment executionEnvironment{};
    auto wddm = static_cast<WddmMock *>(Wddm::createWddm(nullptr, *executionEnvironment.rootDeviceEnvironments[0].get()));
    wddm->init();
    uint64_t base = 0x56000;
    uint64_t size = 0x9000;
    wddm->setHeap32(base, size);

    std::unique_ptr<WddmMemoryManager> memoryManager = std::unique_ptr<WddmMemoryManager>(new WddmMemoryManager(executionEnvironment));

    EXPECT_EQ(base, memoryManager->getExternalHeapBaseAddress(0, false));
}

TEST(WddmMemoryManagerTest3, givenWmmWhenAsyncDeleterIsEnabledAndWaitForDeletionsIsCalledThenDeleterInWddmIsSetToNullptr) {
    MockExecutionEnvironment executionEnvironment{};
    auto wddm = new WddmMock(*executionEnvironment.rootDeviceEnvironments[0].get());
    wddm->init();
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDeferredDeleter.set(1);
    MockWddmMemoryManager memoryManager(executionEnvironment);
    EXPECT_NE(nullptr, memoryManager.getDeferredDeleter());
    memoryManager.waitForDeletions();
    EXPECT_EQ(nullptr, memoryManager.getDeferredDeleter());
}

class WddmMemoryManagerBindlessHeapHelperCustomHeapAllocatorCfgTest : public WddmMemoryManagerSimpleTest {
  public:
    void SetUp() override {
        debugManager.flags.UseExternalAllocatorForSshAndDsh.set(1);
        WddmMemoryManagerSimpleTest::SetUp();
        wddm->callBaseMapGpuVa = false;

        heapBase = alignUp(0xAAAAAAAA, alignment);
        heapFrontStart = heapBase;
        heapRegularStart = heapFrontStart + heapFrontSize;

        heapFrontWindow = std::make_unique<HeapAllocator>(heapFrontStart, heapFrontSize, alignment, 0);
        heapRegular = std::make_unique<HeapAllocator>(heapRegularStart, heapRegularSize, alignment, 0);
    }

    void TearDown() override {
        WddmMemoryManagerSimpleTest::TearDown();
    }

    DebugManagerStateRestore restore{};

    size_t allocationSize = MemoryConstants::pageSize64k;
    size_t alignment = MemoryConstants::pageSize64k;

    size_t heapFrontSize = 1 * MemoryConstants::gigaByte;
    size_t heapRegularSize = 2 * MemoryConstants::gigaByte;

    uint64_t heapBase = 0u;
    uint64_t heapFrontStart = 0u;
    uint64_t heapRegularStart = 0u;

    std::unique_ptr<HeapAllocator> heapFrontWindow;
    std::unique_ptr<HeapAllocator> heapRegular;
};

TEST_F(WddmMemoryManagerBindlessHeapHelperCustomHeapAllocatorCfgTest, givenCustomHeapAllocatorForFrontWindowWhenAllocatingThenGpuAddressAndBaseAreAssignedByCustomAllocator) {
    memoryManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, true, mockRootDeviceIndex, {heapFrontWindow.get(), heapBase});
    memoryManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, false, mockRootDeviceIndex, {heapRegular.get(), heapBase});

    NEO::AllocationProperties properties{mockRootDeviceIndex, true, allocationSize, AllocationType::linearStream, false, mockDeviceBitfield};
    properties.flags.use32BitFrontWindow = 1;
    properties.alignment = alignment;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(heapFrontStart, allocation->getGpuBaseAddress());
    EXPECT_EQ(heapFrontStart, allocation->getGpuAddress());

    EXPECT_LE(allocationSize, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_TRUE(allocation->isAllocInFrontWindowPool());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerBindlessHeapHelperCustomHeapAllocatorCfgTest, givenCustomHeapAllocatorForNonFrontWindowHeapWhenAllocatingThenGpuAddressAndBaseAreAssignedByCustomAllocator) {
    memoryManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, true, mockRootDeviceIndex, {heapFrontWindow.get(), heapBase});
    memoryManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, false, mockRootDeviceIndex, {heapRegular.get(), heapBase});

    NEO::AllocationProperties properties{mockRootDeviceIndex, true, allocationSize, AllocationType::linearStream, false, mockDeviceBitfield};
    properties.flags.use32BitFrontWindow = 0;
    properties.alignment = alignment;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(heapBase, allocation->getGpuBaseAddress());
    EXPECT_EQ(heapRegularStart, allocation->getGpuAddress());

    EXPECT_LE(allocationSize, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_FALSE(allocation->isAllocInFrontWindowPool());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerBindlessHeapHelperCustomHeapAllocatorCfgTest, givenCustomHeapAllocatorCfgWithoutGpuVaBaseWhenAllocatingThenGpuBaseAddressIsNotObtainedFromCfg) {
    CustomHeapAllocatorConfig cfg1;
    cfg1.allocator = heapFrontWindow.get();
    CustomHeapAllocatorConfig cfg2;
    cfg2.allocator = heapRegular.get();

    memoryManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, true, mockRootDeviceIndex, cfg1);
    memoryManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, false, mockRootDeviceIndex, cfg2);

    NEO::AllocationProperties properties{mockRootDeviceIndex, true, allocationSize, AllocationType::linearStream, false, mockDeviceBitfield};
    properties.flags.use32BitFrontWindow = 1;
    properties.alignment = alignment;

    auto allocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
    ASSERT_NE(nullptr, allocation);

    EXPECT_NE(heapFrontStart, allocation->getGpuBaseAddress());
    EXPECT_EQ(heapFrontStart, allocation->getGpuAddress());

    EXPECT_LE(allocationSize, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_TRUE(allocation->isAllocInFrontWindowPool());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerSimpleTest, givenReservingWouldFailWhenUnmappingPhysicalDeviceMemoryThenUnmapSucceedsWithoutReserving) {
    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize64k;
    MemoryManager::AllocationStatus status;
    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocationData, status);
    EXPECT_NE(nullptr, allocation);
    const uint64_t gpuRange = 0x1234;
    MultiGraphicsAllocation multiGraphicsAllocation(allocation->getRootDeviceIndex());
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocationData.size, nullptr, 0u));

    wddm->failReserveGpuVirtualAddress = true;
    const auto reserveCalledBefore = wddm->reserveGpuVirtualAddressResult.called;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocationData.size, osContext));
    EXPECT_EQ(reserveCalledBefore, wddm->reserveGpuVirtualAddressResult.called);
    wddm->failReserveGpuVirtualAddress = false;

    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(allocation->getRootDeviceIndex()));

    memoryManager->freeGraphicsMemory(allocation);
}

struct WddmMemoryManagerAllocationFromSharedSectionTest : public WddmFixture {
    void SetUp() override {
        WddmFixture::SetUp();
        view = alignedMalloc(viewSize, MemoryConstants::pageSize64k);
        memset(view, 0, viewSize);
    }

    void TearDown() override {
        alignedFree(view);
        WddmFixture::TearDown();
    }

    static constexpr size_t viewSize = 2 * MemoryConstants::pageSize;
    void *view = nullptr;
};

TEST_F(WddmMemoryManagerAllocationFromSharedSectionTest, givenSizeWithinUsableSizeWhenCreatingBufferAllocationFromSectionThenHostAllocationOfThatSizeIsCreatedOverView) {
    MockSharedSection section(view);
    section.usableSize = MemoryConstants::pageSize;
    AllocationProperties properties(0, MemoryConstants::pageSize - 1, AllocationType::buffer, mockDeviceBitfield);

    auto allocation = memoryManager->createBufferAllocationFromSection(section, properties);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(view, allocation->getUnderlyingBuffer());
    EXPECT_EQ(MemoryConstants::pageSize - 1, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(AllocationType::bufferHostMemory, allocation->getAllocationType());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerAllocationFromSharedSectionTest, givenZeroSizeOrSizeExceedingUsableSizeWhenCreatingBufferAllocationFromSectionThenNullptrIsReturned) {
    MockSharedSection section(view);
    section.usableSize = MemoryConstants::pageSize;

    for (auto size : {size_t{0u}, MemoryConstants::pageSize + 1}) {
        AllocationProperties properties(0, size, AllocationType::bufferHostMemory, mockDeviceBitfield);
        EXPECT_EQ(nullptr, memoryManager->createBufferAllocationFromSection(section, properties));
    }
}

TEST_F(WddmMemoryManagerAllocationFromSharedSectionTest, givenLinearImageWhenCreatingImageAllocationFromSectionThenAllocationOfImageSizeIsCreatedOverViewUsingSectionGmmParams) {
    MockSharedSection section(view);
    section.gmmParams.Type = RESOURCE_2D;
    section.gmmParams.Flags.Info.Linear = 1;
    section.gmmParams.Format = GMM_FORMAT_R8G8B8A8_UNORM_TYPE;
    section.gmmParams.BaseWidth64 = 256u;
    section.gmmParams.BaseHeight = 4u;
    section.gmmParams.ExistingSysMemSize = MemoryConstants::pageSize;
    section.gmmParams.pExistingSysMem = castToUint64(view);
    section.usableSize = MemoryConstants::pageSize;
    AllocationProperties properties(0, true, nullptr, AllocationType::sharedImage, mockDeviceBitfield);

    auto allocation = memoryManager->createImageAllocationFromSection(section, properties);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(view, allocation->getUnderlyingBuffer());
    EXPECT_EQ(MemoryConstants::pageSize, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(AllocationType::sharedImage, allocation->getAllocationType());
    auto &gmmParams = static_cast<MockGmmResourceInfo *>(allocation->getDefaultGmm()->gmmResourceInfo.get())->mockResourceCreateParams;
    EXPECT_EQ(0, memcmp(&section.getGmmParams(), &gmmParams, sizeof(gmmParams)));
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(WddmMemoryManagerAllocationFromSharedSectionTest, givenExportedResourceTypeWhenCreatingImageAllocationFromSectionThenOnlyLinearImagesAreAccepted) {
    MockSharedSection section(view);
    AllocationProperties properties(0, true, nullptr, AllocationType::sharedImage, mockDeviceBitfield);

    for (auto type : {RESOURCE_1D, RESOURCE_2D, RESOURCE_3D}) {
        section.gmmParams.Type = type;
        section.gmmParams.Flags.Info.Linear = 1;
        auto allocation = memoryManager->createImageAllocationFromSection(section, properties);
        EXPECT_NE(nullptr, allocation);
        memoryManager->freeGraphicsMemory(allocation);
    }

    section.gmmParams.Type = RESOURCE_BUFFER;
    section.gmmParams.Flags.Info.Linear = 1;
    EXPECT_EQ(nullptr, memoryManager->createImageAllocationFromSection(section, properties));

    section.gmmParams.Type = RESOURCE_2D;
    section.gmmParams.Flags.Info.Linear = 0;
    EXPECT_EQ(nullptr, memoryManager->createImageAllocationFromSection(section, properties));
}

TEST_F(WddmMemoryManagerAllocationFromSharedSectionTest, givenImageLargerThanUsableSizeWhenCreatingImageAllocationFromSectionThenNullptrIsReturned) {
    MockSharedSection section(view);
    section.gmmParams.Type = RESOURCE_2D;
    section.gmmParams.Flags.Info.Linear = 1;
    section.gmmParams.Format = GMM_FORMAT_R8G8B8A8_UNORM_TYPE;
    section.gmmParams.BaseWidth64 = 256u;
    section.gmmParams.BaseHeight = 4u;
    section.usableSize = MemoryConstants::pageSize - 1;
    AllocationProperties properties(0, true, nullptr, AllocationType::sharedImage, mockDeviceBitfield);
    auto createAllocationCalledBefore = wddm->createAllocationResult.called;

    EXPECT_EQ(nullptr, memoryManager->createImageAllocationFromSection(section, properties));
    EXPECT_EQ(createAllocationCalledBefore, wddm->createAllocationResult.called);
}

TEST_F(WddmMemoryManagerAllocationFromSharedSectionTest, givenCreatingWddmAllocationFailsWhenCreatingImageAllocationFromSectionThenNullptrIsReturned) {
    MockSharedSection section(view);
    section.gmmParams.Type = RESOURCE_2D;
    section.gmmParams.Flags.Info.Linear = 1;
    wddm->failCreateAllocation = true;
    AllocationProperties properties(0, true, nullptr, AllocationType::sharedImage, mockDeviceBitfield);

    EXPECT_EQ(nullptr, memoryManager->createImageAllocationFromSection(section, properties));
}
