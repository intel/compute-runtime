/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver_with_aub_dump.h"
#include "shared/source/command_stream/preemption.h"
#include "shared/source/direct_submission/direct_submission_controller.h"
#include "shared/source/direct_submission/dispatchers/blitter_dispatcher.h"
#include "shared/source/direct_submission/dispatchers/render_dispatcher.h"
#include "shared/source/direct_submission/relaxed_ordering_helper.h"
#include "shared/source/gmm_helper/gmm_callbacks.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/os_interface/sys_calls_common.h"
#include "shared/source/os_interface/windows/os_context_win.h"
#include "shared/source/os_interface/windows/wddm/wddm_residency_logger.h"
#include "shared/source/os_interface/windows/wddm_device_command_stream.h"
#include "shared/source/os_interface/windows/wddm_memory_operations_handler.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/fixtures/mock_aub_center_fixture.h"
#include "shared/test/common/helpers/batch_buffer_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/dispatch_flags_helper.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/helpers/execution_environment_helper.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_external_semaphore.h"
#include "shared/test/common/mocks/mock_gmm_page_table_mngr.h"
#include "shared/test/common/mocks/mock_io_functions.h"
#include "shared/test/common/mocks/mock_submissions_aggregator.h"
#include "shared/test/common/mocks/mock_wddm.h"
#include "shared/test/common/mocks/mock_wddm_interface23.h"
#include "shared/test/common/mocks/mock_wddm_interface32.h"
#include "shared/test/common/mocks/windows/mock_gdi_interface.h"
#include "shared/test/common/os_interface/windows/mock_sys_calls.h"
#include "shared/test/common/os_interface/windows/mock_wddm_memory_manager.h"
#include "shared/test/common/os_interface/windows/wddm_fixture.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/unit_test/mocks/windows/mock_wddm_direct_submission.h"

using namespace NEO;
using namespace ::testing;

template <typename GfxFamily>
struct MockWddmCsr : public WddmCommandStreamReceiver<GfxFamily> {
    using CommandStreamReceiver::clearColorAllocation;
    using CommandStreamReceiver::commandStream;
    using CommandStreamReceiver::dispatchMode;
    using CommandStreamReceiver::getCS;
    using CommandStreamReceiver::globalFenceAllocation;
    using CommandStreamReceiver::latestTaskCountUpdateOnlyFlushTaskCount;
    using CommandStreamReceiver::requiresInstructionCacheFlush;
    using CommandStreamReceiver::taskCount;
    using CommandStreamReceiver::useGpuIdleImplicitFlush;
    using CommandStreamReceiver::useNewResourceImplicitFlush;
    using CommandStreamReceiverHw<GfxFamily>::blitterDirectSubmission;
    using CommandStreamReceiverHw<GfxFamily>::directSubmission;
    using WddmCommandStreamReceiver<GfxFamily>::commandBufferHeader;
    using WddmCommandStreamReceiver<GfxFamily>::initDirectSubmission;
    using WddmCommandStreamReceiver<GfxFamily>::WddmCommandStreamReceiver;

    void overrideDispatchPolicy(DispatchMode overrideValue) {
        this->dispatchMode = overrideValue;
    }

    SubmissionAggregator *peekSubmissionAggregator() {
        return this->submissionAggregator.get();
    }

    void overrideSubmissionAggregator(SubmissionAggregator *newSubmissionsAggregator) {
        this->submissionAggregator.reset(newSubmissionsAggregator);
    }

    void overrideRecorededCommandBuffer(Device &device) {
        recordedCommandBuffer = std::unique_ptr<CommandBuffer>(new CommandBuffer(device));
    }

    void fillReusableAllocationsList() override {
        fillReusableAllocationsListCalled++;
    }

    std::unique_lock<CommandStreamReceiver::MutexType> tryObtainUniqueOwnership() override {
        if (failTryObtainUniqueOwnership) {
            return {};
        }
        return WddmCommandStreamReceiver<GfxFamily>::tryObtainUniqueOwnership();
    }

    bool initDirectSubmission() override {
        if (callParentInitDirectSubmission) {
            return WddmCommandStreamReceiver<GfxFamily>::initDirectSubmission();
        }
        bool ret = true;
        if (debugManager.flags.EnableDirectSubmission.get() == 1) {
            if (!initBlitterDirectSubmission) {
                directSubmission = std::make_unique<
                    MockWddmDirectSubmission<GfxFamily, RenderDispatcher<GfxFamily>>>(*this);
                ret = directSubmission->initialize(true);
                this->dispatchMode = DispatchMode::immediateDispatch;
            } else {
                blitterDirectSubmission = std::make_unique<
                    MockWddmDirectSubmission<GfxFamily, BlitterDispatcher<GfxFamily>>>(*this);
                blitterDirectSubmission->initialize(true);
            }
        }
        return ret;
    }
    uint32_t flushCalledCount = 0;
    std::unique_ptr<CommandBuffer> recordedCommandBuffer;

    bool callParentInitDirectSubmission = true;
    bool initBlitterDirectSubmission = false;
    bool failTryObtainUniqueOwnership = false;
    uint32_t fillReusableAllocationsListCalled = 0;
};

class WddmCommandStreamMockGdiTest : public ::testing::Test {
  public:
    CommandStreamReceiver *csr = nullptr;
    MemoryManager *memoryManager = nullptr;
    std::unique_ptr<MockDevice> device = nullptr;
    WddmMock *wddm = nullptr;
    MockGdi *gdi = nullptr;
    DebugManagerStateRestore stateRestore;
    GraphicsAllocation *preemptionAllocation = nullptr;

    template <typename FamilyType>
    void setUpT() {
        HardwareInfo *hwInfo = nullptr;
        ExecutionEnvironment *executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 1);
        wddm = static_cast<WddmMock *>(executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<Wddm>());
        gdi = new MockGdi();
        wddm->resetGdi(gdi);
        ASSERT_NE(wddm, nullptr);
        debugManager.flags.CsrDispatchMode.set(static_cast<uint32_t>(DispatchMode::immediateDispatch));
        auto mockCsr = new MockWddmCsr<FamilyType>(*executionEnvironment, 0, 1);
        this->csr = mockCsr;
        memoryManager = new WddmMemoryManager(*executionEnvironment);
        executionEnvironment->memoryManager.reset(memoryManager);
        device = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));
        device->resetCommandStreamReceiver(csr);
        ASSERT_NE(nullptr, device);
        mockCsr->overrideRecorededCommandBuffer(*device);
    }

    template <typename FamilyType>
    void tearDownT() {
        wddm = nullptr;
    }
};

using WddmDefaultTest = ::Test<DeviceFixture>;
struct DeviceCommandStreamTest : ::Test<MockAubCenterFixture>, DeviceFixture {
    void SetUp() override {
        DeviceFixture::setUp();
        MockAubCenterFixture::setUp();
        setMockAubCenter(pDevice->getRootDeviceEnvironmentRef());
    }
    void TearDown() override {
        MockAubCenterFixture::tearDown();
        DeviceFixture::tearDown();
    }
};

HWTEST_F(DeviceCommandStreamTest, WhenCreatingWddmCsrThenWddmPointerIsSetCorrectly) {
    ExecutionEnvironment *executionEnvironment = pDevice->getExecutionEnvironment();
    auto wddm = Wddm::createWddm(nullptr, *executionEnvironment->rootDeviceEnvironments[0].get());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
    executionEnvironment->initializeMemoryManager();
    std::unique_ptr<WddmCommandStreamReceiver<FamilyType>> csr(static_cast<WddmCommandStreamReceiver<FamilyType> *>(WddmCommandStreamReceiver<FamilyType>::create(false, *executionEnvironment, 0, 1)));
    EXPECT_NE(nullptr, csr);
    auto wddmFromCsr = csr->peekWddm();
    EXPECT_NE(nullptr, wddmFromCsr);
}

