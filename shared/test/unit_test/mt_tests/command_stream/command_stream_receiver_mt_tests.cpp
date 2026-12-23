/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/os_thread.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/fixtures/mock_aub_center_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/mocks/mock_aub_manager.h"
#include "shared/test/common/mocks/mock_csr.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_tbx_csr.h"
#include "shared/test/common/test_macros/hw_test.h"

#include <atomic>
#include <thread>
#include <vector>

using namespace NEO;

struct CommandStreamReceiverMtTest : public DeviceFixture,
                                     public ::testing::Test {
    void SetUp() override {
        DeviceFixture::setUp();

        commandStreamReceiver = &pDevice->getGpgpuCommandStreamReceiver();
        ASSERT_NE(nullptr, commandStreamReceiver);
    }

    void TearDown() override {
        DeviceFixture::tearDown();
    }

    template <typename CsrType>
    static void waitForDebugPauseState(CsrType &csr, DebugPauseState expectedState) {
        while (true) {
            {
                std::unique_lock<SpinLock> lock{csr.debugPauseStateLock};
                if (*csr.debugPauseStateAddress == expectedState) {
                    return;
                }
            }
            std::this_thread::yield();
        }
    }

    CommandStreamReceiver *commandStreamReceiver;
};

HWTEST_F(CommandStreamReceiverMtTest, givenDebugPauseThreadWhenSettingFlagProgressThenFunctionAsksTwiceForConfirmation) {
    DebugManagerStateRestore restore;
    debugManager.flags.PauseOnEnqueue.set(0);
    StreamCapture capture;
    capture.captureStdout();
    int32_t executionStamp = 0;
    auto mockCSR = new MockCsr<FamilyType>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    uint32_t confirmationCounter = 0;

    mockCSR->debugConfirmationFunction = [&confirmationCounter, &mockCSR]() {
        if (confirmationCounter == 0) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserStartConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        } else if (confirmationCounter == 1) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserEndConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        }
    };

    pDevice->resetCommandStreamReceiver(mockCSR);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserStartConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserStartConfirmation);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserEndConfirmation);
    EXPECT_EQ(2u, confirmationCounter);

    auto output = capture.getCapturedStdout();
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Press enter to start workload")));
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Workload ended, press enter to continue")));
    mockCSR->userPauseConfirmation->join();
    mockCSR->userPauseConfirmation.reset();
}

HWTEST_F(CommandStreamReceiverMtTest, givenDebugPauseThreadBeforeWalkerOnlyWhenSettingFlagProgressThenFunctionAsksOnceForConfirmation) {
    DebugManagerStateRestore restore;
    debugManager.flags.PauseOnEnqueue.set(0);
    debugManager.flags.PauseOnGpuMode.set(0);
    StreamCapture capture;
    capture.captureStdout();
    int32_t executionStamp = 0;
    auto mockCSR = new MockCsr<FamilyType>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    uint32_t confirmationCounter = 0;

    mockCSR->debugConfirmationFunction = [&confirmationCounter, &mockCSR]() {
        EXPECT_EQ(0u, confirmationCounter);
        EXPECT_TRUE(DebugPauseState::waitingForUserStartConfirmation == *mockCSR->debugPauseStateAddress);
        confirmationCounter++;
    };

    pDevice->resetCommandStreamReceiver(mockCSR);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserStartConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserStartConfirmation);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    EXPECT_EQ(1u, confirmationCounter);

    auto output = capture.getCapturedStdout();
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Press enter to start workload")));
    EXPECT_FALSE(hasSubstr(output, std::string("Debug break: Workload ended, press enter to continue")));
    mockCSR->userPauseConfirmation->join();
    mockCSR->userPauseConfirmation.reset();
}

