/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_thread.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/unit_test/direct_submission/direct_submission_controller_mock.h"

namespace NEO {
extern unsigned int testCaseMaxTimeInMs;

TEST(DirectSubmissionControllerTestsMt, givenDirectSubmissionControllerWhenNewSubmissionThenDirectSubmissionsAreChecked) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(1);
    executionEnvironment.initializeMemoryManager();
    executionEnvironment.rootDeviceEnvironments[0]->initOsTime();

    DeviceBitfield deviceBitfield(1);
    std::unique_ptr<OsContext> osContext(OsContext::create(nullptr, 0, 0,
                                                           EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular},
                                                                                                        PreemptionMode::ThreadGroup, deviceBitfield)));

    MockCommandStreamReceiver csr1(executionEnvironment, 0, deviceBitfield);
    MockCommandStreamReceiver csr2(executionEnvironment, 0, deviceBitfield);

    csr1.setupContext(*osContext.get());
    csr2.setupContext(*osContext.get());

    DirectSubmissionControllerMock controller;
    controller.timeoutElapsedReturnValue.store(TimeoutElapsedMode::fullyElapsed);

    controller.registerDirectSubmission(&csr1);
    controller.registerDirectSubmission(&csr2);

    controller.startThread();
    controller.waitTillSleep();
    // Nothing to do, we are deep sleeping on condition var
    EXPECT_TRUE(controller.waitOnConditionVar.load());
    EXPECT_FALSE(controller.handlePagingFenceRequestsCalled.load());
    EXPECT_FALSE(controller.sleepCalled.load());
    EXPECT_FALSE(controller.checkNewSubmissionCalled.load());

    // Wake up controller with new submission to csr1 only, work should be done and wait again
    controller.waitOnConditionVar.store(false);
    EXPECT_FALSE(controller.waitOnConditionVar.load());

    csr1.taskCount = 10;
    csr2.taskCount = 20;
    controller.notifyNewSubmission(&csr1);

    controller.waitTillSleep();

    // Work is done, verify results for csr1
    EXPECT_TRUE(controller.waitOnConditionVar.load());
    EXPECT_TRUE(controller.handlePagingFenceRequestsCalled.load());
    EXPECT_TRUE(controller.sleepCalled.load());
    EXPECT_TRUE(controller.checkNewSubmissionCalled.load());
    EXPECT_NE(controller.directSubmissionControllingThread.get(), nullptr);
    EXPECT_TRUE(controller.directSubmissions[&csr1].isStopped.load());
    EXPECT_EQ(10u, controller.directSubmissions[&csr1].taskCount.load());
    EXPECT_EQ(10u, csr1.peekTaskCount());

    // csr2 is unhandled despite task count is not 0, direct submission was not started on csr2
    EXPECT_FALSE(controller.directSubmissions[&csr2].isActive.load());
    EXPECT_TRUE(controller.directSubmissions[&csr2].isStopped.load());
    EXPECT_EQ(0u, controller.directSubmissions[&csr2].taskCount.load());
    EXPECT_EQ(20u, csr2.peekTaskCount());

    // csr2 should be as well handled when direct submission started
    controller.waitOnConditionVar.store(false);
    EXPECT_FALSE(controller.waitOnConditionVar.load());

    controller.notifyNewSubmission(&csr2);
    controller.waitTillSleep();

    EXPECT_TRUE(controller.waitOnConditionVar.load());
    EXPECT_TRUE(controller.handlePagingFenceRequestsCalled.load());
    EXPECT_TRUE(controller.sleepCalled.load());
    EXPECT_TRUE(controller.checkNewSubmissionCalled.load());
    EXPECT_TRUE(controller.directSubmissions[&csr2].isStopped.load());
    EXPECT_EQ(20u, controller.directSubmissions[&csr2].taskCount.load());
    EXPECT_EQ(20u, csr2.peekTaskCount());
    controller.stopThread();
    controller.unregisterDirectSubmission(&csr1);
    controller.unregisterDirectSubmission(&csr2);
}

TEST(DirectSubmissionControllerTestsMt, givenDirectSubmissionControllerWhenShuttingDownThenNoHang) {
    DirectSubmissionControllerMock controller;
    controller.startThread();
    EXPECT_NE(controller.directSubmissionControllingThread.get(), nullptr);
    std::this_thread::yield();
    controller.stopThread();
    EXPECT_EQ(controller.directSubmissionControllingThread.get(), nullptr);
}

