/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_stream/submissions_aggregator.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/direct_submission/dispatchers/blitter_dispatcher.h"
#include "shared/source/direct_submission/dispatchers/render_dispatcher.h"
#include "shared/source/direct_submission/relaxed_ordering_helper.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/flush_stamp.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/utilities/cpu_info.h"
#include "shared/test/common/cmd_parse/hw_parse.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/dispatch_flags_helper.h"
#include "shared/test/common/helpers/raii_product_helper.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_csr.h"
#include "shared/test/common/mocks/mock_direct_submission_hw.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_io_functions.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/unit_test/fixtures/direct_submission_fixture.h"

#include <algorithm>

using DirectSubmissionTest = Test<DirectSubmissionFixture>;

struct DirectSubmissionLocalMemoryFixture : DirectSubmissionFixture {
    void setUp() {
        this->debugRestore = std::make_unique<DebugManagerStateRestore>();
        debugManager.flags.EnableLocalMemory.set(1);
        debugManager.flags.DirectSubmissionSemaphorePlacement.set(0);
        debugManager.flags.DirectSubmissionRelaxedOrdering.set(0);
        DirectSubmissionFixture::setUp();
        this->productHelper = std::make_unique<RAIIProductHelperFactory<MockProductHelper>>(*this->pDevice->getExecutionEnvironment()->rootDeviceEnvironments[this->pDevice->getRootDeviceIndex()]);
        this->productHelper->mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;
    }

    void tearDown() {
        this->productHelper.reset();
        DirectSubmissionFixture::tearDown();
        this->debugRestore.reset();
    }

    std::unique_ptr<DebugManagerStateRestore> debugRestore;
    std::unique_ptr<RAIIProductHelperFactory<MockProductHelper>> productHelper;
};

using DirectSubmissionSemaphorePoolTest = Test<DirectSubmissionLocalMemoryFixture>;
using DirectSubmissionRingSizeTest = Test<DirectSubmissionLocalMemoryFixture>;

HWTEST_F(DirectSubmissionRingSizeTest, givenRingPlacementAndAlignmentPolicyWhenInitializingThenUsableSizeFitsStandaloneAllocation) {
    auto memoryManager = static_cast<MockMemoryManager *>(this->pDevice->getMemoryManager());
    VariableBackup localMemorySupportBackup{&memoryManager->localMemorySupported};
    for (auto localMemorySupported : {false, true}) {
        memoryManager->localMemorySupported[this->rootDeviceIndex] = localMemorySupported;
        for (auto alignTo2MB : {false, true}) {
            this->productHelper->mockProductHelper->is2MBLocalMemAlignmentEnabledResult = alignTo2MB;
            for (auto useSystemMemory : {false, true}) {
                debugManager.flags.DirectSubmissionBufferPlacement.set(useSystemMemory ? 1 : 0);
                auto checkRingSize = [&]<typename Dispatcher>() {
                    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*this->pDevice->getDefaultEngine().commandStreamReceiver);
                    ASSERT_TRUE(directSubmission.initialize(false));
                    const auto useLocalMemory = localMemorySupported && !useSystemMemory;
                    const auto expectedUsableSize = alignTo2MB && useLocalMemory ? MemoryConstants::pageSize2M - MemoryConstants::pageSize : 256 * MemoryConstants::kiloByte;
                    const auto expectedAllocationSize = alignUp(expectedUsableSize + MemoryConstants::pageSize, MemoryConstants::pageSize64k);
                    EXPECT_EQ(expectedUsableSize, directSubmission.ringCommandStream.getMaxAvailableSpace());
                    for (auto &ring : directSubmission.ringBuffers) {
                        EXPECT_FALSE(ring.ringBuffer->isView());
                        EXPECT_EQ(useLocalMemory, ring.ringBuffer->isAllocatedInLocalMemoryPool());
                        EXPECT_EQ(expectedAllocationSize, ring.ringBuffer->getUnderlyingBufferSize());
                    }
                };
                checkRingSize.template operator()<RenderDispatcher<FamilyType>>();
                checkRingSize.template operator()<BlitterDispatcher<FamilyType>>();
            }
        }
    }
}

HWTEST_F(DirectSubmissionRingSizeTest, givenLargeRingWhenFillingBeyond256KBAndSwitchingThenInitialAndAsyncRingsRetainUsableSize) {
    debugManager.flags.DirectSubmissionBufferPlacement.set(0);
    this->pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface = std::make_unique<MockMemoryOperations>();
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*this->pDevice->getDefaultEngine().commandStreamReceiver);
    ASSERT_TRUE(directSubmission.initialize(true));
    directSubmission.isCompletedReturn = true;
    const auto initialRingBufferCount = directSubmission.ringBuffers.size();

    const auto usableSize = MemoryConstants::pageSize2M - MemoryConstants::pageSize;
    for (auto ringIndex = 0u; ringIndex < 3u; ringIndex++) {
        auto ring = directSubmission.ringCommandStream.getGraphicsAllocation();
        ASSERT_EQ(MemoryConstants::pageSize2M, ring->getUnderlyingBufferSize());
        EXPECT_EQ(usableSize, directSubmission.ringCommandStream.getMaxAvailableSpace());
        auto tail = ptrOffset(ring->getUnderlyingBuffer(), usableSize);
        memset(tail, 0x5a, MemoryConstants::pageSize);

        const auto remainingSpace = directSubmission.getSizeSwitchRingBufferSection() + directSubmission.getSizeEnd(false);
        auto bytesToFill = directSubmission.ringCommandStream.getAvailableSpace() - remainingSpace;
        memset(directSubmission.ringCommandStream.getSpace(bytesToFill), 0, bytesToFill);
        EXPECT_GT(directSubmission.ringCommandStream.getUsed(), 256 * MemoryConstants::kiloByte);
        directSubmission.ensureRingBufferSpace(remainingSpace, nullptr);
        EXPECT_EQ(ring, directSubmission.ringCommandStream.getGraphicsAllocation());
        directSubmission.ensureRingBufferSpace(remainingSpace + 1, nullptr);
        EXPECT_NE(ring, directSubmission.ringCommandStream.getGraphicsAllocation());
        EXPECT_EQ(usableSize, directSubmission.ringCommandStream.getMaxAvailableSpace());
        EXPECT_TRUE(std::all_of(static_cast<uint8_t *>(tail), ptrOffset(static_cast<uint8_t *>(tail), MemoryConstants::pageSize), [](uint8_t value) { return value == 0x5a; }));
    }
    EXPECT_GT(directSubmission.fetchAsyncRingBufferCalled, 0u);
    EXPECT_GT(directSubmission.ringBuffers.size(), initialRingBufferCount);
}

