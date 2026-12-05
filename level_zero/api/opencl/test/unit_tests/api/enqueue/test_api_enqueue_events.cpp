/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/hw_info.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/api/leo_api.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/event/leo_event.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/helpers/leo_cl_memory_properties_helpers.h"
#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/test/common/fixtures/failing_event_creation_hook.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_capture_fixture.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

#include <array>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

struct EnqueueEventPlumbingFixture : public Test<LeoCaptureFixture> {
    void SetUp() override {
        Test<LeoCaptureFixture>::SetUp();
        buffer = createBuffer(bufferSize);
        ASSERT_NE(nullptr, buffer);
    }

    void TearDown() override {
        for (auto event : userEvents) {
            clReleaseEvent(event);
        }
        if (buffer != nullptr) {
            clReleaseMemObject(buffer);
        }
        Test<LeoCaptureFixture>::TearDown();
    }

    cl_event createUserEvent() {
        cl_int errcode = CL_SUCCESS;
        auto event = clCreateUserEvent(clContext, &errcode);
        EXPECT_EQ(CL_SUCCESS, errcode);
        userEvents.push_back(event);
        return event;
    }

    std::vector<cl_event> createUserEvents(size_t count) {
        std::vector<cl_event> events;
        events.reserve(count);
        for (size_t i = 0; i < count; i++) {
            events.push_back(createUserEvent());
        }
        return events;
    }

    static cl_command_type commandTypeOf(cl_event event) {
        return castToObject<Event>(event)->getCommandType();
    }

    static ze_event_handle_t l0HandleOf(cl_event event) {
        return castToObject<Event>(event)->getL0Handle();
    }

    static constexpr size_t bufferSize = 256u;

    cl_mem buffer = nullptr;
    std::vector<cl_event> userEvents;
    std::array<uint8_t, bufferSize> hostData{};
    std::array<uint8_t, bufferSize> usmLikeDst{};
    std::array<uint8_t, bufferSize> usmLikeSrc{};
    uint32_t pattern = 0xA5A5A5A5u;
    size_t origin[3] = {0u, 0u, 0u};
    size_t region[3] = {4u, 2u, 1u};
};

TEST_F(EnqueueEventPlumbingFixture, givenNoOutputEventWhenEnqueuingThenSignalEventIsNull) {
    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(nullptr, capturingCmdList.appendMemoryCopyArgs[0].signalEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenOutputEventWhenEnqueuingThenSignalEventMatchesReturnedEventHandle) {
    cl_event outEvent = nullptr;
    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, &outEvent));
    ASSERT_NE(nullptr, outEvent);

    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(l0HandleOf(outEvent), capturingCmdList.appendMemoryCopyArgs[0].signalEvent);

    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenWaitListWhenEnqueuingThenHandlesArePassedInGivenOrder) {
    auto events = createUserEvents(3u);

    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(),
                                               static_cast<cl_uint>(events.size()), events.data(), nullptr));

    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    const auto &waitEvents = capturingCmdList.appendMemoryCopyArgs[0].waitEvents;
    ASSERT_EQ(events.size(), waitEvents.size());
    for (size_t i = 0; i < events.size(); i++) {
        EXPECT_EQ(l0HandleOf(events[i]), waitEvents[i]) << "wait event index " << i;
    }
}

TEST_F(EnqueueEventPlumbingFixture, givenWaitListExceedingInlineCapacityWhenEnqueuingThenAllHandlesArePassed) {
    constexpr size_t aboveInlineCapacity = EventHandleSpan::maxInlineWaitEvents + 1u;
    auto events = createUserEvents(aboveInlineCapacity);

    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(),
                                               static_cast<cl_uint>(events.size()), events.data(), nullptr));

    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    const auto &waitEvents = capturingCmdList.appendMemoryCopyArgs[0].waitEvents;
    ASSERT_EQ(aboveInlineCapacity, waitEvents.size());
    for (size_t i = 0; i < events.size(); i++) {
        EXPECT_EQ(l0HandleOf(events[i]), waitEvents[i]) << "wait event index " << i;
    }
}

TEST_F(EnqueueEventPlumbingFixture, givenWaitListAtInlineCapacityWhenEnqueuingThenAllHandlesArePassed) {
    constexpr size_t atInlineCapacity = EventHandleSpan::maxInlineWaitEvents;
    auto events = createUserEvents(atInlineCapacity);

    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(),
                                               static_cast<cl_uint>(events.size()), events.data(), nullptr));

    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    ASSERT_EQ(atInlineCapacity, capturingCmdList.appendMemoryCopyArgs[0].waitEvents.size());
    EXPECT_EQ(l0HandleOf(events.back()), capturingCmdList.appendMemoryCopyArgs[0].waitEvents.back());
}