HWTEST_F(DeviceCommandStreamTest, WhenCreatingWddmCsrWithAubDumpThenAubCsrIsCreated) {
    ExecutionEnvironment *executionEnvironment = pDevice->getExecutionEnvironment();
    auto wddm = Wddm::createWddm(nullptr, *executionEnvironment->rootDeviceEnvironments[0].get());
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
    executionEnvironment->initializeMemoryManager();
    std::unique_ptr<WddmCommandStreamReceiver<FamilyType>> csr(static_cast<WddmCommandStreamReceiver<FamilyType> *>(WddmCommandStreamReceiver<FamilyType>::create(true, *executionEnvironment, 0, 1)));
    EXPECT_NE(nullptr, csr);
    auto wddmFromCsr = csr->peekWddm();
    EXPECT_NE(nullptr, wddmFromCsr);
    auto aubCSR = static_cast<CommandStreamReceiverWithAUBDump<WddmCommandStreamReceiver<FamilyType>> *>(csr.get())->aubCSR.get();
    EXPECT_NE(nullptr, aubCSR);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenFlushStampWhenWaitCalledThenWaitForSpecifiedMonitoredFence) {
    uint64_t stampToWait = 123;
    wddm->waitFromCpuResult.called = 0u;
    csr->waitForFlushStamp(stampToWait);
    EXPECT_EQ(1u, wddm->waitFromCpuResult.called);
    EXPECT_TRUE(wddm->waitFromCpuResult.success);
    EXPECT_EQ(stampToWait, wddm->waitFromCpuResult.uint64ParamPassed);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenFlushStampAndTimeoutWhenWaitCalledThenWaitForSpecifiedMonitoredFenceWithTimeout) {
    constexpr uint64_t timeoutNanoseconds = 123456789u;
    uint64_t stampToWait = 123u;
    wddm->callBaseWaitFromCpuWithTimeout = false;
    wddm->waitFromCpuWithTimeoutReturnValue = WaitStatus::gpuHang;

    EXPECT_EQ(WaitStatus::gpuHang, csr->waitForFlushStamp(stampToWait, timeoutNanoseconds));
    EXPECT_EQ(1u, wddm->waitFromCpuWithTimeoutCalled);
    EXPECT_EQ(stampToWait, wddm->waitFromCpuWithTimeoutFenceValue);
    EXPECT_EQ(timeoutNanoseconds, wddm->waitFromCpuTimeoutNanoseconds);
    EXPECT_EQ(&csr->getOsContext(), wddm->waitFromCpuWithTimeoutOsContext);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenWddmInterfaceBeforeWddm3ThenCreatingNativeFenceFails) {
    MonitoredFence fence;
    WddmMockInterface23 *wddmMockInterface = new WddmMockInterface23(*wddm);
    wddm->wddmInterface.reset(wddmMockInterface);
    EXPECT_FALSE(wddm->wddmInterface->createNativeFence(fence, false));
    EXPECT_FALSE(wddm->isNativeFenceAvailable());
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenHardwareOrHardwareWithAubCsrWithoutDirectSubmissionWhenCreatingKmdWaiterThenWaiterForGivenFlushStampIsCreated) {
    csr->createKmdWaiter(7u, 0u);
    EXPECT_EQ(1u, wddm->createMonitoredFenceKmdWaiterCalled);
    EXPECT_EQ(7u, wddm->createMonitoredFenceKmdWaiterFenceValue);

    auto &executionEnvironment = *device->getExecutionEnvironment();
    MockAubCenterFixture::setMockAubCenter(*executionEnvironment.rootDeviceEnvironments[0], CommandStreamReceiverType::hardwareWithAub, true);
    std::unique_ptr<CommandStreamReceiver> csrWithAubDump(WddmCommandStreamReceiver<FamilyType>::create(true, executionEnvironment, 0, device->getDeviceBitfield()));
    csrWithAubDump->setupContext(csr->getOsContext());
    ASSERT_EQ(CommandStreamReceiverType::hardwareWithAub, csrWithAubDump->getType());

    csrWithAubDump->createKmdWaiter(8u, 0u);
    EXPECT_EQ(2u, wddm->createMonitoredFenceKmdWaiterCalled);
    EXPECT_EQ(8u, wddm->createMonitoredFenceKmdWaiterFenceValue);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenWddmWhenCallingWaitUserFenceThenUseMonitoredFenceForSynchronization) {
    std::unique_ptr<SyncFence> mf = std::make_unique<WddmSyncFence>();
    uint32_t waitFromCpuCallCount = wddm->waitFromCpuResult.called;
    wddm->callBaseWaitFromCpu = false;

    csr->waitUserFence(0, 0, 0, false, 0, nullptr, mf.get());
    EXPECT_EQ(waitFromCpuCallCount + 1, wddm->waitFromCpuResult.called);
    EXPECT_EQ(wddm->waitFromCpuResult.monitoredFence, mf->getFence());
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, WhenFlushingThenFlushIsSubmitted) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    csr->flush(batchBuffer, csr->getResidencyAllocations());

    EXPECT_EQ(1u, wddm->submitResult.called);
    EXPECT_TRUE(wddm->submitResult.success);
    EXPECT_EQ(csr->obtainCurrentFlushStamp(), static_cast<OsContextWin &>(csr->getOsContext()).getMonitoredFence().lastSubmittedFence);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenOsContextOnPeerPhysicalAdapterWhenFlushingThenSubmissionTargetsThatPhysicalAdapter) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    volatile uint64_t peerPagingFence = 0u;
    wddm->peerPagingQueues = decltype(wddm->peerPagingQueues)(1);
    wddm->peerPagingQueues[0].fenceAddress = &peerPagingFence;
    static_cast<OsContextWin &>(csr->getOsContext()).setPhysicalAdapterIndex(1u);

    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    csr->flush(batchBuffer, csr->getResidencyAllocations());

    EXPECT_EQ(1u, wddm->submitResult.called);
    EXPECT_TRUE(wddm->submitResult.success);
    EXPECT_EQ(1u, wddm->submitResult.submitArgs.physicalAdapterIndex);

    wddm->peerPagingQueues = decltype(wddm->peerPagingQueues){};
    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenPrintIndicesEnabledWhenFlushThenPrintIndices) {
    DebugManagerStateRestore restorer;
    debugManager.flags.PrintDeviceAndEngineIdOnSubmission.set(true);
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    StreamCapture capture;
    capture.captureStdout();
    csr->flush(batchBuffer, csr->getResidencyAllocations());

    auto priority = csr->getOsContext().hasHwPriority() ? std::to_string(static_cast<uint32_t>(csr->getOsContext().getHwPriority())) : "std::nullopt";
    const std::string engineType = EngineHelpers::engineTypeToString(csr->getOsContext().getEngineType());
    const std::string engineUsage = EngineHelpers::engineUsageToString(csr->getOsContext().getEngineUsage());
    std::ostringstream expectedValue;
    expectedValue << SysCalls::getProcessId() << ": Submission to RootDevice Index: " << csr->getRootDeviceIndex()
                  << ", Sub-Devices Mask: " << csr->getOsContext().getDeviceBitfield().to_ulong()
                  << ", EngineId: " << csr->getOsContext().getEngineType()
                  << " (" << engineType << ", " << engineUsage << "), Priority: " << priority << "\n";

    auto osContextWin = static_cast<OsContextWin *>(&csr->getOsContext());

    expectedValue << SysCalls::getProcessId() << ": Wddm Submission with context handle " << osContextWin->getWddmContextHandle() << " and HwQueue handle " << osContextWin->getHwQueue().handle << "\n";
    EXPECT_STREQ(capture.getCapturedStdout().c_str(), expectedValue.str().c_str());

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenGraphicsAllocationWithDifferentGpuAddressThenCpuAddressWhenSubmitIsCalledThenGpuAddressIsUsed) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});

    auto cpuAddress = commandBuffer->getUnderlyingBuffer();
    uint64_t mockGpuAddres = 1337;
    commandBuffer->setCpuPtrAndGpuAddress(cpuAddress, mockGpuAddres);

    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    EXPECT_EQ(mockGpuAddres, wddm->submitResult.commandBufferSubmitted);
    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, GivenOffsetWhenFlushingThenFlushIsSubmittedCorrectly) {
    auto offset = 128u;
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize, mockDeviceBitfield});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.startOffset = offset;
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    EXPECT_EQ(1u, wddm->submitResult.called);
    EXPECT_TRUE(wddm->submitResult.success);
    EXPECT_EQ(wddm->submitResult.commandBufferSubmitted, commandBuffer->getGpuAddress() + offset);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenWdmmWhenSubmitIsCalledThenCoherencyRequiredFlagIsSetToFalse) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto commandHeader = wddm->submitResult.commandHeaderSubmitted;

    COMMAND_BUFFER_HEADER *pHeader = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);

    EXPECT_FALSE(pHeader->RequiresCoherency);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenFailureFromMakeResidentWhenFlushingThenOutOfMemoryIsReturned) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    wddm->makeResidentNumberOfBytesToTrim = 4 * 4096;
    wddm->makeResidentStatus = false;

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    SubmissionStatus retVal = csr->flush(batchBuffer, csr->getResidencyAllocations());

    EXPECT_EQ(SubmissionStatus::outOfMemory, retVal);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

struct WddmPreemptionHeaderFixture {
    void setUp() {
        executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 1);
        executionEnvironment->incRefInternal();
        wddm = static_cast<WddmMock *>(executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<Wddm>());
    }

    void tearDown() {
        executionEnvironment->decRefInternal();
    }

    ExecutionEnvironment *executionEnvironment = nullptr;
    HardwareInfo *hwInfo = nullptr;
    WddmMock *wddm = nullptr;
};

using WddmPreemptionHeaderTests = ::Test<WddmPreemptionHeaderFixture>;

HWTEST_F(WddmPreemptionHeaderTests, givenWddmCommandStreamReceiverWhenPreemptionIsOffWhenWorkloadIsSubmittedThenHeaderDoesntHavePreemptionFieldSet) {
    hwInfo->capabilityTable.defaultPreemptionMode = PreemptionMode::Disabled;
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(hwInfo);
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    auto csr = std::make_unique<MockWddmCsr<FamilyType>>(*executionEnvironment, 0, 1);
    executionEnvironment->memoryManager.reset(new MemoryManagerCreate<WddmMemoryManager>(false, false, *executionEnvironment));
    csr->overrideDispatchPolicy(DispatchMode::immediateDispatch);

    auto &gfxCoreHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>();
    OsContextWin osContext(*wddm, csr->getRootDeviceIndex(), 0u,
                           EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment->rootDeviceEnvironments[0])[0],
                                                                        PreemptionHelper::getDefaultPreemptionMode(*hwInfo)));
    csr->setupContext(osContext);

    auto commandBuffer = executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    LinearStream cs(commandBuffer);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto commandHeader = wddm->submitResult.commandHeaderSubmitted;
    COMMAND_BUFFER_HEADER *pHeader = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);

    EXPECT_FALSE(pHeader->NeedsMidBatchPreEmptionSupport);
    executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(WddmPreemptionHeaderTests, givenWddmCommandStreamReceiverWhenPreemptionIsOnWhenWorkloadIsSubmittedThenHeaderDoesHavePreemptionFieldSet) {
    hwInfo->capabilityTable.defaultPreemptionMode = PreemptionMode::MidThread;
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(hwInfo);
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    auto csr = std::make_unique<MockWddmCsr<FamilyType>>(*executionEnvironment, 0, 1);
    executionEnvironment->memoryManager.reset(new MemoryManagerCreate<WddmMemoryManager>(false, false, *executionEnvironment));
    csr->overrideDispatchPolicy(DispatchMode::immediateDispatch);

    auto &gfxCoreHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>();
    OsContextWin osContext(*wddm, csr->getRootDeviceIndex(), 0u,
                           EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(*executionEnvironment->rootDeviceEnvironments[0])[0],
                                                                        PreemptionHelper::getDefaultPreemptionMode(*hwInfo)));
    csr->setupContext(osContext);

    auto commandBuffer = executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    LinearStream cs(commandBuffer);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto commandHeader = wddm->submitResult.commandHeaderSubmitted;
    COMMAND_BUFFER_HEADER *pHeader = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);

    EXPECT_TRUE(pHeader->NeedsMidBatchPreEmptionSupport);
    executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(WddmPreemptionHeaderTests, givenDeviceSupportingPreemptionWhenCommandStreamReceiverIsCreatedThenHeaderContainsPreemptionFieldSet) {
    hwInfo->capabilityTable.defaultPreemptionMode = PreemptionMode::MidThread;
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(hwInfo);
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    auto commandStreamReceiver = std::make_unique<MockWddmCsr<FamilyType>>(*executionEnvironment, 0, 1);
    auto commandHeader = commandStreamReceiver->commandBufferHeader;
    auto header = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);
    EXPECT_TRUE(header->NeedsMidBatchPreEmptionSupport);
}