HWTEST_F(DirectSubmissionRingSizeTest, givenLocalRingWhenSwitchingToAsyncSystemMemoryRingThenStreamCapacityMatchesNewAllocation) {
    debugManager.flags.DirectSubmissionBufferPlacement.set(0);
    this->pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface = std::make_unique<MockMemoryOperations>();
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*this->pDevice->getDefaultEngine().commandStreamReceiver);
    ASSERT_TRUE(directSubmission.initialize(false));
    directSubmission.isCompletedReturn = true;
    EXPECT_EQ(MemoryConstants::pageSize2M - MemoryConstants::pageSize, directSubmission.ringCommandStream.getMaxAvailableSpace());

    debugManager.flags.DirectSubmissionBufferPlacement.set(1);
    for (auto switchIndex = 0u; switchIndex < 2u; switchIndex++) {
        directSubmission.ensureRingBufferSpace(directSubmission.ringCommandStream.getAvailableSpace() + 1, nullptr);
    }
    EXPECT_GT(directSubmission.fetchAsyncRingBufferCalled, 0u);
    EXPECT_TRUE(MemoryPoolHelper::isSystemMemoryPool(directSubmission.ringCommandStream.getGraphicsAllocation()->getMemoryPool()));
    EXPECT_EQ(256 * MemoryConstants::kiloByte, directSubmission.ringCommandStream.getMaxAvailableSpace());
}

HWTEST_F(DirectSubmissionSemaphorePoolTest, givenLocalSemaphoresWhenInitializingMultipleDirectSubmissionsThenSeparateViewsShareDevicePool) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> first(*pDevice->getDefaultEngine().commandStreamReceiver);
    MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>> second(*pDevice->getDefaultEngine().commandStreamReceiver);

    ASSERT_TRUE(first.initialize(false));
    first.semaphoreData->queueWorkCount = 123u;
    ASSERT_TRUE(second.initialize(false));

    ASSERT_TRUE(first.semaphores->isView());
    ASSERT_TRUE(second.semaphores->isView());
    auto parent = first.semaphores->getParentAllocation();
    EXPECT_EQ(parent, second.semaphores->getParentAllocation());
    EXPECT_TRUE(pDevice->getSemaphorePoolAllocator().isPoolBuffer(parent));
    EXPECT_EQ(MemoryPool::localMemory, parent->getMemoryPool());
    EXPECT_EQ(SemaphorePoolTraits::defaultPoolSize, parent->getUnderlyingBufferSize());
    EXPECT_EQ(AllocationType::semaphoreBuffer, parent->getAllocationType());
    EXPECT_EQ(pDevice->getRootDeviceIndex(), parent->getRootDeviceIndex());
    EXPECT_EQ(pDevice->getDeviceBitfield(), parent->storageInfo.subDeviceBitfield);

    for (auto allocation : {first.semaphores, second.semaphores}) {
        EXPECT_EQ(MemoryConstants::pageSize, allocation->getUnderlyingBufferSize());
        EXPECT_EQ(parent->getGpuAddress() + allocation->getOffsetInParent(), allocation->getGpuAddress());
        EXPECT_EQ(ptrOffset(parent->getUnderlyingBuffer(), allocation->getOffsetInParent()), allocation->getUnderlyingBuffer());
    }
    EXPECT_NE(first.semaphoreGpuVa, second.semaphoreGpuVa);
    EXPECT_EQ(first.semaphores->getGpuAddress(), first.semaphoreGpuVa);
    EXPECT_EQ(second.semaphores->getGpuAddress(), second.semaphoreGpuVa);
    EXPECT_EQ(123u, first.semaphoreData->queueWorkCount);
    EXPECT_EQ(0u, second.semaphoreData->queueWorkCount);
}

HWTEST_F(DirectSubmissionSemaphorePoolTest, givenPlatformWithout2MBAlignmentWhenInitializingDirectSubmissionThenSemaphoreIsNotPooled) {
    productHelper->mockProductHelper->is2MBLocalMemAlignmentEnabledResult = false;
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    ASSERT_TRUE(directSubmission.initialize(false));
    EXPECT_FALSE(directSubmission.semaphores->isView());
    EXPECT_EQ(MemoryPool::localMemory, directSubmission.semaphores->getMemoryPool());
}

HWTEST_F(DirectSubmissionSemaphorePoolTest, givenSystemMemoryPlacementWhenInitializingDirectSubmissionThenSemaphoreIsNotPooled) {
    debugManager.flags.DirectSubmissionSemaphorePlacement.set(1);
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    ASSERT_TRUE(directSubmission.initialize(false));
    EXPECT_FALSE(directSubmission.semaphores->isView());
    EXPECT_TRUE(MemoryPoolHelper::isSystemMemoryPool(directSubmission.semaphores->getMemoryPool()));
}

HWTEST_F(DirectSubmissionSemaphorePoolTest, givenSemaphoreAllocationOutsideDirectSubmissionWhenAllocatingThenAllocationIsNotPooled) {
    AllocationProperties properties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize,
                                    AllocationType::semaphoreBuffer, pDevice->getDeviceBitfield()};
    auto allocation = pDevice->getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);

    ASSERT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->isView());
    pDevice->getMemoryManager()->freeGraphicsMemory(allocation);
}

HWTEST_F(DirectSubmissionSemaphorePoolTest, givenFullSemaphorePoolWhenDirectSubmissionIsDestroyedThenItsChunkCanBeReusedWithoutAffectingOtherSemaphores) {
    auto &allocator = pDevice->getSemaphorePoolAllocator();
    auto directSubmission = std::make_unique<MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>>(*pDevice->getDefaultEngine().commandStreamReceiver);
    ASSERT_TRUE(directSubmission->initialize(false));
    auto parent = directSubmission->semaphores->getParentAllocation();
    ASSERT_NE(nullptr, parent);
    auto freedGpuAddress = directSubmission->semaphoreGpuVa;
    const auto allocationCount = parent->getUnderlyingBufferSize() / MemoryConstants::pageSize;
    std::vector<GraphicsAllocation *> allocations;
    for (size_t i = 1; i < allocationCount; i++) {
        auto allocation = allocator.allocate(MemoryConstants::pageSize);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(parent, allocation->getParentAllocation());
        allocations.push_back(allocation);
    }
    memset(allocations.front()->getUnderlyingBuffer(), 0x5a, MemoryConstants::pageSize);
    directSubmission.reset();

    auto reused = allocator.allocate(MemoryConstants::pageSize);
    ASSERT_NE(nullptr, reused);
    EXPECT_EQ(parent, reused->getParentAllocation());
    EXPECT_EQ(freedGpuAddress, reused->getGpuAddress());
    EXPECT_EQ(0x5a, *static_cast<uint8_t *>(allocations.front()->getUnderlyingBuffer()));

    auto overflow = allocator.allocate(MemoryConstants::pageSize);
    ASSERT_NE(nullptr, overflow);
    EXPECT_NE(parent, overflow->getParentAllocation());
    allocator.free(overflow);
    allocator.free(reused);
    for (auto allocation : allocations) {
        allocator.free(allocation);
    }
}

