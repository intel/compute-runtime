/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_stream/tag_allocation_layout.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/os_interface/linux/drm_command_stream.h"
#include "shared/source/os_interface/linux/drm_memory_manager.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/batch_buffer_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/mocks/linux/mock_drm_allocation.h"
#include "shared/test/common/mocks/linux/mock_drm_memory_manager.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/os_interface/linux/drm_buffer_object_fixture.h"
#include "shared/test/common/os_interface/linux/drm_command_stream_fixture.h"
#include "shared/test/common/test_macros/hw_test.h"

using namespace NEO;

using DrmCommandStreamMMTest = ::testing::Test;

struct DrmCommandStreamMemExecTest : public DrmCommandStreamEnhancedTemplate<DrmMockCustom> {
    void SetUp() override {
        DrmCommandStreamEnhancedTemplate::SetUp();
    }
    void TearDown() override {
        DrmCommandStreamEnhancedTemplate::TearDown();
    }
};

HWTEST_F(DrmCommandStreamMMTest, GivenForcePinThenMemoryManagerCreatesPinBb) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.EnableForcePin.set(true);
    debugManager.flags.EnableL3FlushAfterPostSync.set(0);

    MockExecutionEnvironment executionEnvironment;
    auto drm = DrmMockCustom::create(*executionEnvironment.rootDeviceEnvironments[0]).release();

    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    DrmCommandStreamReceiver<FamilyType> csr(executionEnvironment, 0, 1);

    auto memoryManager = new TestedDrmMemoryManager(false, true, false, executionEnvironment);
    executionEnvironment.memoryManager.reset(memoryManager);
    EXPECT_NE(nullptr, memoryManager->pinBBs[0]);
}

HWTEST_F(DrmCommandStreamMMTest, givenForcePinDisabledWhenMemoryManagerIsCreatedThenPinBBIsCreated) {
    DebugManagerStateRestore dbgRestorer;
    debugManager.flags.EnableForcePin.set(false);
    debugManager.flags.EnableL3FlushAfterPostSync.set(0);

    MockExecutionEnvironment executionEnvironment;
    auto drm = DrmMockCustom::create(*executionEnvironment.rootDeviceEnvironments[0]).release();
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());

    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();

    DrmCommandStreamReceiver<FamilyType> csr(executionEnvironment, 0, 1);
    auto memoryManager = new TestedDrmMemoryManager(false, true, false, executionEnvironment);

    executionEnvironment.memoryManager.reset(memoryManager);
    EXPECT_NE(nullptr, memoryManager->pinBBs[0]);
}

HWTEST_F(DrmCommandStreamMMTest, givenExecutionEnvironmentWithMoreThanOneRootDeviceEnvWhenCreatingDrmMemoryManagerThenCreateAsManyPinBBs) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(2);

    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < executionEnvironment.rootDeviceEnvironments.size(); rootDeviceIndex++) {
        executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
        executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->initGmm();
        auto drm = DrmMockCustom::create(*executionEnvironment.rootDeviceEnvironments[0]).release();
        executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
        executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    }

    auto memoryManager = new TestedDrmMemoryManager(false, true, false, executionEnvironment);

    executionEnvironment.memoryManager.reset(memoryManager);
    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < executionEnvironment.rootDeviceEnvironments.size(); rootDeviceIndex++) {
        EXPECT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
    }
}

