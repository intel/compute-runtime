/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/utilities/tag_allocator.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/test/unit_tests/fixtures/event_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"

#include <atomic>
#include <thread>

namespace L0 {
namespace ult {

template <int32_t eventPoolTimestampFlag>
struct EventHostSignalMtTest : public Test<EventFixture<1, eventPoolTimestampFlag>> {
    void signalWhileQueryingFromAnotherThread() {
        constexpr uint32_t iterations = 64u;
        auto &event = *this->event;
        auto csr = this->neoDevice->getDefaultEngine().commandStreamReceiver;
        const auto initialNumClients = csr->getNumClients();
        Mock<CommandQueue> cmdQueue(this->device, csr);
        for (uint32_t i = 0; i < iterations; i++) {
            cmdQueue.registerCsrClient();
            event.setLatestUsedCmdQueue(&cmdQueue);
            ASSERT_EQ(initialNumClients + 1, csr->getNumClients());

            std::atomic_bool start = false;
            std::thread queryThread([&]() {
                while (!start) {
                    std::this_thread::yield();
                }
                while (event.queryStatus(0) != ZE_RESULT_SUCCESS) {
                }
            });
            start = true;
            EXPECT_EQ(ZE_RESULT_SUCCESS, event.hostSignal(false));
            queryThread.join();
            EXPECT_EQ(nullptr, event.getLatestUsedCmdQueue());
            EXPECT_EQ(initialNumClients, csr->getNumClients());
            EXPECT_EQ(ZE_RESULT_SUCCESS, event.queryStatus(0));
            EXPECT_EQ(ZE_RESULT_SUCCESS, event.reset());
        }
    }
};

using EventHostSignalMtTests = EventHostSignalMtTest<0>;
using TimestampEventHostSignalMtTests = EventHostSignalMtTest<1>;

TEST_F(EventHostSignalMtTests, givenEventQueriedFromAnotherThreadWhenHostSignalingThenQueryCompletes) {
    signalWhileQueryingFromAnotherThread();
}

TEST_F(TimestampEventHostSignalMtTests, givenTimestampEventQueriedFromAnotherThreadWhenHostSignalingThenQueryCompletes) {
    signalWhileQueryingFromAnotherThread();
}

TEST_F(EventHostSignalMtTests, givenRegularEventWithTemporaryInOrderDataWhenQueriedFromTwoThreadsThenBothQueriesComplete) {
    constexpr uint32_t iterations = 256u;
    auto &event = *this->event;
    auto inOrderExecInfo = NEO::InOrderExecInfo::create(this->device->getDeviceInOrderCounterAllocator()->getTag(), nullptr, *this->neoDevice, 1);
    inOrderExecInfo->setLastWaitedCounterValue(1, 0);

    for (uint32_t i = 0; i < iterations; i++) {
        if (!event.getInOrderExecEventHelper().getEventData()) {
            event.getInOrderExecEventHelper().initializeLocalTempStorage();
        }
        event.updateInOrderExecState(inOrderExecInfo, 1, 0, 0);
        ASSERT_TRUE(event.getInOrderExecEventHelper().isDataAssigned());

        std::atomic_bool start = false;
        std::atomic<ze_result_t> secondThreadResult = ZE_RESULT_NOT_READY;
        std::thread queryThread([&]() {
            while (!start) {
                std::this_thread::yield();
            }
            secondThreadResult = event.queryStatus(0);
        });
        start = true;
        EXPECT_EQ(ZE_RESULT_SUCCESS, event.queryStatus(0));
        queryThread.join();
        EXPECT_EQ(ZE_RESULT_SUCCESS, secondThreadResult.load());
        EXPECT_EQ(ZE_RESULT_SUCCESS, event.reset());
    }
}

TEST(KernelEventCompletionDataMtTest, givenTimestampPacketsNotAllocatedWhenReadFromTwoThreadsThenBothThreadsUseTheSameStorage) {
    constexpr uint32_t iterations = 256u;
    for (uint32_t i = 0; i < iterations; i++) {
        KernelEventCompletionData completionData;
        std::atomic_bool start = false;
        void const *secondThreadAddress = nullptr;
        std::thread readThread([&]() {
            while (!start) {
                std::this_thread::yield();
            }
            secondThreadAddress = completionData.getContextStartAddress(0);
        });
        start = true;
        auto address = completionData.getContextStartAddress(0);
        readThread.join();
        EXPECT_TRUE(completionData.areTimestampPacketsAllocated());
        EXPECT_EQ(address, secondThreadAddress);
    }
}

} // namespace ult
} // namespace L0