HWTEST_F(DirectSubmissionSemaphorePoolTest, givenSemaphorePoolAllocationFailureWhenInitializingDirectSubmissionThenStandaloneAllocationIsUsed) {
    struct SemaphorePoolFailMemoryManager : MockMemoryManager {
        using MockMemoryManager::allocateGraphicsMemoryWithProperties;
        using MockMemoryManager::MockMemoryManager;

        GraphicsAllocation *allocateGraphicsMemoryWithProperties(const AllocationProperties &properties) override {
            if (properties.allocationType == AllocationType::semaphoreBuffer && properties.size == SemaphorePoolTraits::defaultPoolSize) {
                this->poolAllocationAttempts++;
                return nullptr;
            }
            return MockMemoryManager::allocateGraphicsMemoryWithProperties(properties);
        }

        uint32_t poolAllocationAttempts = 0;
    };
    auto &executionEnvironment = *pDevice->getExecutionEnvironment();
    auto memoryManager = std::make_unique<SemaphorePoolFailMemoryManager>(true, executionEnvironment);
    auto mockMemoryManager = memoryManager.get();
    std::unique_ptr<MemoryManager> originalMemoryManager = std::move(executionEnvironment.memoryManager);
    executionEnvironment.memoryManager = std::move(memoryManager);
    {
        MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
        EXPECT_TRUE(directSubmission.initialize(false));
        EXPECT_GT(mockMemoryManager->poolAllocationAttempts, 0u);
        EXPECT_FALSE(directSubmission.semaphores->isView());
    }
    executionEnvironment.memoryManager = std::move(originalMemoryManager);
}

HWTEST_F(DirectSubmissionTest, givenStartedRingWhenTryingToFlushMonitorFenceThenNothingIsDispatched) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    EXPECT_TRUE(directSubmission.initialize(true));
    auto usedBefore = directSubmission.ringCommandStream.getUsed();

    EXPECT_FALSE(directSubmission.tryFlushMonitorFence(true));
    EXPECT_EQ(usedBefore, directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionDisabledWhenStopThenRingIsNotStopped) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallDirectSubmissionAvailable = true;
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    EXPECT_TRUE(directSubmission.ringStart);

    csr.stopDirectSubmission(false, false);
    EXPECT_TRUE(directSubmission.ringStart);

    csr.directSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenStopThenRingIsNotStarted) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallDirectSubmissionAvailable = true;
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.directSubmission.reset(&directSubmission);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    EXPECT_TRUE(directSubmission.ringStart);

    csr.stopDirectSubmission(false, false);
    EXPECT_FALSE(directSubmission.ringStart);

    csr.directSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenBlitterDirectSubmissionWhenStopThenRingIsNotStarted) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = true;
    MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    std::unique_ptr<OsContext> osContext(OsContext::create(pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->osInterface.get(), pDevice->getRootDeviceIndex(), 0,
                                                           EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::regular},
                                                                                                        PreemptionMode::ThreadGroup, pDevice->getDeviceBitfield())));
    csr.blitterDirectSubmission.reset(&directSubmission);
    csr.osContext = nullptr;
    csr.setupContext(*osContext);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    EXPECT_TRUE(directSubmission.ringStart);

    csr.stopDirectSubmission(false, false);
    EXPECT_FALSE(directSubmission.ringStart);

    csr.blitterDirectSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenNoDirectSubmissionWhenCheckingIfDirectSubmissionRingIsRunningThenFalseIsReturned) {
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.directSubmission.reset();

    EXPECT_FALSE(csr.isDirectSubmissionRingRunning());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenCheckingIfDirectSubmissionRingIsRunningThenRingStartIsReturned) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.directSubmission.reset(&directSubmission);

    directSubmission.ringStart = true;
    EXPECT_TRUE(csr.isDirectSubmissionRingRunning());
    directSubmission.ringStart = false;
    EXPECT_FALSE(csr.isDirectSubmissionRingRunning());

    csr.directSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenBlitterDirectSubmissionWhenCheckingIfDirectSubmissionRingIsRunningThenBlitterRingStartIsReturned) {
    MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    std::unique_ptr<OsContext> osContext(OsContext::create(pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->osInterface.get(), pDevice->getRootDeviceIndex(), 0,
                                                           EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::regular},
                                                                                                        PreemptionMode::ThreadGroup, pDevice->getDeviceBitfield())));
    csr.osContext = nullptr;
    csr.setupContext(*osContext);
    csr.blitterDirectSubmission.reset();
    EXPECT_FALSE(csr.isDirectSubmissionRingRunning());

    csr.blitterDirectSubmission.reset(&directSubmission);
    directSubmission.ringStart = true;
    EXPECT_TRUE(csr.isDirectSubmissionRingRunning());
    directSubmission.ringStart = false;
    EXPECT_FALSE(csr.isDirectSubmissionRingRunning());

    csr.blitterDirectSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenDeviceStopDirectSubmissionAndWaitForCompletionCalledThenCsrStopDirectSubmissionCalledBlocking) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallDirectSubmissionAvailable = true;
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = true;

    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.directSubmission.reset(&directSubmission);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);

    if (pDevice->getSecondaryCsrs().size() > 0) {
        auto secondaryCsr = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(pDevice->getSecondaryCsrs()[0].get());
        secondaryCsr->isAnyDirectSubmissionEnabledCallBase = false;
        secondaryCsr->isAnyDirectSubmissionEnabledResult = true;
        secondaryCsr->callBaseStopDirectSubmission = false;
    }

    EXPECT_FALSE(csr.stopDirectSubmissionCalled);
    pDevice->stopDirectSubmissionAndWaitForCompletion();
    EXPECT_TRUE(csr.stopDirectSubmissionCalled);
    EXPECT_TRUE(csr.stopDirectSubmissionCalledBlocking);

    csr.directSubmission.release();

    if (pDevice->getSecondaryCsrs().size() > 0) {
        auto secondaryCsr = reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(pDevice->getSecondaryCsrs()[0].get());
        EXPECT_TRUE(secondaryCsr->stopDirectSubmissionCalled);
    }
}

