/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_buffer.h"
#include "level_zero/api/opencl/test/common/fixtures/capturing_context.h"
#include "level_zero/api/opencl/test/unit_tests/sharings/gl/linux/gl_sharing_linux_fixture.h"

#include "CL/cl.h"

namespace NEO {
namespace LEO {
namespace ult {

struct LeoGlBufferLinuxTest : public LeoGlSharingLinuxFixture<CapturingContext> {
    void SetUp() override {
        getDriverHandleCallBase = true;
        LeoGlSharingLinuxFixture<CapturingContext>::SetUp();
    }

    Buffer *createSharedGlBuffer() {
        return GlBuffer::createSharedGlBuffer(leoContext.get(), CL_MEM_READ_WRITE, glBufferId, &retCode);
    }

    static constexpr unsigned int glBufferId = 1u;
    cl_int retCode = CL_SUCCESS;
};

TEST_F(LeoGlBufferLinuxTest, givenNewGlBufferWhenCreatingSharedGlBufferThenBufferOwnsExportedFdAndItIsNotClosed) {
    auto buffer = createSharedGlBuffer();

    ASSERT_NE(nullptr, buffer);
    EXPECT_EQ(CL_SUCCESS, retCode);
    EXPECT_EQ(static_cast<osHandle>(StubGlSharingFunctionsLinux::exportedFd), buffer->getGraphicsAllocation(clDevice->getRootDeviceIndex())->peekSharedHandle());
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceFd, SysCalls::closeFuncArgPassed);

    buffer->release();
}

TEST_F(LeoGlBufferLinuxTest, givenAlreadySharedGlBufferWhenCreatingSharedGlBufferAgainThenAllocationIsReusedAndNewExportedFdIsClosed) {
    auto firstBuffer = createSharedGlBuffer();
    ASSERT_NE(nullptr, firstBuffer);
    SysCalls::closeFuncCalled = 0u;
    constexpr int secondExportedFd = 22;
    VariableBackup<int> exportedFdBackup(&StubGlSharingFunctionsLinux::exportedFd);
    StubGlSharingFunctionsLinux::exportedFd = secondExportedFd;

    auto secondBuffer = createSharedGlBuffer();

    ASSERT_NE(nullptr, secondBuffer);
    EXPECT_EQ(CL_SUCCESS, retCode);
    const auto rootDeviceIndex = clDevice->getRootDeviceIndex();
    EXPECT_EQ(firstBuffer->getGraphicsAllocation(rootDeviceIndex), secondBuffer->getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(secondExportedFd, SysCalls::closeFuncArgPassed);

    secondBuffer->release();
    firstBuffer->release();
}

TEST_F(LeoGlBufferLinuxTest, givenImportFailsWhenCreatingSharedGlBufferThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    auto memoryManager = static_cast<MockMemoryManager *>(clDevice->getDevice().getMemoryManager());
    VariableBackup<uint32_t> failingRootDeviceIndexBackup(&memoryManager->createGraphicsAllocationFromSharedHandleFailingRootDeviceIndex, clDevice->getRootDeviceIndex());

    EXPECT_EQ(nullptr, createSharedGlBuffer());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    EXPECT_EQ(StubGlSharingFunctionsLinux::fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
    EXPECT_EQ(StubGlSharingFunctionsLinux::exportedFd, SysCalls::closeFuncArgPassed);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
