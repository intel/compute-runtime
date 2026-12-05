/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"

#include "CL/cl.h"

namespace NEO {
namespace LEO {
namespace ult {

struct CommandQueueDependenciesTest : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();

        auto &clDevices = platform->getDevices();
        ASSERT_FALSE(clDevices.empty());
        clDevice = clDevices[0].get();

        cl_int errcode = CL_SUCCESS;
        cl_device_id clDeviceId = clDevice;
        clContext = clCreateContext(nullptr, 1, &clDeviceId, nullptr, nullptr, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        ASSERT_NE(nullptr, clContext);

        context = castToObject<Context>(clContext);
        ASSERT_NE(nullptr, context);
    }

    void TearDown() override {
        clReleaseContext(clContext);
        Test<OclFixture>::TearDown();
    }

    CommandQueue *createCommandQueue() {
        return new CommandQueue(context, clDevice, nullptr, mockCmdList.toHandle());
    }

    cl_event createUserEvent() {
        cl_int errcode = CL_SUCCESS;
        auto event = clCreateUserEvent(clContext, &errcode);
        EXPECT_EQ(CL_SUCCESS, errcode);
        EXPECT_NE(nullptr, event);
        return event;
    }

    ClDevice *clDevice = nullptr;
    cl_context clContext = nullptr;
    Context *context = nullptr;
    L0::ult::Mock<L0::ult::CommandList> mockCmdList{};
};

TEST_F(CommandQueueDependenciesTest, givenNewCommandQueueWhenHasDependenciesThenReturnsFalse) {
    auto *cmdQueue = createCommandQueue();

    EXPECT_FALSE(cmdQueue->hasDependencies());

    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenZeroEventsWhenStoreDependenciesThenNoDependenciesStored) {
    auto *cmdQueue = createCommandQueue();

    auto waitEvents = cmdQueue->storeDependencies(0, nullptr);
    EXPECT_FALSE(cmdQueue->hasDependencies());
    EXPECT_EQ(0u, waitEvents.size());
    EXPECT_EQ(nullptr, waitEvents.data());

    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenZeroCountAndNonNullListWhenStoreDependenciesThenNoDependenciesStoredAndNoWaitEventsReturned) {
    auto *cmdQueue = createCommandQueue();

    cl_event fakeEvent = reinterpret_cast<cl_event>(0x1);
    auto waitEvents = cmdQueue->storeDependencies(0, &fakeEvent);
    EXPECT_FALSE(cmdQueue->hasDependencies());
    EXPECT_EQ(0u, waitEvents.size());
    EXPECT_EQ(nullptr, waitEvents.data());

    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenNonZeroCountAndNullListWhenStoreDependenciesThenNoDependenciesStoredAndNoWaitEventsReturned) {
    auto *cmdQueue = createCommandQueue();

    auto waitEvents = cmdQueue->storeDependencies(5, nullptr);
    EXPECT_FALSE(cmdQueue->hasDependencies());
    EXPECT_EQ(0u, waitEvents.size());
    EXPECT_EQ(nullptr, waitEvents.data());

    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenEventsWhenStoreDependenciesThenReturnedWaitEventsHoldTheirL0HandlesInOrder) {
    auto *cmdQueue = createCommandQueue();

    cl_event events[] = {createUserEvent(), createUserEvent()};

    auto waitEvents = cmdQueue->storeDependencies(2, events);

    ASSERT_EQ(2u, waitEvents.size());
    EXPECT_EQ(castToObject<Event>(events[0])->getL0Handle(), waitEvents.data()[0]);
    EXPECT_EQ(castToObject<Event>(events[1])->getL0Handle(), waitEvents.data()[1]);

    cmdQueue->releaseDependenciesUpTo(cmdQueue->getDependenciesEnd());
    clReleaseEvent(events[0]);
    clReleaseEvent(events[1]);
    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenEventsWhenStoreDependenciesThenDependenciesStoredAndInternalRefCountIncremented) {
    auto *cmdQueue = createCommandQueue();

    cl_event events[] = {createUserEvent(), createUserEvent()};
    auto *event0 = castToObject<Event>(events[0]);
    auto *event1 = castToObject<Event>(events[1]);
    const auto baseRefCount0 = event0->getRefInternalCount();
    const auto baseRefCount1 = event1->getRefInternalCount();

    cmdQueue->storeDependencies(2, events);

    EXPECT_TRUE(cmdQueue->hasDependencies());
    EXPECT_EQ(baseRefCount0 + 1, event0->getRefInternalCount());
    EXPECT_EQ(baseRefCount1 + 1, event1->getRefInternalCount());

    cmdQueue->releaseDependenciesUpTo(cmdQueue->getDependenciesEnd());
    clReleaseEvent(events[0]);
    clReleaseEvent(events[1]);
    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenStoredDependenciesWhenReleaseDependenciesUpToEndThenDependenciesClearedAndInternalRefCountDecremented) {
    auto *cmdQueue = createCommandQueue();

    auto event = createUserEvent();
    auto *leoEvent = castToObject<Event>(event);
    const auto baseRefCount = leoEvent->getRefInternalCount();

    cmdQueue->storeDependencies(1, &event);
    ASSERT_TRUE(cmdQueue->hasDependencies());

    cmdQueue->releaseDependenciesUpTo(cmdQueue->getDependenciesEnd());

    EXPECT_FALSE(cmdQueue->hasDependencies());
    EXPECT_EQ(baseRefCount, leoEvent->getRefInternalCount());

    clReleaseEvent(event);
    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenStoredDependenciesWhenHostSynchronizeSucceedsThenCommandListSynchronizedAndDependenciesCleared) {
    auto *cmdQueue = createCommandQueue();

    auto event = createUserEvent();
    auto *leoEvent = castToObject<Event>(event);
    const auto baseRefCount = leoEvent->getRefInternalCount();

    cmdQueue->storeDependencies(1, &event);
    ASSERT_TRUE(cmdQueue->hasDependencies());

    mockCmdList.hostSynchronizeResult = ZE_RESULT_SUCCESS;
    auto result = cmdQueue->finish();

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, mockCmdList.hostSynchronizeCalled);
    EXPECT_FALSE(cmdQueue->hasDependencies());
    EXPECT_EQ(baseRefCount, leoEvent->getRefInternalCount());

