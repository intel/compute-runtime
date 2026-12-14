/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_aub_csr.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/hw_test.h"

using namespace NEO;

TEST(GraphicsAllocationTest, givenGmmOnHandleWhenSettingOwnedGmmOnThatHandleThenReplacedGmmIsFreed) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    MockMemoryManager memoryManager(executionEnvironment);
    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockRootDeviceIndex, MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    constexpr uint32_t handleId = 1u;
    allocation->resizeGmms(handleId + 1);
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[mockRootDeviceIndex]->getGmmHelper();
    allocation->setGmm(std::make_unique<MockGmm>(gmmHelper), handleId);

    auto newGmm = std::make_unique<MockGmm>(gmmHelper);
    auto newGmmPtr = newGmm.get();
    allocation->setGmm(std::move(newGmm), handleId);

    EXPECT_EQ(newGmmPtr, allocation->getGmm(handleId));
    memoryManager.freeGraphicsMemory(allocation);
}

class GraphicsAllocationPhysicalMemoryMappingTest : public ::testing::Test {
  protected:
    struct DestructionTrackingGmm : public MockGmm {
        DestructionTrackingGmm(GmmHelper *gmmHelper, bool &destroyed) : MockGmm(gmmHelper), destroyed(destroyed) {}
        ~DestructionTrackingGmm() override { destroyed = true; }
        bool &destroyed;
    };

    MockExecutionEnvironment executionEnvironment{defaultHwInfo.get()};
    GmmHelper *gmmHelper = executionEnvironment.rootDeviceEnvironments[mockRootDeviceIndex]->getGmmHelper();
    bool physicalGmmDestroyed = false;
    MockGraphicsAllocation physicalAllocation;
};

TEST_F(GraphicsAllocationPhysicalMemoryMappingTest, givenMappingLinkedToPhysicalAllocationWhenGmmIsSetOnPhysicalAllocationThenMappingReturnsThatGmm) {
    MockGraphicsAllocation mappedAllocation;
    mappedAllocation.setMappedPhysicalAllocation(&physicalAllocation);

    auto physicalGmm = std::make_unique<MockGmm>(gmmHelper);
    auto physicalGmmPtr = physicalGmm.get();
    physicalAllocation.setDefaultGmm(std::move(physicalGmm));

    EXPECT_EQ(physicalGmmPtr, mappedAllocation.getDefaultGmm());
}

TEST_F(GraphicsAllocationPhysicalMemoryMappingTest, givenMappingLinkedToPhysicalAllocationWhenMappingIsDestroyedThenPhysicalGmmIsNotDestroyed) {
    physicalAllocation.setDefaultGmm(std::make_unique<DestructionTrackingGmm>(gmmHelper, physicalGmmDestroyed));
    auto mappedAllocation = std::make_unique<MockGraphicsAllocation>();
    mappedAllocation->setMappedPhysicalAllocation(&physicalAllocation);

    mappedAllocation.reset();

    EXPECT_FALSE(physicalGmmDestroyed);
}

TEST_F(GraphicsAllocationPhysicalMemoryMappingTest, givenMappingLinkedToPhysicalAllocationWhenQueryingNumGmmsThenNumGmmsOfPhysicalAllocationIsReturned) {
    constexpr uint32_t physicalNumGmms = 3u;
    physicalAllocation.resizeGmms(physicalNumGmms);
    MockGraphicsAllocation mappedAllocation;
    mappedAllocation.setMappedPhysicalAllocation(&physicalAllocation);

    EXPECT_EQ(physicalNumGmms, mappedAllocation.getNumGmms());
}