HWTEST_F(WddmPreemptionHeaderTests, givenDevicenotSupportingPreemptionWhenCommandStreamReceiverIsCreatedThenHeaderPreemptionFieldIsNotSet) {
    hwInfo->capabilityTable.defaultPreemptionMode = PreemptionMode::Disabled;
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(hwInfo);
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    auto commandStreamReceiver = std::make_unique<MockWddmCsr<FamilyType>>(*executionEnvironment, 0, 1);
    auto commandHeader = commandStreamReceiver->commandBufferHeader;
    auto header = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);
    EXPECT_FALSE(header->NeedsMidBatchPreEmptionSupport);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenWdmmWhenSubmitIsCalledWhenEUCountWouldBeOddThenRequestEvenEuCount) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    wddm->getGtSysInfo()->EUCount = 9;
    wddm->getGtSysInfo()->SubSliceCount = 3;

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.throttle = QueueThrottle::LOW;
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto commandHeader = wddm->submitResult.commandHeaderSubmitted;

    COMMAND_BUFFER_HEADER *pHeader = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);

    EXPECT_EQ(0u, pHeader->UmdRequestedSliceState);
    EXPECT_EQ(0u, pHeader->UmdRequestedSubsliceCount);
    EXPECT_EQ((wddm->getGtSysInfo()->EUCount / wddm->getGtSysInfo()->SubSliceCount) & (~1u), pHeader->UmdRequestedEUCount);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenWdmmWhenSubmitIsCalledAndThrottleIsToLowThenSetHeaderFieldsProperly) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.throttle = QueueThrottle::LOW;
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto commandHeader = wddm->submitResult.commandHeaderSubmitted;

    COMMAND_BUFFER_HEADER *pHeader = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);

    EXPECT_EQ(0u, pHeader->UmdRequestedSliceState);
    EXPECT_EQ(0u, pHeader->UmdRequestedSubsliceCount);
    EXPECT_EQ((wddm->getGtSysInfo()->EUCount / wddm->getGtSysInfo()->SubSliceCount) & (~1u), pHeader->UmdRequestedEUCount);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenWdmmWhenSubmitIsCalledAndThrottleIsToMediumThenSetHeaderFieldsProperly) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto commandHeader = wddm->submitResult.commandHeaderSubmitted;

    COMMAND_BUFFER_HEADER *pHeader = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);

    EXPECT_EQ(0u, pHeader->UmdRequestedSliceState);
    EXPECT_EQ(0u, pHeader->UmdRequestedSubsliceCount);
    EXPECT_EQ((wddm->getGtSysInfo()->EUCount / wddm->getGtSysInfo()->SubSliceCount) & (~1u), pHeader->UmdRequestedEUCount);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenWdmmWhenSubmitIsCalledAndThrottleIsToHighThenSetHeaderFieldsProperly) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.throttle = QueueThrottle::HIGH;
    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto commandHeader = wddm->submitResult.commandHeaderSubmitted;

    COMMAND_BUFFER_HEADER *pHeader = reinterpret_cast<COMMAND_BUFFER_HEADER *>(commandHeader);
    const uint32_t maxRequestedSubsliceCount = 7;
    EXPECT_EQ(0u, pHeader->UmdRequestedSliceState);
    EXPECT_EQ((wddm->getGtSysInfo()->SubSliceCount <= maxRequestedSubsliceCount) ? wddm->getGtSysInfo()->SubSliceCount : 0, pHeader->UmdRequestedSubsliceCount);
    EXPECT_EQ((wddm->getGtSysInfo()->EUCount / wddm->getGtSysInfo()->SubSliceCount) & (~1u), pHeader->UmdRequestedEUCount);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, WhenMakingResidentThenAllocationIsCorrectlySet) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);
    auto expected = wddm->makeResidentResult.called;

    csr->makeResident(*commandBuffer);

    EXPECT_EQ(expected, wddm->makeResidentResult.called);
    EXPECT_EQ(1u, csr->getResidencyAllocations().size());
    EXPECT_EQ(commandBuffer, csr->getResidencyAllocations()[0]);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, WhenMakingNonResidentThenAllocationIsPlacedInEvictionAllocations) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    csr->makeResident(*cs.getGraphicsAllocation());

    csr->makeNonResident(*commandBuffer);

    EXPECT_EQ(1u, static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().size());

    static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().clear();

    commandBuffer->updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, csr->getOsContext().getContextId());
    csr->makeNonResident(*commandBuffer);

    EXPECT_EQ(0u, static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().size());

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenAllocationMadeNonResidentAfterEachSubmissionWhenFreeingItThenItIsNotLeftInEvictionAllocations) {
    GraphicsAllocation *allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    auto &evictionAllocations = static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations();

    for (auto submission = 0u; submission < 3u; submission++) {
        csr->makeResident(*allocation);
        csr->makeNonResident(*allocation);
    }
    EXPECT_EQ(1u, std::count(evictionAllocations.begin(), evictionAllocations.end(), allocation));

    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(0u, std::count(evictionAllocations.begin(), evictionAllocations.end(), allocation));
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, WhenProcesssingEvictionThenEvictionAllocationsListIsNotCleared) {
    GraphicsAllocation *allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);

    static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().push_back(allocation);

    EXPECT_EQ(1u, static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().size());

    csr->processEviction();

    EXPECT_EQ(1u, static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().size());

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, WhenMakingResidentAndNonResidentThenAllocationIsMovedCorrectly) {
    GraphicsAllocation *gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});

    ASSERT_NE(gfxAllocation, nullptr);
    auto expected = wddm->makeResidentResult.called;

    csr->makeResident(*gfxAllocation);
    EXPECT_EQ(expected, wddm->makeResidentResult.called);
    EXPECT_EQ(1u, csr->getResidencyAllocations().size());
    EXPECT_EQ(gfxAllocation, csr->getResidencyAllocations()[0]);

    csr->makeNonResident(*gfxAllocation);
    EXPECT_EQ(gfxAllocation, static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations()[0]);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenGraphicsAllocationWhenMakeResidentThenAllocationIsInResidencyContainer) {
    void *hostPtr = reinterpret_cast<void *>(wddm->virtualAllocAddress + 0x1234);
    auto size = 1234u;

    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), false, size}, hostPtr);

    ASSERT_NE(nullptr, gfxAllocation);

    csr->makeResidentHostPtrAllocation(gfxAllocation);

    EXPECT_EQ(1u, csr->getResidencyAllocations().size());
    EXPECT_EQ(hostPtr, gfxAllocation->getUnderlyingBuffer());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenHostPtrAllocationWhenMapFailsThenFragmentsAreClearedAndNullptrIsReturned) {
    this->wddm->callBaseMapGpuVa = false;
    this->wddm->mapGpuVaStatus = false;
    void *hostPtr = reinterpret_cast<void *>(wddm->virtualAllocAddress + 0x1234);
    auto size = 1234u;

    wddm->mapGpuVirtualAddressResult.called = 0u;
    wddm->destroyAllocationResult.called = 0u;

    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), false, size}, hostPtr);

    EXPECT_EQ(1u, wddm->mapGpuVirtualAddressResult.called);
    EXPECT_EQ(1u, wddm->destroyAllocationResult.called);
    EXPECT_EQ(nullptr, gfxAllocation);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenAddressWithHighestBitSetWhenItIsMappedThenProperAddressIsPassed) {
    uintptr_t address = 0xffff0000;
    void *faultyAddress = reinterpret_cast<void *>(address);

    wddm->mapGpuVirtualAddressResult.called = 0u;

    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), false, MemoryConstants::pageSize}, faultyAddress);

    EXPECT_EQ(1u, wddm->mapGpuVirtualAddressResult.called);
    ASSERT_NE(nullptr, gfxAllocation);
    auto expectedAddress = castToUint64(faultyAddress);
    EXPECT_EQ(gfxAllocation->getGpuAddress(), expectedAddress);
    ASSERT_EQ(gfxAllocation->getFragmentCount(), 1u);
    EXPECT_EQ(expectedAddress, static_cast<OsHandleWin *>(gfxAllocation->fragmentsStorage->fragmentStorageData[0].osHandleStorage)->gpuPtr);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenHostPtrWhenPtrBelowRestrictionThenCreateAllocationAndMakeResident) {
    void *hostPtr = reinterpret_cast<void *>(memoryManager->getAlignedMallocRestrictions()->minAddress - 0x1000);
    auto size = 0x2000u;

    auto gfxAllocation = static_cast<WddmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), false, size}, hostPtr));

    void *expectedReserve = reinterpret_cast<void *>(wddm->virtualAllocAddress);

    ASSERT_NE(nullptr, gfxAllocation);

    csr->makeResidentHostPtrAllocation(gfxAllocation);

    EXPECT_EQ(1u, csr->getResidencyAllocations().size());
    EXPECT_EQ(hostPtr, gfxAllocation->getUnderlyingBuffer());
    EXPECT_EQ(expectedReserve, gfxAllocation->getReservedAddressPtr());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenTwoTemporaryAllocationsWhenCleanTemporaryAllocationListThenDestoryOnlyCompletedAllocations) {
    void *hostPtr = reinterpret_cast<void *>(0x1212341);
    void *hostPtr2 = reinterpret_cast<void *>(0x2212341);
    auto size = 17262u;

    GraphicsAllocation *graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), false, size}, hostPtr);
    GraphicsAllocation *graphicsAllocation2 = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), false, size}, hostPtr2);
    csr->getInternalAllocationStorage()->storeAllocation(std::unique_ptr<GraphicsAllocation>(graphicsAllocation), TEMPORARY_ALLOCATION);
    csr->getInternalAllocationStorage()->storeAllocation(std::unique_ptr<GraphicsAllocation>(graphicsAllocation2), TEMPORARY_ALLOCATION);

    graphicsAllocation->updateTaskCount(1, csr->getOsContext().getContextId());
    graphicsAllocation2->updateTaskCount(100, csr->getOsContext().getContextId());

    const auto firstWaitResult = csr->waitForTaskCountAndCleanAllocationList(1, TEMPORARY_ALLOCATION);
    EXPECT_EQ(WaitStatus::ready, firstWaitResult);
    // graphicsAllocation2 still lives
    EXPECT_EQ(hostPtr2, graphicsAllocation2->getUnderlyingBuffer());

    auto hostPtrManager = memoryManager->getHostPtrManager();

    auto alignedPtr = alignDown(hostPtr, MemoryConstants::pageSize);
    auto alignedPtr2 = alignDown(hostPtr2, MemoryConstants::pageSize);

    auto fragment = hostPtrManager->getFragment({alignedPtr2, csr->getRootDeviceIndex()});
    ASSERT_NE(nullptr, fragment);

    EXPECT_EQ(alignedPtr2, fragment->fragmentCpuPointer);

    auto fragment2 = hostPtrManager->getFragment({alignedPtr, csr->getRootDeviceIndex()});
    EXPECT_EQ(nullptr, fragment2);

    // destroy remaining allocation
    const auto secondWaitResult = csr->waitForTaskCountAndCleanAllocationList(100, TEMPORARY_ALLOCATION);
    EXPECT_EQ(WaitStatus::ready, secondWaitResult);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, WhenFlushingThenWddmMakeResidentIsCalledForResidencyAllocations) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    wddm->callBaseMakeResident = true;
    csr->makeResident(*commandBuffer);

    EXPECT_EQ(1u, csr->getResidencyAllocations().size());

    gdi->getMakeResidentArg().NumAllocations = 0;

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    csr->flush(batchBuffer, csr->getResidencyAllocations());

    EXPECT_NE(0u, gdi->getMakeResidentArg().NumAllocations);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, WhenMakingResidentThenResidencyAllocationsListIsCleared) {
    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);

    csr->makeResident(*commandBuffer);

    EXPECT_EQ(1u, csr->getResidencyAllocations().size());
    EXPECT_EQ(0u, static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().size());

    csr->processResidency(csr->getResidencyAllocations(), 0u);

    csr->makeSurfacePackNonResident(csr->getResidencyAllocations(), true);

    EXPECT_EQ(0u, csr->getResidencyAllocations().size());
    EXPECT_EQ(1u, static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().size());

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenRecordedCommandBufferWhenItIsSubmittedThenFlushTaskIsProperlyCalled) {
    if (device->getGfxCoreHelper().makeResidentBeforeLockNeeded(false)) {
        GTEST_SKIP();
    }

    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    // preemption allocation + sip allocation
    size_t csrSurfaceCount = 0;
    if (device->getPreemptionMode() == PreemptionMode::MidThread) {
        csrSurfaceCount = 2;
    }
    csrSurfaceCount += mockCsr->globalFenceAllocation ? 1 : 0;

    mockCsr->overrideDispatchPolicy(DispatchMode::batchedDispatch);
    mockCsr->useNewResourceImplicitFlush = false;
    mockCsr->useGpuIdleImplicitFlush = false;

    auto mockedSubmissionsAggregator = new MockSubmissionsAggregator();
    mockCsr->overrideSubmissionAggregator(mockedSubmissionsAggregator);

    auto commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto dshAlloc = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto iohAlloc = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize});
    auto sshAlloc = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize});

    auto tagAllocation = mockCsr->getTagAllocation();

    LinearStream cs(commandBuffer);
    IndirectHeap dsh(dshAlloc);
    IndirectHeap ioh(iohAlloc);
    IndirectHeap ssh(sshAlloc);

    DispatchFlags dispatchFlags = DispatchFlagsHelper::createDefaultDispatchFlags();
    dispatchFlags.preemptionMode = PreemptionHelper::getDefaultPreemptionMode(device->getHardwareInfo());
    dispatchFlags.guardCommandBufferWithPipeControl = true;

    mockCsr->flushTask(cs, 0u, &dsh, &ioh, &ssh, 0u, dispatchFlags, *device);

    auto &cmdBuffers = mockedSubmissionsAggregator->peekCommandBuffers();
    auto storedCommandBuffer = cmdBuffers.front().get();

    ResidencyContainer copyOfResidency = storedCommandBuffer->surfaces;
    copyOfResidency.push_back(storedCommandBuffer->batchBuffer.commandBufferAllocation);

    mockCsr->flushBatchedSubmissions();

    csrSurfaceCount += mockCsr->clearColorAllocation ? 1 : 0;
    csrSurfaceCount -= device->getHardwareInfo().capabilityTable.supportsImages ? 0 : 1;
    EXPECT_TRUE(cmdBuffers.empty());

    EXPECT_EQ(1u, wddm->submitResult.called);
    auto csrCommandStream = mockCsr->commandStream.getGraphicsAllocation();
    EXPECT_EQ(csrCommandStream->getGpuAddress(), wddm->submitResult.commandBufferSubmitted);
    EXPECT_FALSE(((COMMAND_BUFFER_HEADER *)wddm->submitResult.commandHeaderSubmitted)->RequiresCoherency);
    EXPECT_EQ(6u + csrSurfaceCount, wddm->makeResidentResult.handleCount);

    std::vector<D3DKMT_HANDLE> expectedHandles;
    expectedHandles.push_back(static_cast<WddmAllocation *>(tagAllocation)->getDefaultHandle());
    expectedHandles.push_back(static_cast<WddmAllocation *>(commandBuffer)->getDefaultHandle());
    expectedHandles.push_back(static_cast<WddmAllocation *>(dshAlloc)->getDefaultHandle());
    expectedHandles.push_back(static_cast<WddmAllocation *>(iohAlloc)->getDefaultHandle());
    expectedHandles.push_back(static_cast<WddmAllocation *>(sshAlloc)->getDefaultHandle());
    expectedHandles.push_back(static_cast<WddmAllocation *>(csrCommandStream)->getDefaultHandle());
    if (csr->getGlobalFenceAllocation()) {
        expectedHandles.push_back(static_cast<WddmAllocation *>(csr->getGlobalFenceAllocation())->getDefaultHandle());
    }

    for (auto i = 0u; i < wddm->makeResidentResult.handleCount; i++) {
        auto handle = wddm->makeResidentResult.handlePack[i];
        auto found = false;
        for (auto &expectedHandle : expectedHandles) {
            if (expectedHandle == handle) {
                found = true;
            }
        }
        EXPECT_TRUE(found);
    }

    struct {
        GraphicsAllocation *gfxAlloc;
        bool expectEviction;
    } evictAllocs[] = {
        {tagAllocation, true},
        {commandBuffer, true},
        {sshAlloc, true},
        {csrCommandStream, true},
        {dshAlloc, false},
        {iohAlloc, false}};

    for (auto &alloc : evictAllocs) {
        // If eviction is required then allocation should be added to container
        auto iter = std::find(static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().begin(), static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().end(), alloc.gfxAlloc);
        EXPECT_EQ(alloc.expectEviction, iter != static_cast<OsContextWin &>(csr->getOsContext()).getResidencyController().getEvictionAllocations().end());
    }

    memoryManager->freeGraphicsMemory(dshAlloc);
    memoryManager->freeGraphicsMemory(iohAlloc);
    memoryManager->freeGraphicsMemory(sshAlloc);
    memoryManager->freeGraphicsMemory(commandBuffer);
}

