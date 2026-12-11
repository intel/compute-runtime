/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_capture_fixture.h"
#include "level_zero/api/opencl/test/common/fixtures/mock_sharing_handler.h"

#include "CL/cl.h"
#include "CL/cl_gl.h"

namespace NEO {
namespace LEO {
namespace ult {

struct CommandQueueSharingTest : public Test<LeoCaptureFixture> {
    void SetUp() override {
        Test<LeoCaptureFixture>::SetUp();
        sharedBuffer = createBuffer(64);
        plainBuffer = createBuffer(64);
        ASSERT_NE(nullptr, getSharedMemObj()->getGraphicsAllocation(clDevice->getDevice().getRootDeviceIndex()));
        sharingHandler = new MockSharingHandler();
        getSharedMemObj()->setSharingHandler(sharingHandler);
    }

    void TearDown() override {
        getSharedMemObj()->setSharingHandler(nullptr);
        clReleaseMemObject(sharedBuffer);
        clReleaseMemObject(plainBuffer);
        Test<LeoCaptureFixture>::TearDown();
    }

    MemObj *getSharedMemObj() const { return castToObject<MemObj>(sharedBuffer); }

    cl_int acquire(cl_uint numObjects, const cl_mem *memObjects) {
        return commandQueue->enqueueAcquireSharedObjects(numObjects, memObjects, 0, nullptr, nullptr, CL_COMMAND_ACQUIRE_GL_OBJECTS);
    }

    cl_int release(cl_uint numObjects, const cl_mem *memObjects) {
        return commandQueue->enqueueReleaseSharedObjects(numObjects, memObjects, 0, nullptr, nullptr, CL_COMMAND_RELEASE_GL_OBJECTS);
    }

    void runLastHostFunction() {
        ASSERT_TRUE(capturingCmdList.appendHostFunctionArgs.wasCalled());
        const auto &args = capturingCmdList.appendHostFunctionArgs[capturingCmdList.appendHostFunctionArgs.count() - 1];
        args.hostFunction(args.userData);
    }

    DebugManagerStateRestore restorer;
    MockSharingHandler *sharingHandler = nullptr;
    cl_mem sharedBuffer = nullptr;
    cl_mem plainBuffer = nullptr;
};

TEST_F(CommandQueueSharingTest, givenInPlaceModeWhenAcquiringAndReleasingSharedObjectThenSharingIsSynchronizedAndBarriersAreAppended) {
    debugManager.flags.LeoInPlaceSharingAcquireRelease.set(1);

    EXPECT_EQ(CL_SUCCESS, acquire(1, &sharedBuffer));
    EXPECT_EQ(1u, getSharedMemObj()->acquireCount.load());
    EXPECT_EQ(1u, sharingHandler->synchronizeObjectCalled);
    EXPECT_EQ(1u, capturingCmdList.appendBarrierArgs.count());

    EXPECT_EQ(CL_SUCCESS, release(1, &sharedBuffer));
    EXPECT_EQ(0u, getSharedMemObj()->acquireCount.load());
    EXPECT_EQ(1u, sharingHandler->releaseResourceCalled);
    EXPECT_EQ(2u, capturingCmdList.appendBarrierArgs.count());
    EXPECT_FALSE(capturingCmdList.appendHostFunctionArgs.wasCalled());
}

TEST_F(CommandQueueSharingTest, givenHostFunctionModeWhenAcquiringAndReleasingSharedObjectThenAppendedHostFunctionsSynchronizeSharing) {
    debugManager.flags.LeoInPlaceSharingAcquireRelease.set(0);

    EXPECT_EQ(CL_SUCCESS, acquire(1, &sharedBuffer));
    EXPECT_EQ(1u, getSharedMemObj()->acquireCount.load());
    EXPECT_EQ(0u, sharingHandler->synchronizeObjectCalled);
    runLastHostFunction();
    EXPECT_EQ(1u, sharingHandler->synchronizeObjectCalled);

    EXPECT_EQ(CL_SUCCESS, release(1, &sharedBuffer));
    EXPECT_EQ(0u, getSharedMemObj()->acquireCount.load());
    EXPECT_EQ(0u, sharingHandler->releaseResourceCalled);
    runLastHostFunction();
    EXPECT_EQ(1u, sharingHandler->releaseResourceCalled);

    EXPECT_EQ(2u, capturingCmdList.appendHostFunctionArgs.count());
    EXPECT_FALSE(capturingCmdList.appendBarrierArgs.wasCalled());
}

TEST_F(CommandQueueSharingTest, givenInPlaceModeAndObjectWithoutSharingHandlerWhenAcquiringOrReleasingThenInvalidMemObjectIsReturned) {
    debugManager.flags.LeoInPlaceSharingAcquireRelease.set(1);

    EXPECT_EQ(CL_INVALID_MEM_OBJECT, acquire(1, &plainBuffer));
    EXPECT_EQ(CL_INVALID_MEM_OBJECT, release(1, &plainBuffer));
    EXPECT_FALSE(capturingCmdList.appendBarrierArgs.wasCalled());
}

TEST_F(CommandQueueSharingTest, givenInPlaceModeAndObjectListNotMatchingObjectCountWhenAcquiringOrReleasingThenInvalidValueIsReturned) {
    debugManager.flags.LeoInPlaceSharingAcquireRelease.set(1);

    EXPECT_EQ(CL_INVALID_VALUE, acquire(1, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, release(1, nullptr));
    EXPECT_EQ(CL_INVALID_VALUE, acquire(0, &sharedBuffer));
    EXPECT_EQ(CL_INVALID_VALUE, release(0, &sharedBuffer));
    EXPECT_EQ(0u, getSharedMemObj()->acquireCount.load());
    EXPECT_FALSE(capturingCmdList.appendBarrierArgs.wasCalled());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
