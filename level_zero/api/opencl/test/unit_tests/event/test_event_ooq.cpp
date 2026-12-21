/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/api/opencl/test/common/fixtures/white_box_event.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"

#include "CL/cl.h"

#include <memory>

namespace NEO {
namespace LEO {
namespace ult {

struct EventOoqFixture : public OclFixture {
    void setUp() {
        OclFixture::setUp();
        clDeviceId = platform->getDevices()[0].get();
        cl_int errcode = CL_SUCCESS;
        clContext = clCreateContext(nullptr, 1, &clDeviceId, nullptr, nullptr, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        ASSERT_NE(nullptr, clContext);
    }

    void tearDown() {
        clReleaseContext(clContext);
        OclFixture::tearDown();
    }

    cl_command_queue createQueue(cl_command_queue_properties properties) {
        cl_int errcode = CL_SUCCESS;
        cl_queue_properties props[] = {CL_QUEUE_PROPERTIES, properties, 0};
        auto queue = clCreateCommandQueueWithProperties(clContext, clDeviceId, props, &errcode);
        EXPECT_EQ(CL_SUCCESS, errcode);
        return queue;
    }

    cl_device_id clDeviceId = nullptr;
    cl_context clContext = nullptr;
};

using EventOoqTests = Test<EventOoqFixture>;

TEST_F(EventOoqTests, givenOutOfOrderQueueWhenCreatingCommandEventThenEventIsRegularNotCounterBased) {
    auto queue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    ASSERT_NE(nullptr, queue);
    auto leoQueue = castToObject<CommandQueue>(queue);

    auto event = new WhiteBoxEvent(CL_COMMAND_MARKER, leoQueue);
    EXPECT_FALSE(L0::Event::fromHandle(event->getL0Handle())->isCounterBased());

    clReleaseEvent(event);
    clReleaseCommandQueue(queue);
}

TEST_F(EventOoqTests, givenEventCreatedForSubmissionOnOutOfOrderQueueWhenDroppedBeforeSubmissionThenItsPooledEventIsReusedByTheNextEvent) {
    auto queue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    ASSERT_NE(nullptr, queue);
    auto leoQueue = castToObject<CommandQueue>(queue);

    cl_event event = nullptr;
    std::unique_ptr<Event> droppedEvent;
    ASSERT_EQ(CL_SUCCESS, Event::createIfRequested(&event, CL_COMMAND_MARKER, leoQueue, droppedEvent));
    ASSERT_NE(nullptr, droppedEvent);
    const auto droppedHandle = droppedEvent->getL0Handle();
    droppedEvent.reset();

    auto nextEvent = Event::create(CL_COMMAND_MARKER, leoQueue);
    ASSERT_NE(nullptr, nextEvent);
    EXPECT_EQ(droppedHandle, nextEvent->getL0Handle());

    nextEvent.reset();
    clReleaseCommandQueue(queue);
}

TEST_F(EventOoqTests, givenInOrderQueueWhenCreatingCommandEventThenEventIsCounterBased) {
    auto queue = createQueue(0);
    ASSERT_NE(nullptr, queue);
    auto leoQueue = castToObject<CommandQueue>(queue);

    auto event = new WhiteBoxEvent(CL_COMMAND_MARKER, leoQueue);
    EXPECT_TRUE(L0::Event::fromHandle(event->getL0Handle())->isCounterBased());

    clReleaseEvent(event);
    clReleaseCommandQueue(queue);
}

TEST_F(EventOoqTests, givenOutOfOrderProfilingQueueWhenCreatingCommandEventThenEventIsRegularTimestamp) {
    auto queue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE | CL_QUEUE_PROFILING_ENABLE);
    ASSERT_NE(nullptr, queue);
    auto leoQueue = castToObject<CommandQueue>(queue);

    auto event = new WhiteBoxEvent(CL_COMMAND_MARKER, leoQueue);
    auto l0Event = L0::Event::fromHandle(event->getL0Handle());
    EXPECT_FALSE(l0Event->isCounterBased());
    EXPECT_TRUE(l0Event->isEventTimestampFlagSet());

    clReleaseEvent(event);
    clReleaseCommandQueue(queue);
}

TEST_F(EventOoqTests, givenUserEventThenEventIsRegularNotCounterBased) {
    auto leoContext = castToObject<Context>(clContext);

    auto event = new WhiteBoxEvent(leoContext);
    EXPECT_FALSE(L0::Event::fromHandle(event->getL0Handle())->isCounterBased());

    clReleaseEvent(event);
}

TEST_F(EventOoqTests, givenDeferCacheFlushKeyWhenCreatingCommandEventThenCacheFlushIsDeferredToHostSyncOnlyForOutOfOrderQueueWithKeyEnabled) {
    struct Case {
        cl_command_queue_properties queueProperties;
        int32_t keyValue;
        int32_t allowDcFlush;
        bool expectedDeferred;
    };
    const Case cases[] = {
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, -1, 1, true},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 0, 1, false},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 1, true},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 0, false},
        {0, 1, 1, false},
    };

    DebugManagerStateRestore restorer;
    for (const auto &testCase : cases) {
        debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.set(testCase.keyValue);
        debugManager.flags.AllowDcFlush.set(testCase.allowDcFlush);
        auto queue = createQueue(testCase.queueProperties);
        ASSERT_NE(nullptr, queue);

        auto event = Event::create(CL_COMMAND_MARKER, castToObject<CommandQueue>(queue));
        ASSERT_NE(nullptr, event);
        EXPECT_EQ(testCase.expectedDeferred, event->getL0Object()->isCacheFlushDeferredToHostSync());

        event.reset();
        clReleaseCommandQueue(queue);
    }
}