HWTEST_TEMPLATED_F(DrmCommandStreamMemExecTest, GivenDrmSupportsVmBindAndCompletionFenceWhenCallingCsrExecThenTagAllocationIsPassed) {
    mock->completionFenceSupported = true;
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    auto *testCsr = static_cast<TestedDrmCommandStreamReceiver<FamilyType> *>(csr);
    *const_cast<bool *>(&testCsr->vmBindAvailable) = true;

    TestedBufferObject bo(rootDeviceIndex, mock, 128);
    MockDrmAllocation cmdBuffer(rootDeviceIndex, AllocationType::commandBuffer, MemoryPool::system4KBPages);
    cmdBuffer.bufferObjects[0] = &bo;
    uint8_t buff[128];

    LinearStream cs(&cmdBuffer, buff, 128);
    CommandStreamReceiverHw<FamilyType>::addBatchBufferEnd(cs, nullptr);
    EncodeNoop<FamilyType>::alignToCacheLine(cs);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    auto allocation = mm->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    csr->makeResident(cmdBuffer);
    csr->makeResident(*allocation);
    csr->makeResident(*csr->getTagAllocation());

    uint64_t expectedCompletionGpuAddress = csr->getTagAllocation()->getGpuAddress() + TagAllocationLayout::completionFenceOffset;
    testCsr->latestSentTaskCount = 2;

    int ret = testCsr->exec(batchBuffer, 1, 2, 0);
    EXPECT_EQ(0, ret);

    EXPECT_EQ(expectedCompletionGpuAddress, bo.receivedCompletionGpuAddress);
    EXPECT_EQ(testCsr->latestSentTaskCount, bo.receivedCompletionValue);

    mm->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmCommandStreamMemExecTest, GivenDrmSupportsVmBindAndNotCompletionFenceWhenCallingCsrExecThenTagAllocationIsNotPassed) {
    mock->completionFenceSupported = false;
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    TestedBufferObject bo(rootDeviceIndex, mock, 128);
    MockDrmAllocation cmdBuffer(rootDeviceIndex, AllocationType::commandBuffer, MemoryPool::system4KBPages);
    cmdBuffer.bufferObjects[0] = &bo;
    uint8_t buff[128];

    LinearStream cs(&cmdBuffer, buff, 128);
    CommandStreamReceiverHw<FamilyType>::addBatchBufferEnd(cs, nullptr);
    EncodeNoop<FamilyType>::alignToCacheLine(cs);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    auto allocation = mm->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    csr->makeResident(cmdBuffer);
    csr->makeResident(*allocation);
    csr->makeResident(*csr->getTagAllocation());

    constexpr uint64_t expectedCompletionGpuAddress = 0;
    constexpr uint32_t expectedCompletionValue = 0;
    auto *testCsr = static_cast<TestedDrmCommandStreamReceiver<FamilyType> *>(csr);
    testCsr->latestSentTaskCount = 2;

    int ret = testCsr->exec(batchBuffer, 1, 2, 0);
    EXPECT_EQ(0, ret);

    EXPECT_EQ(expectedCompletionGpuAddress, bo.receivedCompletionGpuAddress);
    EXPECT_EQ(expectedCompletionValue, bo.receivedCompletionValue);

    mm->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmCommandStreamMemExecTest, GivenDrmSupportsCompletionFenceAndNotVmBindWhenCallingCsrExecThenTagAllocationIsNotPassed) {
    mock->completionFenceSupported = true;
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;

    TestedBufferObject bo(rootDeviceIndex, mock, 128);
    MockDrmAllocation cmdBuffer(rootDeviceIndex, AllocationType::commandBuffer, MemoryPool::system4KBPages);
    cmdBuffer.bufferObjects[0] = &bo;
    uint8_t buff[128];

    LinearStream cs(&cmdBuffer, buff, 128);
    CommandStreamReceiverHw<FamilyType>::addBatchBufferEnd(cs, nullptr);
    EncodeNoop<FamilyType>::alignToCacheLine(cs);

    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    auto allocation = mm->allocateGraphicsMemoryWithProperties(MockAllocationProperties{csr->getRootDeviceIndex(), MemoryConstants::pageSize});
    csr->makeResident(cmdBuffer);
    csr->makeResident(*allocation);
    csr->makeResident(*csr->getTagAllocation());

    constexpr uint64_t expectedCompletionGpuAddress = 0;
    constexpr uint32_t expectedCompletionValue = 0;
    auto *testCsr = static_cast<TestedDrmCommandStreamReceiver<FamilyType> *>(csr);
    testCsr->latestSentTaskCount = 2;

    int ret = testCsr->exec(batchBuffer, 1, 2, 0);
    EXPECT_EQ(0, ret);

    EXPECT_EQ(expectedCompletionGpuAddress, bo.receivedCompletionGpuAddress);
    EXPECT_EQ(expectedCompletionValue, bo.receivedCompletionValue);

    mm->freeGraphicsMemory(allocation);
}

class FailingExecBufferObject : public TestedBufferObject {
  public:
    FailingExecBufferObject(DrmMockCustom *drm) : TestedBufferObject(0u, drm, 128), drm(drm) {}

