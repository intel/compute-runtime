/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"

#include "CL/cl.h"

#include <atomic>
#include <thread>

namespace NEO {
namespace LEO {
namespace ult {

struct DependencyProbingCommandList : public L0::ult::Mock<L0::ult::CommandList> {
    using BaseClass = L0::ult::Mock<L0::ult::CommandList>;

    DependencyProbingCommandList() : BaseClass(nullptr) {}

    ze_result_t appendBarrier(ze_event_handle_t hSignalEvent, uint32_t numWaitEvents,
                              ze_event_handle_t *phWaitEvents, L0::CmdListWaitEventParameters &waitEventsParameters,
                              L0::CmdListSignalEventParameters &signalEventParameters) override {
        probeDependencies(numWaitEvents);
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t appendMemoryFill(void *ptr, const void *pattern, size_t patternSize, size_t size,
                                 ze_event_handle_t hEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents,
                                 L0::CmdListMemoryCopyParams &memoryCopyParams) override {
        probeDependencies(numWaitEvents);
        return ZE_RESULT_SUCCESS;
    }

    ze_result_t hostSynchronize(uint64_t timeout) override {
        if (blockFirstHostSynchronize && false == hostSynchronizeEntered.exchange(true)) {
            while (false == hostSynchronizeReleased) {
                std::this_thread::yield();
            }
        }
        return ZE_RESULT_SUCCESS;
    }

    void probeDependencies(uint32_t numWaitEvents) {
        UNRECOVERABLE_IF(nullptr == commandQueue);
        if (numWaitEvents == 0u) {
            return;
        }
        appendsWithWaitEvents++;
        if (false == commandQueue->hasDependencies()) {
            appendsWithoutDependencies++;
        }
    }

    CommandQueue *commandQueue = nullptr;
    std::atomic<uint32_t> appendsWithWaitEvents{0u};
    std::atomic<uint32_t> appendsWithoutDependencies{0u};
    std::atomic<bool> blockFirstHostSynchronize{false};
    std::atomic<bool> hostSynchronizeEntered{false};
    std::atomic<bool> hostSynchronizeReleased{false};
};

struct CommandQueueDependenciesMtTests : public Test<OclFixture> {
    void SetUp() override {
        Test<OclFixture>::SetUp();
        clDevice = platform->getDevices()[0].get();
        cl_device_id clDeviceId = clDevice;
        cl_int errcode = CL_SUCCESS;
        clContext = clCreateContext(nullptr, 1, &clDeviceId, nullptr, nullptr, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        commandQueue = new CommandQueue(castToObject<Context>(clContext), clDevice, nullptr, probingCmdList.toHandle());
        probingCmdList.commandQueue = commandQueue;
        waitEvent = clCreateUserEvent(clContext, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
    }

    void TearDown() override {
        clReleaseEvent(waitEvent);
        commandQueue->decRefApi();
        clReleaseContext(clContext);
        Test<OclFixture>::TearDown();
    }

    template <typename EnqueueT>
    void enqueueConcurrentlyWithFinish(EnqueueT &&enqueue) {
        std::atomic<bool> finishThreadStarted{false};
        std::atomic<bool> enqueuesDone{false};
        std::atomic<uint32_t> failedFinishes{0u};
        std::thread finishThread([this, &finishThreadStarted, &enqueuesDone, &failedFinishes]() {
            finishThreadStarted = true;
            while (false == enqueuesDone) {
                if (clFinish(commandQueue) != CL_SUCCESS) {
                    failedFinishes++;
                }
            }
        });
        while (false == finishThreadStarted) {
            std::this_thread::yield();
        }

        uint32_t failedEnqueues = 0u;
        for (uint32_t i = 0u; i < iterations; i++) {
            if (enqueue() != CL_SUCCESS) {
                failedEnqueues++;
            }
        }
        enqueuesDone = true;
        finishThread.join();

        EXPECT_EQ(CL_SUCCESS, clFinish(commandQueue));
        EXPECT_EQ(0u, failedEnqueues);
        EXPECT_EQ(0u, failedFinishes);
        EXPECT_EQ(iterations, probingCmdList.appendsWithWaitEvents);
        EXPECT_EQ(0u, probingCmdList.appendsWithoutDependencies);
        EXPECT_FALSE(commandQueue->hasDependencies());
    }

    static constexpr uint32_t iterations = 2000u;
    ClDevice *clDevice = nullptr;
    cl_context clContext = nullptr;
    DependencyProbingCommandList probingCmdList{};
    CommandQueue *commandQueue = nullptr;
    cl_event waitEvent = nullptr;
};

TEST_F_DEFAULT(CommandQueueDependenciesMtTests, givenConcurrentFinishWhenBarrierWithWaitListIsEnqueuedThenWaitEventIsQueueDependencyDuringAppend) {
    enqueueConcurrentlyWithFinish([this]() {
        return clEnqueueBarrierWithWaitList(commandQueue, 1u, &waitEvent, nullptr);
    });
}

TEST_F_DEFAULT(CommandQueueDependenciesMtTests, givenConcurrentFinishWhenFillBufferWithWaitListIsEnqueuedThenWaitEventIsQueueDependencyDuringAppend) {
    cl_int errcode = CL_SUCCESS;
    auto buffer = clCreateBuffer(clContext, CL_MEM_READ_WRITE, 64u, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    const uint32_t pattern = 0xabcdu;

    enqueueConcurrentlyWithFinish([this, buffer, &pattern]() {
        return clEnqueueFillBuffer(commandQueue, buffer, &pattern, sizeof(pattern), 0u, 64u, 1u, &waitEvent, nullptr);
    });

    clReleaseMemObject(buffer);
}

TEST_F_DEFAULT(CommandQueueDependenciesMtTests, givenFinishWaitingInHostSynchronizeWhenBarrierWithWaitListIsEnqueuedThenFinishKeepsWaitEventAsQueueDependency) {
    auto *leoWaitEvent = castToObject<Event>(waitEvent);
    probingCmdList.blockFirstHostSynchronize = true;

    std::atomic<cl_int> finishResult{CL_INVALID_VALUE};
    std::thread finishThread([this, &finishResult]() {
        finishResult = clFinish(commandQueue);
    });
    while (false == probingCmdList.hostSynchronizeEntered) {
        std::this_thread::yield();
    }

    EXPECT_EQ(CL_SUCCESS, clEnqueueBarrierWithWaitList(commandQueue, 1u, &waitEvent, nullptr));
    const auto refCountAfterEnqueue = leoWaitEvent->getRefInternalCount();
    probingCmdList.hostSynchronizeReleased = true;
    finishThread.join();

    EXPECT_EQ(CL_SUCCESS, finishResult);
    EXPECT_TRUE(commandQueue->hasDependencies());
    EXPECT_EQ(refCountAfterEnqueue, leoWaitEvent->getRefInternalCount());

    EXPECT_EQ(CL_SUCCESS, clFinish(commandQueue));
    EXPECT_FALSE(commandQueue->hasDependencies());
    EXPECT_EQ(refCountAfterEnqueue - 1, leoWaitEvent->getRefInternalCount());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