HWTEST_F(DirectSubmissionTest, givenDeviceStopDirectSubmissionAndWaitForCompletionCalledThenBcsStopDirectSubmissionCalledBlocking) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallDirectSubmissionAvailable = true;
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = true;

    MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    std::unique_ptr<OsContext> osContext(OsContext::create(pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->osInterface.get(), pDevice->getRootDeviceIndex(), 0,
                                                           EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::regular},
                                                                                                        PreemptionMode::ThreadGroup, pDevice->getDeviceBitfield())));
    csr.blitterDirectSubmission.reset(&directSubmission);
    csr.callBaseStopDirectSubmission = false;
    csr.setupContext(*osContext);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);

    EXPECT_FALSE(csr.stopDirectSubmissionCalled);
    pDevice->stopDirectSubmissionAndWaitForCompletion();
    EXPECT_TRUE(csr.stopDirectSubmissionCalled);
    EXPECT_TRUE(csr.stopDirectSubmissionCalledBlocking);

    csr.blitterDirectSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenCsrWhenGetLastDirectSubmissionThrottleCalledThenDirectSubmissionLastSubmittedThrottleReturned) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallDirectSubmissionAvailable = false;
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = false;

    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.directSubmission.reset(&directSubmission);
    csr.directSubmissionAvailable = true;

    directSubmission.lastSubmittedThrottle = QueueThrottle::LOW;
    EXPECT_EQ(QueueThrottle::LOW, csr.getLastDirectSubmissionThrottle());

    csr.directSubmissionAvailable = false;
    EXPECT_EQ(QueueThrottle::MEDIUM, csr.getLastDirectSubmissionThrottle());

    csr.directSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenBcsCsrWhenGetLastDirectSubmissionThrottleCalledThenDirectSubmissionLastSubmittedThrottleReturned) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallDirectSubmissionAvailable = false;
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = false;

    MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    std::unique_ptr<OsContext> osContext(OsContext::create(pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->osInterface.get(), pDevice->getRootDeviceIndex(), 0,
                                                           EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::regular},
                                                                                                        PreemptionMode::ThreadGroup, pDevice->getDeviceBitfield())));
    csr.blitterDirectSubmission.reset(&directSubmission);
    csr.setupContext(*osContext);
    csr.blitterDirectSubmissionAvailable = true;

    directSubmission.lastSubmittedThrottle = QueueThrottle::LOW;
    EXPECT_EQ(QueueThrottle::LOW, csr.getLastDirectSubmissionThrottle());

    csr.blitterDirectSubmissionAvailable = false;
    EXPECT_EQ(QueueThrottle::MEDIUM, csr.getLastDirectSubmissionThrottle());

    csr.blitterDirectSubmission.release();
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionStopRingBufferBlockingCalledAndRingBufferIsNotStartedThenEnsureRingCompletionCalled) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);

    EXPECT_FALSE(directSubmission.ringStart);
    EXPECT_EQ(0u, directSubmission.ensureRingCompletionCalled);
    directSubmission.stopRingBuffer(true);
    EXPECT_EQ(1u, directSubmission.ensureRingCompletionCalled);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenMakingResourcesResidentThenCorrectContextIsUsed) {
    auto mockMemoryOperations = std::make_unique<MockMemoryOperations>();

    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(mockMemoryOperations.get());

    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    EXPECT_NE(0x0u, directSubmission.ringCommandStream.getUsed());
    GraphicsAllocation *alloc = directSubmission.ringCommandStream.getGraphicsAllocation();

    directSubmission.callBaseResident = true;

    DirectSubmissionAllocations allocs;
    allocs.push_back(alloc);

    directSubmission.makeResourcesResident(allocs);

    EXPECT_EQ(osContext->getContextId(), mockMemoryOperations->makeResidentContextId);

    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.release();
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWithCompletionFenceAllocationWhenAllocatingResourcesThenMakeResidentIsCalledForRingAndSemaphoreBuffersAndCompletionFenceAllocation) {
    auto mockMemoryOperations = std::make_unique<MockMemoryOperations>();
    mockMemoryOperations->captureGfxAllocationsForMakeResident = true;

    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(mockMemoryOperations.get());

    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    MockGraphicsAllocation completionFenceAllocation{};

    directSubmission.completionFenceAllocation = &completionFenceAllocation;

    directSubmission.callBaseResident = true;
    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    EXPECT_EQ(&completionFenceAllocation, directSubmission.completionFenceAllocation);

    size_t expectedAllocationsCnt = 4;
    auto &gfxCoreHelper = pDevice->getGfxCoreHelper();
    if (directSubmission.globalFenceAllocation != nullptr) {
        expectedAllocationsCnt += 1;
    }
    if (gfxCoreHelper.isRelaxedOrderingSupported()) {
        expectedAllocationsCnt += 2;
    }

    EXPECT_EQ(1, mockMemoryOperations->makeResidentCalledCount);
    ASSERT_EQ(expectedAllocationsCnt, mockMemoryOperations->gfxAllocationsForMakeResident.size());
    EXPECT_EQ(directSubmission.ringBuffers[0].ringBuffer, mockMemoryOperations->gfxAllocationsForMakeResident[0]);
    EXPECT_EQ(directSubmission.ringBuffers[1].ringBuffer, mockMemoryOperations->gfxAllocationsForMakeResident[1]);
    EXPECT_EQ(directSubmission.semaphores, mockMemoryOperations->gfxAllocationsForMakeResident[2]);
    EXPECT_EQ(directSubmission.completionFenceAllocation, mockMemoryOperations->gfxAllocationsForMakeResident[3]);

    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.release();
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionInitializedWhenRingIsStartedThenExpectAllocationsCreatedAndCommandsDispatched) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    EXPECT_TRUE(directSubmission.ringStart);

    EXPECT_NE(nullptr, directSubmission.ringBuffers[0].ringBuffer);
    EXPECT_NE(nullptr, directSubmission.ringBuffers[1].ringBuffer);
    EXPECT_NE(nullptr, directSubmission.semaphores);

    EXPECT_NE(0u, directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionInitializedThenRingBuffersAndSemaphoresAreWriteMemoryOnly) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    EXPECT_TRUE(directSubmission.initialize(false));

    EXPECT_TRUE(directSubmission.ringBuffers[0].ringBuffer->getAubInfo().writeMemoryOnly);
    EXPECT_TRUE(directSubmission.ringBuffers[1].ringBuffer->getAubInfo().writeMemoryOnly);
    EXPECT_TRUE(directSubmission.semaphores->getAubInfo().writeMemoryOnly);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionRingBuffersInUseWhenSwitchRingBufferThenNewRingBufferIsWriteMemoryOnly) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface = std::make_unique<MockMemoryOperations>();
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.isCompletedReturn = false;
    EXPECT_TRUE(directSubmission.initialize(false));

    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(3u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[2].ringBuffer, nextRing);
    EXPECT_TRUE(directSubmission.ringBuffers[2].ringBuffer->getAubInfo().writeMemoryOnly);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionInitializedWhenRingIsNotStartedThenExpectAllocationsCreatedAndCommandsNotDispatched) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    EXPECT_TRUE(directSubmission.detectGpuHang);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_FALSE(directSubmission.ringStart);

    EXPECT_NE(nullptr, directSubmission.ringBuffers[0].ringBuffer);
    EXPECT_NE(nullptr, directSubmission.ringBuffers[1].ringBuffer);
    EXPECT_NE(nullptr, directSubmission.semaphores);

    EXPECT_EQ(0u, directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionSwitchBuffersWhenCurrentIsPrimaryThenExpectNextSecondary) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(0u, directSubmission.currentRingBuffer);

    GraphicsAllocation *nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(directSubmission.ringBuffers[1].ringBuffer, nextRing);
    EXPECT_EQ(1u, directSubmission.currentRingBuffer);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionSwitchBuffersWhenCurrentIsSecondaryThenExpectNewRingBuffer) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(0u, directSubmission.currentRingBuffer);

    GraphicsAllocation *nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(directSubmission.ringBuffers[1].ringBuffer, nextRing);
    EXPECT_EQ(1u, directSubmission.currentRingBuffer);

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(directSubmission.ringBuffers[2].ringBuffer, nextRing);
    EXPECT_EQ(2u, directSubmission.currentRingBuffer);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionCurrentRingBuffersInUseWhenSwitchRingBufferThenAllocateNewInsteadOfWaiting) {
    auto mockMemoryOperations = std::make_unique<MockMemoryOperations>();
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(mockMemoryOperations.get());
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.isCompletedReturn = false;

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(0u, directSubmission.currentRingBuffer);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());

    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(3u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[2].ringBuffer, nextRing);
    EXPECT_EQ(2u, directSubmission.currentRingBuffer);

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(4u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[3].ringBuffer, nextRing);
    EXPECT_EQ(3u, directSubmission.currentRingBuffer);

    directSubmission.isCompletedReturn = true;

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(4u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[0].ringBuffer, nextRing);
    EXPECT_EQ(0u, directSubmission.currentRingBuffer);

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(4u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[1].ringBuffer, nextRing);
    EXPECT_EQ(1u, directSubmission.currentRingBuffer);

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(4u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[2].ringBuffer, nextRing);
    EXPECT_EQ(2u, directSubmission.currentRingBuffer);

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(4u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[3].ringBuffer, nextRing);
    EXPECT_EQ(3u, directSubmission.currentRingBuffer);

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(4u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[0].ringBuffer, nextRing);
    EXPECT_EQ(0u, directSubmission.currentRingBuffer);

    directSubmission.isCompletedReturn = false;

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(5u, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[4].ringBuffer, nextRing);
    EXPECT_EQ(4u, directSubmission.currentRingBuffer);

    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.release();
}