TEST_F(EnqueueEventPlumbingFixture, givenBufferCommandsWhenEnqueuedThenReturnedEventCarriesMatchingCommandType) {
    cl_event outEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueReadBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_READ_BUFFER), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_WRITE_BUFFER), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueFillBuffer(getCommandQueue(), buffer, &pattern, sizeof(pattern), 0, bufferSize, 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_FILL_BUFFER), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueCopyBuffer(getCommandQueue(), buffer, buffer, 0, 0, 16u, 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_COPY_BUFFER), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenRectCommandsWhenEnqueuedThenReturnedEventCarriesMatchingCommandType) {
    cl_event outEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueReadBufferRect(getCommandQueue(), buffer, CL_FALSE, origin, origin, region,
                                                  0, 0, 0, 0, hostData.data(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_READ_BUFFER_RECT), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBufferRect(getCommandQueue(), buffer, CL_FALSE, origin, origin, region,
                                                   0, 0, 0, 0, hostData.data(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_WRITE_BUFFER_RECT), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueCopyBufferRect(getCommandQueue(), buffer, buffer, origin, origin, region,
                                                  0, 0, 0, 0, 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_COPY_BUFFER_RECT), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenSynchronizationCommandsWhenEnqueuedThenReturnedEventCarriesMatchingCommandType) {
    cl_event outEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueMarkerWithWaitList(getCommandQueue(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_MARKER), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueBarrierWithWaitList(getCommandQueue(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_BARRIER), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &buffer, 0, 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_MIGRATE_MEM_OBJECTS), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    const void *svmPointer = usmLikeDst.data();
    size_t svmSize = usmLikeDst.size();
    ASSERT_EQ(CL_SUCCESS, clEnqueueSVMMigrateMem(getCommandQueue(), 1, &svmPointer, &svmSize, 0, 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_SVM_MIGRATE_MEM), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenUsmCommandsWhenEnqueuedThenReturnedEventCarriesMatchingCommandType) {
    cl_event outEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueMemsetINTEL(getCommandQueue(), usmLikeDst.data(), 0, usmLikeDst.size(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_MEMSET_INTEL), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueMemFillINTEL(getCommandQueue(), usmLikeDst.data(), &pattern, sizeof(pattern),
                                                usmLikeDst.size(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_MEMFILL_INTEL), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);

    ASSERT_EQ(CL_SUCCESS, clEnqueueMemcpyINTEL(getCommandQueue(), CL_FALSE, usmLikeDst.data(), usmLikeSrc.data(),
                                               usmLikeDst.size(), 0, nullptr, &outEvent));
    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_MEMCPY_INTEL), commandTypeOf(outEvent));
    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenSvmMemcpyWhenEnqueuedThenEventCarriesSvmMemcpyCommandType) {
    cl_event outEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueSVMMemcpy(getCommandQueue(), CL_FALSE, usmLikeDst.data(), usmLikeSrc.data(),
                                             usmLikeDst.size(), 0, nullptr, &outEvent));

    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_SVM_MEMCPY), commandTypeOf(outEvent));
    ASSERT_EQ(1u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(l0HandleOf(outEvent), capturingCmdList.appendMemoryCopyArgs[0].signalEvent);

    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenSvmMemFillWhenEnqueuedThenEventCarriesSvmMemFillCommandType) {
    cl_event outEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueSVMMemFill(getCommandQueue(), usmLikeDst.data(), &pattern, sizeof(pattern),
                                              usmLikeDst.size(), 0, nullptr, &outEvent));

    EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_SVM_MEMFILL), commandTypeOf(outEvent));
    ASSERT_EQ(1u, capturingCmdList.appendMemoryFillArgs.count());
    EXPECT_EQ(l0HandleOf(outEvent), capturingCmdList.appendMemoryFillArgs[0].signalEvent);

    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenBlockingMemcpyIntelWhenEnqueuedThenHostSynchronizeFollowsTheCopy) {
    ASSERT_EQ(CL_SUCCESS, clEnqueueMemcpyINTEL(getCommandQueue(), CL_TRUE, usmLikeDst.data(), usmLikeSrc.data(),
                                               usmLikeDst.size(), 0, nullptr, nullptr));

    ASSERT_EQ(2u, capturingCmdList.sequence.size());
    EXPECT_EQ(ApiId::appendMemoryCopy, capturingCmdList.sequence[0]);
    EXPECT_EQ(ApiId::hostSynchronize, capturingCmdList.sequence[1]);
}

TEST_F(EnqueueEventPlumbingFixture, givenNonBlockingMemcpyIntelWhenEnqueuedThenNoHostSynchronizeIsIssued) {
    ASSERT_EQ(CL_SUCCESS, clEnqueueMemcpyINTEL(getCommandQueue(), CL_FALSE, usmLikeDst.data(), usmLikeSrc.data(),
                                               usmLikeDst.size(), 0, nullptr, nullptr));

    ASSERT_EQ(1u, capturingCmdList.sequence.size());
    EXPECT_EQ(ApiId::appendMemoryCopy, capturingCmdList.sequence[0]);
}