TEST_F(GraphicsAllocationPhysicalMemoryMappingTest, givenMappingLinkedToPhysicalAllocationWhenSettingGmmsOnMappingThenAbortIsThrown) {
    MockGraphicsAllocation mappedAllocation;
    mappedAllocation.setMappedPhysicalAllocation(&physicalAllocation);

    EXPECT_THROW(mappedAllocation.setGmm(std::make_unique<MockGmm>(gmmHelper), 0u), std::exception);
    EXPECT_THROW(mappedAllocation.resizeGmms(2u), std::exception);
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenIsCreatedThenAllInspectionIdsAreSetToZero) {
    MockGraphicsAllocation graphicsAllocation(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, 0u, 0u, 0, MemoryPool::memoryNull, MemoryManager::maxOsContextCount);
    for (auto i = 0u; i < MemoryManager::maxOsContextCount; i++) {
        EXPECT_EQ(0u, graphicsAllocation.getInspectionId(i));
    }
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenIsCreatedThenTaskCountsAreInitializedProperly) {
    GraphicsAllocation graphicsAllocation1(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, 0u, 0u, 0, MemoryPool::memoryNull, MemoryManager::maxOsContextCount);
    GraphicsAllocation graphicsAllocation2(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, 0u, 0u, 0, MemoryPool::memoryNull, MemoryManager::maxOsContextCount);
    for (auto i = 0u; i < MemoryManager::maxOsContextCount; i++) {
        EXPECT_EQ(MockGraphicsAllocation::objectNotUsed, graphicsAllocation1.getTaskCount(i));
        EXPECT_EQ(MockGraphicsAllocation::objectNotUsed, graphicsAllocation2.getTaskCount(i));
        EXPECT_EQ(MockGraphicsAllocation::objectNotResident, graphicsAllocation1.getResidencyTaskCount(i));
        EXPECT_EQ(MockGraphicsAllocation::objectNotResident, graphicsAllocation2.getResidencyTaskCount(i));
    }
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenUpdatedTaskCountThenAllocationWasUsed) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isUsed());
    graphicsAllocation.updateTaskCount(0u, 0u);
    EXPECT_TRUE(graphicsAllocation.isUsed());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingSimulationInitialUploadDoneStateThenStateIsUpdated) {
    MockGraphicsAllocation graphicsAllocation;

    EXPECT_FALSE(graphicsAllocation.isSimulationInitialUploadDone());

    graphicsAllocation.setSimulationInitialUploadDone(true);
    EXPECT_TRUE(graphicsAllocation.isSimulationInitialUploadDone());

    graphicsAllocation.setSimulationInitialUploadDone(false);
    EXPECT_FALSE(graphicsAllocation.isSimulationInitialUploadDone());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingSharedPhysicalMemoryMappingThenStateIsUpdated) {
    MockGraphicsAllocation graphicsAllocation;

    EXPECT_FALSE(graphicsAllocation.isSharedPhysicalMemoryMapping());

    graphicsAllocation.setSharedPhysicalMemoryMapping(true);
    EXPECT_TRUE(graphicsAllocation.isSharedPhysicalMemoryMapping());

    graphicsAllocation.setSharedPhysicalMemoryMapping(false);
    EXPECT_FALSE(graphicsAllocation.isSharedPhysicalMemoryMapping());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationGetDefaultHandleAddressAndHandleSize) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_EQ(0lu, graphicsAllocation.getHandleAddressBase(0));
    EXPECT_EQ(0lu, graphicsAllocation.getHandleSize(0));
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenCheckingPartialObjectMappingThenDefaultImplementationReturnsFalse) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isPartialObjectMapping());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenCheckingReadOnlyGpuResourceThenDefaultImplementationReturnsFalse) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.GraphicsAllocation::isReadOnlyGpuResource());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenCheckingInternalHandleThenDefaultImplementationReturnsFalse) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.hasInternalHandle(0u));
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenUpdatedTaskCountThenOnlyOneTaskCountIsUpdated) {
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.updateTaskCount(1u, 0u);
    EXPECT_EQ(1u, graphicsAllocation.getTaskCount(0u));
    for (auto i = 1u; i < MemoryManager::maxOsContextCount; i++) {
        EXPECT_EQ(MockGraphicsAllocation::objectNotUsed, graphicsAllocation.getTaskCount(i));
    }
    graphicsAllocation.updateTaskCount(2u, 1u);
    EXPECT_EQ(1u, graphicsAllocation.getTaskCount(0u));
    EXPECT_EQ(2u, graphicsAllocation.getTaskCount(1u));
    for (auto i = 2u; i < MemoryManager::maxOsContextCount; i++) {
        EXPECT_EQ(MockGraphicsAllocation::objectNotUsed, graphicsAllocation.getTaskCount(i));
    }
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenGettingTaskCountForInvalidContextIdThenObjectNotUsedIsReturned) {
    MockGraphicsAllocation graphicsAllocation;
    for (auto i = 0u; i < MemoryManager::maxOsContextCount; i++) {
        graphicsAllocation.updateTaskCount(1u, i);
    }
    EXPECT_EQ(MockGraphicsAllocation::objectNotUsed, graphicsAllocation.getTaskCount(MemoryManager::maxOsContextCount));
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenUpdatingTaskCountForInvalidContextIdThenAbortExecution) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_THROW(graphicsAllocation.updateTaskCount(1u, MemoryManager::maxOsContextCount), std::runtime_error);
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenUpdatedTaskCountToobjectNotUsedValueThenUnregisterContext) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isUsed());
    graphicsAllocation.updateTaskCount(0u, 0u);
    EXPECT_TRUE(graphicsAllocation.isUsed());
    graphicsAllocation.updateTaskCount(MockGraphicsAllocation::objectNotUsed, 0u);
    EXPECT_FALSE(graphicsAllocation.isUsed());
}
TEST(GraphicsAllocationTest, whenTwoContextsUpdatedTaskCountAndOneOfThemUnregisteredThenOneContextUsageRemains) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isUsed());
    graphicsAllocation.updateTaskCount(0u, 0u);
    graphicsAllocation.updateTaskCount(0u, 1u);
    EXPECT_TRUE(graphicsAllocation.isUsed());
    graphicsAllocation.updateTaskCount(MockGraphicsAllocation::objectNotUsed, 0u);
    EXPECT_TRUE(graphicsAllocation.isUsed());
    graphicsAllocation.updateTaskCount(MockGraphicsAllocation::objectNotUsed, 0u);
    EXPECT_TRUE(graphicsAllocation.isUsed());
    graphicsAllocation.updateTaskCount(MockGraphicsAllocation::objectNotUsed, 1u);
    EXPECT_FALSE(graphicsAllocation.isUsed());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenUpdatedResidencyTaskCountToNonDefaultValueThenAllocationIsResident) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isResident(0u));
    uint32_t residencyTaskCount = 1u;
    graphicsAllocation.updateResidencyTaskCount(residencyTaskCount, 0u);
    EXPECT_EQ(residencyTaskCount, graphicsAllocation.getResidencyTaskCount(0u));
    EXPECT_TRUE(graphicsAllocation.isResident(0u));
    graphicsAllocation.updateResidencyTaskCount(MockGraphicsAllocation::objectNotResident, 0u);
    EXPECT_EQ(MockGraphicsAllocation::objectNotResident, graphicsAllocation.getResidencyTaskCount(0u));
    EXPECT_FALSE(graphicsAllocation.isResident(0u));
}

