/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

namespace NEO {
namespace LEO {
namespace ult {

TEST(CommandQueuePropertiesTests, givenNullPropertiesWhenGettingQueueFlagsThenReturnsZero) {
    EXPECT_EQ(0u, CommandQueue::getQueueFlags(PropertyList<cl_queue_properties>{nullptr}));
}

TEST(CommandQueuePropertiesTests, givenProfilingEnabledWhenGettingQueueFlagsThenReturnsProfilingFlag) {
    cl_queue_properties props[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_PROFILING_ENABLE, 0};
    EXPECT_EQ(static_cast<cl_command_queue_properties>(CL_QUEUE_PROFILING_ENABLE), CommandQueue::getQueueFlags(PropertyList{props}));
}

TEST(CommandQueuePropertiesTests, givenFlagsAfterOtherPropertiesWhenGettingQueueFlagsThenFlagsAreReturned) {
    cl_queue_properties props[] = {CL_QUEUE_FAMILY_INTEL, 5, CL_QUEUE_PROPERTIES, CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE, 0};
    EXPECT_EQ(static_cast<cl_command_queue_properties>(CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE), CommandQueue::getQueueFlags(PropertyList{props}));
}

TEST(CommandQueuePropertiesTests, givenEmptyPropertiesWhenGettingQueueFlagsThenReturnsZero) {
    cl_queue_properties props[] = {0};
    EXPECT_EQ(0u, CommandQueue::getQueueFlags(PropertyList{props}));
}

TEST(InPlaceSharingAcquireReleaseTests, givenDefaultDebugFlagWhenCheckingInPlaceModeThenGlSharingUsesItInPlace) {
    DebugManagerStateRestore debugRestorer;
    debugManager.flags.LeoInPlaceSharingAcquireRelease.set(-1);

    EXPECT_TRUE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_ACQUIRE_GL_OBJECTS));
    EXPECT_TRUE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_RELEASE_GL_OBJECTS));

    EXPECT_FALSE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_ACQUIRE_EXTERNAL_MEM_OBJECTS_KHR));
    EXPECT_FALSE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_RELEASE_EXTERNAL_MEM_OBJECTS_KHR));
}

TEST(InPlaceSharingAcquireReleaseTests, givenDebugFlagSetToZeroWhenCheckingInPlaceModeThenNoSharingUsesItInPlace) {
    DebugManagerStateRestore debugRestorer;
    debugManager.flags.LeoInPlaceSharingAcquireRelease.set(0);

    EXPECT_FALSE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_ACQUIRE_GL_OBJECTS));
    EXPECT_FALSE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_RELEASE_GL_OBJECTS));
    EXPECT_FALSE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_ACQUIRE_EXTERNAL_MEM_OBJECTS_KHR));
}

TEST(InPlaceSharingAcquireReleaseTests, givenDebugFlagSetToOneWhenCheckingInPlaceModeThenEverySharingUsesItInPlace) {
    DebugManagerStateRestore debugRestorer;
    debugManager.flags.LeoInPlaceSharingAcquireRelease.set(1);

    EXPECT_TRUE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_ACQUIRE_GL_OBJECTS));
    EXPECT_TRUE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_RELEASE_GL_OBJECTS));
    EXPECT_TRUE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_ACQUIRE_EXTERNAL_MEM_OBJECTS_KHR));
    EXPECT_TRUE(CommandQueue::isInPlaceSharingAcquireReleaseEnabled(CL_COMMAND_RELEASE_EXTERNAL_MEM_OBJECTS_KHR));
}

} // namespace ult
} // namespace LEO
} // namespace NEO