using WddmSimpleTest = ::testing::Test;

HWTEST_F(WddmSimpleTest, givenDefaultWddmCsrWhenItIsCreatedThenBatchingIsTurnedOn) {
    debugManager.flags.CsrDispatchMode.set(0);
    HardwareInfo *hwInfo = nullptr;
    ExecutionEnvironment *executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 1);
    std::unique_ptr<MockDevice> device(Device::create<MockDevice>(executionEnvironment, 0u));
    {
        std::unique_ptr<MockWddmCsr<FamilyType>> mockCsr(new MockWddmCsr<FamilyType>(*executionEnvironment, 0, 1));
        EXPECT_EQ(DispatchMode::batchedDispatch, mockCsr->dispatchMode);
    }
}

HWTEST_F(WddmDefaultTest, givenFtrWddmHwQueuesFlagWhenCreatingCsrThenPickWddmVersionBasingOnFtrFlag) {
    auto wddm = Wddm::createWddm(nullptr, *pDevice->executionEnvironment->rootDeviceEnvironments[0].get());
    pDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    pDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
    pDevice->executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
    WddmCommandStreamReceiver<FamilyType> wddmCsr(*pDevice->executionEnvironment, 0, 1);

    auto wddmFromCsr = wddmCsr.peekWddm();
    EXPECT_NE(nullptr, wddmFromCsr);
}

struct WddmCsrCompressionTests : ::testing::Test {
    void setCompressionEnabled(bool enableForBuffer, bool enableForImages) {
        RuntimeCapabilityTable capabilityTable = defaultHwInfo->capabilityTable;
        capabilityTable.ftrRenderCompressedBuffers = enableForBuffer;
        capabilityTable.ftrRenderCompressedImages = enableForImages;
        hwInfo->capabilityTable = capabilityTable;
    }

    HardwareInfo *hwInfo = nullptr;
    WddmMock *myMockWddm;
};

struct WddmCsrCompressionParameterizedTest : WddmCsrCompressionTests, ::testing::WithParamInterface<std::tuple<bool /*compressionEnabled*/, bool /*aub capture mode*/>> {
    void SetUp() override {
        std::tie(compressionEnabled, aubCaptureMode) = GetParam();
        if (aubCaptureMode) {
            debugManager.flags.SetCommandStreamReceiver.set(3);
        }
    }

    DebugManagerStateRestore restorer;
    bool compressionEnabled;
    bool aubCaptureMode;
};

HWTEST_P(WddmCsrCompressionParameterizedTest, givenEnabledCompressionWhenInitializedThenCreatePagetableMngr) {
    uint32_t index = 1u;
    ExecutionEnvironment *executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 2);
    std::unique_ptr<MockDevice> device(Device::create<MockDevice>(executionEnvironment, 1u));
    setCompressionEnabled(compressionEnabled, !compressionEnabled);
    myMockWddm = static_cast<WddmMock *>(executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<Wddm>());

    MockWddmCsr<FamilyType> mockWddmCsr(*executionEnvironment, index, 1);
    auto *pageTableManager = mockWddmCsr.createPageTableManager();

    ASSERT_NE(nullptr, mockWddmCsr.pageTableManager.get());
    EXPECT_EQ(mockWddmCsr.pageTableManager.get(), pageTableManager);

    auto mockMngr = reinterpret_cast<MockGmmPageTableMngr *>(mockWddmCsr.pageTableManager.get());

    if (aubCaptureMode) {
        EXPECT_EQ(&mockWddmCsr, mockMngr->passedAubCsrHandle);
    } else {
        EXPECT_EQ(nullptr, mockMngr->passedAubCsrHandle);
    }

    GMM_TRANSLATIONTABLE_CALLBACKS expectedTTCallbacks = {};
    unsigned int expectedFlags = TT_TYPE::AUXTT;

    expectedTTCallbacks.pfWriteL3Adr = GmmCallbacks<FamilyType>::writeL3Address;

    EXPECT_TRUE(memcmp(&expectedTTCallbacks, &mockMngr->translationTableCb, sizeof(GMM_TRANSLATIONTABLE_CALLBACKS)) == 0);
    EXPECT_TRUE(memcmp(&expectedFlags, &mockMngr->translationTableFlags, sizeof(unsigned int)) == 0);
}

HWTEST_F(WddmCsrCompressionTests, givenDisabledCompressionWhenInitializedThenDontCreatePagetableMngr) {
    ExecutionEnvironment *executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 2);
    std::unique_ptr<MockDevice> device(Device::create<MockDevice>(executionEnvironment, 1u));
    setCompressionEnabled(false, false);
    myMockWddm = static_cast<WddmMock *>(executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<Wddm>());
    MockWddmCsr<FamilyType> mockWddmCsr(*executionEnvironment, 1, device->getDeviceBitfield());
    for (auto engine : executionEnvironment->memoryManager->getRegisteredEngines(device->getRootDeviceIndex())) {
        EXPECT_EQ(nullptr, engine.commandStreamReceiver->pageTableManager.get());
    }
}

INSTANTIATE_TEST_SUITE_P(
    ,
    WddmCsrCompressionParameterizedTest,
    ::testing::Combine(::testing::Bool(),
                       ::testing::Bool()));

struct WddmCsrCompressionTestsWithMockWddmCsr : public WddmCsrCompressionTests {

    void SetUp() override {}

    void TearDown() override {}

    template <typename FamilyType>
    void setUpT() {
        EnvironmentWithCsrWrapper environment;
        environment.setCsrType<MockWddmCsr<FamilyType>>();
        WddmCsrCompressionTests::SetUp();
    }

    template <typename FamilyType>
    void tearDownT() {
        WddmCsrCompressionTests::TearDown();
    }
};

HWTEST_TEMPLATED_F(WddmCsrCompressionTestsWithMockWddmCsr, givenDisabledCompressionWhenFlushingThenDontInitTranslationTable) {
    ExecutionEnvironment *executionEnvironment = getExecutionEnvironmentImpl(hwInfo, 2);
    setCompressionEnabled(false, false);
    myMockWddm = static_cast<WddmMock *>(executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<Wddm>());

    executionEnvironment->memoryManager.reset(new WddmMemoryManager(*executionEnvironment));

    std::unique_ptr<MockDevice> device(Device::create<MockDevice>(executionEnvironment, 1u));

    auto mockWddmCsr = static_cast<MockWddmCsr<FamilyType> *>(&device->getGpgpuCommandStreamReceiver());
    mockWddmCsr->overrideDispatchPolicy(DispatchMode::batchedDispatch);

    auto memoryManager = executionEnvironment->memoryManager.get();
    for (auto engine : memoryManager->getRegisteredEngines(device->getRootDeviceIndex())) {
        EXPECT_EQ(nullptr, engine.commandStreamReceiver->pageTableManager.get());
    }

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockWddmCsr->getRootDeviceIndex(), MemoryConstants::pageSize});
    IndirectHeap cs(graphicsAllocation);

    for (auto engine : memoryManager->getRegisteredEngines(device->getRootDeviceIndex())) {
        EXPECT_EQ(nullptr, engine.commandStreamReceiver->pageTableManager.get());
    }

    DispatchFlags dispatchFlags = DispatchFlagsHelper::createDefaultDispatchFlags();

    mockWddmCsr->flushTask(cs, 0u, &cs, &cs, &cs, 0u, dispatchFlags, *device);

    for (auto engine : memoryManager->getRegisteredEngines(device->getRootDeviceIndex())) {
        EXPECT_EQ(nullptr, engine.commandStreamReceiver->pageTableManager.get());
    }

    mockWddmCsr->flushBatchedSubmissions();
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

