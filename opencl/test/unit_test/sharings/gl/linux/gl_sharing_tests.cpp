/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/array_count.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/test.h"

#include "opencl/source/command_queue/command_queue.h"
#include "opencl/source/event/user_event.h"
#include "opencl/source/mem_obj/buffer.h"
#include "opencl/source/mem_obj/image.h"
#include "opencl/source/sharings/gl/cl_gl_api_intel.h"
#include "opencl/source/sharings/gl/gl_arb_sync_event.h"
#include "opencl/source/sharings/gl/gl_buffer.h"
#include "opencl/source/sharings/gl/gl_context_guard.h"
#include "opencl/source/sharings/gl/gl_sync_event.h"
#include "opencl/source/sharings/gl/gl_texture.h"
#include "opencl/source/sharings/gl/linux/gl_sharing_linux.h"
#include "opencl/source/sharings/gl/linux/include/gl_types.h"
#include "opencl/source/sharings/sharing.h"
#include "opencl/test/unit_test/mocks/gl/linux/mock_gl_arb_sync_event_linux.h"
#include "opencl/test/unit_test/mocks/gl/linux/mock_gl_sharing_linux.h"
#include "opencl/test/unit_test/mocks/mock_async_event_handler.h"
#include "opencl/test/unit_test/mocks/mock_cl_device.h"
#include "opencl/test/unit_test/mocks/mock_command_queue.h"
#include "opencl/test/unit_test/mocks/mock_context.h"
#include "opencl/test/unit_test/mocks/mock_event.h"

#include "drm_fourcc.h"

using namespace NEO;

class GlSharingTests : public ::testing::Test {
  public:
    void SetUp() override {
        rootDeviceIndex = context.getDevice(0)->getRootDeviceIndex();
        mockGlSharingFunctions = mockGlSharing->sharingFunctions.release();
        context.setSharingFunctions(mockGlSharingFunctions);

        mockGlSharing->bufferInfoOutput.globalShareHandle = bufferId;
        mockGlSharing->bufferInfoOutput.bufferSize = 4096u;
        mockGlSharing->uploadDataToBufferInfo();
    }

    uint32_t rootDeviceIndex;
    MockContext context;
    std::unique_ptr<MockGlSharing> mockGlSharing = std::make_unique<MockGlSharing>();
    GlSharingFunctionsMock *mockGlSharingFunctions;
    unsigned int bufferId = 1u;
    VariableBackup<uint32_t> closeFuncCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<int> closeFuncArgPassedBackup{&SysCalls::closeFuncArgPassed, 0};
};

TEST(APIclCreateEventFromGLsyncKHR, givenInvalidContexWhenCreateThenReturnError) {
    cl_int retVal = CL_SUCCESS;
    cl_GLsync sync = {0};

    auto event = clCreateEventFromGLsyncKHR(nullptr, sync, &retVal);
    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);
    EXPECT_EQ(nullptr, event);
}

using clGetSupportedGLTextureFormatsINTELTests = GlSharingTests;

TEST_F(clGetSupportedGLTextureFormatsINTELTests, givenContextWithoutGlSharingWhenGettingFormatsThenInvalidContextErrorIsReturned) {
    MockContext context;

    auto retVal = clGetSupportedGLTextureFormatsINTEL(&context, CL_MEM_READ_WRITE, CL_MEM_OBJECT_IMAGE2D, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_CONTEXT, retVal);
}

TEST_F(clGetSupportedGLTextureFormatsINTELTests, givenValidInputsWhenGettingFormatsThenSuccesAndValidFormatsAreReturned) {
    cl_uint numFormats = 0;
    cl_GLenum glFormats[2] = {};
    auto glFormatsCount = static_cast<cl_uint>(arrayCount(glFormats));

    auto retVal = clGetSupportedGLTextureFormatsINTEL(&context, CL_MEM_READ_WRITE, CL_MEM_OBJECT_IMAGE2D,
                                                      glFormatsCount, glFormats, &numFormats);
    EXPECT_EQ(CL_SUCCESS, retVal);

    EXPECT_NE(0u, numFormats);

    for (uint32_t i = 0; i < glFormatsCount; i++) {
        EXPECT_NE(GlSharing::glToCLFormats.end(), GlSharing::glToCLFormats.find(glFormats[i]));
    }
}

class GlBufferWithGraphicsAllocationCreation : public GlBuffer {
  public:
    using GlBuffer::createGraphicsAllocation;
};