    int exec(uint32_t used, size_t startOffset, unsigned int flags, bool requiresCoherency, OsContext *osContext, uint32_t vmHandleId, uint32_t drmContextId,
             BufferObject *const residency[], size_t residencyCount, ExecObject *execObjectsStorage, uint64_t completionGpuAddress, TaskCountType completionValue) override {
        if (this->execCalled + 1 == failingExecCall) {
            drm->ioctlRes = -1;
            drm->errnoValue = ENOMEM;
        }
        auto ret = TestedBufferObject::exec(used, startOffset, flags, requiresCoherency, osContext, vmHandleId, drmContextId, residency, residencyCount, execObjectsStorage, completionGpuAddress, completionValue);
        drm->ioctlRes = 0;
        drm->errnoValue = 0;
        return ret;
    }

    DrmMockCustom *drm;
    uint32_t failingExecCall = 0;
};

template <typename FamilyType>
struct DrmCsrWithKmdSubmissions {
    DrmCsrWithKmdSubmissions(ExecutionEnvironment &executionEnvironment, Device &device, DrmMockCustom *drm, DeviceBitfield deviceBitfield)
        : bo(drm), cmdBuffer(0u, AllocationType::commandBuffer, MemoryPool::system4KBPages), cs(&cmdBuffer, buff, sizeof(buff)) {
        auto engineDescriptor = EngineDescriptorHelper::getDefaultDescriptor({device.getDefaultEngine().osContext->getEngineType(), EngineUsage::regular}, PreemptionMode::Disabled, deviceBitfield);
        osContext = std::make_unique<OsContextLinux>(*drm, 0u, 0u, engineDescriptor);
        osContext->ensureContextInitialized();
        csr = std::make_unique<TestedDrmCommandStreamReceiver<FamilyType>>(executionEnvironment, 0u, deviceBitfield);
        csr->setupContext(*osContext);
        csr->initializeTagAllocation();
        cmdBuffer.bufferObjects[0] = &bo;
        CommandStreamReceiverHw<FamilyType>::addBatchBufferEnd(cs, nullptr);
        EncodeNoop<FamilyType>::alignToCacheLine(cs);
    }

    SubmissionStatus flush(TaskCountType sentTaskCount) {
        csr->latestSentTaskCount = sentTaskCount;
        BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
        return csr->flush(batchBuffer, csr->getResidencyAllocations());
    }

    uint64_t completionAddress(uint32_t contextIndex) const {
        return csr->getCompletionAddress() + contextIndex * csr->immWritePostSyncWriteOffset;
    }

    FailingExecBufferObject bo;
    MockDrmAllocation cmdBuffer;
    uint8_t buff[128];
    LinearStream cs;
    std::unique_ptr<OsContextLinux> osContext;
    std::unique_ptr<TestedDrmCommandStreamReceiver<FamilyType>> csr;
};