TEST(GraphicsAllocationTest, givenResidentGraphicsAllocationWhenResetResidencyTaskCountThenAllocationIsNotResident) {
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.updateResidencyTaskCount(1u, 0u);
    EXPECT_TRUE(graphicsAllocation.isResident(0u));

    graphicsAllocation.releaseResidencyInOsContext(0u);
    EXPECT_FALSE(graphicsAllocation.isResident(0u));
}

TEST(GraphicsAllocationTest, givenNonResidentGraphicsAllocationWhenCheckIfResidencyTaskCountIsBelowAnyValueThenReturnTrue) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isResident(0u));
    EXPECT_TRUE(graphicsAllocation.isResidencyTaskCountBelow(0u, 0u));
}

TEST(GraphicsAllocationTest, givenResidentGraphicsAllocationWhenCheckIfResidencyTaskCountIsBelowCurrentResidencyTaskCountThenReturnFalse) {
    MockGraphicsAllocation graphicsAllocation;
    auto currentResidencyTaskCount = 1u;
    graphicsAllocation.updateResidencyTaskCount(currentResidencyTaskCount, 0u);
    EXPECT_TRUE(graphicsAllocation.isResident(0u));
    EXPECT_FALSE(graphicsAllocation.isResidencyTaskCountBelow(currentResidencyTaskCount, 0u));
}

TEST(GraphicsAllocationTest, givenResidentGraphicsAllocationWhenCheckIfResidencyTaskCountIsBelowHigherThanCurrentResidencyTaskCountThenReturnTrue) {
    MockGraphicsAllocation graphicsAllocation;
    auto currentResidencyTaskCount = 1u;
    graphicsAllocation.updateResidencyTaskCount(currentResidencyTaskCount, 0u);
    EXPECT_TRUE(graphicsAllocation.isResident(0u));
    EXPECT_TRUE(graphicsAllocation.isResidencyTaskCountBelow(currentResidencyTaskCount + 1u, 0u));
}

TEST(GraphicsAllocationTest, givenResidentGraphicsAllocationWhenUpdatingResidencyTaskCountForUnusedContextIdThenDoEarlyReturn) {
    MockGraphicsAllocation graphicsAllocation;
    auto contextId = static_cast<uint32_t>(graphicsAllocation.usageInfos.size());
    graphicsAllocation.updateResidencyTaskCount(1u, contextId);
}

TEST(GraphicsAllocationTest, givenImportedAllocationWhenCheckingAubWritableThenFalseIsReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_TRUE(graphicsAllocation.isAubWritable(GraphicsAllocation::defaultBank));

    graphicsAllocation.setIsImported();
    EXPECT_FALSE(graphicsAllocation.isAubWritable(GraphicsAllocation::defaultBank));
}

TEST(GraphicsAllocationTest, givenAllocationTypeWhenCheckingCpuAccessRequiredThenReturnTrue) {
    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocType = static_cast<AllocationType>(i);

        switch (allocType) {
        case AllocationType::commandBuffer:
        case AllocationType::constantSurface:
        case AllocationType::globalSurface:
        case AllocationType::internalHeap:
        case AllocationType::linearStream:
        case AllocationType::printfSurface:
        case AllocationType::timestampPacketTagBuffer:
        case AllocationType::ringBuffer:
        case AllocationType::semaphoreBuffer:
        case AllocationType::debugContextSaveArea:
        case AllocationType::debugSbaTrackingBuffer:
        case AllocationType::gpuTimestampDeviceBuffer:
        case AllocationType::debugModuleArea:
        case AllocationType::assertBuffer:
        case AllocationType::syncDispatchToken:
        case AllocationType::syncBuffer:
            EXPECT_TRUE(GraphicsAllocation::isCpuAccessRequired(allocType));
            break;
        default:
            EXPECT_FALSE(GraphicsAllocation::isCpuAccessRequired(allocType));
            break;
        }
    }
}