HWTEST_F(DirectSubmissionTest, givenOnlyOneCompletedRingBufferWhenSwitchRingBufferThenAsyncAllocationIsTriggered) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());

    directSubmission.isCompletedReturn = true;
    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(directSubmission.ringBuffers[1].ringBuffer, nextRing);
    EXPECT_EQ(1u, directSubmission.currentRingBuffer);
    EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());

    auto ringBufferSizeBefore = directSubmission.ringBuffers.size();
    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(ringBufferSizeBefore + 1, directSubmission.ringBuffers.size());
    EXPECT_EQ(directSubmission.ringBuffers[2].ringBuffer, nextRing);
    EXPECT_EQ(2u, directSubmission.currentRingBuffer);
}

HWTEST_F(DirectSubmissionTest, givenMultipleCompletedRingBuffersWhenSwitchRingBufferThenAsyncAllocationIsNotTriggered) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);

    directSubmission.isCompletedReturn = false;
    directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(3u, directSubmission.ringBuffers.size());

    directSubmission.isCompletedReturn = true;
    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(directSubmission.ringBuffers[0].ringBuffer, nextRing);
    EXPECT_FALSE(directSubmission.asyncNewRingBufferAllocation.valid());
}

HWTEST_F(DirectSubmissionTest, givenMaxRingBufferCountReachedWhenSwitchRingBufferThenAsyncAllocationIsNotTriggered) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.maxRingBufferCount = 2u;

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());

    directSubmission.isCompletedReturn = true;
    directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());
    EXPECT_FALSE(directSubmission.asyncNewRingBufferAllocation.valid());
}

HWTEST_F(DirectSubmissionTest, givenPendingAsyncAllocationWhenDeallocateResourcesThenAsyncAllocationIsFreed) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    {
        MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
        bool ret = directSubmission.initialize(false);
        EXPECT_TRUE(ret);
        directSubmission.isCompletedReturn = true;
        directSubmission.switchRingBuffersAllocations(nullptr);
        EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());
    }
}

HWTEST_F(DirectSubmissionTest, givenAsyncAllocationNotReadyAndNoCompletedRingBuffersWhenSwitchRingBufferThenBlockingFetchIsUsed) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.isCompletedReturn = true;

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());

    directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());

    directSubmission.disableNonBlockingFetch = true;
    directSubmission.isCompletedReturn = false;
    directSubmission.fetchAsyncRingBufferCalled = 0;

    auto ringBufferSizeBefore = directSubmission.ringBuffers.size();
    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(2u, directSubmission.fetchAsyncRingBufferCalled);
    EXPECT_NE(nullptr, nextRing);
    EXPECT_EQ(ringBufferSizeBefore + 1, directSubmission.ringBuffers.size());
}

HWTEST_F(DirectSubmissionTest, givenFinishedFailedAsyncAllocationAndOneCompletedRingBufferWhenSwitchRingBufferThenNewAsyncAllocationIsTriggered) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    EXPECT_TRUE(directSubmission.initialize(false));
    ASSERT_EQ(2u, directSubmission.ringBuffers.size());

    std::promise<GraphicsAllocation *> failedAllocationPromise;
    failedAllocationPromise.set_value(nullptr);
    directSubmission.asyncNewRingBufferAllocation = failedAllocationPromise.get_future();
    directSubmission.isCompletedReturn = true;

    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(directSubmission.ringBuffers[1].ringBuffer, nextRing);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());
    EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());
}