TEST_F(GlSharingTests, givenSharedHandleAllocationWithGmmAndGmmResourceInfoWhenGraphicsAllocationIsCreatedThenGmmOfSharedHandleAllocationIsReplaced) {
    MockMemoryManager memoryManager(*context.getDevice(0)->getExecutionEnvironment());
    memoryManager.setGmmInSharedHandleAllocation = true;
    VariableBackup<MemoryManager *> memoryManagerBackup(&context.memoryManager, &memoryManager);

    auto gmmWithGlResourceInfo = std::make_unique<MockGmm>(context.getDevice(0)->getGmmHelper());
    CL_GL_BUFFER_INFO bufferInfo = mockGlSharing->bufferInfoOutput;
    bufferInfo.pGmmResInfo = gmmWithGlResourceInfo->gmmResourceInfo->peekGmmResourceInfo();

    auto graphicsAllocation = GlBufferWithGraphicsAllocationCreation::createGraphicsAllocation(&context, bufferId, bufferInfo);
    ASSERT_NE(nullptr, graphicsAllocation);
    ASSERT_NE(nullptr, memoryManager.sharedHandleAllocationGmm);
    ASSERT_NE(nullptr, graphicsAllocation->getDefaultGmm());
    EXPECT_NE(memoryManager.sharedHandleAllocationGmm, graphicsAllocation->getDefaultGmm());
    EXPECT_NE(nullptr, graphicsAllocation->getDefaultGmm()->gmmResourceInfo->peekHandle());

    mockGlSharingFunctions->graphicsAllocationsForGlBufferReuse.clear();
    memoryManager.freeGraphicsMemory(graphicsAllocation);
}

TEST_F(GlSharingTests, givenSharedHandleAllocationWithGmmAndNoGmmResourceInfoWhenGraphicsAllocationIsCreatedThenGmmOfSharedHandleAllocationIsReplaced) {
    MockMemoryManager memoryManager(*context.getDevice(0)->getExecutionEnvironment());
    memoryManager.setGmmInSharedHandleAllocation = true;
    VariableBackup<MemoryManager *> memoryManagerBackup(&context.memoryManager, &memoryManager);

    CL_GL_BUFFER_INFO bufferInfo = mockGlSharing->bufferInfoOutput;
    bufferInfo.pGmmResInfo = nullptr;

    auto graphicsAllocation = GlBufferWithGraphicsAllocationCreation::createGraphicsAllocation(&context, bufferId, bufferInfo);
    ASSERT_NE(nullptr, graphicsAllocation);
    ASSERT_NE(nullptr, memoryManager.sharedHandleAllocationGmm);
    ASSERT_NE(nullptr, graphicsAllocation->getDefaultGmm());
    EXPECT_NE(memoryManager.sharedHandleAllocationGmm, graphicsAllocation->getDefaultGmm());
    const auto *resourceDesc = &graphicsAllocation->getDefaultGmm()->resourceCreateDesc;
    EXPECT_EQ(GmmResourceUsageType::unknown, resourceDesc->usage);

    mockGlSharingFunctions->graphicsAllocationsForGlBufferReuse.clear();
    memoryManager.freeGraphicsMemory(graphicsAllocation);
}

TEST_F(GlSharingTests, givenAllocationOfGlBufferInReuseListWhenGraphicsAllocationIsCreatedAgainThenAllocationIsReusedAndNewSharedHandleIsClosed) {
    MockMemoryManager memoryManager(*context.getDevice(0)->getExecutionEnvironment());
    SysCalls::closeFuncCalled = 0u;
    VariableBackup<MemoryManager *> memoryManagerBackup(&context.memoryManager, &memoryManager);
    CL_GL_BUFFER_INFO bufferInfo = mockGlSharing->bufferInfoOutput;
    auto graphicsAllocation = GlBufferWithGraphicsAllocationCreation::createGraphicsAllocation(&context, bufferId, bufferInfo);
    ASSERT_NE(nullptr, graphicsAllocation);
    constexpr unsigned int secondSharedHandle = 2u;
    bufferInfo.globalShareHandle = secondSharedHandle;

    auto reusedGraphicsAllocation = GlBufferWithGraphicsAllocationCreation::createGraphicsAllocation(&context, bufferId, bufferInfo);

    EXPECT_EQ(graphicsAllocation, reusedGraphicsAllocation);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(static_cast<int>(secondSharedHandle), SysCalls::closeFuncArgPassed);

    mockGlSharingFunctions->graphicsAllocationsForGlBufferReuse.clear();
    memoryManager.freeGraphicsMemory(graphicsAllocation);
}