TEST_F(EventOoqTests, givenDeferCacheFlushKeyWhenStoringDependenciesThenTagUpdateFlushBeforeNextSubmissionIsRequestedOnlyForPendingDependencyFromOutsideOfQueueWithKeyEnabled) {
    enum class Dependency {
        pendingUserEvent,
        completedUserEvent,
        pendingEventOfOtherQueue,
        signaledEventOfOtherQueue,
        pendingEventOfSameQueue
    };
    struct Case {
        cl_command_queue_properties queueProperties;
        int32_t keyValue;
        int32_t allowDcFlush;
        Dependency dependency;
        bool expectedFlush;
    };
    const Case cases[] = {
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 1, Dependency::pendingUserEvent, true},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 1, Dependency::completedUserEvent, false},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 1, Dependency::pendingEventOfOtherQueue, true},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 1, Dependency::signaledEventOfOtherQueue, false},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 1, Dependency::pendingEventOfSameQueue, false},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, -1, 1, Dependency::pendingUserEvent, true},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 0, 1, Dependency::pendingUserEvent, false},
        {CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 1, 0, Dependency::pendingUserEvent, false},
        {0, 1, 1, Dependency::pendingUserEvent, true},
        {0, 1, 1, Dependency::pendingEventOfSameQueue, false},
    };

    DebugManagerStateRestore restorer;
    auto leoContext = castToObject<Context>(clContext);
    auto otherQueue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    ASSERT_NE(nullptr, otherQueue);
    for (const auto &testCase : cases) {
        debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.set(testCase.keyValue);
        debugManager.flags.AllowDcFlush.set(testCase.allowDcFlush);
        auto queue = createQueue(testCase.queueProperties);
        ASSERT_NE(nullptr, queue);
        auto leoQueue = castToObject<CommandQueue>(queue);

        Event *dependency = nullptr;
        switch (testCase.dependency) {
        case Dependency::pendingUserEvent:
        case Dependency::completedUserEvent:
            dependency = new WhiteBoxEvent(leoContext);
            break;
        case Dependency::pendingEventOfOtherQueue:
        case Dependency::signaledEventOfOtherQueue:
            dependency = new WhiteBoxEvent(CL_COMMAND_MARKER, castToObject<CommandQueue>(otherQueue));
            break;
        case Dependency::pendingEventOfSameQueue:
            dependency = new WhiteBoxEvent(CL_COMMAND_MARKER, leoQueue);
            break;
        }
        if (testCase.dependency == Dependency::completedUserEvent) {
            EXPECT_EQ(CL_SUCCESS, clSetUserEventStatus(dependency, CL_COMPLETE));
        }
        if (testCase.dependency == Dependency::signaledEventOfOtherQueue) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, L0::Event::fromHandle(dependency->getL0Handle())->hostSignal(false));
        }

        auto l0CmdList = L0::ult::WhiteBox<L0::CommandList>::whiteboxCast(leoQueue->getL0Object());
        cl_event dependencyHandle = dependency;
        leoQueue->storeDependencies(1, &dependencyHandle);
        EXPECT_EQ(testCase.expectedFlush, l0CmdList->flushTagUpdateBeforeNextSubmission);

        l0CmdList->setFlushTagUpdateBeforeNextSubmission(false);
        leoQueue->releaseDependenciesUpTo(leoQueue->getDependenciesEnd());
        clReleaseEvent(dependency);
        clReleaseCommandQueue(queue);
    }
    clReleaseCommandQueue(otherQueue);
}