HWTEST_F(DirectSubmissionTest, givenAsyncRingBufferAllocationFailsWhenBlockingFetchIsNeededThenSwitchRingBufferFails) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.isCompletedReturn = true;
    EXPECT_TRUE(directSubmission.initialize(false));

    directSubmission.switchRingBuffersAllocations(nullptr);
    ASSERT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());

    directSubmission.disableNonBlockingFetch = true;
    directSubmission.isCompletedReturn = false;
    memoryManager->isMockHostMemoryManager = true;
    memoryManager->forceFailureInPrimaryAllocation = true;
    const auto ringBuffersCountBefore = directSubmission.ringBuffers.size();

    EXPECT_FALSE(directSubmission.ensureRingBufferSpace(directSubmission.ringCommandStream.getAvailableSpace() + 1, nullptr));
    EXPECT_EQ(ringBuffersCountBefore, directSubmission.ringBuffers.size());
    EXPECT_FALSE(directSubmission.asyncNewRingBufferAllocation.valid());
}

HWTEST_F(DirectSubmissionTest, givenAsyncAndSynchronousRingBufferResidencyFailsWhenBlockingFetchIsNeededThenAllocationsAreFreedAndSwitchRingBufferFails) {
    auto memoryOperations = new MockMemoryOperations{};
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(memoryOperations);
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.isCompletedReturn = true;
    EXPECT_TRUE(directSubmission.initialize(false));

    directSubmission.switchRingBuffersAllocations(nullptr);
    ASSERT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());

    directSubmission.disableNonBlockingFetch = true;
    directSubmission.isCompletedReturn = false;
    memoryOperations->makeResidentWithinOsContextResult = MemoryOperationsStatus::outOfMemory;
    const auto ringBuffersCountBefore = directSubmission.ringBuffers.size();
    const auto freeCalledBefore = memoryManager->freeGraphicsMemoryCalled.load();

    EXPECT_EQ(nullptr, directSubmission.switchRingBuffersAllocations(nullptr));
    EXPECT_EQ(freeCalledBefore + 2, memoryManager->freeGraphicsMemoryCalled.load());
    EXPECT_EQ(ringBuffersCountBefore, directSubmission.ringBuffers.size());
    EXPECT_EQ(0u, memoryOperations->waitForAsyncResidencyCalledCount.load());
}

HWTEST_F(DirectSubmissionTest, givenRingBufferAllocationFailsWhenNewRingBufferIsAllocatedSynchronouslyThenSwitchRingBufferFails) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    EXPECT_TRUE(directSubmission.initialize(false));
    ASSERT_FALSE(directSubmission.asyncNewRingBufferAllocation.valid());

    directSubmission.isCompletedReturn = false;
    memoryManager->isMockHostMemoryManager = true;
    memoryManager->forceFailureInPrimaryAllocation = true;
    const auto ringBuffersCountBefore = directSubmission.ringBuffers.size();

    EXPECT_EQ(nullptr, directSubmission.switchRingBuffersAllocations(nullptr));
    EXPECT_EQ(ringBuffersCountBefore, directSubmission.ringBuffers.size());
}

HWTEST_F(DirectSubmissionTest, givenRingBufferResidencyFailsWhenNewRingBufferIsAllocatedSynchronouslyThenAllocationIsFreedAndSwitchRingBufferFails) {
    auto memoryOperations = new MockMemoryOperations{};
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(memoryOperations);
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    EXPECT_TRUE(directSubmission.initialize(false));
    ASSERT_FALSE(directSubmission.asyncNewRingBufferAllocation.valid());

    directSubmission.isCompletedReturn = false;
    memoryOperations->makeResidentWithinOsContextResult = MemoryOperationsStatus::outOfMemory;
    const auto ringBuffersCountBefore = directSubmission.ringBuffers.size();
    const auto freeCalledBefore = memoryManager->freeGraphicsMemoryCalled.load();

    EXPECT_EQ(nullptr, directSubmission.switchRingBuffersAllocations(nullptr));
    EXPECT_EQ(freeCalledBefore + 1, memoryManager->freeGraphicsMemoryCalled.load());
    EXPECT_EQ(ringBuffersCountBefore, directSubmission.ringBuffers.size());
}

HWTEST_F(DirectSubmissionTest, givenAsyncAllocationNotReadyButCompletedRingBufferAvailableWhenSwitchRingBufferThenNoBlockingFetch) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.isCompletedReturn = true;

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());

    directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());

    directSubmission.disableNonBlockingFetch = true;
    directSubmission.isCompletedReturn = true;
    directSubmission.fetchAsyncRingBufferCalled = 0;

    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(1u, directSubmission.fetchAsyncRingBufferCalled);
    EXPECT_NE(nullptr, nextRing);
    EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());
}

HWTEST_F(DirectSubmissionTest, givenAsyncAllocationSucceedsWhenSwitchRingBufferThenCheckForCurrentRingBufferIsSkipped) {
    pDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.reset(new MockMemoryOperations{});
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    directSubmission.isCompletedReturn = true;

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    EXPECT_EQ(2u, directSubmission.ringBuffers.size());
    EXPECT_EQ(0u, directSubmission.currentRingBuffer);

    auto nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(1u, directSubmission.currentRingBuffer);
    EXPECT_EQ(directSubmission.ringBuffers[1].ringBuffer, nextRing);
    EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());

    directSubmission.isCompletedReturn = false;

    nextRing = directSubmission.switchRingBuffersAllocations(nullptr);
    EXPECT_EQ(3u, directSubmission.ringBuffers.size());
    EXPECT_EQ(2u, directSubmission.currentRingBuffer);
    EXPECT_EQ(directSubmission.ringBuffers[2].ringBuffer, nextRing);
    EXPECT_TRUE(directSubmission.asyncNewRingBufferAllocation.valid());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionAllocateFailWhenRingIsStartedThenExpectRingNotStarted) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    directSubmission.allocateOsResourcesReturn = false;
    bool ret = directSubmission.initialize(true);
    EXPECT_FALSE(ret);
    EXPECT_FALSE(directSubmission.ringStart);

    EXPECT_EQ(0u, directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionSubmitFailWhenRingIsStartedThenExpectRingNotStartedCommandsDispatched) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    directSubmission.submitReturn = false;
    bool ret = directSubmission.initialize(true);
    EXPECT_FALSE(ret);
    EXPECT_FALSE(directSubmission.ringStart);

    EXPECT_NE(0u, directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionStopWhenStopRingIsCalledThenExpectStopCommandDispatched) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    size_t alreadyDispatchedSize = directSubmission.ringCommandStream.getUsed();
    uint32_t oldQueueCount = directSubmission.semaphoreData->queueWorkCount;

    directSubmission.stopRingBuffer(false);

    size_t expectedDispatchSize = alreadyDispatchedSize + directSubmission.getSizeEnd(false);
    EXPECT_LE(directSubmission.ringCommandStream.getUsed(), expectedDispatchSize);
    EXPECT_GE(directSubmission.ringCommandStream.getUsed() + MemoryConstants::cacheLineSize, expectedDispatchSize);
    EXPECT_EQ(oldQueueCount + 1, directSubmission.semaphoreData->queueWorkCount);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenDispatchSemaphoreThenExpectCorrectSizeUsed) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);

    directSubmission.dispatchSemaphoreSection(1u);
    EXPECT_EQ(directSubmission.getSizeSemaphoreSection(false), directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenDispatchStartSectionThenExpectCorrectSizeUsed) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);

    directSubmission.dispatchStartSection(1ull);
    EXPECT_EQ(directSubmission.getSizeStartSection(), directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenDispatchSwitchRingBufferSectionThenExpectCorrectSizeUsed) {
    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);

    directSubmission.dispatchSwitchRingBufferSection(1ull);
    EXPECT_EQ(directSubmission.getSizeSwitchRingBufferSection(), directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenDispatchTagUpdateSectionThenExpectCorrectSizeUsed) {
    using Dispatcher = RenderDispatcher<FamilyType>;
    MockDirectSubmissionHw<FamilyType, Dispatcher>
        directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);
    Dispatcher::dispatchMonitorFence(directSubmission.ringCommandStream, 0ull, 0ull, directSubmission.rootDeviceEnvironment, false, directSubmission.dcFlushRequired, false);
    EXPECT_NE(0x0u, directSubmission.ringCommandStream.getUsed());
    EXPECT_EQ(Dispatcher::getSizeMonitorFence(directSubmission.rootDeviceEnvironment), directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenDispatchEndingSectionThenExpectCorrectSizeUsed) {
    using Dispatcher = RenderDispatcher<FamilyType>;
    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);

    Dispatcher::dispatchStopCommandBuffer(directSubmission.ringCommandStream);
    EXPECT_NE(0x0u, directSubmission.ringCommandStream.getUsed());
    EXPECT_EQ(Dispatcher::getSizeStopCommandBuffer(), directSubmission.ringCommandStream.getUsed());
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenGetDispatchSizeThenExpectCorrectSizeReturned) {
    using Dispatcher = RenderDispatcher<FamilyType>;
    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    size_t expectedSize = directSubmission.getSizeStartSection() +
                          directSubmission.getSizeSemaphoreSection(false) + directSubmission.getSizeNewResourceHandler();

    size_t actualSize = directSubmission.getSizeDispatch(false, false, directSubmission.dispatchMonitorFenceRequired(true));
    EXPECT_EQ(expectedSize, actualSize);
}