TEST_F(EnqueueEventPlumbingFixture, givenMemsetIntelWhenEnqueuedThenSingleBytePatternIsForwarded) {
    constexpr cl_int value = 0x7Bu;

    ASSERT_EQ(CL_SUCCESS, clEnqueueMemsetINTEL(getCommandQueue(), usmLikeDst.data(), value, usmLikeDst.size(), 0, nullptr, nullptr));

    ASSERT_EQ(1u, capturingCmdList.appendMemoryFillArgs.count());
    const auto &params = capturingCmdList.appendMemoryFillArgs[0];
    EXPECT_EQ(usmLikeDst.data(), params.ptr);
    EXPECT_EQ(1u, params.patternSize);
    ASSERT_EQ(1u, params.pattern.size());
    EXPECT_EQ(static_cast<uint8_t>(value), params.pattern[0]);
    EXPECT_EQ(usmLikeDst.size(), params.size);
}

TEST_F(EnqueueEventPlumbingFixture, givenMemFillIntelWhenEnqueuedThenFullPatternIsForwarded) {
    const std::array<uint8_t, 4> patternBytes{0x11u, 0x22u, 0x33u, 0x44u};

    ASSERT_EQ(CL_SUCCESS, clEnqueueMemFillINTEL(getCommandQueue(), usmLikeDst.data(), patternBytes.data(),
                                                patternBytes.size(), usmLikeDst.size(), 0, nullptr, nullptr));

    ASSERT_EQ(1u, capturingCmdList.appendMemoryFillArgs.count());
    const auto &params = capturingCmdList.appendMemoryFillArgs[0];
    EXPECT_EQ(patternBytes.size(), params.patternSize);
    ASSERT_EQ(patternBytes.size(), params.pattern.size());
    for (size_t i = 0; i < patternBytes.size(); i++) {
        EXPECT_EQ(patternBytes[i], params.pattern[i]) << "pattern byte " << i;
    }
}

TEST_F(EnqueueEventPlumbingFixture, givenWaitListWhenEnqueuingBarrierBasedCommandThenHandlesReachAppendBarrier) {
    auto events = createUserEvents(2u);
    cl_event outEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &buffer, 0,
                                                     static_cast<cl_uint>(events.size()), events.data(), &outEvent));

    ASSERT_EQ(1u, capturingCmdList.appendBarrierArgs.count());
    const auto &params = capturingCmdList.appendBarrierArgs[0];
    ASSERT_EQ(events.size(), params.waitEvents.size());
    EXPECT_EQ(l0HandleOf(events[0]), params.waitEvents[0]);
    EXPECT_EQ(l0HandleOf(events[1]), params.waitEvents[1]);
    EXPECT_EQ(l0HandleOf(outEvent), params.signalEvent);

    clReleaseEvent(outEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenOutputEventThatIsAlsoInWaitListWhenEnqueuingThenOriginalEventIsWaitedOn) {
    cl_event event = createUserEvent();
    const auto originalHandle = l0HandleOf(event);

    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &buffer, 0, 1, &event, &event));

    ASSERT_EQ(1u, capturingCmdList.appendBarrierArgs.count());
    const auto &params = capturingCmdList.appendBarrierArgs[0];
    ASSERT_EQ(1u, params.waitEvents.size());
    EXPECT_EQ(originalHandle, params.waitEvents[0]);
    EXPECT_EQ(l0HandleOf(event), params.signalEvent);
    EXPECT_NE(originalHandle, params.signalEvent);

    clReleaseEvent(event);
}

TEST_F(EnqueueEventPlumbingFixture, givenFailingEnqueueWhenOutputEventRequestedThenNoEventIsProduced) {
    cl_event outEvent = nullptr;

    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, nullptr, 0, nullptr, &outEvent));

    EXPECT_EQ(nullptr, outEvent);
    EXPECT_EQ(0u, capturingCmdList.totalCalls());
}