TEST_F(EventOoqTests, givenDeferCacheFlushKeyAndDeferredImmediateCmdListInitializationWhenStoringDependenciesThenImmediateResourcesAreInitializedOnlyForSubmittedDeferredDependency) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.set(1);
    debugManager.flags.AllowDcFlush.set(1);
    debugManager.flags.DeferCmdQGpgpuInitialization.set(1);
    debugManager.flags.DeferCmdQBcsInitialization.set(1);
    castToObject<ClDevice>(clDeviceId)->getL0Object()->setFirstImmCmdlistCreated();
    auto queue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    ASSERT_NE(nullptr, queue);
    auto leoQueue = castToObject<CommandQueue>(queue);
    auto l0CmdList = L0::ult::WhiteBox<L0::CommandList>::whiteboxCast(leoQueue->getL0Object());
    ASSERT_EQ(nullptr, l0CmdList->cmdQImmediate);

    cl_int errcode = CL_SUCCESS;
    cl_event userEvent = clCreateUserEvent(clContext, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    leoQueue->storeDependencies(1, &userEvent);
    EXPECT_EQ(nullptr, l0CmdList->cmdQImmediate);

    auto otherQueue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    ASSERT_NE(nullptr, otherQueue);
    cl_event deferredEvent = new WhiteBoxEvent(CL_COMMAND_MARKER, castToObject<CommandQueue>(otherQueue));
    auto l0Event = L0::Event::fromHandle(castToObject<Event>(deferredEvent)->getL0Handle());
    EXPECT_TRUE(l0Event->isCacheFlushDeferredToHostSync());
    l0Event->setCsrForCacheFlush(neoDevice->getInternalEngine().commandStreamReceiver);
    cl_event deferredDependencies[] = {deferredEvent, deferredEvent};
    leoQueue->storeDependencies(2, deferredDependencies);
    EXPECT_NE(nullptr, l0CmdList->cmdQImmediate);

    l0CmdList->setFlushTagUpdateBeforeNextSubmission(false);
    EXPECT_EQ(CL_SUCCESS, clSetUserEventStatus(userEvent, CL_COMPLETE));
    l0Event->setCsrForCacheFlush(nullptr);
    leoQueue->releaseDependenciesUpTo(leoQueue->getDependenciesEnd());
    clReleaseEvent(userEvent);
    clReleaseEvent(deferredEvent);
    clReleaseCommandQueue(otherQueue);
    clReleaseCommandQueue(queue);
}

TEST_F(EventOoqTests, givenDeferCacheFlushKeyAndTwoPendingUserEventDependenciesWhenStoringDependenciesThenTagUpdateFlushBeforeNextSubmissionIsRequested) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.set(1);
    debugManager.flags.AllowDcFlush.set(1);
    auto queue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    ASSERT_NE(nullptr, queue);
    auto leoQueue = castToObject<CommandQueue>(queue);
    auto leoContext = castToObject<Context>(clContext);

    cl_event dependencies[] = {new WhiteBoxEvent(leoContext), new WhiteBoxEvent(leoContext)};
    leoQueue->storeDependencies(2, dependencies);
    auto l0CmdList = L0::ult::WhiteBox<L0::CommandList>::whiteboxCast(leoQueue->getL0Object());
    EXPECT_TRUE(l0CmdList->flushTagUpdateBeforeNextSubmission);

    l0CmdList->setFlushTagUpdateBeforeNextSubmission(false);
    leoQueue->releaseDependenciesUpTo(leoQueue->getDependenciesEnd());
    clReleaseEvent(dependencies[0]);
    clReleaseEvent(dependencies[1]);
    clReleaseCommandQueue(queue);
}

HWTEST_F(EventOoqTests, givenDeferCacheFlushKeyAndDeferredDependencyFromAnotherCsrWhenStoringDependenciesThenCacheFlushOfSignalingCsrIsSubmitted) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.set(1);
    debugManager.flags.AllowDcFlush.set(1);
    auto queue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    auto otherQueue = createQueue(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE);
    ASSERT_NE(nullptr, queue);
    ASSERT_NE(nullptr, otherQueue);
    auto leoQueue = castToObject<CommandQueue>(queue);
    auto queueCsr = leoQueue->getL0Object()->getCsr(false);
    auto signalingCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(neoDevice->getInternalEngine().commandStreamReceiver);
    ASSERT_NE(queueCsr, signalingCsr);
    constexpr TaskCountType signalTaskCount = 5;

    for (NEO::CommandStreamReceiver *csrForCacheFlush : {static_cast<NEO::CommandStreamReceiver *>(signalingCsr), queueCsr}) {
        auto dependency = new WhiteBoxEvent(CL_COMMAND_MARKER, castToObject<CommandQueue>(otherQueue));
        auto l0Event = L0::Event::fromHandle(dependency->getL0Handle());
        ASSERT_TRUE(l0Event->isCacheFlushDeferredToHostSync());
        l0Event->setCsrForCacheFlush(csrForCacheFlush);
        l0Event->setCleanupTaskCount(csrForCacheFlush, signalTaskCount);

        const auto taskCount = signalingCsr->peekTaskCount();
        signalingCsr->taskCount = signalTaskCount;
        signalingCsr->latestFlushedTaskCount = 0;
        signalingCsr->callFlushTagUpdate = false;
        signalingCsr->flushTagUpdateCalled = false;

        cl_event dependencyHandle = dependency;
        leoQueue->storeDependencies(1, &dependencyHandle);
        EXPECT_EQ(csrForCacheFlush == signalingCsr, signalingCsr->flushTagUpdateCalled);

        signalingCsr->taskCount = taskCount;
        L0::ult::WhiteBox<L0::CommandList>::whiteboxCast(leoQueue->getL0Object())->setFlushTagUpdateBeforeNextSubmission(false);
        leoQueue->releaseDependenciesUpTo(leoQueue->getDependenciesEnd());
        clReleaseEvent(dependency);
    }
    clReleaseCommandQueue(otherQueue);
    clReleaseCommandQueue(queue);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