HWTEST_F(DirectSubmissionTest,
         givenDirectSubmissionDisableCacheFlushWhenGetDispatchSizeThenExpectCorrectSizeReturned) {
    using Dispatcher = RenderDispatcher<FamilyType>;

    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);
    size_t expectedSize = directSubmission.getSizeStartSection() +
                          directSubmission.getSizeSemaphoreSection(false) + directSubmission.getSizeNewResourceHandler();

    size_t actualSize = directSubmission.getSizeDispatch(false, false, directSubmission.dispatchMonitorFenceRequired(false));
    EXPECT_EQ(expectedSize, actualSize);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenGetEndSizeThenExpectCorrectSizeReturned) {
    using Dispatcher = RenderDispatcher<FamilyType>;

    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    size_t expectedSize = Dispatcher::getSizeStopCommandBuffer() +
                          (Dispatcher::getSizeStartCommandBuffer() - Dispatcher::getSizeStopCommandBuffer()) +
                          MemoryConstants::cacheLineSize;
    size_t actualSize = directSubmission.getSizeEnd(false);
    EXPECT_EQ(expectedSize, actualSize);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionWhenSettingAddressInReturnCommandThenVerifyCorrectlySet) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(false);
    EXPECT_TRUE(ret);

    uint64_t returnAddress = 0x1A2BF000;
    void *space = directSubmission.ringCommandStream.getSpace(sizeof(MI_BATCH_BUFFER_START));
    directSubmission.setReturnAddress(space, returnAddress);
    MI_BATCH_BUFFER_START *bbStart = reinterpret_cast<MI_BATCH_BUFFER_START *>(space);
    EXPECT_EQ(returnAddress, bbStart->getBatchBufferStartAddress());
}

HWTEST_F(DirectSubmissionTest, whenDirectSubmissionInitializedThenExpectCreatedAllocationsFreed) {
    MemoryManager *memoryManager = pDevice->getExecutionEnvironment()->memoryManager.get();

    auto directSubmission = std::make_unique<MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>>(*pDevice->getDefaultEngine().commandStreamReceiver);
    bool ret = directSubmission->initialize(false);
    EXPECT_TRUE(ret);

    GraphicsAllocation *nulledAllocation = directSubmission->ringBuffers[0u].ringBuffer;
    directSubmission->ringBuffers[0u].ringBuffer = nullptr;
    directSubmission.reset(nullptr);
    memoryManager->freeGraphicsMemory(nulledAllocation);

    directSubmission = std::make_unique<
        MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>>(*pDevice->getDefaultEngine().commandStreamReceiver);
    ret = directSubmission->initialize(false);
    EXPECT_TRUE(ret);

    nulledAllocation = directSubmission->ringBuffers[1u].ringBuffer;
    directSubmission->ringBuffers[1u].ringBuffer = nullptr;
    directSubmission.reset(nullptr);
    memoryManager->freeGraphicsMemory(nulledAllocation);

    directSubmission = std::make_unique<
        MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>>(*pDevice->getDefaultEngine().commandStreamReceiver);
    ret = directSubmission->initialize(false);
    EXPECT_TRUE(ret);
    nulledAllocation = directSubmission->semaphores;
    directSubmission->semaphores = nullptr;
    directSubmission.reset(nullptr);
    if (nulledAllocation->isView()) {
        pDevice->getSemaphorePoolAllocator().free(nulledAllocation);
    } else {
        memoryManager->freeGraphicsMemory(nulledAllocation);
    }
}

HWTEST_F(DirectSubmissionTest, givenSuperBaseCsrWhenCheckingDirectSubmissionAvailableThenReturnFalse) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrSuperBaseCallDirectSubmissionAvailable = true;
    ultHwConfig.csrSuperBaseCallBlitterDirectSubmissionAvailable = true;

    int32_t executionStamp = 0;
    std::unique_ptr<MockCsr<FamilyType>> mockCsr =
        std::make_unique<MockCsr<FamilyType>>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    bool ret = mockCsr->isDirectSubmissionEnabled();
    EXPECT_FALSE(ret);
    ret = mockCsr->isBlitterDirectSubmissionEnabled();
    EXPECT_FALSE(ret);
}