TEST_F(EnqueueEventPlumbingFixture, givenL0EventCreationFailsWhenEnqueuingCommandsWithOutputEventThenOutOfResourcesIsReturnedAndNothingIsAppended) {
    const void *svmPointer = usmLikeDst.data();
    size_t svmSize = usmLikeDst.size();
    FailingEventCreationHook::expectEachEnqueueFailsWithOutOfResourcesAndNoEvent({
        [&](cl_event *event) { return clEnqueueReadBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueFillBuffer(getCommandQueue(), buffer, &pattern, sizeof(pattern), 0, bufferSize, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueCopyBuffer(getCommandQueue(), buffer, buffer, 0, 0, 16u, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueReadBufferRect(getCommandQueue(), buffer, CL_FALSE, origin, origin, region, 0, 0, 0, 0, hostData.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueWriteBufferRect(getCommandQueue(), buffer, CL_FALSE, origin, origin, region, 0, 0, 0, 0, hostData.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueCopyBufferRect(getCommandQueue(), buffer, buffer, origin, origin, region, 0, 0, 0, 0, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueMarkerWithWaitList(getCommandQueue(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueMigrateMemObjects(getCommandQueue(), 1, &buffer, 0, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueSVMMigrateMem(getCommandQueue(), 1, &svmPointer, &svmSize, 0, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueMemsetINTEL(getCommandQueue(), usmLikeDst.data(), 0, usmLikeDst.size(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueMemFillINTEL(getCommandQueue(), usmLikeDst.data(), &pattern, sizeof(pattern), usmLikeDst.size(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueMemcpyINTEL(getCommandQueue(), CL_FALSE, usmLikeDst.data(), usmLikeSrc.data(), usmLikeDst.size(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueMigrateMemINTEL(getCommandQueue(), usmLikeDst.data(), usmLikeDst.size(), 0, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueMemAdviseINTEL(getCommandQueue(), usmLikeDst.data(), usmLikeDst.size(), 0, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueSVMMap(getCommandQueue(), CL_FALSE, CL_MAP_READ, usmLikeDst.data(), usmLikeDst.size(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueSVMUnmap(getCommandQueue(), usmLikeDst.data(), 0, nullptr, event); },
    });
    EXPECT_EQ(0u, capturingCmdList.totalCalls());
}

TEST_F(EnqueueEventPlumbingFixture, givenSeveralEnqueuesWithEventsWhenInspectingCaptureThenEachSignalEventIsDistinct) {
    cl_event firstEvent = nullptr;
    cl_event secondEvent = nullptr;

    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, &firstEvent));
    ASSERT_EQ(CL_SUCCESS, clEnqueueReadBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, &secondEvent));

    ASSERT_EQ(2u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(l0HandleOf(firstEvent), capturingCmdList.appendMemoryCopyArgs[0].signalEvent);
    EXPECT_EQ(l0HandleOf(secondEvent), capturingCmdList.appendMemoryCopyArgs[1].signalEvent);
    EXPECT_NE(capturingCmdList.appendMemoryCopyArgs[0].signalEvent, capturingCmdList.appendMemoryCopyArgs[1].signalEvent);

    clReleaseEvent(firstEvent);
    clReleaseEvent(secondEvent);
}

TEST_F(EnqueueEventPlumbingFixture, givenCommandWaitingOnUserEventNotSetWhenReadBufferIsEnqueuedThenOnlyThatCopyHasStagingDisabled) {
    auto userEvent = createUserEvent();
    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &buffer, 0, 1, &userEvent, nullptr));

    ASSERT_EQ(CL_SUCCESS, clEnqueueReadBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, nullptr));
    ASSERT_EQ(CL_SUCCESS, clSetUserEventStatus(userEvent, CL_COMPLETE));
    ASSERT_EQ(CL_SUCCESS, clEnqueueReadBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(2u, capturingCmdList.stagingCopiesAllowedAtMemoryCopy.size());
    EXPECT_FALSE(capturingCmdList.stagingCopiesAllowedAtMemoryCopy[0]);
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowedAtMemoryCopy[1]);
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowed);
}

TEST_F(EnqueueEventPlumbingFixture, givenUserEventNotSetButNotADependencyWhenReadBufferIsEnqueuedThenStagingCopiesAreAllowed) {
    createUserEvent();

    ASSERT_EQ(CL_SUCCESS, clEnqueueReadBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(1u, capturingCmdList.stagingCopiesAllowedAtMemoryCopy.size());
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowedAtMemoryCopy[0]);
}

TEST_F(EnqueueEventPlumbingFixture, givenCommandWaitingOnIncompleteNonUserEventWhenReadBufferIsEnqueuedThenStagingCopiesAreAllowed) {
    cl_event markerEvent = nullptr;
    ASSERT_EQ(CL_SUCCESS, clEnqueueMarkerWithWaitList(getCommandQueue(), 0, nullptr, &markerEvent));
    ASSERT_GT(castToObject<Event>(markerEvent)->peekExecutionStatus(), CL_COMPLETE);
    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &buffer, 0, 1, &markerEvent, nullptr));

    ASSERT_EQ(CL_SUCCESS, clEnqueueReadBuffer(getCommandQueue(), buffer, CL_FALSE, 0, bufferSize, hostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(1u, capturingCmdList.stagingCopiesAllowedAtMemoryCopy.size());
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowedAtMemoryCopy[0]);

    EXPECT_EQ(CL_SUCCESS, clFinish(getCommandQueue()));
    clReleaseEvent(markerEvent);
}

struct EnqueueUseHostPtrBufferMapFixture : public EnqueueEventPlumbingFixture {
    Buffer *createUseHostPtrBuffer(bool zeroCopy) {
        constexpr cl_mem_flags flags = CL_MEM_READ_WRITE | CL_MEM_USE_HOST_PTR;
        auto memoryProperties = ClMemoryPropertiesHelper::createMemoryProperties(flags, 0, 0, &clDevice->getDevice());
        auto useHostPtrBuffer = new Buffer(castToObject<Context>(clContext), memoryProperties, flags, deviceAddress, hostStorage.data(), hostStorage.size(), true);
        useHostPtrBuffer->setZeroCopy(zeroCopy);
        return useHostPtrBuffer;
    }

    void mapAndUnmap(Buffer *useHostPtrBuffer) {
        capturingCmdList.clearCaptures();

        cl_int errcode = CL_INVALID_VALUE;
        auto mappedPtr = clEnqueueMapBuffer(getCommandQueue(), useHostPtrBuffer, CL_TRUE, CL_MAP_READ | CL_MAP_WRITE, 0, hostStorage.size(), 0, nullptr, nullptr, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        EXPECT_EQ(hostStorage.data(), mappedPtr);

        EXPECT_EQ(CL_SUCCESS, clEnqueueUnmapMemObject(getCommandQueue(), useHostPtrBuffer, mappedPtr, 0, nullptr, nullptr));
    }

    alignas(MemoryConstants::cacheLineSize) std::array<uint8_t, MemoryConstants::cacheLineSize> hostStorage{};
    void *deviceAddress = reinterpret_cast<void *>(0x100000);
};

TEST_F(EnqueueUseHostPtrBufferMapFixture, givenZeroCopyUseHostPtrBufferWithDeviceAddressDifferentFromHostPtrWhenMappedAndUnmappedThenNoMemoryCopyIsAppended) {
    auto useHostPtrBuffer = createUseHostPtrBuffer(true);

    mapAndUnmap(useHostPtrBuffer);

    EXPECT_FALSE(capturingCmdList.appendMemoryCopyArgs.wasCalled());
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(useHostPtrBuffer));
}

TEST_F(EnqueueUseHostPtrBufferMapFixture, givenNotZeroCopyUseHostPtrBufferWithDeviceAddressDifferentFromHostPtrWhenMappedAndUnmappedThenDataIsCopiedBothWays) {
    auto useHostPtrBuffer = createUseHostPtrBuffer(false);

    mapAndUnmap(useHostPtrBuffer);

    ASSERT_EQ(2u, capturingCmdList.appendMemoryCopyArgs.count());
    EXPECT_EQ(hostStorage.data(), capturingCmdList.appendMemoryCopyArgs[0].dstptr);
    EXPECT_EQ(deviceAddress, capturingCmdList.appendMemoryCopyArgs[0].srcptr);
    EXPECT_EQ(deviceAddress, capturingCmdList.appendMemoryCopyArgs[1].dstptr);
    EXPECT_EQ(hostStorage.data(), capturingCmdList.appendMemoryCopyArgs[1].srcptr);
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(useHostPtrBuffer));
}

TEST_F(EnqueueUseHostPtrBufferMapFixture, givenL0EventCreationFailsWhenNotZeroCopyBufferIsMappedWithOutputEventThenOutOfResourcesIsReturnedAndNothingIsAppended) {
    auto useHostPtrBuffer = createUseHostPtrBuffer(false);
    capturingCmdList.clearCaptures();
    cl_event outEvent = nullptr;
    cl_int errcode = CL_SUCCESS;
    {
        FailingEventCreationHook hook;
        EXPECT_EQ(nullptr, clEnqueueMapBuffer(getCommandQueue(), useHostPtrBuffer, CL_FALSE, CL_MAP_READ, 0, hostStorage.size(), 0, nullptr, &outEvent, &errcode));
    }

    EXPECT_EQ(CL_OUT_OF_RESOURCES, errcode);
    EXPECT_EQ(nullptr, outEvent);
    EXPECT_EQ(0u, capturingCmdList.totalCalls());
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(useHostPtrBuffer));
}

TEST_F(EnqueueUseHostPtrBufferMapFixture, givenEachBufferMapPathWhenMappedAndUnmappedWithOutputEventsThenEventsCarryMapBufferAndUnmapCommandTypes) {
    const bool zeroCopyModes[] = {true, false};
    const cl_map_flags mapFlagsList[] = {CL_MAP_READ, CL_MAP_READ | CL_MAP_WRITE, CL_MAP_WRITE_INVALIDATE_REGION};
    for (const auto zeroCopy : zeroCopyModes) {
        for (const auto mapFlags : mapFlagsList) {
            auto useHostPtrBuffer = createUseHostPtrBuffer(zeroCopy);
            cl_event mapEvent = nullptr;
            cl_int errcode = CL_INVALID_VALUE;
            auto mappedPtr = clEnqueueMapBuffer(getCommandQueue(), useHostPtrBuffer, CL_FALSE, mapFlags, 0, hostStorage.size(), 0, nullptr, &mapEvent, &errcode);
            ASSERT_EQ(CL_SUCCESS, errcode);
            ASSERT_NE(nullptr, mapEvent);
            EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_MAP_BUFFER), commandTypeOf(mapEvent));

            cl_event unmapEvent = nullptr;
            EXPECT_EQ(CL_SUCCESS, clEnqueueUnmapMemObject(getCommandQueue(), useHostPtrBuffer, mappedPtr, 0, nullptr, &unmapEvent));
            ASSERT_NE(nullptr, unmapEvent);
            EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_UNMAP_MEM_OBJECT), commandTypeOf(unmapEvent));

            EXPECT_EQ(CL_SUCCESS, clReleaseEvent(mapEvent));
            EXPECT_EQ(CL_SUCCESS, clReleaseEvent(unmapEvent));
            EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(useHostPtrBuffer));
        }
    }
}

TEST_F(EnqueueUseHostPtrBufferMapFixture, givenNotZeroCopyBufferWhenUnmappingNullPtrThenInvalidValueIsReturnedAndNothingIsAppended) {
    auto useHostPtrBuffer = createUseHostPtrBuffer(false);
    capturingCmdList.clearCaptures();

    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueUnmapMemObject(getCommandQueue(), useHostPtrBuffer, nullptr, 0, nullptr, nullptr));

    EXPECT_EQ(0u, capturingCmdList.totalCalls());
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(useHostPtrBuffer));
}

TEST_F(EnqueueUseHostPtrBufferMapFixture, givenZeroCopyBufferWhenUnmappingPointerThatWasNotMappedThenInvalidValueIsReturnedAndNothingIsAppended) {
    auto useHostPtrBuffer = createUseHostPtrBuffer(true);
    capturingCmdList.clearCaptures();

    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueUnmapMemObject(getCommandQueue(), useHostPtrBuffer, hostStorage.data(), 0, nullptr, nullptr));

    EXPECT_EQ(0u, capturingCmdList.totalCalls());
    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(useHostPtrBuffer));
}

TEST_F(EnqueueUseHostPtrBufferMapFixture, givenMappedBufferWhenUnmappedTwiceThenSecondUnmapReturnsInvalidValue) {
    auto useHostPtrBuffer = createUseHostPtrBuffer(true);
    cl_int errcode = CL_INVALID_VALUE;
    auto mappedPtr = clEnqueueMapBuffer(getCommandQueue(), useHostPtrBuffer, CL_TRUE, CL_MAP_READ, 0, hostStorage.size(), 0, nullptr, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);

    EXPECT_EQ(CL_SUCCESS, clEnqueueUnmapMemObject(getCommandQueue(), useHostPtrBuffer, mappedPtr, 0, nullptr, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueUnmapMemObject(getCommandQueue(), useHostPtrBuffer, mappedPtr, 0, nullptr, nullptr));

    EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(useHostPtrBuffer));
}

struct EnqueueImageEventPlumbingFixture : public EnqueueEventPlumbingFixture {
    void SetUp() override {
        EnqueueEventPlumbingFixture::SetUp();
        if (!clDevice->getHardwareInfo().capabilityTable.supportsImages) {
            GTEST_SKIP() << "Product does not support images";
        }
        capturingCmdList.setCmdListContext(context->getL0ContextHandle());

        cl_image_format format{CL_RGBA, CL_UNSIGNED_INT8};
        cl_image_desc desc{};
        desc.image_type = CL_MEM_OBJECT_IMAGE2D;
        desc.image_width = imageWidth;
        desc.image_height = imageHeight;

        cl_int errcode = CL_INVALID_VALUE;
        image = clCreateImage(clContext, CL_MEM_READ_WRITE, &format, &desc, nullptr, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        ASSERT_NE(nullptr, image);
    }

    void TearDown() override {
        if (image != nullptr) {
            EXPECT_EQ(CL_SUCCESS, clReleaseMemObject(image));
        }
        EnqueueEventPlumbingFixture::TearDown();
    }

    static constexpr size_t imageWidth = 4u;
    static constexpr size_t imageHeight = 4u;
    static constexpr size_t imagePixelSize = 4u;
    static constexpr std::array<size_t, 3> origin{0, 0, 0};
    static constexpr std::array<size_t, 3> region{imageWidth, imageHeight, 1};

    cl_mem image = nullptr;
    std::vector<uint8_t> imageHostData = std::vector<uint8_t>(imageWidth * imageHeight * imagePixelSize);
};

TEST_F(EnqueueImageEventPlumbingFixture, givenCommandWaitingOnUserEventNotSetWhenReadImageIsEnqueuedThenOnlyThatCopyHasStagingDisabled) {
    auto userEvent = createUserEvent();
    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &image, 0, 1, &userEvent, nullptr));

    ASSERT_EQ(CL_SUCCESS, clEnqueueReadImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));
    ASSERT_EQ(CL_SUCCESS, clSetUserEventStatus(userEvent, CL_COMPLETE));
    ASSERT_EQ(CL_SUCCESS, clEnqueueReadImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(2u, capturingCmdList.stagingCopiesAllowedAtImageCopy.size());
    EXPECT_FALSE(capturingCmdList.stagingCopiesAllowedAtImageCopy[0]);
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowedAtImageCopy[1]);
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowed);
}