template <typename GfxFamily, typename Dispatcher>
struct MockWddmDrmDirectSubmissionDispatchCommandBuffer : public MockWddmDirectSubmission<GfxFamily, Dispatcher> {
    MockWddmDrmDirectSubmissionDispatchCommandBuffer<GfxFamily, Dispatcher>(const CommandStreamReceiver &commandStreamReceiver)
        : MockWddmDirectSubmission<GfxFamily, Dispatcher>(commandStreamReceiver) {
    }

    bool dispatchCommandBuffer(BatchBuffer &batchBuffer, FlushStampTracker &flushStamp) override {
        dispatchCommandBufferCalled++;
        return false;
    }

    void setDispatchStatus(SubmissionStatus status) {
        this->dispatchStatus = status;
    }

    void flushMonitorFence(bool notifyKmd) override {
        flushMonitorFenceCalled++;
        lastNotifyKmdParamValue = notifyKmd;
    }

    bool tryFlushMonitorFence(bool notifyKmd) override {
        tryFlushMonitorFenceCalled++;
        lastNotifyKmdParamValue = notifyKmd;
        return tryFlushMonitorFenceResult;
    }

    uint32_t dispatchCommandBufferCalled = 0;
    uint32_t flushMonitorFenceCalled = 0u;
    uint32_t tryFlushMonitorFenceCalled = 0u;
    bool tryFlushMonitorFenceResult = true;
    uint32_t lastNotifyKmdParamValue = false;
};

namespace {
constexpr uint32_t flushMonitorFenceCallsPerWaitFromCpu = 2u;

bool hasRenderEngine(MockDevice &device) {
    for (auto &engine : device.allEngines) {
        if (engine.osContext->getEngineType() == aub_stream::EngineType::ENGINE_RCS) {
            return true;
        }
    }
    return false;
}

template <typename FamilyType>
MockWddmDrmDirectSubmissionDispatchCommandBuffer<FamilyType, RenderDispatcher<FamilyType>> *setUpDirectSubmissionRecordingNotifyKmd(MockDevice &device, CommandStreamReceiver *csr) {
    using MockSubmission = MockWddmDrmDirectSubmissionDispatchCommandBuffer<FamilyType, RenderDispatcher<FamilyType>>;

    if (!hasRenderEngine(device)) {
        return nullptr;
    }

    debugManager.flags.EnableDirectSubmission.set(1);

    auto hwInfo = device.getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_RCS].engineSupported = true;

    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    mockCsr->callParentInitDirectSubmission = false;

    EXPECT_TRUE(csr->initDirectSubmission());
    EXPECT_TRUE(csr->isDirectSubmissionEnabled());

    mockCsr->directSubmission = std::make_unique<MockSubmission>(*csr);
    return static_cast<MockSubmission *>(mockCsr->directSubmission.get());
}

void waitFromCpuOnDefaultEngineMonitoredFence(MockDevice &device, WddmMock *wddm) {
    constexpr D3DKMT_HANDLE defaultMonitoredFenceHandle = 1;
    constexpr uint64_t signalledFenceValue = 0u;
    constexpr uint64_t fenceValueToWaitFor = 1u;
    constexpr bool busyWait = false;

    D3DKMT_HANDLE monitoredFenceHandle = defaultMonitoredFenceHandle;
    uint64_t fenceCpuValue = signalledFenceValue;
    D3DGPU_VIRTUAL_ADDRESS fenceGpuAddress = castToUint64(&fenceCpuValue);

    NEO::MonitoredFence monitoredFence = {};
    monitoredFence.fenceHandle = monitoredFenceHandle;
    monitoredFence.gpuAddress = fenceGpuAddress;
    monitoredFence.cpuAddress = &fenceCpuValue;
    monitoredFence.currentFenceValue = fenceValueToWaitFor;

    auto osContext = static_cast<OsContextWin *>(device.getDefaultEngine().osContext);
    osContext->resetMonitoredFenceParams(monitoredFenceHandle, &fenceCpuValue, fenceGpuAddress);

    wddm->waitFromCpu(fenceValueToWaitFor, monitoredFence, busyWait);
}

struct CapturedWaitFromCpu {
    UINT objectCount = 0;
    UINT waitAny = 0;
    std::vector<D3DKMT_HANDLE> handles;
    std::vector<uint64_t> fenceValues;
};
CapturedWaitFromCpu capturedWaitFromCpu;