TEST(GraphicsAllocationTest, whenAllocationRequiresCpuAccessThenAllocationIsLockable) {
    auto firstAllocationIdx = static_cast<int>(AllocationType::unknown);
    auto lastAllocationIdx = static_cast<int>(AllocationType::count);

    for (int allocationIdx = firstAllocationIdx; allocationIdx != lastAllocationIdx; allocationIdx++) {
        auto allocationType = static_cast<AllocationType>(allocationIdx);
        if (GraphicsAllocation::isCpuAccessRequired(allocationType)) {
            EXPECT_TRUE(GraphicsAllocation::isLockable(allocationType));
        }
    }
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsISAThenAllocationIsLockable) {
    EXPECT_TRUE(GraphicsAllocation::isLockable(AllocationType::kernelIsa));
    EXPECT_TRUE(GraphicsAllocation::isLockable(AllocationType::kernelIsaInternal));
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsBufferThenAllocationIsNotLockable) {
    EXPECT_FALSE(GraphicsAllocation::isLockable(AllocationType::buffer));
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsBufferHostMemoryThenAllocationIsLockable) {
    EXPECT_TRUE(GraphicsAllocation::isLockable(AllocationType::bufferHostMemory));
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsGpuTimestampDeviceBufferThenAllocationIsLockable) {
    EXPECT_TRUE(GraphicsAllocation::isLockable(AllocationType::gpuTimestampDeviceBuffer));
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsSvmGpuThenAllocationIsNotLockable) {
    EXPECT_FALSE(GraphicsAllocation::isLockable(AllocationType::svmGpu));
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsSvmZeroCopyThenAllocationIsLockable) {
    EXPECT_TRUE(GraphicsAllocation::isLockable(AllocationType::svmZeroCopy));
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsSharedResourceCopyThenAllocationIsLockable) {
    EXPECT_TRUE(GraphicsAllocation::isLockable(AllocationType::sharedResourceCopy));
}

TEST(GraphicsAllocationTest, whenAllocationTypeIsImageThenAllocationIsNotLockable) {
    EXPECT_FALSE(GraphicsAllocation::isLockable(AllocationType::image));
}

TEST(GraphicsAllocationTest, givenAllocationTypeWhenCheckingIs2MBPageAllocationTypeThenReturnTrue) {
    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocType = static_cast<AllocationType>(i);

        switch (allocType) {
        case AllocationType::timestampPacketTagBuffer:
        case AllocationType::gpuTimestampDeviceBuffer:
        case AllocationType::profilingTagBuffer:
        case AllocationType::printfSurface:
        case AllocationType::scratchSurface:
            EXPECT_TRUE(GraphicsAllocation::is2MBPageAllocationType(allocType));
            break;
        default:
            EXPECT_FALSE(GraphicsAllocation::is2MBPageAllocationType(allocType));
            break;
        }
    }
}

TEST(GraphicsAllocationTest, givenNumMemoryBanksWhenGettingNumHandlesForKmdSharedAllocationThenReturnCorrectValue) {
    DebugManagerStateRestore restore;

    EXPECT_EQ(1u, GraphicsAllocation::getNumHandlesForKmdSharedAllocation(1));
    EXPECT_EQ(2u, GraphicsAllocation::getNumHandlesForKmdSharedAllocation(2));

    debugManager.flags.CreateKmdMigratedSharedAllocationWithMultipleBOs.set(0);
    EXPECT_EQ(1u, GraphicsAllocation::getNumHandlesForKmdSharedAllocation(2));

    debugManager.flags.CreateKmdMigratedSharedAllocationWithMultipleBOs.set(1);
    EXPECT_EQ(2u, GraphicsAllocation::getNumHandlesForKmdSharedAllocation(2));
}

TEST(GraphicsAllocationTest, givenDefaultAllocationWhenGettingNumHandlesThenOneIsReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_EQ(1u, graphicsAllocation.getNumGmms());
}