HWTEST_F(DirectSubmissionTest, givenBaseCsrWhenCheckingDirectSubmissionAvailableThenReturnFalse) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.csrBaseCallDirectSubmissionAvailable = true;
    ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable = true;

    int32_t executionStamp = 0;
    std::unique_ptr<MockCsr<FamilyType>> mockCsr =
        std::make_unique<MockCsr<FamilyType>>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    bool ret = mockCsr->isDirectSubmissionEnabled();
    EXPECT_FALSE(ret);
    ret = mockCsr->isBlitterDirectSubmissionEnabled();
    EXPECT_FALSE(ret);
}

HWTEST_F(DirectSubmissionTest, givenDirectSubmissionAvailableWhenProgrammingEndingCommandThenUseBatchBufferStart) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;
    int32_t executionStamp = 0;

    std::unique_ptr<MockCsr<FamilyType>> mockCsr =
        std::make_unique<MockCsr<FamilyType>>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    mockCsr->setupContext(*osContext);

    mockCsr->directSubmission = std::make_unique<MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>>(*mockCsr);

    mockCsr->directSubmissionAvailable = true;
    bool ret = mockCsr->isDirectSubmissionEnabled();
    EXPECT_TRUE(ret);

    MockGraphicsAllocation mockAllocation;

    void *location = nullptr;
    uint8_t buffer[128];
    mockCsr->commandStream.replaceBuffer(&buffer[0], 128u);
    mockCsr->commandStream.replaceGraphicsAllocation(&mockAllocation);
    mockCsr->programEndingCmd(mockCsr->commandStream, &location, ret, false, false);
    EXPECT_EQ(sizeof(MI_BATCH_BUFFER_START), mockCsr->commandStream.getUsed());

    DispatchFlags dispatchFlags = DispatchFlagsHelper::createDefaultDispatchFlags();
    dispatchFlags.epilogueRequired = true;
    size_t expectedSize = sizeof(MI_BATCH_BUFFER_START) +
                          mockCsr->getCmdSizeForEpilogueCommands(dispatchFlags);
    expectedSize = alignUp(expectedSize, MemoryConstants::cacheLineSize);
    EXPECT_EQ(expectedSize, mockCsr->getCmdSizeForEpilogue(dispatchFlags));

    mockCsr->commandStream.replaceGraphicsAllocation(nullptr);
}

HWTEST_F(DirectSubmissionTest, givenDebugFlagSetWhenProgrammingEndingCommandThenUseCorrectBatchBufferStartValue) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    DebugManagerStateRestore restorer;
    MockGraphicsAllocation mockAllocation;
    int32_t executionStamp = 0;

    std::unique_ptr<MockCsr<FamilyType>> mockCsr = std::make_unique<MockCsr<FamilyType>>(executionStamp, *pDevice->executionEnvironment,
                                                                                         pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    mockCsr->setupContext(*osContext);

    mockCsr->directSubmission = std::make_unique<MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>>(*mockCsr);

    mockCsr->directSubmissionAvailable = true;
    bool ret = mockCsr->isDirectSubmissionEnabled();
    EXPECT_TRUE(ret);

    void *location = nullptr;

    uint8_t buffer[256] = {};
    auto &cmdStream = mockCsr->commandStream;
    cmdStream.replaceBuffer(&buffer[0], 256);
    cmdStream.replaceGraphicsAllocation(&mockAllocation);

    for (int32_t value : {-1, 0, 1}) {
        debugManager.flags.BatchBufferStartPrepatchingWaEnabled.set(value);

        auto currectBbStartCmd = reinterpret_cast<MI_BATCH_BUFFER_START *>(cmdStream.getSpace(0));
        uint64_t expectedGpuVa = cmdStream.getGraphicsAllocation()->getGpuAddress() + cmdStream.getUsed();

        mockCsr->programEndingCmd(cmdStream, &location, ret, false, false);
        EncodeNoop<FamilyType>::alignToCacheLine(cmdStream);

        if (value == 0) {
            EXPECT_EQ(0u, currectBbStartCmd->getBatchBufferStartAddress());
        } else {
            EXPECT_EQ(expectedGpuVa, currectBbStartCmd->getBatchBufferStartAddress());
        }
    }

    cmdStream.replaceGraphicsAllocation(nullptr);
}

HWCMDTEST_F(IGFX_GEN12LP_CORE, DirectSubmissionTest,
            givenLegacyPlatformsWhenProgrammingPartitionRegisterThenExpectNoAction) {
    using Dispatcher = RenderDispatcher<FamilyType>;

    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.initialize(true);
    EXPECT_TRUE(ret);
    size_t usedSize = directSubmission.ringCommandStream.getUsed();

    constexpr size_t expectedSize = 0;
    size_t estimatedSize = directSubmission.getSizePartitionRegisterConfigurationSection();
    EXPECT_EQ(expectedSize, estimatedSize);

    directSubmission.dispatchPartitionRegisterConfiguration();
    size_t usedSizeAfter = directSubmission.ringCommandStream.getUsed();
    EXPECT_EQ(expectedSize, usedSizeAfter - usedSize);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DirectSubmissionTest, givenDebugFlagSetWhenDispatchingPrefetcherThenSetCorrectValue) {
    DebugManagerStateRestore restore;
    debugManager.flags.ForcePreParserEnabledForMiArbCheck.set(1);

    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    using Dispatcher = BlitterDispatcher<FamilyType>;

    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.allocateResources();
    EXPECT_TRUE(ret);

    directSubmission.dispatchDisablePrefetcher(true);

    HardwareParse hwParse;
    hwParse.parseCommands<FamilyType>(directSubmission.ringCommandStream, 0);
    hwParse.findHardwareCommands<FamilyType>();
    MI_ARB_CHECK *arbCheck = hwParse.getCommand<MI_ARB_CHECK>();
    ASSERT_NE(nullptr, arbCheck);

    EXPECT_EQ(0u, arbCheck->getPreParserDisable());
}

HWCMDTEST_F(IGFX_XE_HP_CORE, DirectSubmissionTest, givenDisablePrefetcherDebugFlagDisabledWhenDispatchingPrefetcherThenSetCorrectValue) {
    DebugManagerStateRestore restore;
    debugManager.flags.DirectSubmissionDisablePrefetcher.set(0);

    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    using Dispatcher = BlitterDispatcher<FamilyType>;

    MockDirectSubmissionHw<FamilyType, Dispatcher> directSubmission(*pDevice->getDefaultEngine().commandStreamReceiver);

    bool ret = directSubmission.allocateResources();
    EXPECT_TRUE(ret);

    directSubmission.dispatchDisablePrefetcher(true);

    HardwareParse hwParse;
    hwParse.parseCommands<FamilyType>(directSubmission.ringCommandStream, 0);
    hwParse.findHardwareCommands<FamilyType>();
    MI_ARB_CHECK *arbCheck = hwParse.getCommand<MI_ARB_CHECK>();
    EXPECT_EQ(nullptr, arbCheck);
}