HWTEST_F(CommandStreamReceiverMtTest, givenDebugPauseThreadAfterWalkerOnlyWhenSettingFlagProgressThenFunctionAsksOnceForConfirmation) {
    DebugManagerStateRestore restore;
    debugManager.flags.PauseOnEnqueue.set(0);
    debugManager.flags.PauseOnGpuMode.set(1);
    StreamCapture capture;
    capture.captureStdout();
    int32_t executionStamp = 0;
    auto mockCSR = new MockCsr<FamilyType>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    uint32_t confirmationCounter = 0;

    mockCSR->debugConfirmationFunction = [&confirmationCounter, &mockCSR]() {
        EXPECT_EQ(0u, confirmationCounter);
        EXPECT_TRUE(DebugPauseState::waitingForUserEndConfirmation == *mockCSR->debugPauseStateAddress);
        confirmationCounter++;
    };

    pDevice->resetCommandStreamReceiver(mockCSR);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserEndConfirmation);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    EXPECT_EQ(1u, confirmationCounter);

    auto output = capture.getCapturedStdout();
    EXPECT_FALSE(hasSubstr(output, std::string("Debug break: Press enter to start workload")));
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Workload ended, press enter to continue")));
    mockCSR->userPauseConfirmation->join();
    mockCSR->userPauseConfirmation.reset();
}

HWTEST_F(CommandStreamReceiverMtTest, givenDebugPauseThreadOnEachEnqueueWhenSettingFlagProgressThenFunctionAsksMultipleTimesForConfirmation) {
    DebugManagerStateRestore restore;
    debugManager.flags.PauseOnEnqueue.set(-2);
    StreamCapture capture;
    capture.captureStdout();
    int32_t executionStamp = 0;
    auto mockCSR = new MockCsr<FamilyType>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    uint32_t confirmationCounter = 0;

    mockCSR->debugConfirmationFunction = [&confirmationCounter, &mockCSR]() {
        if (confirmationCounter == 0) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserStartConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        } else if (confirmationCounter == 1) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserEndConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        } else if (confirmationCounter == 2) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserStartConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        } else if (confirmationCounter == 3) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserEndConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        }
    };

    pDevice->resetCommandStreamReceiver(mockCSR);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserStartConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserStartConfirmation);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserEndConfirmation);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserStartConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserStartConfirmation);
    debugManager.flags.PauseOnEnqueue.set(-1);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserEndConfirmation);

    EXPECT_EQ(4u, confirmationCounter);

    auto output = capture.getCapturedStdout();
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Press enter to start workload")));
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Workload ended, press enter to continue")));
    mockCSR->userPauseConfirmation->join();
    mockCSR->userPauseConfirmation.reset();
}

HWTEST_F(CommandStreamReceiverMtTest, givenDebugPauseThreadOnEachBlitWhenSettingFlagProgressThenFunctionAsksMultipleTimesForConfirmation) {
    DebugManagerStateRestore restore;
    debugManager.flags.PauseOnBlitCopy.set(-2);
    StreamCapture capture;
    capture.captureStdout();
    int32_t executionStamp = 0;
    auto mockCSR = new MockCsr<FamilyType>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    uint32_t confirmationCounter = 0;

    mockCSR->debugConfirmationFunction = [&confirmationCounter, &mockCSR]() {
        if (confirmationCounter == 0) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserStartConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        } else if (confirmationCounter == 1) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserEndConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        } else if (confirmationCounter == 2) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserStartConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        } else if (confirmationCounter == 3) {
            {
                std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
                EXPECT_TRUE(DebugPauseState::waitingForUserEndConfirmation == *mockCSR->debugPauseStateAddress);
            }
            confirmationCounter++;
        }
    };

    pDevice->resetCommandStreamReceiver(mockCSR);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserStartConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserStartConfirmation);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserEndConfirmation);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserStartConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserStartConfirmation);
    debugManager.flags.PauseOnBlitCopy.set(-1);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserEndConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserEndConfirmation);

    EXPECT_EQ(4u, confirmationCounter);

    auto output = capture.getCapturedStdout();
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Press enter to start workload")));
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Workload ended, press enter to continue")));
    mockCSR->userPauseConfirmation->join();
    mockCSR->userPauseConfirmation.reset();
}