TEST(GraphicsAllocationTest, givenAlwaysResidentAllocationWhenUpdateTaskCountThenItIsNotUpdated) {
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, 0u);

    graphicsAllocation.updateResidencyTaskCount(10u, 0u);

    EXPECT_EQ(graphicsAllocation.getResidencyTaskCount(0u), GraphicsAllocation::objectAlwaysResident);
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenInternalHandleIsBeingObtainedThenZeroIsReturned) {
    MockGraphicsAllocation graphicsAllocation;
    uint64_t handle = 0;
    graphicsAllocation.peekInternalHandle(nullptr, handle, nullptr);
    EXPECT_EQ(0ull, handle);
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenInternalHandleIsBeingObtainedOrCreatedThenZeroIsReturned) {
    MockGraphicsAllocation graphicsAllocation;
    uint64_t handle = 0;
    graphicsAllocation.createInternalHandle(nullptr, 0u, handle, nullptr);
    EXPECT_EQ(0ull, handle);
    graphicsAllocation.clearInternalHandle(0u);
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenGettingNumHandlesThenZeroIsReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_EQ(0u, graphicsAllocation.getNumHandles());
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenGettingNumHandlesAfterSettingNonZeroNumberThenZeroIsReturned) {
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.setNumHandles(64u);
    EXPECT_EQ(0u, graphicsAllocation.getNumHandles());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenQueryingUsedPageSizeThenCorrectSizeForMemoryPoolUsedIsReturned) {

    MemoryPool page4kPools[] = {MemoryPool::memoryNull,
                                MemoryPool::system4KBPages,
                                MemoryPool::system4KBPagesWith32BitGpuAddressing,
                                MemoryPool::systemCpuInaccessible};

    for (auto pool : page4kPools) {
        MockGraphicsAllocation graphicsAllocation(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, 0u, 0u, static_cast<osHandle>(1), pool, MemoryManager::maxOsContextCount);

        EXPECT_EQ(MemoryConstants::pageSize, graphicsAllocation.getUsedPageSize());
    }

    MemoryPool page64kPools[] = {MemoryPool::system64KBPages,
                                 MemoryPool::system64KBPagesWith32BitGpuAddressing,
                                 MemoryPool::localMemory};

    for (auto pool : page64kPools) {
        MockGraphicsAllocation graphicsAllocation(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, 0u, 0u, 0, pool, MemoryManager::maxOsContextCount);

        EXPECT_EQ(MemoryConstants::pageSize64k, graphicsAllocation.getUsedPageSize());
    }
}

TEST(GraphicsAllocationTest, givenLocalMemoryAllocationWhenQualifiedFor2MBPagesThenUsedPageSizeIs2MB) {
    MockGraphicsAllocation graphicsAllocation(nullptr, MemoryConstants::pageSize);
    graphicsAllocation.overrideMemoryPool(MemoryPool::localMemory);
    graphicsAllocation.setQualifiesFor2MBPages(true);

    EXPECT_EQ(static_cast<uint32_t>(MemoryConstants::pageSize2M), graphicsAllocation.getUsedPageSize());
}

TEST(GraphicsAllocationTest, givenLocalMemoryAllocationWhenNotQualifiedFor2MBPagesThenUsedPageSizeIs64KB) {
    MockGraphicsAllocation graphicsAllocation(nullptr, 10 * MemoryConstants::pageSize2M);
    graphicsAllocation.overrideMemoryPool(MemoryPool::localMemory);

    EXPECT_EQ(MemoryConstants::pageSize64k, graphicsAllocation.getUsedPageSize());
}

TEST(GraphicsAllocationTest, givenSystem64KBPagesAllocationWithSizeGreaterOrEqualTo2MBThenUsedPageSizeIs64KB) {
    MockGraphicsAllocation graphicsAllocation(nullptr, MemoryConstants::pageSize2M);
    graphicsAllocation.overrideMemoryPool(MemoryPool::system64KBPages);

    EXPECT_EQ(MemoryConstants::pageSize64k, graphicsAllocation.getUsedPageSize());
}

struct GraphicsAllocationTests : public ::testing::Test {
    template <typename GfxFamily>
    void initializeCsr() {
        executionEnvironment.initializeMemoryManager();
        DeviceBitfield deviceBitfield(3);
        auto csr = new MockAubCsr<GfxFamily>("", true, executionEnvironment, 0, deviceBitfield);
        csr->multiOsContextCapable = true;
        aubCsr.reset(csr);
    }

    template <typename GfxFamily>
    MockAubCsr<GfxFamily> &getAubCsr() {
        return *(static_cast<MockAubCsr<GfxFamily> *>(aubCsr.get()));
    }

    void gfxAllocationSetToDefault() {
        graphicsAllocation.storageInfo.memoryBanks = 0;
        graphicsAllocation.overrideMemoryPool(MemoryPool::memoryNull);
    }

    MockExecutionEnvironment executionEnvironment;
    std::unique_ptr<CommandStreamReceiver> aubCsr;
    MockGraphicsAllocation graphicsAllocation;
};

HWTEST_F(GraphicsAllocationTests, givenGraphicsAllocationThatHasPageTablesCloningWhenWriteableFlagsAreUsedThenDefaultBankIsUsed) {
    initializeCsr<FamilyType>();
    auto &aubCsr = getAubCsr<FamilyType>();

    gfxAllocationSetToDefault();
    graphicsAllocation.storageInfo.memoryBanks = 0x2;
    graphicsAllocation.overrideMemoryPool(MemoryPool::localMemory);
    graphicsAllocation.storageInfo.cloningOfPageTables = true;

    EXPECT_TRUE(aubCsr.isAubWritable(graphicsAllocation));

    // modify non default bank
    graphicsAllocation.setAubWritable(false, 0x2);

    EXPECT_TRUE(aubCsr.isAubWritable(graphicsAllocation));

    aubCsr.setAubWritable(false, graphicsAllocation);

    EXPECT_FALSE(aubCsr.isAubWritable(graphicsAllocation));

    EXPECT_TRUE(aubCsr.isTbxWritable(graphicsAllocation));

    graphicsAllocation.setTbxWritable(false, 0x2);
    EXPECT_TRUE(aubCsr.isTbxWritable(graphicsAllocation));

    aubCsr.setTbxWritable(false, graphicsAllocation);

    EXPECT_FALSE(aubCsr.isTbxWritable(graphicsAllocation));
}

