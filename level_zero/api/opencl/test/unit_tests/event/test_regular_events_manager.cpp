/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/event/regular_events_manager.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"
#include <level_zero/ze_api.h>

namespace NEO {
namespace LEO {
namespace ult {

struct WhiteBoxRegularEventsManager : public RegularEventsManager {
    using RegularEventsManager::RegularEventsManager;
    size_t hostVisibleFreeCount() const { return this->hostVisibleGroup.freeEvents.size(); }
    size_t timestampFreeCount() const { return this->timestampGroup.freeEvents.size(); }
    size_t hostVisiblePoolCount() const { return this->hostVisibleGroup.pools.size(); }
    size_t hostVisiblePendingCount() const { return this->hostVisibleGroup.pendingEvents.size(); }
    size_t timestampPendingCount() const { return this->timestampGroup.pendingEvents.size(); }
    void exhaustHostVisiblePool() { this->hostVisibleGroup.createdFromLatestPool = eventCountInPool; }
};

using RegularEventsManagerTests = Test<OclFixture>;

TEST_F(RegularEventsManagerTests, givenCompletedEventWhenReturnedThenItIsPooledAndReusedOnNextObtain) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto firstEvent = manager.obtainEvent(false);
    ASSERT_NE(nullptr, firstEvent);
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());

    zeEventHostSignal(firstEvent);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventQueryStatus(firstEvent));

    manager.returnEvent(firstEvent, false);
    EXPECT_EQ(1u, manager.hostVisibleFreeCount());

    auto secondEvent = manager.obtainEvent(false);
    EXPECT_EQ(firstEvent, secondEvent);
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());
    EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(secondEvent));

    manager.returnEvent(secondEvent, false);
}

TEST_F(RegularEventsManagerTests, givenIncompleteEventWhenReturnedThenItIsKeptAsPendingAndNotPooled) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto event = manager.obtainEvent(false);
    ASSERT_NE(nullptr, event);

    zeEventHostReset(event);
    ASSERT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(event));

    manager.returnEvent(event, false);
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());
    EXPECT_EQ(1u, manager.hostVisiblePendingCount());
    EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(event));
}

TEST_F(RegularEventsManagerTests, givenIncompleteEventWhenReturnedAsUnsubmittedThenItIsPooledAndReusedOnNextObtain) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto event = manager.obtainEvent(false);
    ASSERT_NE(nullptr, event);
    ASSERT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(event));

    manager.returnUnsubmittedEvent(event, false);
    EXPECT_EQ(1u, manager.hostVisibleFreeCount());
    EXPECT_EQ(0u, manager.hostVisiblePendingCount());

    EXPECT_EQ(event, manager.obtainEvent(false));
    manager.returnEvent(event, false);
}

TEST_F(RegularEventsManagerTests, givenIncompleteTimestampEventWhenReturnedThenItIsKeptAsPending) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto event = manager.obtainEvent(true);
    ASSERT_NE(nullptr, event);

    zeEventHostReset(event);
    ASSERT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(event));

    manager.returnEvent(event, true);
    EXPECT_EQ(0u, manager.timestampFreeCount());
    EXPECT_EQ(1u, manager.timestampPendingCount());
}

TEST_F(RegularEventsManagerTests, givenFreeIndexInPoolWhenObtainingEventThenCompletedPendingEventIsNotReused) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto pendingEvent = manager.obtainEvent(false);
    ASSERT_NE(nullptr, pendingEvent);
    zeEventHostReset(pendingEvent);
    manager.returnEvent(pendingEvent, false);
    ASSERT_EQ(1u, manager.hostVisiblePendingCount());
    ASSERT_EQ(1u, manager.hostVisiblePoolCount());

    zeEventHostSignal(pendingEvent);

    auto event = manager.obtainEvent(false);
    ASSERT_NE(nullptr, event);
    EXPECT_NE(pendingEvent, event);
    EXPECT_EQ(1u, manager.hostVisiblePendingCount());
    EXPECT_EQ(1u, manager.hostVisiblePoolCount());

    zeEventHostSignal(event);
    manager.returnEvent(event, false);
}