NTSTATUS __stdcall captureWaitFromCpuMock(const D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU *waitStruct) {
    capturedWaitFromCpu.objectCount = waitStruct->ObjectCount;
    capturedWaitFromCpu.waitAny = waitStruct->Flags.WaitAny;
    capturedWaitFromCpu.handles.assign(waitStruct->ObjectHandleArray, waitStruct->ObjectHandleArray + waitStruct->ObjectCount);
    capturedWaitFromCpu.fenceValues.assign(waitStruct->FenceValueArray, waitStruct->FenceValueArray + waitStruct->ObjectCount);
    return STATUS_SUCCESS;
}
} // namespace

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionAndUllsKmdWaitDisabledWhenCreatingKmdWaiterThenNoWaiterIsCreated) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EventHostSynchronizeWindowsDiscreteKmdWaitUlls.set(0);
    auto directSubmission = setUpDirectSubmissionRecordingNotifyKmd<FamilyType>(*device, csr);
    if (directSubmission == nullptr) {
        GTEST_SKIP();
    }
    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    auto &monitoredFence = static_cast<OsContextWin &>(csr->getOsContext()).getMonitoredFence();
    *monitoredFence.cpuAddress = 5u;
    mockCsr->taskCount = 10u;

    EXPECT_EQ(nullptr, csr->createKmdWaiter(6u, 10u));
    EXPECT_EQ(0u, wddm->createMonitoredFenceKmdWaiterCalled);
    EXPECT_EQ(0u, directSubmission->tryFlushMonitorFenceCalled);
    EXPECT_EQ(0u, directSubmission->flushMonitorFenceCalled);

    mockCsr->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionAndReachedFlushStampWhenCreatingKmdWaiterThenWaiterIsCreatedWithoutFlushingMonitorFence) {
    auto directSubmission = setUpDirectSubmissionRecordingNotifyKmd<FamilyType>(*device, csr);
    if (directSubmission == nullptr) {
        GTEST_SKIP();
    }
    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    auto &monitoredFence = static_cast<OsContextWin &>(csr->getOsContext()).getMonitoredFence();
    *monitoredFence.cpuAddress = 5u;
    mockCsr->taskCount = 10u;

    csr->createKmdWaiter(5u, 9u);
    EXPECT_EQ(0u, directSubmission->tryFlushMonitorFenceCalled);
    EXPECT_EQ(1u, wddm->createMonitoredFenceKmdWaiterCalled);
    EXPECT_EQ(5u, wddm->createMonitoredFenceKmdWaiterFenceValue);

    mockCsr->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionNotReachedFlushStampAndNothingOrOnlyTaskCountUpdateFlushedAfterEventWhenCreatingKmdWaiterThenMonitorFenceWithNotifyIsFlushedAndWaiterIsCreated) {
    auto directSubmission = setUpDirectSubmissionRecordingNotifyKmd<FamilyType>(*device, csr);
    if (directSubmission == nullptr) {
        GTEST_SKIP();
    }
    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    auto &monitoredFence = static_cast<OsContextWin &>(csr->getOsContext()).getMonitoredFence();
    *monitoredFence.cpuAddress = 5u;
    mockCsr->taskCount = 10u;

    csr->createKmdWaiter(6u, 10u);
    EXPECT_EQ(1u, directSubmission->tryFlushMonitorFenceCalled);
    EXPECT_TRUE(directSubmission->lastNotifyKmdParamValue);
    EXPECT_EQ(1u, wddm->createMonitoredFenceKmdWaiterCalled);
    EXPECT_EQ(6u, wddm->createMonitoredFenceKmdWaiterFenceValue);

    mockCsr->latestTaskCountUpdateOnlyFlushTaskCount = 10u;
    csr->createKmdWaiter(7u, 9u);
    EXPECT_EQ(2u, directSubmission->tryFlushMonitorFenceCalled);
    EXPECT_EQ(2u, wddm->createMonitoredFenceKmdWaiterCalled);
    EXPECT_EQ(7u, wddm->createMonitoredFenceKmdWaiterFenceValue);
    EXPECT_EQ(0u, directSubmission->flushMonitorFenceCalled);

    mockCsr->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenBlitterDirectSubmissionAndNotReachedFlushStampWhenCreatingKmdWaiterThenMonitorFenceWithNotifyIsFlushedOnBlitterDirectSubmission) {
    using MockSubmission = MockWddmDrmDirectSubmissionDispatchCommandBuffer<FamilyType, BlitterDispatcher<FamilyType>>;

    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    OsContextWin bcsOsContext(*wddm, 0, 0, EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::regular}));
    D3DKMT_HANDLE fenceHandle = 1;
    uint64_t fenceCpuValue = 5u;
    D3DGPU_VIRTUAL_ADDRESS fenceGpuAddress = castToUint64(&fenceCpuValue);
    bcsOsContext.resetMonitoredFenceParams(fenceHandle, &fenceCpuValue, fenceGpuAddress);
    mockCsr->setupContext(bcsOsContext);
    mockCsr->blitterDirectSubmission = std::make_unique<MockSubmission>(*device->getDefaultEngine().commandStreamReceiver);
    auto blitterDirectSubmission = static_cast<MockSubmission *>(mockCsr->blitterDirectSubmission.get());
    EXPECT_TRUE(csr->isBlitterDirectSubmissionEnabled());
    mockCsr->taskCount = 10u;

    csr->createKmdWaiter(6u, 10u);
    EXPECT_EQ(1u, blitterDirectSubmission->tryFlushMonitorFenceCalled);
    EXPECT_TRUE(blitterDirectSubmission->lastNotifyKmdParamValue);
    EXPECT_EQ(1u, wddm->createMonitoredFenceKmdWaiterCalled);
    EXPECT_EQ(6u, wddm->createMonitoredFenceKmdWaiterFenceValue);

    mockCsr->blitterDirectSubmission.reset();
    device.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionNotReachedFlushStampAndWorkFlushedAfterEventBusyCsrOrFailedMonitorFenceFlushWhenCreatingKmdWaiterThenNoWaiterIsCreated) {
    auto directSubmission = setUpDirectSubmissionRecordingNotifyKmd<FamilyType>(*device, csr);
    if (directSubmission == nullptr) {
        GTEST_SKIP();
    }
    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    auto &monitoredFence = static_cast<OsContextWin &>(csr->getOsContext()).getMonitoredFence();
    *monitoredFence.cpuAddress = 5u;
    mockCsr->taskCount = 10u;

    EXPECT_EQ(nullptr, csr->createKmdWaiter(6u, 9u));
    mockCsr->latestTaskCountUpdateOnlyFlushTaskCount = 10u;
    EXPECT_EQ(nullptr, csr->createKmdWaiter(6u, 8u));
    mockCsr->latestTaskCountUpdateOnlyFlushTaskCount = 9u;
    EXPECT_EQ(nullptr, csr->createKmdWaiter(6u, 9u));
    EXPECT_EQ(0u, directSubmission->tryFlushMonitorFenceCalled);

    mockCsr->failTryObtainUniqueOwnership = true;
    EXPECT_EQ(nullptr, csr->createKmdWaiter(6u, 10u));
    EXPECT_EQ(0u, directSubmission->tryFlushMonitorFenceCalled);

    mockCsr->failTryObtainUniqueOwnership = false;
    directSubmission->tryFlushMonitorFenceResult = false;
    EXPECT_EQ(nullptr, csr->createKmdWaiter(6u, 10u));
    EXPECT_EQ(1u, directSubmission->tryFlushMonitorFenceCalled);

    EXPECT_EQ(0u, wddm->createMonitoredFenceKmdWaiterCalled);
    mockCsr->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenCsrWhenResetDirectSubmissionThenObjectDeleted) {
    using Dispatcher = RenderDispatcher<FamilyType>;
    using MockSubmission = MockWddmDrmDirectSubmissionDispatchCommandBuffer<FamilyType, Dispatcher>;
    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    mockCsr->directSubmission = std::make_unique<MockSubmission>(*device->getDefaultEngine().commandStreamReceiver);

    mockCsr->resetDirectSubmission();

    EXPECT_EQ(mockCsr->directSubmission.get(), nullptr);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenCsrWhenFlushMonitorFenceThenFlushMonitorFenceOnDirectSubmission) {
    using Dispatcher = RenderDispatcher<FamilyType>;
    using MockSubmission = MockWddmDrmDirectSubmissionDispatchCommandBuffer<FamilyType, Dispatcher>;
    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);

    debugManager.flags.EnableDirectSubmission.set(1);
    bool renderStreamerFound = false;
    for (auto &engine : device->allEngines) {
        if (engine.osContext->getEngineType() == aub_stream::EngineType::ENGINE_RCS) {
            renderStreamerFound = true;
            break;
        }
    }
    if (!renderStreamerFound) {
        GTEST_SKIP();
    }
    auto hwInfo = device->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_RCS].engineSupported = true;

    mockCsr->callParentInitDirectSubmission = false;

    bool ret = csr->initDirectSubmission();
    EXPECT_TRUE(ret);
    EXPECT_TRUE(csr->isDirectSubmissionEnabled());
    EXPECT_FALSE(csr->isBlitterDirectSubmissionEnabled());

    mockCsr->directSubmission = std::make_unique<MockSubmission>(*device->getDefaultEngine().commandStreamReceiver);
    auto directSubmission = reinterpret_cast<MockSubmission *>(mockCsr->directSubmission.get());
    EXPECT_EQ(directSubmission->flushMonitorFenceCalled, 0u);

    csr->flushMonitorFence(false);

    EXPECT_EQ(directSubmission->flushMonitorFenceCalled, 1u);
    mockCsr->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionEnabledOnBcsWhenCsrFlushMonitorFenceCalledThenFlushCalled) {
    using Dispatcher = BlitterDispatcher<FamilyType>;
    using MockSubmission = MockWddmDrmDirectSubmissionDispatchCommandBuffer<FamilyType, Dispatcher>;

    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    OsContextWin bcsOsContext(*wddm, 0, 0, EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::regular}));
    mockCsr->setupContext(bcsOsContext);

    debugManager.flags.EnableDirectSubmission.set(1);
    debugManager.flags.DirectSubmissionFlatRingBuffer.set(0);

    auto hwInfo = device->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_BCS].engineSupported = true;

    mockCsr->blitterDirectSubmission = std::make_unique<MockSubmission>(*device->getDefaultEngine().commandStreamReceiver);
    auto directSubmission = reinterpret_cast<MockSubmission *>(mockCsr->blitterDirectSubmission.get());
    EXPECT_FALSE(csr->isDirectSubmissionEnabled());
    EXPECT_TRUE(csr->isBlitterDirectSubmissionEnabled());

    EXPECT_EQ(directSubmission->flushMonitorFenceCalled, 0u);
    csr->flushMonitorFence(false);
    EXPECT_EQ(directSubmission->flushMonitorFenceCalled, 1u);
    mockCsr->blitterDirectSubmission.reset();

    device.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionWhenWaitFromCpuThenFlushMonitorFenceWithNotifyEnabledFlag) {
    auto directSubmission = setUpDirectSubmissionRecordingNotifyKmd<FamilyType>(*device, csr);
    if (directSubmission == nullptr) {
        GTEST_SKIP();
    }
    EXPECT_FALSE(csr->isBlitterDirectSubmissionEnabled());

    wddm->callBaseWaitFromCpu = true;
    EXPECT_EQ(directSubmission->flushMonitorFenceCalled, 0u);

    waitFromCpuOnDefaultEngineMonitoredFence(*device, wddm);

    EXPECT_EQ(directSubmission->flushMonitorFenceCalled, flushMonitorFenceCallsPerWaitFromCpu);
    EXPECT_TRUE(directSubmission->lastNotifyKmdParamValue);

    static_cast<MockWddmCsr<FamilyType> *>(csr)->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionWhenWaitFromCpuWithTimeoutThenFlushMonitorFenceWithNotifyEnabledFlag) {
    auto directSubmission = setUpDirectSubmissionRecordingNotifyKmd<FamilyType>(*device, csr);
    if (directSubmission == nullptr) {
        GTEST_SKIP();
    }

    D3DKMT_HANDLE fenceHandle = 1;
    uint64_t fenceCpuValue = 0u;
    D3DGPU_VIRTUAL_ADDRESS fenceGpuAddress = castToUint64(&fenceCpuValue);
    auto osContext = static_cast<OsContextWin *>(device->getDefaultEngine().osContext);
    osContext->resetMonitoredFenceParams(fenceHandle, &fenceCpuValue, fenceGpuAddress);

    wddm->waitFromCpu(1u, *osContext, 10000000u);

    EXPECT_EQ(directSubmission->flushMonitorFenceCalled, flushMonitorFenceCallsPerWaitFromCpu);
    EXPECT_TRUE(directSubmission->lastNotifyKmdParamValue);

    static_cast<MockWddmCsr<FamilyType> *>(csr)->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenSecondaryContextWhosePrimaryContextHasGpuHangIndicationWhenWaitFromCpuThenMonitorFenceIsNotFlushedAndKmdWaitIsSkipped) {
    auto directSubmission = setUpDirectSubmissionRecordingNotifyKmd<FamilyType>(*device, csr);
    if (directSubmission == nullptr) {
        GTEST_SKIP();
    }

    auto defaultOsContext = static_cast<OsContextWin *>(device->getDefaultEngine().osContext);
    OsContextWin primaryOsContext(*wddm, 0, 100u, EngineDescriptorHelper::getDefaultDescriptor({defaultOsContext->getEngineType(), EngineUsage::regular}, defaultOsContext->getPreemptionMode()));
    primaryOsContext.setContextGroupCount(8u);
    uint64_t primaryFenceCpuValue = Wddm::gpuHangIndication;
    D3DKMT_HANDLE primaryFenceHandle = 2u;
    D3DGPU_VIRTUAL_ADDRESS primaryFenceGpuAddress = castToUint64(&primaryFenceCpuValue);
    primaryOsContext.resetMonitoredFenceParams(primaryFenceHandle, &primaryFenceCpuValue, primaryFenceGpuAddress);
    defaultOsContext->setPrimaryContext(&primaryOsContext);

    wddm->callBaseWaitFromCpu = true;
    gdi->getWaitFromCpuArg().ObjectCount = 0;

    waitFromCpuOnDefaultEngineMonitoredFence(*device, wddm);

    EXPECT_EQ(0u, directSubmission->flushMonitorFenceCalled);
    EXPECT_EQ(0u, gdi->getWaitFromCpuArg().ObjectCount);

    defaultOsContext->setContextGroupCount(0u);
    static_cast<MockWddmCsr<FamilyType> *>(csr)->directSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenSecondaryContextWhenWaitFromCpuWaitsInKmdThenWaitAlsoCompletesOnGpuHangIndicationOfPrimaryContext) {
    VariableBackup<CapturedWaitFromCpu> capturedWaitBackup(&capturedWaitFromCpu, {});
    gdi->waitForSynchronizationObjectFromCpu = &captureWaitFromCpuMock;
    wddm->callBaseWaitFromCpu = true;

    auto defaultOsContext = static_cast<OsContextWin *>(device->getDefaultEngine().osContext);
    OsContextWin primaryOsContext(*wddm, 0, 100u, EngineDescriptorHelper::getDefaultDescriptor({defaultOsContext->getEngineType(), EngineUsage::regular}, defaultOsContext->getPreemptionMode()));
    primaryOsContext.setContextGroupCount(8u);
    uint64_t primaryFenceCpuValue = 0u;
    D3DKMT_HANDLE primaryFenceHandle = 2u;
    D3DGPU_VIRTUAL_ADDRESS primaryFenceGpuAddress = castToUint64(&primaryFenceCpuValue);
    primaryOsContext.resetMonitoredFenceParams(primaryFenceHandle, &primaryFenceCpuValue, primaryFenceGpuAddress);
    defaultOsContext->setPrimaryContext(&primaryOsContext);

    waitFromCpuOnDefaultEngineMonitoredFence(*device, wddm);

    EXPECT_EQ(2u, capturedWaitFromCpu.objectCount);
    EXPECT_EQ(1u, capturedWaitFromCpu.waitAny);
    EXPECT_EQ((std::vector<D3DKMT_HANDLE>{1u, primaryFenceHandle}), capturedWaitFromCpu.handles);
    EXPECT_EQ((std::vector<uint64_t>{1u, Wddm::gpuHangIndication}), capturedWaitFromCpu.fenceValues);

    defaultOsContext->setContextGroupCount(0u);

    waitFromCpuOnDefaultEngineMonitoredFence(*device, wddm);

    EXPECT_EQ(1u, capturedWaitFromCpu.objectCount);
    EXPECT_EQ(0u, capturedWaitFromCpu.waitAny);
    EXPECT_EQ((std::vector<D3DKMT_HANDLE>{1u}), capturedWaitFromCpu.handles);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenSecondaryContextWhosePrimaryContextHasGpuHangIndicationWhenKmdWaiterWaitsThenGpuHangIsReturned) {
    VariableBackup<DWORD> waitResultBackup(&SysCalls::waitForMultipleObjectsReturnValue, WAIT_OBJECT_0 + 1);

    auto defaultOsContext = static_cast<OsContextWin *>(device->getDefaultEngine().osContext);
    uint64_t secondaryFenceCpuValue = 0u;
    D3DKMT_HANDLE secondaryFenceHandle = 1u;
    D3DGPU_VIRTUAL_ADDRESS secondaryFenceGpuAddress = castToUint64(&secondaryFenceCpuValue);
    defaultOsContext->resetMonitoredFenceParams(secondaryFenceHandle, &secondaryFenceCpuValue, secondaryFenceGpuAddress);

    OsContextWin primaryOsContext(*wddm, 0, 100u, EngineDescriptorHelper::getDefaultDescriptor({defaultOsContext->getEngineType(), EngineUsage::regular}, defaultOsContext->getPreemptionMode()));
    primaryOsContext.setContextGroupCount(8u);
    uint64_t primaryFenceCpuValue = 0u;
    D3DKMT_HANDLE primaryFenceHandle = 2u;
    D3DGPU_VIRTUAL_ADDRESS primaryFenceGpuAddress = castToUint64(&primaryFenceCpuValue);
    primaryOsContext.resetMonitoredFenceParams(primaryFenceHandle, &primaryFenceCpuValue, primaryFenceGpuAddress);
    defaultOsContext->setPrimaryContext(&primaryOsContext);

    auto kmdWaiter = wddm->Wddm::createMonitoredFenceKmdWaiter(*defaultOsContext, 1u);
    ASSERT_NE(nullptr, kmdWaiter);
    EXPECT_EQ(2u, gdi->getWaitFromCpuArg().ObjectCount);
    EXPECT_EQ(1u, gdi->getWaitFromCpuArg().Flags.WaitAny);
    EXPECT_EQ(WaitStatus::notReady, kmdWaiter->wait(500000u));

    primaryFenceCpuValue = Wddm::gpuHangIndication;
    EXPECT_EQ(WaitStatus::gpuHang, kmdWaiter->wait(500000u));

    kmdWaiter.reset();
    defaultOsContext->setContextGroupCount(0u);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionFailsThenFlushReturnsDispatchStatus) {
    using Dispatcher = RenderDispatcher<FamilyType>;
    using MockSubmission = MockWddmDrmDirectSubmissionDispatchCommandBuffer<FamilyType, Dispatcher>;
    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);

    bool renderStreamerFound = false;
    for (auto &engine : device->allEngines) {
        if (engine.osContext->getEngineType() == aub_stream::EngineType::ENGINE_RCS) {
            renderStreamerFound = true;
            break;
        }
    }
    if (!renderStreamerFound) {
        GTEST_SKIP();
    }

    debugManager.flags.EnableDirectSubmission.set(1);

    auto hwInfo = device->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_RCS].engineSupported = true;

    mockCsr->callParentInitDirectSubmission = false;

    bool ret = csr->initDirectSubmission();
    EXPECT_TRUE(ret);
    EXPECT_TRUE(csr->isDirectSubmissionEnabled());
    EXPECT_FALSE(csr->isBlitterDirectSubmissionEnabled());

    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    mockCsr->directSubmission = std::make_unique<MockSubmission>(*device->getDefaultEngine().commandStreamReceiver);
    auto directSubmission = reinterpret_cast<MockSubmission *>(mockCsr->directSubmission.get());
    directSubmission->setDispatchStatus(NEO::SubmissionStatus::outOfMemory);
    auto res = csr->flush(batchBuffer, csr->getResidencyAllocations());
    EXPECT_EQ(NEO::SubmissionStatus::outOfMemory, res);
    EXPECT_GT(directSubmission->dispatchCommandBufferCalled, 0u);

    mockCsr->directSubmission.reset();
    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionEnabledOnRcsWhenFlushingCommandBufferThenExpectDirectSubmissionUsed) {
    using Dispatcher = RenderDispatcher<FamilyType>;
    using MockSubmission =
        MockWddmDirectSubmission<FamilyType, Dispatcher>;

    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);
    bool renderStreamerFound = false;
    for (auto &engine : device->allEngines) {
        if (engine.osContext->getEngineType() == aub_stream::EngineType::ENGINE_RCS) {
            renderStreamerFound = true;
            break;
        }
    }
    if (!renderStreamerFound) {
        GTEST_SKIP();
    }

    debugManager.flags.EnableDirectSubmission.set(1);
    debugManager.flags.DirectSubmissionFlatRingBuffer.set(0);

    auto hwInfo = device->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_RCS].engineSupported = true;

    mockCsr->callParentInitDirectSubmission = false;
    bool ret = csr->initDirectSubmission();
    EXPECT_TRUE(ret);
    EXPECT_TRUE(csr->isDirectSubmissionEnabled());
    EXPECT_FALSE(csr->isBlitterDirectSubmissionEnabled());

    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.endCmdPtr = commandBuffer->getUnderlyingBuffer();

    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto directSubmission = reinterpret_cast<MockSubmission *>(mockCsr->directSubmission.get());
    EXPECT_TRUE(directSubmission->ringStart);
    size_t actualDispatchSize = directSubmission->ringCommandStream.getUsed();
    size_t expectedSize = directSubmission->getSizeSemaphoreSection(false) +
                          Dispatcher::getSizePreemption() +
                          directSubmission->getSizeDispatch(false, false, directSubmission->dispatchMonitorFenceRequired(false));

    if (directSubmission->miMemFenceRequired) {
        expectedSize += directSubmission->getSizeSystemMemoryFenceAddress();
    }
    if (directSubmission->isRelaxedOrderingEnabled()) {
        expectedSize += RelaxedOrderingHelper::getSizeRegistersInit<FamilyType>();
    }
    expectedSize -= directSubmission->getSizeNewResourceHandler();

    EXPECT_EQ(expectedSize, actualDispatchSize);
    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_TEMPLATED_F(WddmCommandStreamMockGdiTest, givenDirectSubmissionEnabledOnBcsWhenFlushingCommandBufferThenExpectDirectSubmissionUsed) {
    using Dispatcher = BlitterDispatcher<FamilyType>;
    using MockSubmission =
        MockWddmDirectSubmission<FamilyType, Dispatcher>;

    auto mockCsr = static_cast<MockWddmCsr<FamilyType> *>(csr);

    debugManager.flags.EnableDirectSubmission.set(1);
    debugManager.flags.DirectSubmissionFlatRingBuffer.set(0);

    auto hwInfo = device->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_BCS].engineSupported = true;

    mockCsr->callParentInitDirectSubmission = false;
    mockCsr->initBlitterDirectSubmission = true;
    bool ret = csr->initDirectSubmission();
    EXPECT_TRUE(ret);
    EXPECT_FALSE(csr->isDirectSubmissionEnabled());
    EXPECT_TRUE(csr->isBlitterDirectSubmissionEnabled());

    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.endCmdPtr = commandBuffer->getUnderlyingBuffer();

    csr->flush(batchBuffer, csr->getResidencyAllocations());
    auto directSubmission = reinterpret_cast<MockSubmission *>(mockCsr->blitterDirectSubmission.get());
    EXPECT_TRUE(directSubmission->ringStart);
    size_t actualDispatchSize = directSubmission->ringCommandStream.getUsed();
    size_t expectedSize = directSubmission->getSizeSemaphoreSection(false) +
                          Dispatcher::getSizePreemption() +
                          directSubmission->getSizeDispatch(false, false, directSubmission->dispatchMonitorFenceRequired(false));

    auto &compilerProductHelper = device->getCompilerProductHelper();
    auto heaplessModeEnabled = compilerProductHelper.isHeaplessModeEnabled(*defaultHwInfo);

    if (directSubmission->miMemFenceRequired && !heaplessModeEnabled) {
        expectedSize += directSubmission->getSizeSystemMemoryFenceAddress();
    }
    if (directSubmission->isRelaxedOrderingEnabled()) {
        expectedSize += RelaxedOrderingHelper::getSizeRegistersInit<FamilyType>();
    }
    expectedSize -= directSubmission->getSizeNewResourceHandler();

    EXPECT_EQ(expectedSize, actualDispatchSize);
    memoryManager->freeGraphicsMemory(commandBuffer);
    mockCsr->blitterDirectSubmission.reset();
}