uint32_t MockGraphicsAllocationTaskCount::getTaskCountCalleedTimes = 0;

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenAssignedTaskCountEqualZeroThenPrepareForResidencyDoeNotCallGetTaskCount) {
    MockGraphicsAllocationTaskCount::getTaskCountCalleedTimes = 0;
    MockGraphicsAllocationTaskCount graphicsAllocation;
    graphicsAllocation.setHostPtrTaskCountAssignment(0);
    graphicsAllocation.prepareHostPtrForResidency(nullptr);
    EXPECT_EQ(MockGraphicsAllocationTaskCount::getTaskCountCalleedTimes, 0u);
    MockGraphicsAllocationTaskCount::getTaskCountCalleedTimes = 0;
}

HWTEST_F(GraphicsAllocationTests, givenGraphicsAllocationWhenAssignedTaskCountAbovelZeroThenPrepareForResidencyGetTaskCountWasCalled) {
    executionEnvironment.initializeMemoryManager();
    auto osContext = std::unique_ptr<OsContext>(OsContext::create(nullptr, 0, 0, EngineDescriptorHelper::getDefaultDescriptor()));
    MockCommandStreamReceiver csr(executionEnvironment, 0, 1);
    csr.setupContext(*osContext);
    MockGraphicsAllocationTaskCount::getTaskCountCalleedTimes = 0;
    MockGraphicsAllocationTaskCount graphicsAllocation;
    graphicsAllocation.setHostPtrTaskCountAssignment(1);
    graphicsAllocation.prepareHostPtrForResidency(&csr);
    EXPECT_EQ(MockGraphicsAllocationTaskCount::getTaskCountCalleedTimes, 1u);
    MockGraphicsAllocationTaskCount::getTaskCountCalleedTimes = 0;
}

HWTEST_F(GraphicsAllocationTests, givenGraphicsAllocationAllocTaskCountHigherThanInCsrThenUpdateTaskCountWasNotCalled) {
    executionEnvironment.initializeMemoryManager();
    auto osContext = std::unique_ptr<OsContext>(OsContext::create(nullptr, 0, 0, EngineDescriptorHelper::getDefaultDescriptor()));
    MockCommandStreamReceiver csr(executionEnvironment, 0, 1);
    csr.setupContext(*osContext);
    MockGraphicsAllocationTaskCount graphicsAllocation;
    graphicsAllocation.updateTaskCount(10u, 0u);
    *csr.getTagAddress() = 5;
    graphicsAllocation.setHostPtrTaskCountAssignment(1);
    auto calledTimesBefore = graphicsAllocation.updateTaskCountCalleedTimes;
    graphicsAllocation.prepareHostPtrForResidency(&csr);
    EXPECT_EQ(graphicsAllocation.updateTaskCountCalleedTimes, calledTimesBefore);
}

HWTEST_F(GraphicsAllocationTests, givenGraphicsAllocationAllocTaskCountLowerThanInCsrThenUpdateTaskCountWasCalled) {
    executionEnvironment.initializeMemoryManager();
    auto osContext = std::unique_ptr<OsContext>(OsContext::create(nullptr, 0, 0, EngineDescriptorHelper::getDefaultDescriptor()));
    MockCommandStreamReceiver csr(executionEnvironment, 0, 1);
    csr.setupContext(*osContext);
    MockGraphicsAllocationTaskCount graphicsAllocation;
    graphicsAllocation.updateTaskCount(5u, 0u);
    csr.taskCount = 10;
    graphicsAllocation.setHostPtrTaskCountAssignment(1);
    auto calledTimesBefore = graphicsAllocation.updateTaskCountCalleedTimes;
    graphicsAllocation.prepareHostPtrForResidency(&csr);
    EXPECT_EQ(graphicsAllocation.updateTaskCountCalleedTimes, calledTimesBefore + 1u);
}

HWTEST_F(GraphicsAllocationTests, givenGraphicsAllocationAllocTaskCountNotUsedLowerThanInCsrThenUpdateTaskCountWasCalled) {
    executionEnvironment.initializeMemoryManager();
    auto osContext = std::unique_ptr<OsContext>(OsContext::create(nullptr, 0, 0, EngineDescriptorHelper::getDefaultDescriptor()));
    MockCommandStreamReceiver csr(executionEnvironment, 0, 1);
    csr.setupContext(*osContext);
    MockGraphicsAllocationTaskCount graphicsAllocation;
    graphicsAllocation.updateTaskCount(GraphicsAllocation::objectNotResident, 0u);
    csr.taskCount = 10;
    graphicsAllocation.setHostPtrTaskCountAssignment(1);
    auto calledTimesBefore = graphicsAllocation.updateTaskCountCalleedTimes;
    graphicsAllocation.prepareHostPtrForResidency(&csr);
    EXPECT_EQ(graphicsAllocation.updateTaskCountCalleedTimes, calledTimesBefore + 1u);
}