TEST_F(EnqueueImageEventPlumbingFixture, givenCommandWaitingOnUserEventNotSetWhenWriteImageIsEnqueuedThenOnlyThatCopyHasStagingDisabled) {
    auto userEvent = createUserEvent();
    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &image, 0, 1, &userEvent, nullptr));

    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));
    ASSERT_EQ(CL_SUCCESS, clSetUserEventStatus(userEvent, CL_COMPLETE));
    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(2u, capturingCmdList.stagingCopiesAllowedAtImageCopy.size());
    EXPECT_FALSE(capturingCmdList.stagingCopiesAllowedAtImageCopy[0]);
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowedAtImageCopy[1]);
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowed);
}

TEST_F(EnqueueImageEventPlumbingFixture, givenCommandWaitingOnUserEventNotSetWhenMapImageIsEnqueuedThenItsCopyHasStagingDisabled) {
    auto userEvent = createUserEvent();
    ASSERT_EQ(CL_SUCCESS, clEnqueueMigrateMemObjects(getCommandQueue(), 1, &image, 0, 1, &userEvent, nullptr));

    size_t rowPitch = 0;
    cl_int errcode = CL_INVALID_VALUE;
    auto mappedPtr = clEnqueueMapImage(getCommandQueue(), image, CL_FALSE, CL_MAP_READ, origin.data(), region.data(), &rowPitch, nullptr, 0, nullptr, nullptr, &errcode);
    ASSERT_EQ(CL_SUCCESS, errcode);
    ASSERT_NE(nullptr, mappedPtr);

    ASSERT_EQ(1u, capturingCmdList.stagingCopiesAllowedAtImageCopy.size());
    EXPECT_FALSE(capturingCmdList.stagingCopiesAllowedAtImageCopy[0]);
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowed);

    ASSERT_EQ(CL_SUCCESS, clSetUserEventStatus(userEvent, CL_COMPLETE));
    EXPECT_EQ(CL_SUCCESS, clEnqueueUnmapMemObject(getCommandQueue(), image, mappedPtr, 0, nullptr, nullptr));
}

