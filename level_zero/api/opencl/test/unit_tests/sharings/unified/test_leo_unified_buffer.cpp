/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/debug_manager_state_restore.h"

#include "level_zero/api/opencl/source/mem_obj/leo_buffer.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_buffer.h"
#include "level_zero/api/opencl/source/sharings/unified/leo_unified_sharing.h"
#include "level_zero/api/opencl/test/unit_tests/sharings/unified/unified_sharing_fixture.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"

namespace NEO {
namespace LEO {
namespace ult {

struct UnifiedBufferTest : public UnifiedSharingFixture {
    void SetUp() override {
        // The import target must be its own allocation: a pooled chunk shares the pool's SVM data, which the buffer frees.
        debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
        UnifiedSharingFixture::SetUp();
        leoContext->registerSharing(new UnifiedSharingFunctions());
    }

    void *allocateImportTarget() {
        ze_device_mem_alloc_desc_t deviceAllocDesc{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
        void *ptr = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeMemAllocDevice(context->toHandle(), &deviceAllocDesc, memorySize, 0, device->toHandle(), &ptr));
        return ptr;
    }

    DebugManagerStateRestore restorer;
};

TEST_F(UnifiedBufferTest, givenLinuxFdHandleWhenCreatingSharedUnifiedBufferThenFileDescriptorIsImportedOnDefaultDeviceAndUnifiedBufferHandlerIsAttached) {
    capturingContext->allocDeviceMemPtr = allocateImportTarget();
    cl_int errcode = CL_INVALID_VALUE;

    auto buffer = UnifiedBuffer::createSharedUnifiedBuffer(leoContext.get(), CL_MEM_READ_WRITE, description(UnifiedSharingHandleType::linuxFd), &errcode);

    ASSERT_NE(nullptr, buffer);
    EXPECT_EQ(CL_SUCCESS, errcode);
    auto sharingHandler = buffer->peekSharingHandler();
    ASSERT_NE(nullptr, sharingHandler);
    EXPECT_EQ(UnifiedSharingHandleType::linuxFd, static_cast<UnifiedSharing *>(sharingHandler)->getExternalMemoryType());
    ASSERT_EQ(1u, capturingContext->allocDeviceMemArgs.count());
    const auto &args = capturingContext->allocDeviceMemArgs[0];
    EXPECT_EQ(clDevice->getL0Handle(), args.hDevice);
    EXPECT_EQ(memorySize, args.size);
    EXPECT_TRUE(args.fdImport);
    EXPECT_FALSE(args.win32Import);
    EXPECT_EQ(0x10, args.fd);

    buffer->release();
}

TEST_F(UnifiedBufferTest, givenWin32HandleWhenCreatingSharedUnifiedBufferThenWin32HandleIsImportedWithoutNameOnDefaultDeviceAndUnifiedBufferHandlerIsAttached) {
    capturingContext->allocDeviceMemPtr = allocateImportTarget();
    cl_int errcode = CL_INVALID_VALUE;

    auto buffer = UnifiedBuffer::createSharedUnifiedBuffer(leoContext.get(), CL_MEM_READ_WRITE, description(UnifiedSharingHandleType::win32Nt), &errcode);

    ASSERT_NE(nullptr, buffer);
    EXPECT_EQ(CL_SUCCESS, errcode);
    auto sharingHandler = buffer->peekSharingHandler();
    ASSERT_NE(nullptr, sharingHandler);
    EXPECT_EQ(UnifiedSharingHandleType::win32Nt, static_cast<UnifiedSharing *>(sharingHandler)->getExternalMemoryType());
    ASSERT_EQ(1u, capturingContext->allocDeviceMemArgs.count());
    const auto &args = capturingContext->allocDeviceMemArgs[0];
    EXPECT_EQ(clDevice->getL0Handle(), args.hDevice);
    EXPECT_EQ(memorySize, args.size);
    EXPECT_TRUE(args.win32Import);
    EXPECT_FALSE(args.fdImport);
    EXPECT_EQ(reinterpret_cast<void *>(0x10), args.win32Handle);
    EXPECT_EQ(nullptr, args.win32Name);

    buffer->release();
}

TEST_F(UnifiedBufferTest, givenImportFailureWhenCreatingSharedUnifiedBufferThenInvalidMemObjectIsReturned) {
    capturingContext->allocDeviceMemResult = ZE_RESULT_ERROR_INVALID_ARGUMENT;
    cl_int errcode = CL_SUCCESS;

    auto buffer = UnifiedBuffer::createSharedUnifiedBuffer(leoContext.get(), CL_MEM_READ_WRITE, description(UnifiedSharingHandleType::linuxFd), &errcode);

    EXPECT_EQ(nullptr, buffer);
    EXPECT_EQ(CL_INVALID_MEM_OBJECT, errcode);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