HWTEST_F(GraphicsAllocationTests, givenGraphicsAllocationAllocTaskCountLowerThanInCsrThenAssignmentCountIsDecremented) {
    executionEnvironment.initializeMemoryManager();
    auto osContext = std::unique_ptr<OsContext>(OsContext::create(nullptr, 0, 0, EngineDescriptorHelper::getDefaultDescriptor()));
    MockCommandStreamReceiver csr(executionEnvironment, 0, 1);
    csr.setupContext(*osContext);
    MockGraphicsAllocationTaskCount graphicsAllocation;
    graphicsAllocation.updateTaskCount(5u, 0u);
    csr.taskCount = 10;
    graphicsAllocation.setHostPtrTaskCountAssignment(1);
    graphicsAllocation.prepareHostPtrForResidency(&csr);
    EXPECT_EQ(graphicsAllocation.getHostPtrTaskCountAssignment(), 0u);
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenHasAllocationReadOnlyTypeCalledThenFalseReturned) {
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::buffer;
    EXPECT_FALSE(graphicsAllocation.hasAllocationReadOnlyType());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsKernelIsaAndMaskSupportItThenAllocationHasReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::kernelIsa) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::kernelIsa;
    EXPECT_TRUE(graphicsAllocation.hasAllocationReadOnlyType());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsInternalIsaAndMaskSupportItThenAllocationHasReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::kernelIsaInternal) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::kernelIsaInternal;
    EXPECT_TRUE(graphicsAllocation.hasAllocationReadOnlyType());
}
TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsCommandBufferAndMaskSupportItThenAllocationHasReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::commandBuffer) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::commandBuffer;
    EXPECT_TRUE(graphicsAllocation.hasAllocationReadOnlyType());
}
TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsLinearStreamAndMaskSupportItThenAllocationHasReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::linearStream) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::linearStream;
    EXPECT_TRUE(graphicsAllocation.hasAllocationReadOnlyType());
}
TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsKernelIsaAndMaskDoesNotSupportItThenAllocationHasReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::linearStream) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::kernelIsa;
    EXPECT_TRUE(graphicsAllocation.hasAllocationReadOnlyType());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsInternalIsaAndMaskDoesNotSupportItThenAllocationHasReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::kernelIsa) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::kernelIsaInternal;
    EXPECT_TRUE(graphicsAllocation.hasAllocationReadOnlyType());
}
TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsCommandBufferAndMaskDoesNotSupportItThenAllocationHasNotReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::kernelIsaInternal) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::commandBuffer;
    EXPECT_FALSE(graphicsAllocation.hasAllocationReadOnlyType());
}
TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsLinearStreamAndMaskDoesNotSupportItThenAllocationHasNotReadonlyType) {
    DebugManagerStateRestore restorer;
    auto mask = 1llu << (static_cast<int64_t>(AllocationType::commandBuffer) - 1);
    debugManager.flags.ReadOnlyAllocationsTypeMask.set(mask);
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::linearStream;
    EXPECT_FALSE(graphicsAllocation.hasAllocationReadOnlyType());
}
TEST(GraphicsAllocationTest, givenGraphicsAllocationsWhenAllocationTypeIsRingBufferThenAllocationHasReadonlyType) {
    MockGraphicsAllocation graphicsAllocation;
    graphicsAllocation.hasAllocationReadOnlyTypeCallBase = true;
    graphicsAllocation.allocationType = AllocationType::ringBuffer;
    EXPECT_TRUE(graphicsAllocation.hasAllocationReadOnlyType());
}
TEST(GraphicsAllocationTest, givenOtherThanPreemptionAllocationTypeWhenIsZeroInitRequiredIsCalledThenFalseReturned) {
    for (std::underlying_type_t<AllocationType> allocType = 0; allocType < static_cast<std::underlying_type_t<AllocationType>>(AllocationType::count); allocType++) {
        if (static_cast<AllocationType>(allocType) == AllocationType::preemption) {
            EXPECT_TRUE(GraphicsAllocation::isZeroInitRequired(static_cast<AllocationType>(allocType)));
        } else {
            EXPECT_FALSE(GraphicsAllocation::isZeroInitRequired(static_cast<AllocationType>(allocType)));
        }
    }
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenCheckingShareableHostMemoryThenFalseReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isShareableHostMemory());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingShareableHostMemoryThenValueIsReflected) {
    MockGraphicsAllocation graphicsAllocation;

    graphicsAllocation.setShareableHostMemory(true);
    EXPECT_TRUE(graphicsAllocation.isShareableHostMemory());

    graphicsAllocation.setShareableHostMemory(false);
    EXPECT_FALSE(graphicsAllocation.isShareableHostMemory());
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenCheckingCanBeReadOnlyThenTrueReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_TRUE(graphicsAllocation.canBeReadOnly());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingCantBeReadOnlyThenCanBeReadOnlyReturnsFalse) {
    MockGraphicsAllocation graphicsAllocation;

    graphicsAllocation.setAsCantBeReadOnly(true);
    EXPECT_FALSE(graphicsAllocation.canBeReadOnly());

    graphicsAllocation.setAsCantBeReadOnly(false);
    EXPECT_TRUE(graphicsAllocation.canBeReadOnly());
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenCheckingExplicitlyMadeResidentThenFalseReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.isExplicitlyMadeResident());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingExplicitlyMadeResidentThenValueIsReflected) {
    MockGraphicsAllocation graphicsAllocation;

    graphicsAllocation.setExplicitlyMadeResident(true);
    EXPECT_TRUE(graphicsAllocation.isExplicitlyMadeResident());

    graphicsAllocation.setExplicitlyMadeResident(false);
    EXPECT_FALSE(graphicsAllocation.isExplicitlyMadeResident());
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenCheckingIsImportedThenFalseReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.getIsImported());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingIsImportedThenGetIsImportedReturnsTrue) {
    MockGraphicsAllocation graphicsAllocation;

    graphicsAllocation.setIsImported();
    EXPECT_TRUE(graphicsAllocation.getIsImported());
}