TEST_F(EnqueueImageEventPlumbingFixture, givenImageAndBufferWhenCopyImageToBufferIsEnqueuedThenOnlyThatCopyHasImageCopyOffloadDisabled) {
    ASSERT_EQ(CL_SUCCESS, clEnqueueCopyImageToBuffer(getCommandQueue(), image, buffer, origin.data(), region.data(), 0, 0, nullptr, nullptr));
    ASSERT_EQ(CL_SUCCESS, clEnqueueReadImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(2u, capturingCmdList.imageCopyOffloadAllowedAtImageCopy.size());
    EXPECT_FALSE(capturingCmdList.imageCopyOffloadAllowedAtImageCopy[0]);
    EXPECT_TRUE(capturingCmdList.imageCopyOffloadAllowedAtImageCopy[1]);
    EXPECT_TRUE(capturingCmdList.imageCopyOffloadAllowed);
}

TEST_F(EnqueueImageEventPlumbingFixture, givenImageAndBufferWhenCopyBufferToImageIsEnqueuedThenOnlyThatCopyHasImageCopyOffloadDisabled) {
    ASSERT_EQ(CL_SUCCESS, clEnqueueCopyBufferToImage(getCommandQueue(), buffer, image, 0, origin.data(), region.data(), 0, nullptr, nullptr));
    ASSERT_EQ(CL_SUCCESS, clEnqueueWriteImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(2u, capturingCmdList.imageCopyOffloadAllowedAtImageCopy.size());
    EXPECT_FALSE(capturingCmdList.imageCopyOffloadAllowedAtImageCopy[0]);
    EXPECT_TRUE(capturingCmdList.imageCopyOffloadAllowedAtImageCopy[1]);
    EXPECT_TRUE(capturingCmdList.imageCopyOffloadAllowed);
}

TEST_F(EnqueueImageEventPlumbingFixture, givenUserEventNotSetButNotADependencyWhenReadImageIsEnqueuedThenStagingCopiesAreAllowed) {
    createUserEvent();

    ASSERT_EQ(CL_SUCCESS, clEnqueueReadImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));

    ASSERT_EQ(1u, capturingCmdList.stagingCopiesAllowedAtImageCopy.size());
    EXPECT_TRUE(capturingCmdList.stagingCopiesAllowedAtImageCopy[0]);
}

TEST_F(EnqueueImageEventPlumbingFixture, givenCommandListReturningErrorWhenBlockingReadImageEnqueuedThenErrorMappedAndQueueIsNotSynchronized) {
    capturingCmdList.appendImageCopyToMemoryExtResult = ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;

    EXPECT_EQ(CL_OUT_OF_RESOURCES, clEnqueueReadImage(getCommandQueue(), image, CL_TRUE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));
    EXPECT_EQ(1u, capturingCmdList.stagingCopiesAllowedAtImageCopy.size());
    EXPECT_FALSE(capturingCmdList.hostSynchronizeArgs.wasCalled());
}

TEST_F(EnqueueImageEventPlumbingFixture, givenCommandListReturningErrorWhenBlockingWriteImageEnqueuedThenErrorMappedAndQueueIsNotSynchronized) {
    capturingCmdList.appendImageCopyFromMemoryExtResult = ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;

    EXPECT_EQ(CL_OUT_OF_RESOURCES, clEnqueueWriteImage(getCommandQueue(), image, CL_TRUE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));
    EXPECT_EQ(1u, capturingCmdList.appendImageCopyFromMemoryExtArgs.count());
    EXPECT_FALSE(capturingCmdList.hostSynchronizeArgs.wasCalled());
}

TEST_F(EnqueueImageEventPlumbingFixture, givenBlockingReadImageWhenEnqueuedThenHostSynchronizeFollowsTheCopy) {
    EXPECT_EQ(CL_SUCCESS, clEnqueueReadImage(getCommandQueue(), image, CL_TRUE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));
    EXPECT_EQ(1u, capturingCmdList.stagingCopiesAllowedAtImageCopy.size());
    EXPECT_EQ(1u, capturingCmdList.hostSynchronizeArgs.count());
}

TEST_F(EnqueueImageEventPlumbingFixture, givenBlockingWriteImageWhenEnqueuedThenHostSynchronizeFollowsTheCopy) {
    EXPECT_EQ(CL_SUCCESS, clEnqueueWriteImage(getCommandQueue(), image, CL_TRUE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, nullptr));
    EXPECT_EQ(1u, capturingCmdList.appendImageCopyFromMemoryExtArgs.count());
    EXPECT_EQ(1u, capturingCmdList.hostSynchronizeArgs.count());
}

TEST_F(EnqueueImageEventPlumbingFixture, givenImageWhenCopyImageEnqueuedThenImageCopyRegionIsAppended) {
    EXPECT_EQ(CL_SUCCESS, clEnqueueCopyImage(getCommandQueue(), image, image, origin.data(), origin.data(), region.data(), 0, nullptr, nullptr));
    EXPECT_EQ(1u, capturingCmdList.appendImageCopyRegionArgs.count());
}

TEST_F(EnqueueImageEventPlumbingFixture, givenL0EventCreationFailsWhenEnqueuingImageCommandsWithOutputEventThenOutOfResourcesIsReturnedAndNothingIsAppended) {
    const std::array<uint32_t, 4> fillColor{};
    FailingEventCreationHook::expectEachEnqueueFailsWithOutOfResourcesAndNoEvent({
        [&](cl_event *event) { return clEnqueueReadImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueWriteImage(getCommandQueue(), image, CL_FALSE, origin.data(), region.data(), 0, 0, imageHostData.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueFillImage(getCommandQueue(), image, fillColor.data(), origin.data(), region.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueCopyImage(getCommandQueue(), image, image, origin.data(), origin.data(), region.data(), 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueCopyImageToBuffer(getCommandQueue(), image, buffer, origin.data(), region.data(), 0, 0, nullptr, event); },
        [&](cl_event *event) { return clEnqueueCopyBufferToImage(getCommandQueue(), buffer, image, 0, origin.data(), region.data(), 0, nullptr, event); },
        [&](cl_event *event) {
            size_t rowPitch = 0;
            cl_int errcode = CL_SUCCESS;
            EXPECT_EQ(nullptr, clEnqueueMapImage(getCommandQueue(), image, CL_FALSE, CL_MAP_READ, origin.data(), region.data(), &rowPitch, nullptr, 0, nullptr, event, &errcode));
            return errcode;
        },
    });
    EXPECT_EQ(0u, capturingCmdList.totalCalls());
}

TEST_F(EnqueueImageEventPlumbingFixture, givenEachImageMapPathWhenMappedAndUnmappedWithOutputEventsThenEventsCarryMapImageAndUnmapCommandTypes) {
    const cl_map_flags mapFlagsList[] = {CL_MAP_READ, CL_MAP_WRITE, CL_MAP_WRITE_INVALIDATE_REGION};
    for (const auto mapFlags : mapFlagsList) {
        size_t rowPitch = 0;
        cl_event mapEvent = nullptr;
        cl_int errcode = CL_INVALID_VALUE;
        auto mappedPtr = clEnqueueMapImage(getCommandQueue(), image, CL_FALSE, mapFlags, origin.data(), region.data(), &rowPitch, nullptr, 0, nullptr, &mapEvent, &errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        ASSERT_NE(nullptr, mapEvent);
        EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_MAP_IMAGE), commandTypeOf(mapEvent));

        cl_event unmapEvent = nullptr;
        EXPECT_EQ(CL_SUCCESS, clEnqueueUnmapMemObject(getCommandQueue(), image, mappedPtr, 0, nullptr, &unmapEvent));
        ASSERT_NE(nullptr, unmapEvent);
        EXPECT_EQ(static_cast<cl_command_type>(CL_COMMAND_UNMAP_MEM_OBJECT), commandTypeOf(unmapEvent));

        EXPECT_EQ(CL_SUCCESS, clReleaseEvent(mapEvent));
        EXPECT_EQ(CL_SUCCESS, clReleaseEvent(unmapEvent));
    }
}

TEST_F(EnqueueImageEventPlumbingFixture, givenImageWhenUnmappingNullPtrThenInvalidValueIsReturnedAndNothingIsAppended) {
    capturingCmdList.clearCaptures();

    EXPECT_EQ(CL_INVALID_VALUE, clEnqueueUnmapMemObject(getCommandQueue(), image, nullptr, 0, nullptr, nullptr));

    EXPECT_EQ(0u, capturingCmdList.totalCalls());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