    clReleaseEvent(event);
    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenStoredDependenciesWhenHostSynchronizeFailsThenDependenciesNotCleared) {
    auto *cmdQueue = createCommandQueue();

    auto event = createUserEvent();
    auto *leoEvent = castToObject<Event>(event);
    const auto baseRefCount = leoEvent->getRefInternalCount();

    cmdQueue->storeDependencies(1, &event);
    ASSERT_TRUE(cmdQueue->hasDependencies());

    mockCmdList.hostSynchronizeResult = ZE_RESULT_ERROR_DEVICE_LOST;
    auto result = cmdQueue->finish();

    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, result);
    EXPECT_EQ(1u, mockCmdList.hostSynchronizeCalled);
    EXPECT_TRUE(cmdQueue->hasDependencies());
    EXPECT_EQ(baseRefCount + 1, leoEvent->getRefInternalCount());

    cmdQueue->releaseDependenciesUpTo(cmdQueue->getDependenciesEnd());
    clReleaseEvent(event);
    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenDependenciesWhenCommandQueueIsDestroyedThenHostSynchronizeIsCalledAndDependenciesReleased) {
    auto *cmdQueue = createCommandQueue();

    auto event = createUserEvent();
    auto *leoEvent = castToObject<Event>(event);
    const auto baseRefCount = leoEvent->getRefInternalCount();

    cmdQueue->storeDependencies(1, &event);
    ASSERT_TRUE(cmdQueue->hasDependencies());
    EXPECT_EQ(baseRefCount + 1, leoEvent->getRefInternalCount());

    mockCmdList.hostSynchronizeResult = ZE_RESULT_SUCCESS;
    cmdQueue->decRefApi();

    EXPECT_EQ(1u, mockCmdList.hostSynchronizeCalled);
    EXPECT_EQ(baseRefCount, leoEvent->getRefInternalCount());

    clReleaseEvent(event);
}