HWTEST_TEMPLATED_F(WddmCommandStreamTest, givenResidencyLoggingAvailableWhenFlushingCommandBufferThenNotifiesResidencyLogger) {
    if (!NEO::wddmResidencyLoggingAvailable) {
        GTEST_SKIP();
    }

    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    DebugManagerStateRestore restorer;
    debugManager.flags.WddmResidencyLogger.set(1);

    NEO::IoFunctions::mockFopenCalled = 0u;
    NEO::IoFunctions::mockVfptrinfCalled = 0u;
    NEO::IoFunctions::mockFcloseCalled = 0u;

    wddm->createPagingFenceLogger();
    wddm->callBaseMakeResident = true;

    EXPECT_EQ(1u, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(1u, NEO::IoFunctions::mockVfptrinfCalled);
    EXPECT_EQ(0u, NEO::IoFunctions::mockFcloseCalled);

    csr->flush(batchBuffer, csr->getResidencyAllocations());

    EXPECT_EQ(1u, NEO::IoFunctions::mockFopenCalled);
    EXPECT_EQ(6u, NEO::IoFunctions::mockVfptrinfCalled);
    EXPECT_EQ(0u, NEO::IoFunctions::mockFcloseCalled);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

template <typename GfxFamily>
struct MockWddmDirectSubmissionCsr : public WddmCommandStreamReceiver<GfxFamily> {
    using BaseClass = WddmCommandStreamReceiver<GfxFamily>;

    MockWddmDirectSubmissionCsr(ExecutionEnvironment &executionEnvironment, uint32_t rootDeviceIndex, const DeviceBitfield deviceBitfield) : BaseClass(executionEnvironment, rootDeviceIndex, deviceBitfield) {}

    bool isDirectSubmissionEnabled() const override {
        return directSubmissionAvailable;
    }
    bool directSubmissionAvailable = false;
};

struct SemaphoreWaitForResidencyTest : public WddmCommandStreamTest {
    template <typename GfxFamily>
    void setUpT() {
        WddmCommandStreamTest::setUpT<GfxFamily>();
        debugManager.flags.EnableDirectSubmissionController.set(1);

        auto executionEnvironment = device->getExecutionEnvironment();
        mockCsr = new MockWddmDirectSubmissionCsr<GfxFamily>(*executionEnvironment, 0, 1);
        device->resetCommandStreamReceiver(mockCsr);
        mockCsr->getOsContext().ensureContextInitialized();

        buffer = memoryManager->allocateGraphicsMemoryWithProperties({mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, device->getDeviceBitfield()});
        commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize});
        bufferHostMemory = memoryManager->allocateGraphicsMemoryWithProperties({mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::bufferHostMemory, device->getDeviceBitfield()});
    }
    template <typename GfxFamily>
    void tearDownT() {
        memoryManager->freeGraphicsMemory(buffer);
        memoryManager->freeGraphicsMemory(bufferHostMemory);
        memoryManager->freeGraphicsMemory(commandBuffer);
        WddmCommandStreamTest::tearDownT<GfxFamily>();
    }

    template <typename GfxFamily>
    MockWddmDirectSubmissionCsr<GfxFamily> *getCsr() {
        return static_cast<MockWddmDirectSubmissionCsr<GfxFamily> *>(mockCsr);
    }

    DebugManagerStateRestore restorer{};
    GraphicsAllocation *buffer;
    GraphicsAllocation *commandBuffer;
    GraphicsAllocation *bufferHostMemory;
    CommandStreamReceiver *mockCsr;
};

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenCommandBufferToMakeResidentThenSignalFlag) {
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    // command buffer to be resident, requires blocking
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_TRUE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenPagingFenceNotUpdatedThenDontSignalFlag) {
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    auto controller = mockCsr->peekExecutionEnvironment().initializeDirectSubmissionController();
    controller->stopThread();
    VariableBackup<bool> directSubmissionAvailable{&getCsr<FamilyType>()->directSubmissionAvailable, true};

    mockCsr->getResidencyAllocations().push_back(buffer);
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_FALSE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenOsContextOnPeerPhysicalAdapterWhenPagingFenceNotUpdatedThenSignalFlag) {
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    auto controller = mockCsr->peekExecutionEnvironment().initializeDirectSubmissionController();
    controller->stopThread();
    VariableBackup<bool> directSubmissionAvailable{&getCsr<FamilyType>()->directSubmissionAvailable, true};

    volatile uint64_t peerPagingFence = 0u;
    wddm->peerPagingQueues = decltype(wddm->peerPagingQueues)(1);
    wddm->peerPagingQueues[0].fenceAddress = &peerPagingFence;
    static_cast<OsContextWin &>(mockCsr->getOsContext()).setPhysicalAdapterIndex(1u);

    mockCsr->getResidencyAllocations().push_back(buffer);
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_TRUE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);

    static_cast<OsContextWin &>(mockCsr->getOsContext()).setPhysicalAdapterIndex(0u);
    wddm->peerPagingQueues = decltype(wddm->peerPagingQueues){};
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenUllsControllerNotEnabledThenSignalFlag) {
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    mockCsr->getResidencyAllocations().push_back(buffer);
    *wddm->pagingFenceAddress = 0u;
    wddm->currentPagingFenceValue = 100u;
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_TRUE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenBufferAllocationThenSignalFlagForPagingFenceSemWait) {
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    mockCsr->getResidencyAllocations().push_back(buffer);
    *wddm->pagingFenceAddress = 0u;
    wddm->currentPagingFenceValue = 100u;
    auto controller = mockCsr->peekExecutionEnvironment().initializeDirectSubmissionController();
    controller->stopThread();
    VariableBackup<bool> directSubmissionAvailable{&getCsr<FamilyType>()->directSubmissionAvailable, true};

    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_FALSE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);
    EXPECT_EQ(100u, batchBuffer.pagingFenceSemInfo.pagingFenceValue);
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenBufferHostMemoryAllocationThenSignalFlagForPagingFenceSemWait) {
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    mockCsr->getResidencyAllocations().push_back(bufferHostMemory);
    *wddm->pagingFenceAddress = 0u;
    wddm->currentPagingFenceValue = 100u;
    auto controller = mockCsr->peekExecutionEnvironment().initializeDirectSubmissionController();
    controller->stopThread();
    VariableBackup<bool> directSubmissionAvailable{&getCsr<FamilyType>()->directSubmissionAvailable, true};

    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_FALSE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);
    EXPECT_EQ(100u, batchBuffer.pagingFenceSemInfo.pagingFenceValue);
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenAnotherFlushWithSamePagingFenceValueThenDontProgramPagingFenceSemWaitAndDontBlock) {
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    mockCsr->getResidencyAllocations().push_back(bufferHostMemory);
    *wddm->pagingFenceAddress = 0u;
    wddm->currentPagingFenceValue = 100u;
    auto controller = mockCsr->peekExecutionEnvironment().initializeDirectSubmissionController();
    controller->stopThread();
    VariableBackup<bool> directSubmissionAvailable{&getCsr<FamilyType>()->directSubmissionAvailable, true};

    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_FALSE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);
    EXPECT_EQ(100u, batchBuffer.pagingFenceSemInfo.pagingFenceValue);
    EXPECT_TRUE(batchBuffer.pagingFenceSemInfo.requiresProgrammingSemaphore());

    BatchBuffer batchBuffer2 = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer2, mockCsr->getResidencyAllocations());
    EXPECT_FALSE(batchBuffer2.pagingFenceSemInfo.requiresBlockingResidencyHandling);
    EXPECT_EQ(0u, batchBuffer2.pagingFenceSemInfo.pagingFenceValue);
    EXPECT_FALSE(batchBuffer2.pagingFenceSemInfo.requiresProgrammingSemaphore());
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenDebugFlagDisabledThenDontSignalFlag) {
    debugManager.flags.WaitForPagingFenceInController.set(0);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    mockCsr->getResidencyAllocations().push_back(buffer);
    *wddm->pagingFenceAddress = 0u;
    wddm->currentPagingFenceValue = 100u;
    auto controller = mockCsr->peekExecutionEnvironment().initializeDirectSubmissionController();
    controller->stopThread();

    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_TRUE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);
}