TEST(DirectSubmissionControllerTestsMt, givenDirectSubmissionControllerInSleepWhenStopThreadCalledThenThreadExitsPromptly) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(1);
    executionEnvironment.initializeMemoryManager();
    executionEnvironment.rootDeviceEnvironments[0]->initOsTime();

    DeviceBitfield deviceBitfield(1);
    std::unique_ptr<OsContext> osContext(OsContext::create(nullptr, 0, 0,
                                                           EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular},
                                                                                                        PreemptionMode::ThreadGroup, deviceBitfield)));
    MockCommandStreamReceiver csr(executionEnvironment, 0, deviceBitfield);
    csr.setupContext(*osContext.get());

    DirectSubmissionControllerMock controller;
    controller.callBaseSleepMethod = true;
    controller.timeoutElapsedReturnValue.store(TimeoutElapsedMode::fullyElapsed);

    controller.registerDirectSubmission(&csr);
    controller.startThread();
    controller.waitTillSleep();

    csr.taskCount = 1;
    controller.waitOnConditionVar.store(false);
    controller.notifyNewSubmission(&csr);
    controller.waitTillSleep();

    // Thread is now in wait() -> will go through sleep() with timeout using base implementation.
    // Trigger another cycle so it enters sleep() with a real timed wait.
    controller.sleepCalled.store(false);
    controller.waitOnConditionVar.store(false);
    controller.timeout = std::chrono::microseconds(1000 * testCaseMaxTimeInMs);
    controller.notifyNewSubmission(&csr);

    // Give the thread time to enter sleep()
    while (!controller.sleepCalled.load()) {
        std::this_thread::yield();
    }

    auto startTime = std::chrono::high_resolution_clock::now();
    controller.stopThread();
    auto elapsed = std::chrono::high_resolution_clock::now() - startTime;

    // stopThread should complete within the sleep timeout
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), testCaseMaxTimeInMs);
    EXPECT_EQ(controller.directSubmissionControllingThread.get(), nullptr);

    controller.unregisterDirectSubmission(&csr);
}

TEST(DirectSubmissionControllerTestsMt, givenDirectSubmissionControllerWhenEnqueuedWaitForPagingFenceThenRequestHandled) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(1);
    executionEnvironment.initializeMemoryManager();
    executionEnvironment.rootDeviceEnvironments[0]->initOsTime();

    DeviceBitfield deviceBitfield(1);
    MockCommandStreamReceiver csr(executionEnvironment, 0, deviceBitfield);

    DirectSubmissionControllerMock controller;
    controller.sleepCalled.store(false);
    controller.startThread();
    controller.waitTillSleep();

    EXPECT_TRUE(controller.waitOnConditionVar.load());
    EXPECT_FALSE(controller.handlePagingFenceRequestsCalled.load());
    EXPECT_FALSE(controller.sleepCalled.load());
    EXPECT_FALSE(controller.checkNewSubmissionCalled.load());

    // Wake up controller with paging fence, work should be done and wait again
    controller.waitOnConditionVar.store(false);
    EXPECT_FALSE(controller.waitOnConditionVar.load());

    controller.enqueueWaitForPagingFence(&csr, 10u);
    controller.waitTillSleep();

    EXPECT_TRUE(controller.waitOnConditionVar.load());
    EXPECT_TRUE(controller.sleepCalled.load());
    EXPECT_TRUE(controller.handlePagingFenceRequestsCalled.load());
    EXPECT_TRUE(controller.checkNewSubmissionCalled.load());
    EXPECT_EQ(10u, csr.pagingFenceValueToUnblock);
    controller.stopThread();
}

struct CsrOwnershipHoldingThread {
    explicit CsrOwnershipHoldingThread(CommandStreamReceiver &csr)
        : thread([this, &csr]() {
              auto lock = csr.obtainUniqueOwnership();
              this->ownershipTaken = true;
              while (!this->releaseRequested) {
                  std::this_thread::yield();
              }
          }) {
        while (!this->ownershipTaken) {
            std::this_thread::yield();
        }
    }

    ~CsrOwnershipHoldingThread() {
        this->releaseRequested = true;
        this->thread.join();
    }

    std::atomic_bool ownershipTaken = false;
    std::atomic_bool releaseRequested = false;
    std::thread thread;
};

struct IdleMockCommandStreamReceiver : public MockCommandStreamReceiver {
    using MockCommandStreamReceiver::MockCommandStreamReceiver;

    bool isBusy() override {
        if (takeOwnershipFromOtherThreadWhenPolled && !ownershipHolder) {
            ownershipHolder = std::make_unique<CsrOwnershipHoldingThread>(*this);
        }
        return false;
    }