TEST_F(GlSharingTests, givenImportOfGlBufferFailsWhenGraphicsAllocationIsCreatedThenSharedHandleIsClosed) {
    MockMemoryManager memoryManager(*context.getDevice(0)->getExecutionEnvironment());
    SysCalls::closeFuncCalled = 0u;
    memoryManager.createGraphicsAllocationFromSharedHandleFailingRootDeviceIndex = rootDeviceIndex;
    VariableBackup<MemoryManager *> memoryManagerBackup(&context.memoryManager, &memoryManager);
    CL_GL_BUFFER_INFO bufferInfo = mockGlSharing->bufferInfoOutput;

    EXPECT_EQ(nullptr, GlBufferWithGraphicsAllocationCreation::createGraphicsAllocation(&context, bufferId, bufferInfo));

    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(static_cast<int>(bufferInfo.globalShareHandle), SysCalls::closeFuncArgPassed);
    EXPECT_TRUE(mockGlSharingFunctions->graphicsAllocationsForGlBufferReuse.empty());
}

struct GlTextureExportedFdTests : public GlSharingTests {
    void SetUp() override {
        GlSharingTests::SetUp();
        mockGlSharingFunctions->setHandles(CL_EGL_DISPLAY_KHR, GLContext{}, GLContext{}, GLDisplay{});
        mockGlSharingFunctions->setGLInteropFlushObjectsMock(&flushObjectsStub);
        mockGlSharingFunctions->setGLInteropExportObjectMock(&exportObjectStub);
    }

    static int flushObjectsStub(EGLDisplay, EGLContext, unsigned, mesa_glinterop_export_in *, mesa_glinterop_flush_out *out) {
        *out->fence_fd = fenceFd;
        return MESA_GLINTEROP_SUCCESS;
    }

    static int failingFlushObjectsStub(EGLDisplay, EGLContext, unsigned, mesa_glinterop_export_in *, mesa_glinterop_flush_out *) {
        return MESA_GLINTEROP_INVALID_OPERATION;
    }

    static int exportObjectStub(EGLDisplay, EGLContext, mesa_glinterop_export_in *, mesa_glinterop_export_out *out) {
        out->dmabuf_fd = exportedFd;
        out->internal_format = internalFormat;
        out->modifier = modifier;
        return MESA_GLINTEROP_SUCCESS;
    }

    Image *createSharedGlTexture() {
        return GlTexture::createSharedGlTexture(&context, CL_MEM_READ_WRITE, GL_TEXTURE_2D, 0, 1u, &retCode);
    }

    void expectExportedFdClosed() {
        EXPECT_EQ(fenceAndExportedFdCloseCount, SysCalls::closeFuncCalled);
        EXPECT_EQ(exportedFd, SysCalls::closeFuncArgPassed);
    }

    static constexpr int fenceFd = 20;
    static constexpr int exportedFd = 21;
    static constexpr uint32_t fenceAndExportedFdCloseCount = 2;
    inline static unsigned internalFormat = GL_RGBA8;
    inline static uint64_t modifier = DRM_FORMAT_MOD_LINEAR;

    cl_int retCode = CL_SUCCESS;
};

TEST_F(GlTextureExportedFdTests, givenUnsupportedModifierWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<uint64_t> modifierBackup(&modifier, DRM_FORMAT_MOD_INVALID);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    expectExportedFdClosed();
}

TEST_F(GlTextureExportedFdTests, givenUnsupportedFormatWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<unsigned> internalFormatBackup(&internalFormat, 0u);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    expectExportedFdClosed();
}

TEST_F(GlTextureExportedFdTests, givenFormatWithoutSurfaceFormatForFlagsWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    VariableBackup<unsigned> internalFormatBackup(&internalFormat, GL_SRGB8_ALPHA8);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    expectExportedFdClosed();
}

TEST_F(GlTextureExportedFdTests, givenImportFailsWhenCreatingSharedGlTextureThenExportedFdIsClosedAndInvalidGlObjectIsReturned) {
    MockMemoryManager memoryManager(*context.getDevice(0)->getExecutionEnvironment());
    SysCalls::closeFuncCalled = 0u;
    memoryManager.createGraphicsAllocationFromSharedHandleFailingRootDeviceIndex = rootDeviceIndex;
    VariableBackup<MemoryManager *> memoryManagerBackup(&context.memoryManager, &memoryManager);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_GL_OBJECT, retCode);
    expectExportedFdClosed();
}

TEST_F(GlTextureExportedFdTests, givenFlushFailsWhenCreatingSharedGlTextureThenNoFdIsClosedAndMesaErrorIsReturned) {
    mockGlSharingFunctions->setGLInteropFlushObjectsMock(&failingFlushObjectsStub);

    EXPECT_EQ(nullptr, createSharedGlTexture());

    EXPECT_EQ(CL_INVALID_OPERATION, retCode);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}