struct DrmCommandStreamCompletionFenceOnDestroyTest : public DrmCommandStreamMemExecTest {
    template <typename FamilyType>
    void setUpT() {
        DrmCommandStreamMemExecTest::setUpT<FamilyType>();
        mock->completionFenceSupported = true;
        mock->isVmBindAvailableCall.callParent = false;
        mock->isVmBindAvailableCall.returnValue = true;
    }
};

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenSuccessfulAndFailedSubmissionWhenCsrIsDestroyedThenItWaitsOnCompletionFenceOfSuccessfulExec) {
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    ASSERT_TRUE(testCsr.csr->vmBindAvailable);
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));
    testCsr.bo.failingExecCall = 2;
    EXPECT_NE(SubmissionStatus::success, testCsr.flush(3));

    const auto expectedAddress = testCsr.completionAddress(0);
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(1u, mock->waitUserFenceCall.called);
    EXPECT_EQ(expectedAddress, mock->waitUserFenceCall.address);
    EXPECT_EQ(2u, mock->waitUserFenceCall.value);
    EXPECT_EQ(-1, mock->waitUserFenceCall.timeout);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenDebuggingEnabledWhenCsrIsDestroyedAfterSubmissionThenItWaitsOnCompletionFenceWithBoundedTimeout) {
    executionEnvironment->setDebuggingMode(DebuggingMode::online);
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(1u, mock->waitUserFenceCall.called);
    EXPECT_EQ(TestedDrmCommandStreamReceiver<FamilyType>::completionFenceDestroyWaitTimeoutNs, mock->waitUserFenceCall.timeout);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenHangDetectedWhenCsrIsDestroyedAfterSubmissionThenItWaitsOnCompletionFenceWithMinimalTimeout) {
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));
    testCsr.osContext->setHangDetected();
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(1u, mock->waitUserFenceCall.called);
    EXPECT_EQ(1, mock->waitUserFenceCall.timeout);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenDebuggingEnabledAndHangDetectedWhenCsrIsDestroyedAfterSubmissionThenItWaitsOnCompletionFenceWithMinimalTimeout) {
    executionEnvironment->setDebuggingMode(DebuggingMode::online);
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));
    testCsr.osContext->setHangDetected();
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(1u, mock->waitUserFenceCall.called);
    EXPECT_EQ(1, mock->waitUserFenceCall.timeout);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenSignaledCompletionFenceWhenCsrIsDestroyedAfterSubmissionThenItDoesNotWaitOnCompletionFence) {
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));
    *reinterpret_cast<volatile TagAddressType *>(testCsr.completionAddress(0)) = 2;
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(0u, mock->waitUserFenceCall.called);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenNoSubmissionWhenCsrIsDestroyedThenItDoesNotWaitOnCompletionFence) {
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    testCsr.csr->latestSentTaskCount = 2;
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(0u, mock->waitUserFenceCall.called);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenCompletionFenceNotSupportedWhenCsrIsDestroyedAfterSubmissionThenItDoesNotWaitOnCompletionFence) {
    mock->completionFenceSupported = false;
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(0u, mock->waitUserFenceCall.called);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenDirectSubmissionCompletionFenceWhenCsrIsDestroyedAfterKmdSubmissionThenItDoesNotWaitOnCompletionFence) {
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b1);
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));
    TaskCountType directSubmissionCompletionValue = 5;
    testCsr.csr->completionFenceValuePointer = &directSubmissionCompletionValue;
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(0u, mock->waitUserFenceCall.called);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenSubmissionForcedToSecondTileWhenCsrIsDestroyedThenItWaitsOnlyOnSecondTileCompletionFence) {
    debugManager.flags.ForceExecutionTile.set(1);
    debugManager.flags.EnableWalkerPartition.set(0);
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b11);
    ASSERT_EQ(2u, testCsr.osContext->getDrmContextIds().size());
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));

    const auto expectedAddress = testCsr.completionAddress(1);
    const auto expectedContextId = testCsr.osContext->getDrmContextIds()[1];
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(1u, mock->waitUserFenceCall.called);
    EXPECT_EQ(expectedAddress, mock->waitUserFenceCall.address);
    EXPECT_EQ(expectedContextId, mock->waitUserFenceCall.ctxId);
    EXPECT_EQ(2u, mock->waitUserFenceCall.value);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenSubmissionFailedOnSecondTileWhenCsrIsDestroyedThenItWaitsOnFirstTileCompletionFence) {
    debugManager.flags.EnableImplicitScaling.set(1);
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b11);
    ASSERT_EQ(2u, testCsr.osContext->getDrmContextIds().size());
    testCsr.bo.failingExecCall = 2;
    EXPECT_NE(SubmissionStatus::success, testCsr.flush(2));

    const auto expectedAddress = testCsr.completionAddress(0);
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(1u, mock->waitUserFenceCall.called);
    EXPECT_EQ(expectedAddress, mock->waitUserFenceCall.address);
    EXPECT_EQ(2u, mock->waitUserFenceCall.value);
}

HWTEST_TEMPLATED_F(DrmCommandStreamCompletionFenceOnDestroyTest, GivenStaticPartitioningDisabledWhenCsrIsDestroyedAfterSubmissionOnBothTilesThenItWaitsOnBothCompletionFences) {
    debugManager.flags.EnableImplicitScaling.set(1);
    debugManager.flags.EnableStaticPartitioning.set(0);
    DrmCsrWithKmdSubmissions<FamilyType> testCsr(*executionEnvironment, *device, mock, 0b11);
    ASSERT_EQ(2u, testCsr.osContext->getDrmContextIds().size());
    EXPECT_EQ(1u, testCsr.csr->getActivePartitions());
    EXPECT_EQ(SubmissionStatus::success, testCsr.flush(2));

    const auto expectedLastAddress = testCsr.completionAddress(1);
    mock->waitUserFenceCall.called = 0u;

    testCsr.csr.reset();

    EXPECT_EQ(2u, mock->waitUserFenceCall.called);
    EXPECT_EQ(expectedLastAddress, mock->waitUserFenceCall.address);
}