HWTEST_F(CommandStreamReceiverMtTest, givenDebugPauseThreadWhenTerminatingAtFirstStageThenFunctionEndsCorrectly) {
    DebugManagerStateRestore restore;
    debugManager.flags.PauseOnEnqueue.set(0);
    StreamCapture capture;
    capture.captureStdout();
    int32_t executionStamp = 0;
    auto mockCSR = new MockCsr<FamilyType>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    uint32_t confirmationCounter = 0;

    mockCSR->debugConfirmationFunction = [&confirmationCounter]() {
        confirmationCounter++;
    };

    pDevice->resetCommandStreamReceiver(mockCSR);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::terminate;
    }

    EXPECT_EQ(0u, confirmationCounter);
    auto output = capture.getCapturedStdout();
    EXPECT_EQ(0u, output.length());
    mockCSR->userPauseConfirmation->join();
    mockCSR->userPauseConfirmation.reset();
}

HWTEST_F(CommandStreamReceiverMtTest, givenDebugPauseThreadWhenTerminatingAtSecondStageThenFunctionEndsCorrectly) {
    DebugManagerStateRestore restore;
    debugManager.flags.PauseOnEnqueue.set(0);
    StreamCapture capture;
    capture.captureStdout();
    int32_t executionStamp = 0;
    auto mockCSR = new MockCsr<FamilyType>(executionStamp, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());

    uint32_t confirmationCounter = 0;

    mockCSR->debugConfirmationFunction = [&confirmationCounter]() {
        confirmationCounter++;
    };

    pDevice->resetCommandStreamReceiver(mockCSR);

    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::waitingForUserStartConfirmation;
    }

    waitForDebugPauseState(*mockCSR, DebugPauseState::hasUserStartConfirmation);
    {
        std::unique_lock<SpinLock> lock{mockCSR->debugPauseStateLock};
        *mockCSR->debugPauseStateAddress = DebugPauseState::terminate;
    }

    auto output = capture.getCapturedStdout();
    EXPECT_TRUE(hasSubstr(output, std::string("Debug break: Press enter to start workload")));
    EXPECT_FALSE(hasSubstr(output, std::string("Debug break: Workload ended, press enter to continue")));
    EXPECT_EQ(1u, confirmationCounter);
    mockCSR->userPauseConfirmation->join();
    mockCSR->userPauseConfirmation.reset();
}

struct TbxCommandStreamReceiverMtTest : public DeviceFixture,
                                        public MockAubCenterFixture,
                                        public ::testing::Test {
    TbxCommandStreamReceiverMtTest() : MockAubCenterFixture(CommandStreamReceiverType::tbx) {}

    void SetUp() override {
        DeviceFixture::setUp();
        setMockAubCenter(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    }

    void TearDown() override {
        DeviceFixture::tearDown();
    }
};

HWTEST_F(TbxCommandStreamReceiverMtTest, givenSeveralThreadsPollingSameTbxCsrWhenResubmittingStarvedHardwareContextsThenStarvedContextIsResubmittedOnceInInterval) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto osContext = pDevice->getMemoryManager()->createAndRegisterOsContext(&pendingCsr, EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::lowPriority}, pDevice->getDeviceBitfield()));
    pendingCsr.setupContext(*osContext);
    pendingCsr.initializeTagAllocation();
    pendingCsr.taskCount = 1u;
    pendingCsr.latestFlushedTaskCount = 0u;
    auto pendingHardwareContext = static_cast<MockHardwareContext *>(pendingCsr.hardwareContextController->hardwareContexts[0].get());
    constexpr uint64_t intervalLongerThanAnyThreadSchedulingDelayNs = 3600ull * 1'000'000'000ull;
    waitingCsr.starvedHardwareContextsResubmitIntervalNsOverride = intervalLongerThanAnyThreadSchedulingDelayNs;

    constexpr uint32_t numThreads = 8;
    std::atomic<bool> start{false};
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < numThreads; i++) {
        threads.emplace_back([&] {
            while (!start) {
                std::this_thread::yield();
            }
            waitingCsr.resubmitStarvedHardwareContexts();
        });
    }
    start = true;
    for (auto &thread : threads) {
        thread.join();
    }

    EXPECT_EQ(1u, pendingHardwareContext->resubmitCalledCount);
}