HWTEST_TEMPLATED_F(SemaphoreWaitForResidencyTest, givenIllegalAllocationTypeThenDontSignalFlag) {
    debugManager.flags.WaitForPagingFenceInController.set(0);
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());

    auto cmdBuffer = memoryManager->allocateGraphicsMemoryWithProperties({mockCsr->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::commandBuffer, device->getDeviceBitfield()});

    mockCsr->getResidencyAllocations().push_back(cmdBuffer);
    mockCsr->getResidencyAllocations().push_back(buffer);
    *wddm->pagingFenceAddress = 0u;
    wddm->currentPagingFenceValue = 100u;
    auto controller = mockCsr->peekExecutionEnvironment().initializeDirectSubmissionController();
    controller->stopThread();

    mockCsr->flush(batchBuffer, mockCsr->getResidencyAllocations());
    EXPECT_TRUE(batchBuffer.pagingFenceSemInfo.requiresBlockingResidencyHandling);

    memoryManager->freeGraphicsMemory(cmdBuffer);
}

template <typename GfxFamily>
struct WddmCsrWithStopDirectSubmissionTracking : public WddmCommandStreamReceiver<GfxFamily> {
    using WddmCommandStreamReceiver<GfxFamily>::WddmCommandStreamReceiver;

    void stopDirectSubmission(bool blocking, bool needsLock) override {
        stopDirectSubmissionCalled++;
        stopDirectSubmissionBlocking = blocking;
        stopDirectSubmissionNeedsLock = needsLock;
        kmdWaitsQueuedBeforeStop = static_cast<WddmMock *>(this->wddm)->waitExternalSemaphoresFromGpuCalled;
        WddmCommandStreamReceiver<GfxFamily>::stopDirectSubmission(blocking, needsLock);
    }

    uint32_t stopDirectSubmissionCalled = 0;
    bool stopDirectSubmissionBlocking = true;
    bool stopDirectSubmissionNeedsLock = true;
    uint32_t kmdWaitsQueuedBeforeStop = 0;
};

struct WddmCommandStreamExternalSemaphoreTest : public WddmCommandStreamTest {
    template <typename GfxFamily>
    void setUpT() {
        WddmCommandStreamTest::setUpT<GfxFamily>();
        auto trackingCsr = new WddmCsrWithStopDirectSubmissionTracking<GfxFamily>(*device->getExecutionEnvironment(), 0, device->getDeviceBitfield());
        device->resetCommandStreamReceiver(trackingCsr);
        trackingCsr->getOsContext().ensureContextInitialized();
        csr = trackingCsr;
        wddm->callBaseWaitExternalSemaphoresFromGpu = false;
    }

    template <typename GfxFamily>
    void tearDownT() {
        WddmCommandStreamTest::tearDownT<GfxFamily>();
    }

    template <typename GfxFamily>
    WddmCsrWithStopDirectSubmissionTracking<GfxFamily> &getCsr() {
        return static_cast<WddmCsrWithStopDirectSubmissionTracking<GfxFamily> &>(*csr);
    }
};

HWTEST_TEMPLATED_F(WddmCommandStreamExternalSemaphoreTest, givenExternalSemaphoreWaitsWhenSubmittingThemThenDirectSubmissionIsStoppedBeforeAllWaitsAreQueuedInKmdOnCsrOsContext) {
    auto &trackingCsr = getCsr<FamilyType>();

    MockExternalSemaphore semaphore0;
    MockExternalSemaphore semaphore1;
    const ExternalSemaphoreOperation waits[] = {{&semaphore0, 5u}, {&semaphore1, 7u}};
    EXPECT_TRUE(trackingCsr.submitExternalSemaphoreWaits(waits));

    EXPECT_EQ(1u, trackingCsr.stopDirectSubmissionCalled);
    EXPECT_FALSE(trackingCsr.stopDirectSubmissionBlocking);
    EXPECT_FALSE(trackingCsr.stopDirectSubmissionNeedsLock);
    EXPECT_EQ(0u, trackingCsr.kmdWaitsQueuedBeforeStop);

    EXPECT_EQ(1u, wddm->waitExternalSemaphoresFromGpuCalled);
    EXPECT_EQ(&trackingCsr.getOsContext(), wddm->waitExternalSemaphoresFromGpuOsContext);
    ASSERT_EQ(2u, wddm->waitExternalSemaphoresFromGpuWaits.size());
    EXPECT_EQ(&semaphore0, wddm->waitExternalSemaphoresFromGpuWaits[0].semaphore);
    EXPECT_EQ(5u, wddm->waitExternalSemaphoresFromGpuWaits[0].fenceValue);
    EXPECT_EQ(&semaphore1, wddm->waitExternalSemaphoresFromGpuWaits[1].semaphore);
    EXPECT_EQ(7u, wddm->waitExternalSemaphoresFromGpuWaits[1].fenceValue);
}

HWTEST_TEMPLATED_F(WddmCommandStreamExternalSemaphoreTest, givenKmdWaitFailureWhenSubmittingExternalSemaphoreWaitsThenFalseIsReturned) {
    wddm->waitExternalSemaphoresFromGpuReturnValue = false;

    MockExternalSemaphore semaphore;
    const ExternalSemaphoreOperation waits[] = {{&semaphore, 5u}};
    EXPECT_FALSE(csr->submitExternalSemaphoreWaits(waits));
    EXPECT_EQ(1u, wddm->waitExternalSemaphoresFromGpuCalled);
}

HWTEST_TEMPLATED_F(WddmCommandStreamExternalSemaphoreTest, givenNoExternalSemaphoreWaitsWhenSubmittingThemThenTrueIsReturnedAndDirectSubmissionIsNotStoppedAndKmdIsNotCalled) {
    auto &trackingCsr = getCsr<FamilyType>();

    EXPECT_TRUE(trackingCsr.submitExternalSemaphoreWaits({}));
    EXPECT_EQ(0u, trackingCsr.stopDirectSubmissionCalled);
    EXPECT_EQ(0u, wddm->waitExternalSemaphoresFromGpuCalled);
}