TEST_F(RegularEventsManagerTests, givenExhaustedPoolAndCompletedPendingEventWhenObtainingEventThenPendingEventIsReusedWithoutNewPool) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto pendingEvent = manager.obtainEvent(false);
    ASSERT_NE(nullptr, pendingEvent);
    zeEventHostReset(pendingEvent);
    manager.returnEvent(pendingEvent, false);
    ASSERT_EQ(1u, manager.hostVisiblePendingCount());
    ASSERT_EQ(1u, manager.hostVisiblePoolCount());

    zeEventHostSignal(pendingEvent);
    manager.exhaustHostVisiblePool();

    auto event = manager.obtainEvent(false);
    EXPECT_EQ(pendingEvent, event);
    EXPECT_EQ(0u, manager.hostVisiblePendingCount());
    EXPECT_EQ(1u, manager.hostVisiblePoolCount());
    EXPECT_EQ(ZE_RESULT_NOT_READY, zeEventQueryStatus(event));

    zeEventHostSignal(event);
    manager.returnEvent(event, false);
}

TEST_F(RegularEventsManagerTests, givenExhaustedPoolAndRunOfCompletedPendingEventsWhenObtainingEventThenWholeRunLeavesPendingListAndEventsAfterIncompleteOneStay) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    ze_event_handle_t pendingEvents[4] = {};
    for (auto &pendingEvent : pendingEvents) {
        pendingEvent = manager.obtainEvent(false);
        ASSERT_NE(nullptr, pendingEvent);
        zeEventHostReset(pendingEvent);
        manager.returnEvent(pendingEvent, false);
    }
    ASSERT_EQ(4u, manager.hostVisiblePendingCount());

    zeEventHostSignal(pendingEvents[0]);
    zeEventHostSignal(pendingEvents[1]);
    zeEventHostSignal(pendingEvents[3]);
    manager.exhaustHostVisiblePool();

    auto firstEvent = manager.obtainEvent(false);
    EXPECT_EQ(pendingEvents[1], firstEvent);
    EXPECT_EQ(2u, manager.hostVisiblePendingCount());
    EXPECT_EQ(1u, manager.hostVisibleFreeCount());

    auto secondEvent = manager.obtainEvent(false);
    EXPECT_EQ(pendingEvents[0], secondEvent);
    EXPECT_EQ(2u, manager.hostVisiblePendingCount());
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());

    auto thirdEvent = manager.obtainEvent(false);
    EXPECT_EQ(pendingEvents[3], thirdEvent);
    EXPECT_EQ(1u, manager.hostVisiblePendingCount());
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());
    EXPECT_EQ(1u, manager.hostVisiblePoolCount());

    zeEventHostSignal(pendingEvents[2]);
    for (auto event : {firstEvent, secondEvent, thirdEvent}) {
        zeEventHostSignal(event);
        manager.returnEvent(event, false);
    }
}

TEST_F(RegularEventsManagerTests, givenExhaustedPoolAndStillIncompletePendingEventWhenObtainingEventThenNewPoolIsCreated) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto pendingEvent = manager.obtainEvent(false);
    ASSERT_NE(nullptr, pendingEvent);
    zeEventHostReset(pendingEvent);
    manager.returnEvent(pendingEvent, false);
    ASSERT_EQ(1u, manager.hostVisiblePendingCount());

    manager.exhaustHostVisiblePool();

    auto event = manager.obtainEvent(false);
    ASSERT_NE(nullptr, event);
    EXPECT_NE(pendingEvent, event);
    EXPECT_EQ(1u, manager.hostVisiblePendingCount());
    EXPECT_EQ(2u, manager.hostVisiblePoolCount());

    zeEventHostSignal(event);
    manager.returnEvent(event, false);
}

TEST_F(RegularEventsManagerTests, givenFreeEventAndCompletedPendingEventWhenObtainingEventThenFreeEventIsPreferred) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto pendingEvent = manager.obtainEvent(false);
    ASSERT_NE(nullptr, pendingEvent);
    zeEventHostReset(pendingEvent);
    manager.returnEvent(pendingEvent, false);
    zeEventHostSignal(pendingEvent);

    auto freeEvent = manager.obtainEvent(false);
    ASSERT_NE(nullptr, freeEvent);
    zeEventHostSignal(freeEvent);
    manager.returnEvent(freeEvent, false);

    ASSERT_EQ(1u, manager.hostVisibleFreeCount());
    ASSERT_EQ(1u, manager.hostVisiblePendingCount());

    manager.exhaustHostVisiblePool();

    auto event = manager.obtainEvent(false);
    EXPECT_EQ(freeEvent, event);
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());
    EXPECT_EQ(1u, manager.hostVisiblePendingCount());

    zeEventHostSignal(event);
    manager.returnEvent(event, false);
}

