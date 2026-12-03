/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/event/event_imp.h"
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

} // namespace ult
} // namespace L0