    std::unique_lock<CommandStreamReceiver::MutexType> tryObtainUniqueOwnership() override {
        if (csrToTakeFromOtherThreadOnTryLock != nullptr && !ownershipHolder) {
            ownershipHolder = std::make_unique<CsrOwnershipHoldingThread>(*csrToTakeFromOtherThreadOnTryLock);
        }
        return MockCommandStreamReceiver::tryObtainUniqueOwnership();
    }

    bool takeOwnershipFromOtherThreadWhenPolled = false;
    CommandStreamReceiver *csrToTakeFromOtherThreadOnTryLock = nullptr;
    std::unique_ptr<CsrOwnershipHoldingThread> ownershipHolder;
};

TEST(DirectSubmissionControllerTestsMt, givenCsrOwnedByOtherThreadAfterTagPollWhenCheckingIfDirectSubmissionIsIdleThenNotIdleIsReturnedWithoutWaitingForOwnership) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(1);
    executionEnvironment.initializeMemoryManager();
    executionEnvironment.rootDeviceEnvironments[0]->initOsTime();

    DeviceBitfield deviceBitfield(1);
    std::unique_ptr<OsContext> osContext(OsContext::create(nullptr, 0, 0,
                                                           EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular},
                                                                                                        PreemptionMode::ThreadGroup, deviceBitfield)));
    IdleMockCommandStreamReceiver csr(executionEnvironment, 0, deviceBitfield);
    csr.setupContext(*osContext);
    csr.taskCount.store(10u);
    csr.setLatestFlushedTaskCount(9u);
    csr.takeOwnershipFromOtherThreadWhenPolled = true;

    DirectSubmissionControllerMock controller;
    controller.registerDirectSubmission(&csr);

    auto csrLock = csr.obtainUniqueOwnership();
    const bool isIdle = controller.isDirectSubmissionIdle(&csr, csrLock);
    const bool ownsCsrLock = csrLock.owns_lock();
    csr.ownershipHolder.reset();

    EXPECT_FALSE(isIdle);
    EXPECT_FALSE(ownsCsrLock);

    controller.unregisterDirectSubmission(&csr);
}

TEST(DirectSubmissionControllerTestsMt, givenCsrOwnedByOtherThreadWhileContextGroupIsCheckedWhenCheckingIfDirectSubmissionIsIdleThenNotIdleIsReturnedWithoutWaitingForOwnership) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.prepareRootDeviceEnvironments(1);
    executionEnvironment.initializeMemoryManager();
    executionEnvironment.rootDeviceEnvironments[0]->initOsTime();

    DirectSubmissionControllerMock controller;
    if (!controller.isCsrsContextGroupIdleDetectionEnabled) {
        GTEST_SKIP();
    }

    DeviceBitfield deviceBitfield(1);
    std::unique_ptr<OsContext> primaryContext(OsContext::create(nullptr, 0, 1,
                                                                EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular},
                                                                                                             PreemptionMode::ThreadGroup, deviceBitfield)));
    primaryContext->setContextGroupCount(8);
    std::unique_ptr<OsContext> secondaryContext(OsContext::create(nullptr, 0, 2,
                                                                  EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_CCS, EngineUsage::regular},
                                                                                                               PreemptionMode::ThreadGroup, deviceBitfield)));
    secondaryContext->setPrimaryContext(primaryContext.get());

    IdleMockCommandStreamReceiver mainCsr(executionEnvironment, 0, deviceBitfield);
    IdleMockCommandStreamReceiver peerCsr(executionEnvironment, 0, deviceBitfield);
    mainCsr.setupContext(*primaryContext);
    peerCsr.setupContext(*secondaryContext);
    for (auto csr : {&mainCsr, &peerCsr}) {
        csr->taskCount.store(10u);
        csr->setLatestFlushedTaskCount(10u);
        controller.registerDirectSubmission(csr);
        controller.notifyNewSubmission(csr);
    }
    peerCsr.csrToTakeFromOtherThreadOnTryLock = &mainCsr;

    auto csrLock = mainCsr.obtainUniqueOwnership();
    const bool isIdle = controller.isDirectSubmissionIdle(&mainCsr, csrLock);
    const bool ownsCsrLock = csrLock.owns_lock();
    peerCsr.ownershipHolder.reset();

    EXPECT_FALSE(isIdle);
    EXPECT_FALSE(ownsCsrLock);

    controller.unregisterDirectSubmission(&peerCsr);
    controller.unregisterDirectSubmission(&mainCsr);
}

} // namespace NEO