TEST_F(RegularEventsManagerTests, givenTimestampAndHostVisibleRequestsThenSeparatePoolsAreUsed) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto hostVisibleEvent = manager.obtainEvent(false);
    auto timestampEvent = manager.obtainEvent(true);
    ASSERT_NE(nullptr, hostVisibleEvent);
    ASSERT_NE(nullptr, timestampEvent);
    EXPECT_NE(hostVisibleEvent, timestampEvent);

    EXPECT_FALSE(L0::Event::fromHandle(hostVisibleEvent)->isEventTimestampFlagSet());
    EXPECT_TRUE(L0::Event::fromHandle(timestampEvent)->isEventTimestampFlagSet());

    zeEventHostSignal(hostVisibleEvent);
    zeEventHostSignal(timestampEvent);
    manager.returnEvent(hostVisibleEvent, false);
    manager.returnEvent(timestampEvent, true);
    EXPECT_EQ(1u, manager.hostVisibleFreeCount());
    EXPECT_EQ(1u, manager.timestampFreeCount());
}

TEST_F(RegularEventsManagerTests, givenTimestampEventReturnedCompletedThenReusedFromTimestampPool) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto firstEvent = manager.obtainEvent(true);
    zeEventHostSignal(firstEvent);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventQueryStatus(firstEvent));

    manager.returnEvent(firstEvent, true);
    EXPECT_EQ(1u, manager.timestampFreeCount());

    auto secondEvent = manager.obtainEvent(true);
    EXPECT_EQ(firstEvent, secondEvent);
    EXPECT_EQ(0u, manager.timestampFreeCount());

    manager.returnEvent(secondEvent, true);
}

TEST_F(RegularEventsManagerTests, givenEventPoolCreationFailsWhenObtainingEventThenNullptrReturnedAndNoPoolIsStored) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {nullptr});

    auto event = manager.obtainEvent(false);
    EXPECT_EQ(nullptr, event);
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());
    EXPECT_EQ(0u, manager.hostVisiblePoolCount());

    EXPECT_EQ(nullptr, manager.obtainEvent(false));
}

struct FailingEventHostResetHook {
    static ze_result_t ZE_APICALL failingHostReset(ze_event_handle_t hEvent) {
        return ZE_RESULT_ERROR_DEVICE_LOST;
    }

    static ze_result_t ZE_APICALL recordingDestroy(ze_event_handle_t hEvent) {
        destroyedEvent = hEvent;
        return ::zeEventDestroy(hEvent);
    }

    inline static ze_event_handle_t destroyedEvent = nullptr;

    VariableBackup<ze_event_handle_t> destroyedEventBackup{&destroyedEvent, nullptr};
    VariableBackup<decltype(NEO::LEO::zeEventHostReset)> hostResetBackup{&NEO::LEO::zeEventHostReset, &failingHostReset};
    VariableBackup<decltype(NEO::LEO::zeEventDestroy)> destroyBackup{&NEO::LEO::zeEventDestroy, &recordingDestroy};
};

TEST_F(RegularEventsManagerTests, givenFreeEventThatFailsHostResetWhenObtainingEventThenItIsDestroyedAndNewEventIsCreated) {
    WhiteBoxRegularEventsManager manager(context->toHandle(), {device->toHandle()});

    auto firstEvent = manager.obtainEvent(false);
    ASSERT_NE(nullptr, firstEvent);
    zeEventHostSignal(firstEvent);
    manager.returnEvent(firstEvent, false);
    ASSERT_EQ(1u, manager.hostVisibleFreeCount());

    ze_event_handle_t secondEvent = nullptr;
    {
        FailingEventHostResetHook hook;
        secondEvent = manager.obtainEvent(false);
        EXPECT_EQ(firstEvent, FailingEventHostResetHook::destroyedEvent);
    }

    ASSERT_NE(nullptr, secondEvent);
    EXPECT_EQ(0u, manager.hostVisibleFreeCount());
    EXPECT_EQ(1u, manager.hostVisiblePoolCount());

    manager.returnEvent(secondEvent, false);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