TEST(GraphicsAllocationTest, givenDefaultGraphicsAllocationWhenCheckingQualifiesFor2MBPagesThenFalseReturned) {
    MockGraphicsAllocation graphicsAllocation;
    EXPECT_FALSE(graphicsAllocation.qualifiesFor2MBPages());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingQualifiesFor2MBPagesThenValueIsReflected) {
    MockGraphicsAllocation graphicsAllocation;

    graphicsAllocation.setQualifiesFor2MBPages(true);
    EXPECT_TRUE(graphicsAllocation.qualifiesFor2MBPages());

    graphicsAllocation.setQualifiesFor2MBPages(false);
    EXPECT_FALSE(graphicsAllocation.qualifiesFor2MBPages());
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenSettingInspectionIdThenGetInspectionIdReturnsUpdatedValue) {
    MockGraphicsAllocation graphicsAllocation;
    const uint32_t contextId = 0u;
    EXPECT_EQ(0u, graphicsAllocation.getInspectionId(contextId));

    graphicsAllocation.setInspectionId(42u, contextId);
    EXPECT_EQ(42u, graphicsAllocation.getInspectionId(contextId));
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenResettingInspectionIdsThenAllContextsAreZero) {
    MockGraphicsAllocation graphicsAllocation;

    for (auto i = 0u; i < MemoryManager::maxOsContextCount; i++) {
        graphicsAllocation.setInspectionId(i + 1u, i);
    }

    graphicsAllocation.resetInspectionIds();

    for (auto i = 0u; i < MemoryManager::maxOsContextCount; i++) {
        EXPECT_EQ(0u, graphicsAllocation.getInspectionId(i));
    }
}

TEST(GraphicsAllocationTest, givenGraphicsAllocationWhenClearingUsageInfoThenInspectionIdsAreZeroed) {
    MockGraphicsAllocation graphicsAllocation;

    for (auto i = 0u; i < MemoryManager::maxOsContextCount; i++) {
        graphicsAllocation.setInspectionId(i + 1u, i);
        graphicsAllocation.updateTaskCount(1u, i);
        graphicsAllocation.updateResidencyTaskCount(1u, i);
    }

    graphicsAllocation.clearUsageInfo();

    for (auto i = 0u; i < MemoryManager::maxOsContextCount; i++) {
        EXPECT_EQ(0u, graphicsAllocation.getInspectionId(i));
        EXPECT_EQ(GraphicsAllocation::objectNotUsed, graphicsAllocation.getTaskCount(i));
        EXPECT_EQ(GraphicsAllocation::objectNotResident, graphicsAllocation.getResidencyTaskCount(i));
    }
}

TEST(GraphicsAllocationTest, givenAllocationInfoFlagsThatInspectionIdExistsInSeparateArrayFromTaskCounts) {
    MockGraphicsAllocation graphicsAllocation;

    graphicsAllocation.setInspectionId(99u, 0u);
    graphicsAllocation.updateTaskCount(5u, 0u);
    graphicsAllocation.updateResidencyTaskCount(3u, 0u);

    EXPECT_EQ(99u, graphicsAllocation.getInspectionId(0u));
    EXPECT_EQ(5u, graphicsAllocation.getTaskCount(0u));
    EXPECT_EQ(3u, graphicsAllocation.getResidencyTaskCount(0u));
}