TEST_F(CommandQueueDependenciesTest, givenNoDependenciesWhenCommandQueueIsDestroyedThenHostSynchronizeIsNotCalled) {
    auto *cmdQueue = createCommandQueue();

    cmdQueue->decRefApi();

    EXPECT_EQ(0u, mockCmdList.hostSynchronizeCalled);
}

TEST_F(CommandQueueDependenciesTest, givenCommandQueueWithDependenciesWhenReleaseCommandQueueWithSingleReferenceThenHostSynchronizeIsCalled) {
    auto *cmdQueue = createCommandQueue();

    auto event = createUserEvent();
    cmdQueue->storeDependencies(1, &event);

    mockCmdList.hostSynchronizeResult = ZE_RESULT_SUCCESS;
    auto retVal = clReleaseCommandQueue(cmdQueue);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(1u, mockCmdList.hostSynchronizeCalled);

    clReleaseEvent(event);
}

TEST_F(CommandQueueDependenciesTest, givenCommandQueueWithDependenciesWhenReleaseCommandQueueWithMultipleReferencesThenHostSynchronizeIsNotCalled) {
    auto *cmdQueue = createCommandQueue();

    auto event = createUserEvent();
    cmdQueue->storeDependencies(1, &event);

    clRetainCommandQueue(cmdQueue);

    mockCmdList.hostSynchronizeResult = ZE_RESULT_SUCCESS;
    auto retVal = clReleaseCommandQueue(cmdQueue);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(0u, mockCmdList.hostSynchronizeCalled);

    // Last reference still holds the dependencies, so releasing it synchronizes.
    retVal = clReleaseCommandQueue(cmdQueue);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(1u, mockCmdList.hostSynchronizeCalled);

    clReleaseEvent(event);
}

TEST_F(CommandQueueDependenciesTest, givenCommandQueueWithDependenciesWhenFinishThenHostSynchronizeIsCalledAndDependenciesCleared) {
    auto *cmdQueue = createCommandQueue();

    auto event = createUserEvent();
    cmdQueue->storeDependencies(1, &event);
    ASSERT_TRUE(cmdQueue->hasDependencies());

    mockCmdList.hostSynchronizeResult = ZE_RESULT_SUCCESS;
    auto retVal = clFinish(cmdQueue);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(1u, mockCmdList.hostSynchronizeCalled);
    EXPECT_FALSE(cmdQueue->hasDependencies());

    clReleaseEvent(event);
    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenEventsWhenEnqueueWaitForEventsThenDependenciesStored) {
    auto *cmdQueue = createCommandQueue();

    cl_event events[] = {createUserEvent(), createUserEvent()};
    auto *event0 = castToObject<Event>(events[0]);
    auto *event1 = castToObject<Event>(events[1]);
    const auto baseRefCount0 = event0->getRefInternalCount();
    const auto baseRefCount1 = event1->getRefInternalCount();

    auto retVal = clEnqueueWaitForEvents(cmdQueue, 2, events);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_TRUE(cmdQueue->hasDependencies());
    EXPECT_EQ(baseRefCount0 + 1, event0->getRefInternalCount());
    EXPECT_EQ(baseRefCount1 + 1, event1->getRefInternalCount());

    cmdQueue->releaseDependenciesUpTo(cmdQueue->getDependenciesEnd());
    clReleaseEvent(events[0]);
    clReleaseEvent(events[1]);
    cmdQueue->decRefApi();
}

