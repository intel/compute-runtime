/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/page_fault_manager/linux/cpu_page_fault_manager_linux.h"
#include "shared/test/common/fixtures/cpu_page_fault_manager_tests_fixture.h"
#include "shared/test/common/mocks/mock_cpu_page_fault_manager.h"

#include "gtest/gtest.h"

#include <atomic>
#include <csignal>
#include <thread>

using namespace NEO;

using MockPageFaultManagerLinux = MockPageFaultManagerHandlerInvoke<PageFaultManagerLinux>;

namespace {
std::atomic<int> blockingHandlerCalls{0};
std::atomic<int> chainingHandlerCalls{0};
std::atomic<bool> releaseFirstThread{false};

void blockingPreviousHandler(int signal, siginfo_t *info, void *context) {
    if (blockingHandlerCalls.fetch_add(1) == 0) {
        while (!releaseFirstThread) {
            std::this_thread::yield();
        }
    }
}

void chainingPreviousHandler(int signal, siginfo_t *info, void *context) {
    chainingHandlerCalls++;
    PageFaultManagerLinux::pageFaultHandlerWrapper(signal, info, context);
}

class PageFaultManagerLinuxMtTest : public PageFaultManagerConfigFixture {
  public:
    void SetUp() override {
        PageFaultManagerConfigFixture::SetUp();
        if (IsSkipped()) {
            return;
        }
        blockingHandlerCalls = 0;
        chainingHandlerCalls = 0;
        releaseFirstThread = false;

        struct sigaction applicationHandler = {};
        applicationHandler.sa_flags = SA_SIGINFO;
        applicationHandler.sa_sigaction = blockingPreviousHandler;
        ASSERT_EQ(0, sigaction(SIGSEGV, &applicationHandler, &originalHandler));

        pageFaultManager = std::make_unique<MockPageFaultManagerLinux>();
        pageFaultManager->returnStatus = false;
    }

    void TearDown() override {
        if (pageFaultManager) {
            pageFaultManager.reset();
            sigaction(SIGSEGV, &originalHandler, nullptr);
        }
        PageFaultManagerConfigFixture::TearDown();
    }

    bool raiseOnSecondThreadWhileFirstThreadWaitsInBlockingHandler() {
        std::thread firstThread([] { std::raise(SIGSEGV); });
        while (blockingHandlerCalls == 0) {
            std::this_thread::yield();
        }

        pageFaultManager->handlerInvoked = false;
        std::raise(SIGSEGV);
        auto secondThreadPageFaultHandled = pageFaultManager->handlerInvoked;

        releaseFirstThread = true;
        firstThread.join();
        return secondThreadPageFaultHandled;
    }

    struct sigaction originalHandler = {};
    std::unique_ptr<MockPageFaultManagerLinux> pageFaultManager;
};
} // namespace

TEST_F(PageFaultManagerLinuxMtTest, givenThreadWaitingInsidePreviousHandlerWhenAnotherThreadRaisesPageFaultThenFaultIsHandledAndPreviousHandlerIsCalled) {
    EXPECT_TRUE(raiseOnSecondThreadWhileFirstThreadWaitsInBlockingHandler());
    EXPECT_EQ(2, blockingHandlerCalls);
}

TEST_F(PageFaultManagerLinuxMtTest, givenTwoPreviousHandlersAndThreadWaitingInOldestOneWhenAnotherThreadRaisesPageFaultThenItGoesThroughWholeChain) {
    struct sigaction applicationHandler = {};
    applicationHandler.sa_flags = SA_SIGINFO;
    applicationHandler.sa_sigaction = chainingPreviousHandler;
    ASSERT_EQ(0, sigaction(SIGSEGV, &applicationHandler, nullptr));
    pageFaultManager->registerFaultHandler();

    raiseOnSecondThreadWhileFirstThreadWaitsInBlockingHandler();

    EXPECT_EQ(2, chainingHandlerCalls);
    EXPECT_EQ(2, blockingHandlerCalls);
}