struct DependencyStoringCommandList : public L0::ult::Mock<L0::ult::CommandList> {
    ze_result_t hostSynchronize(uint64_t timeout) override {
        hostSynchronizeCalled++;
        if (hostSynchronizeCalled == 1u) {
            if (finishDuringSynchronize) {
                commandQueue->finish();
            }
            commandQueue->storeDependencies(1, &eventStoredDuringSynchronize);
        }
        return ZE_RESULT_SUCCESS;
    }

    CommandQueue *commandQueue = nullptr;
    cl_event eventStoredDuringSynchronize = nullptr;
    bool finishDuringSynchronize = false;
};

TEST_F(CommandQueueDependenciesTest, givenDependencyStoredDuringHostSynchronizeWhenFinishThenOnlyDependenciesStoredBeforeSynchronizeAreReleased) {
    DependencyStoringCommandList storingCmdList{};
    auto *cmdQueue = new CommandQueue(context, clDevice, nullptr, storingCmdList.toHandle());
    storingCmdList.commandQueue = cmdQueue;

    auto syncedEvent = createUserEvent();
    auto laterEvent = createUserEvent();
    auto *leoSyncedEvent = castToObject<Event>(syncedEvent);
    auto *leoLaterEvent = castToObject<Event>(laterEvent);
    const auto syncedBaseRefCount = leoSyncedEvent->getRefInternalCount();
    const auto laterBaseRefCount = leoLaterEvent->getRefInternalCount();
    storingCmdList.eventStoredDuringSynchronize = laterEvent;

    cmdQueue->storeDependencies(1, &syncedEvent);

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdQueue->finish());

    EXPECT_TRUE(cmdQueue->hasDependencies());
    EXPECT_EQ(syncedBaseRefCount, leoSyncedEvent->getRefInternalCount());
    EXPECT_EQ(laterBaseRefCount + 1, leoLaterEvent->getRefInternalCount());

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdQueue->finish());

    EXPECT_FALSE(cmdQueue->hasDependencies());
    EXPECT_EQ(laterBaseRefCount, leoLaterEvent->getRefInternalCount());

    clReleaseEvent(syncedEvent);
    clReleaseEvent(laterEvent);
    cmdQueue->decRefApi();
}

TEST_F(CommandQueueDependenciesTest, givenFinishCompletedDuringHostSynchronizeOfAnotherFinishWhenOuterFinishReturnsThenLaterDependencyIsKept) {
    DependencyStoringCommandList storingCmdList{};
    auto *cmdQueue = new CommandQueue(context, clDevice, nullptr, storingCmdList.toHandle());
    storingCmdList.commandQueue = cmdQueue;
    storingCmdList.finishDuringSynchronize = true;

    auto syncedEvent = createUserEvent();
    auto laterEvent = createUserEvent();
    auto *leoSyncedEvent = castToObject<Event>(syncedEvent);
    auto *leoLaterEvent = castToObject<Event>(laterEvent);
    const auto syncedBaseRefCount = leoSyncedEvent->getRefInternalCount();
    const auto laterBaseRefCount = leoLaterEvent->getRefInternalCount();
    storingCmdList.eventStoredDuringSynchronize = laterEvent;

    cmdQueue->storeDependencies(1, &syncedEvent);

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdQueue->finish());

    EXPECT_EQ(2u, storingCmdList.hostSynchronizeCalled);
    EXPECT_TRUE(cmdQueue->hasDependencies());
    EXPECT_EQ(syncedBaseRefCount, leoSyncedEvent->getRefInternalCount());
    EXPECT_EQ(laterBaseRefCount + 1, leoLaterEvent->getRefInternalCount());

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdQueue->finish());
    EXPECT_FALSE(cmdQueue->hasDependencies());

    clReleaseEvent(syncedEvent);
    clReleaseEvent(laterEvent);
    cmdQueue->decRefApi();
}

} // namespace ult
} // namespace LEO
} // namespace NEO
