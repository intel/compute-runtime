/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/encode_surface_state.h"
#include "shared/source/command_stream/csr_definitions.h"
#include "shared/source/command_stream/transfer_direction.h"
#include "shared/source/helpers/append_operations.h"
#include "shared/source/helpers/engine_group_types.h"
#include "shared/source/helpers/register_offsets.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/utilities/staging_buffer_manager.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/cmd_parse/hw_parse.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/builtin/builtin_functions_lib.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdlist/cmdlist_hw.h"
#include "level_zero/core/source/cmdlist/cmdlist_hw_immediate.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/image/image_hw.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"
#include "level_zero/core/test/unit_tests/fixtures/cmdlist_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/cmdlist_fixture.inl"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"
#include "level_zero/core/test/unit_tests/sources/helper/ze_object_utils.h"
#include "level_zero/core/test/unit_tests/white_box.h"
#include "level_zero/driver_experimental/zex_common.h"

#include "test_traits_common.h"

#include <array>
#include <limits>
#include <memory>

namespace L0 {
namespace ult {

using AppendMemoryCopyTests = Test<AppendMemoryCopyFixture>;

template <GFXCORE_FAMILY gfxCoreFamily>
struct MockCommandListRecordingCopyKernels : public MockCommandListCoreFamily<gfxCoreFamily> {
    using BaseClass = MockCommandListCoreFamily<gfxCoreFamily>;
    using BaseClass::minMiddleSizeForBuiltinBufferCopyWith8ByteAccess;

    struct RecordedCopyKernel {
        BufferBuiltIn builtin;
        uint64_t size;
        uint64_t elementSize;
    };

    ze_result_t appendMemoryCopyKernelWithGA(uintptr_t dstPtr,
                                             NEO::GraphicsAllocation *dstPtrAlloc,
                                             uint64_t dstOffset,
                                             uintptr_t srcPtr,
                                             NEO::GraphicsAllocation *srcPtrAlloc,
                                             uint64_t srcOffset,
                                             uint64_t size,
                                             uint64_t elementSize,
                                             BufferBuiltIn builtin,
                                             const NEO::BuiltIn::AddressingMode &builtInMode,
                                             L0::Event *signalEvent,
                                             CmdListKernelLaunchParams &launchParams) override {
        this->recordedCopyKernels.push_back({builtin, size, elementSize});
        return ZE_RESULT_SUCCESS;
    }

    std::vector<RecordedCopyKernel> recordedCopyKernels;
};

struct AppendMemoryCopyWith8ByteAccessTests : public AppendMemoryCopyTests {
    void SetUp() override {
        debugManager.flags.EnableLocalMemory.set(1);
        AppendMemoryCopyTests::SetUp();

        ze_device_mem_alloc_desc_t deviceDesc = {};
        ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, bufferSize, MemoryConstants::pageSize, &deviceSrc));
        ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, bufferSize, MemoryConstants::pageSize, &deviceDst));
        ze_host_mem_alloc_desc_t hostDesc = {};
        ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, bufferSize, MemoryConstants::pageSize, &hostBuffer));
    }

    void TearDown() override {
        context->freeMem(hostBuffer);
        context->freeMem(deviceDst);
        context->freeMem(deviceSrc);
        AppendMemoryCopyTests::TearDown();
    }

    static constexpr size_t minMiddleSize = 8 * MemoryConstants::cacheLineSize;
    static constexpr size_t bufferSize = MemoryConstants::pageSize;
    void *deviceSrc = nullptr;
    void *deviceDst = nullptr;
    void *hostBuffer = nullptr;
    DebugManagerStateRestore restore;
};

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenBuiltinBufferCopyWith8ByteAccessDisabledWhenAppendingAlignedMemoryCopyThenMiddleKernelWith16ByteElementsIsUsed) {
    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = std::numeric_limits<size_t>::max();

    constexpr size_t size = 4 * MemoryConstants::cacheLineSize;

    auto result = commandList.appendMemoryCopy(deviceDst, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(size, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(16u, commandList.recordedCopyKernels[0].elementSize);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMinMiddleSizeForBuiltinBufferCopyWith8ByteAccessWhenAppendingMemoryCopyBelowItThenMiddleKernelWith16ByteElementsIsUsed) {
    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;

    constexpr size_t size = minMiddleSize - MemoryConstants::cacheLineSize;

    auto result = commandList.appendMemoryCopy(deviceDst, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(size, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(16u, commandList.recordedCopyKernels[0].elementSize);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMinMiddleSizeForBuiltinBufferCopyWith8ByteAccessWhenAppendingMemoryCopyOfThatSizeThenMiddleKernelWith8ByteElementsIsUsed) {
    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;

    constexpr size_t size = minMiddleSize;

    auto result = commandList.appendMemoryCopy(deviceDst, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle8Bytes, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(size, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(8u, commandList.recordedCopyKernels[0].elementSize);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMinMiddleSizeForBuiltinBufferCopyWith8ByteAccessWhenAppendingMemoryCopyOfThatSizeFromHostMemoryThenMiddleKernelWith16ByteElementsIsUsed) {
    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;

    constexpr size_t size = minMiddleSize;

    auto result = commandList.appendMemoryCopy(deviceDst, hostBuffer, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(size, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(16u, commandList.recordedCopyKernels[0].elementSize);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMinMiddleSizeForBuiltinBufferCopyWith8ByteAccessWhenAppendingMemoryCopyOfThatSizeToHostMemoryThenMiddleKernelWith16ByteElementsIsUsed) {
    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;

    constexpr size_t size = minMiddleSize;

    auto result = commandList.appendMemoryCopy(hostBuffer, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(size, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(16u, commandList.recordedCopyKernels[0].elementSize);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenSharedSystemUsmAndMinMiddleSizeForBuiltinBufferCopyWith8ByteAccessWhenAppendingMemoryCopyOfThatSizeFromNonUsmMemoryThenMiddleKernelWith16ByteElementsIsUsed) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0xf};

    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;

    constexpr size_t size = minMiddleSize;
    alignas(MemoryConstants::cacheLineSize) uint8_t nonUsmBuffer[size] = {};

    auto result = commandList.appendMemoryCopy(deviceDst, nonUsmBuffer, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(size, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(16u, commandList.recordedCopyKernels[0].elementSize);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenSharedSystemUsmAndMinMiddleSizeForBuiltinBufferCopyWith8ByteAccessWhenAppendingMemoryCopyOfThatSizeToNonUsmMemoryThenMiddleKernelWith16ByteElementsIsUsed) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0xf};

    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;

    constexpr size_t size = minMiddleSize;
    alignas(MemoryConstants::cacheLineSize) uint8_t nonUsmBuffer[size] = {};

    auto result = commandList.appendMemoryCopy(nonUsmBuffer, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(size, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(16u, commandList.recordedCopyKernels[0].elementSize);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMinMiddleSizeForBuiltinBufferCopyWith8ByteAccessWhenAppendingUnalignedMemoryCopyThenSideKernelsUseByteElements) {
    MockCommandListRecordingCopyKernels<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;

    constexpr size_t leftSize = 4;
    constexpr size_t middleSize = minMiddleSize;
    constexpr size_t rightSize = 12;
    void *srcPtr = ptrOffset(deviceSrc, MemoryConstants::cacheLineSize - leftSize);
    void *dstPtr = ptrOffset(deviceDst, MemoryConstants::cacheLineSize - leftSize);

    auto result = commandList.appendMemoryCopy(dstPtr, srcPtr, leftSize + middleSize + rightSize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(3u, commandList.recordedCopyKernels.size());
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferSide, commandList.recordedCopyKernels[0].builtin);
    EXPECT_EQ(leftSize, commandList.recordedCopyKernels[0].size);
    EXPECT_EQ(1u, commandList.recordedCopyKernels[0].elementSize);
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferMiddle8Bytes, commandList.recordedCopyKernels[1].builtin);
    EXPECT_EQ(middleSize, commandList.recordedCopyKernels[1].size);
    EXPECT_EQ(8u, commandList.recordedCopyKernels[1].elementSize);
    EXPECT_EQ(BufferBuiltIn::copyBufferToBufferSide, commandList.recordedCopyKernels[2].builtin);
    EXPECT_EQ(rightSize, commandList.recordedCopyKernels[2].size);
    EXPECT_EQ(1u, commandList.recordedCopyKernels[2].elementSize);
}

template <GFXCORE_FAMILY gfxCoreFamily>
struct MockCommandListRecordingCopyDispatch : public MockCommandListForAppendLaunchKernel<gfxCoreFamily> {
    using BaseClass = MockCommandListForAppendLaunchKernel<gfxCoreFamily>;
    using BaseClass::minMiddleSizeForBuiltinBufferCopyWith8ByteAccess;
    using BaseClass::minMiddleSizeForBuiltinBufferCopyWithMaxGroupSize;
};

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMiddleKernelWith8ByteElementsAndMinMiddleSizeForMaxGroupSizeWhenAppendingMemoryCopyOfThatSizeThenMaxGroupSizeOfKernelIsDispatched) {
    MockCommandListRecordingCopyDispatch<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;
    commandList.minMiddleSizeForBuiltinBufferCopyWithMaxGroupSize = bufferSize;

    auto builtinKernel = device->getBuiltinFunctionsLib()->getFunction(BufferBuiltIn::copyBufferToBufferMiddle8Bytes, commandList.defaultBuiltInMode);
    const auto &kernelDescriptor = builtinKernel->getImmutableData()->getDescriptor();
    const uint32_t maxGroupSize = builtinKernel->getModule()->getMaxGroupSize(kernelDescriptor);
    ASSERT_NE(kernelDescriptor.kernelAttributes.simdSize, maxGroupSize);

    constexpr size_t size = bufferSize;
    auto result = commandList.appendMemoryCopy(deviceDst, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(nullptr, commandList.cmdListHelper.groupSize);
    EXPECT_EQ(maxGroupSize, commandList.cmdListHelper.groupSize[0]);
    EXPECT_EQ(1u, commandList.cmdListHelper.groupSize[1]);
    EXPECT_EQ(1u, commandList.cmdListHelper.groupSize[2]);
    const uint64_t bytesPerGroup = static_cast<uint64_t>(maxGroupSize) * sizeof(uint64_t);
    EXPECT_EQ(static_cast<uint32_t>((size + bytesPerGroup - 1) / bytesPerGroup), commandList.cmdListHelper.threadGroupDimensions.groupCountX);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMiddleKernelWith8ByteElementsAndMinMiddleSizeForMaxGroupSizeWhenAppendingMemoryCopyBelowItThenSimdSizeIsDispatchedAsGroupSize) {
    MockCommandListRecordingCopyDispatch<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = minMiddleSize;
    commandList.minMiddleSizeForBuiltinBufferCopyWithMaxGroupSize = bufferSize + 1;

    auto builtinKernel = device->getBuiltinFunctionsLib()->getFunction(BufferBuiltIn::copyBufferToBufferMiddle8Bytes, commandList.defaultBuiltInMode);
    const uint32_t simdSize = builtinKernel->getImmutableData()->getDescriptor().kernelAttributes.simdSize;

    constexpr size_t size = bufferSize;
    auto result = commandList.appendMemoryCopy(deviceDst, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(nullptr, commandList.cmdListHelper.groupSize);
    EXPECT_EQ(simdSize, commandList.cmdListHelper.groupSize[0]);
    const uint64_t bytesPerGroup = static_cast<uint64_t>(simdSize) * sizeof(uint64_t);
    EXPECT_EQ(static_cast<uint32_t>((size + bytesPerGroup - 1) / bytesPerGroup), commandList.cmdListHelper.threadGroupDimensions.groupCountX);
}

HWTEST_F(AppendMemoryCopyWith8ByteAccessTests, givenMiddleKernelWith16ByteElementsWhenAppendingMemoryCopyThenSimdSizeIsDispatchedAsGroupSize) {
    MockCommandListRecordingCopyDispatch<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.minMiddleSizeForBuiltinBufferCopyWith8ByteAccess = std::numeric_limits<size_t>::max();
    commandList.minMiddleSizeForBuiltinBufferCopyWithMaxGroupSize = bufferSize;

    auto builtinKernel = device->getBuiltinFunctionsLib()->getFunction(BufferBuiltIn::copyBufferToBufferMiddle, commandList.defaultBuiltInMode);
    const uint32_t simdSize = builtinKernel->getImmutableData()->getDescriptor().kernelAttributes.simdSize;

    constexpr size_t size = bufferSize;
    auto result = commandList.appendMemoryCopy(deviceDst, deviceSrc, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(nullptr, commandList.cmdListHelper.groupSize);
    EXPECT_EQ(simdSize, commandList.cmdListHelper.groupSize[0]);
    const uint64_t bytesPerGroup = static_cast<uint64_t>(simdSize) * 4 * sizeof(uint32_t);
    EXPECT_EQ(static_cast<uint32_t>((size + bytesPerGroup - 1) / bytesPerGroup), commandList.cmdListHelper.threadGroupDimensions.groupCountX);
}

HWTEST_F(AppendMemoryCopyTests, givenCommandListAndHostPointersWhenMemoryCopyRegionCalledThenTwoNewAllocationAreAddedToHostMapPtr) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1234);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t dstRegion = {4, 4, 4, 2, 2, 2};
    ze_copy_region_t srcRegion = {4, 4, 4, 2, 2, 2};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(cmdList.hostPtrMap.size(), 2u);
}

HWTEST_F(AppendMemoryCopyTests, givenCommandListAndUnalignedHostPointersWhenMemoryCopyRegion2DCalledThenSrcDstPointersArePageAligned) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1234);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t dstRegion = {4, 4, 0, 2, 2, 0};
    ze_copy_region_t srcRegion = {4, 4, 0, 2, 2, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    auto sshAlignmentMask = NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignmentMask();
    EXPECT_TRUE(cmdList.srcAlignedPtr == (cmdList.srcAlignedPtr & sshAlignmentMask));
    EXPECT_TRUE(cmdList.dstAlignedPtr == (cmdList.dstAlignedPtr & sshAlignmentMask));
}

HWTEST_F(AppendMemoryCopyTests, givenCommandListAndUnalignedHostPointersWhenMemoryCopyRegion3DCalledThenSrcDstPointersArePageAligned) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1234);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t dstRegion = {4, 4, 4, 2, 2, 2};
    ze_copy_region_t srcRegion = {4, 4, 4, 2, 2, 2};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    auto sshAlignmentMask = NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignmentMask();
    EXPECT_TRUE(cmdList.srcAlignedPtr == (cmdList.srcAlignedPtr & sshAlignmentMask));
    EXPECT_TRUE(cmdList.dstAlignedPtr == (cmdList.dstAlignedPtr & sshAlignmentMask));
}

struct AppendMemoryCopyRegionArgsTest : AppendMemoryCopyTests {
    static constexpr uint32_t copyRegionDstPitchArgIndex = 5;
    static constexpr uint32_t copyRegionArgCount = copyRegionDstPitchArgIndex + 1;

    template <typename CoordinateT, typename FamilyType>
    void appendCopyRegion2dAndExpectArgs(const NEO::BuiltIn::AddressingMode &builtInMode) {
        auto mockBuiltinKernel = static_cast<Mock<::L0::KernelImp> *>(device->getBuiltinFunctionsLib()->getFunction(BufferBuiltIn::copyBufferRectBytes2d, builtInMode));
        mockBuiltinKernel->checkPassedArgumentValues = true;
        mockBuiltinKernel->passedArgumentValues.clear();
        mockBuiltinKernel->passedArgumentValues.resize(copyRegionArgCount);

        MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
        cmdList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
        AlignedAllocationData srcAllocation{};
        AlignedAllocationData dstAllocation{};
        const ze_copy_region_t srcRegion = {4, 5, 0, 2, 2, 1};
        const ze_copy_region_t dstRegion = {6, 7, 0, 2, 2, 1};
        constexpr uint32_t srcPitch = 32;
        constexpr uint32_t dstPitch = 64;
        constexpr uint32_t srcOffset = 1;
        constexpr uint32_t dstOffset = 3;
        CmdListWaitEventParameters waitEventParameters{};
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendMemoryCopyKernel2d(&dstAllocation, &srcAllocation, BufferBuiltIn::copyBufferRectBytes2d, builtInMode,
                                                                      &dstRegion, dstPitch, dstOffset, &srcRegion, srcPitch, srcOffset, nullptr, 0, nullptr, waitEventParameters));

        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 2>{srcRegion.originX + srcOffset, srcRegion.originY}), mockBuiltinKernel->passedArgumentValues[2]);
        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 2>{dstRegion.originX + dstOffset, dstRegion.originY}), mockBuiltinKernel->passedArgumentValues[3]);
        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 1>{srcPitch}), mockBuiltinKernel->passedArgumentValues[4]);
        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 1>{dstPitch}), mockBuiltinKernel->passedArgumentValues[5]);
    }

    template <typename CoordinateT, typename FamilyType>
    void appendCopyRegion3dAndExpectArgs(const NEO::BuiltIn::AddressingMode &builtInMode) {
        auto mockBuiltinKernel = static_cast<Mock<::L0::KernelImp> *>(device->getBuiltinFunctionsLib()->getFunction(BufferBuiltIn::copyBufferRectBytes3d, builtInMode));
        mockBuiltinKernel->checkPassedArgumentValues = true;
        mockBuiltinKernel->passedArgumentValues.clear();
        mockBuiltinKernel->passedArgumentValues.resize(copyRegionArgCount);

        MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
        cmdList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
        AlignedAllocationData srcAllocation{};
        AlignedAllocationData dstAllocation{};
        const ze_copy_region_t srcRegion = {4, 5, 6, 2, 2, 2};
        const ze_copy_region_t dstRegion = {7, 8, 9, 2, 2, 2};
        constexpr uint32_t srcPitch = 32;
        constexpr uint32_t dstPitch = 64;
        constexpr uint32_t srcSlicePitch = 512;
        constexpr uint32_t dstSlicePitch = 1024;
        constexpr uint32_t srcOffset = 1;
        constexpr uint32_t dstOffset = 3;
        CmdListWaitEventParameters waitEventParameters{};
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendMemoryCopyKernel3d(&dstAllocation, &srcAllocation, BufferBuiltIn::copyBufferRectBytes3d, builtInMode,
                                                                      &dstRegion, dstPitch, dstSlicePitch, dstOffset, &srcRegion, srcPitch, srcSlicePitch, srcOffset, nullptr, 0, nullptr, waitEventParameters));

        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 3>{srcRegion.originX + srcOffset, srcRegion.originY, srcRegion.originZ}), mockBuiltinKernel->passedArgumentValues[2]);
        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 3>{dstRegion.originX + dstOffset, dstRegion.originY, dstRegion.originZ}), mockBuiltinKernel->passedArgumentValues[3]);
        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 2>{srcPitch, srcSlicePitch}), mockBuiltinKernel->passedArgumentValues[4]);
        EXPECT_EQ(toArgumentBytes(std::array<CoordinateT, 2>{dstPitch, dstSlicePitch}), mockBuiltinKernel->passedArgumentValues[5]);
    }
};

HWTEST_F(AppendMemoryCopyRegionArgsTest, givenWideBuiltInModeWhenCopyRegionKernelsAreAppendedThenOriginsAndPitchesArePassedAs64BitValues) {
    appendCopyRegion2dAndExpectArgs<uint64_t, FamilyType>(NEO::BuiltIn::bindfulImageStatelessBufferWide);
    appendCopyRegion3dAndExpectArgs<uint64_t, FamilyType>(NEO::BuiltIn::bindfulImageStatelessBufferWide);
}

HWTEST_F(AppendMemoryCopyRegionArgsTest, givenNonWideBuiltInModeWhenCopyRegionKernelsAreAppendedThenOriginsAndPitchesArePassedAs32BitValues) {
    appendCopyRegion2dAndExpectArgs<uint32_t, FamilyType>(NEO::BuiltIn::bindfulImageStatelessBuffer);
    appendCopyRegion3dAndExpectArgs<uint32_t, FamilyType>(NEO::BuiltIn::bindfulImageStatelessBuffer);
}

HWTEST_F(AppendMemoryCopyTests, givenCommandListAndUnalignedHostPointersWhenBlitMemoryCopyRegion2DCalledThenSrcDstNotZeroOffsetsArePassed) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1233);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t dstRegion = {4, 4, 0, 2, 2, 0};
    ze_copy_region_t srcRegion = {4, 4, 0, 2, 2, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    EXPECT_GT(cmdList.srcBlitCopyRegionOffset, 0u);
    EXPECT_GT(cmdList.dstBlitCopyRegionOffset, 0u);
}

HWTEST_F(AppendMemoryCopyTests, givenCommandListAndUnalignedHostPointersWhenBlitMemoryCopyRegion3DCalledThenSrcDstNotZeroOffsetsArePassed) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1233);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t dstRegion = {4, 4, 4, 2, 2, 2};
    ze_copy_region_t srcRegion = {4, 4, 4, 2, 2, 2};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    EXPECT_GT(cmdList.srcBlitCopyRegionOffset, 0u);
    EXPECT_GT(cmdList.dstBlitCopyRegionOffset, 0u);
}

HWTEST_F(AppendMemoryCopyTests, givenCommandListAndAlignedHostPointersWhenBlitMemoryCopyRegion3DCalledThenSrcDstZeroOffsetsArePassed) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = alignDown(reinterpret_cast<void *>(0x1233), NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignment());
    void *dstPtr = alignDown(reinterpret_cast<void *>(0x2345), NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignment());
    ze_copy_region_t dstRegion = {4, 4, 4, 2, 2, 2};
    ze_copy_region_t srcRegion = {4, 4, 4, 2, 2, 2};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(cmdList.srcBlitCopyRegionOffset, 0u);
    EXPECT_EQ(cmdList.dstBlitCopyRegionOffset, 0u);
}

HWTEST_F(AppendMemoryCopyTests, givenSingleSliceCopyRegionWithNonZeroOriginZWhenGettingTotalSizeThenZOriginOffsetIsIncluded) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr uint32_t rowPitch = 832u;
    constexpr uint32_t slicePitch = 236288u;
    ze_copy_region_t region = {122u, 142u, 40u, 60u, 51u, 1u};

    auto size = cmdList.getTotalSizeForCopyRegion(&region, rowPitch, slicePitch);

    size_t expectedSize = region.originZ * static_cast<size_t>(slicePitch) +
                          (region.originY + region.height - 1) * rowPitch +
                          region.originX + region.width;
    EXPECT_EQ(expectedSize, size);
    EXPECT_GT(size, region.originZ * static_cast<size_t>(slicePitch));
}

HWTEST_F(AppendMemoryCopyTests, givenMultiSliceCopyRegionWhenGettingTotalSizeThenFullExtentIsReturned) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr uint32_t rowPitch = 832u;
    constexpr uint32_t slicePitch = 236288u;
    ze_copy_region_t region = {122u, 142u, 40u, 60u, 51u, 8u};

    auto size = cmdList.getTotalSizeForCopyRegion(&region, rowPitch, slicePitch);

    size_t expectedSize = (region.originZ + region.depth - 1) * static_cast<size_t>(slicePitch) +
                          (region.originY + region.height - 1) * rowPitch +
                          region.originX + region.width;
    EXPECT_EQ(expectedSize, size);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListAndDestinationPtrOffsetWhenMemoryCopyRegionToSameUsmHostAllocationThenDestinationBlitCopyRegionHasOffset) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 4096;
    void *buffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    auto result = context->allocHostMem(&hostDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = buffer;
    void *dstPtr = ptrOffset(buffer, offset);
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, 0};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(srcPtr));
    EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(dstPtr));

    context->freeMem(buffer);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListAndSourcePtrOffsetWhenMemoryCopyRegionToSameUsmHostAllocationThenSourceBlitCopyRegionHasOffset) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 4096;
    void *buffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    auto result = context->allocHostMem(&hostDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = ptrOffset(buffer, offset);
    void *dstPtr = buffer;
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, 0};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(srcPtr));
    EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(dstPtr));

    context->freeMem(buffer);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListAndDestinationPtrOffsetWhenMemoryCopyRegionToSameUsmSharedAllocationThenDestinationBlitCopyRegionHasOffset) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 4096;
    void *buffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto result = context->allocSharedMem(device->toHandle(), &deviceDesc, &hostDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = buffer;
    void *dstPtr = ptrOffset(buffer, offset);
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, 0};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(srcPtr));
    EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(dstPtr));

    context->freeMem(buffer);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListAndSourcePtrOffsetWhenMemoryCopyRegionToSameUsmSharedAllocationThenSourceBlitCopyRegionHasOffset) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 4096;
    void *buffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto result = context->allocSharedMem(device->toHandle(), &deviceDesc, &hostDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = ptrOffset(buffer, offset);
    void *dstPtr = buffer;
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, 0};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(srcPtr));
    EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(dstPtr));

    context->freeMem(buffer);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListAndDestinationPtrOffsetWhenMemoryCopyRegionToSameUsmDeviceAllocationThenDestinationBlitCopyRegionHasOffset) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 4096;
    void *buffer = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto result = context->allocDeviceMem(device->toHandle(), &deviceDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = buffer;
    void *dstPtr = ptrOffset(buffer, offset);
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, 0};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(srcPtr));
    EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(dstPtr));

    context->freeMem(buffer);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListAndSourcePtrOffsetWhenMemoryCopyRegionToSameUsmDeviceAllocationThenSourceBlitCopyRegionHasOffset) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 4096;
    void *buffer = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto result = context->allocDeviceMem(device->toHandle(), &deviceDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = ptrOffset(buffer, offset);
    void *dstPtr = buffer;
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, 0};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, 0};
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(srcPtr));
    EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(dstPtr));

    context->freeMem(buffer);
}

HWTEST_F(AppendMemoryCopyTests, givenImmediateCommandListWhenAppendingMemoryCopyThenSuccessIsReturned) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);

    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->cmdQImmediate = queue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto taskCountBefore = queue->getTaskCount();
    auto result = commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, queue->executeCommandListsCalled);
    EXPECT_GT(queue->getTaskCount(), taskCountBefore);

    commandList->cmdQImmediate = nullptr;
}

HWTEST_F(AppendMemoryCopyTests, givenImmediateCommandListWhenAppendingMemoryCopySharedSystemUsmThenSuccessIsReturned) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);
    debugManager.flags.EmitMemAdvisePriorToCopyForNonUsm.set(1);

    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);

    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->cmdQImmediate = queue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};

    sharedSystemMemCapabilities = 0xf;
    auto taskCountBefore = queue->getTaskCount();
    auto result = commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, queue->executeCommandListsCalled);
    EXPECT_GT(queue->getTaskCount(), taskCountBefore);

    commandList->cmdQImmediate = nullptr;
}

HWTEST_F(AppendMemoryCopyTests, givenImmediateCommandListWhenAppendingMemoryCopyWithInvalidEventThenInvalidArgumentErrorIsReturned) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->cmdQImmediate = queue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto result = commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 1, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

HWTEST_F(AppendMemoryCopyTests, givenAsyncImmediateCommandListWhenAppendingMemoryCopyWithCopyEngineThenSuccessIsReturned) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    queue->isCopyOnlyCommandQueue = true;
    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->cmdQImmediate = queue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto taskCountBefore = queue->getTaskCount();
    auto result = commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, queue->executeCommandListsCalled);
    EXPECT_GT(queue->getTaskCount(), taskCountBefore);
    EXPECT_EQ(0u, commandList->commandContainer.getResidencyContainer().size());
    commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().freeAllGraphicsAllocations(device->getNEODevice());
}

HWTEST2_F(AppendMemoryCopyTests, givenImmediateCommandListWhenAppendingMemoryCopyWithCopyEngineAndSharedSystemUsmThenSuccessIsReturned, IsNotXeHpgCore) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);
    debugManager.flags.EmitMemAdvisePriorToCopyForNonUsm.set(-1);

    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    queue->isCopyOnlyCommandQueue = true;
    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->cmdQImmediate = queue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};

    sharedSystemMemCapabilities = 0xf;
    auto taskCountBefore = queue->getTaskCount();
    auto result = commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, queue->executeCommandListsCalled);
    EXPECT_GT(queue->getTaskCount(), taskCountBefore);
}

HWTEST_F(AppendMemoryCopyTests, givenAsyncImmediateCommandListWhenAppendingMemoryCopyWithCopyEngineThenProgramCmdStreamWithFlushTask) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(device->getNEODevice()->getDefaultEngine().commandStreamReceiver);
    ultCsr->storeMakeResidentAllocations = true;
    bool heaplessPrologProgrammed = ultCsr->heaplessPrologProgrammed;
    auto cmdQueue = std::make_unique<Mock<CommandQueue>>();
    cmdQueue->csr = ultCsr;
    cmdQueue->isCopyOnlyCommandQueue = true;

    constexpr size_t transferSize = sizeof(size_t);
    void *src, *dst;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, transferSize, 0u, &src));
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, transferSize, 0u, &dst));

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->isSyncModeQueue = false;
    commandList->cmdQImmediate = cmdQueue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;

    // Program CSR state on first submit

    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    if (heaplessPrologProgrammed) {
        EXPECT_NE(0u, ultCsr->getCS(0).getUsed());
    } else {
        EXPECT_EQ(0u, ultCsr->getCS(0).getUsed());
    }
    auto sizeUsedBefore = ultCsr->getCS(0).getUsed();

    bool hwContextProgrammingRequired = (ultCsr->getCmdsSizeForHardwareContext() > 0);

    size_t expectedSize = 0;
    if (hwContextProgrammingRequired) {
        expectedSize = alignUp(ultCsr->getCmdsSizeForHardwareContext() + sizeof(typename FamilyType::MI_BATCH_BUFFER_START), MemoryConstants::cacheLineSize);
    }

    ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->appendMemoryCopy(dst, src, transferSize, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(expectedSize, ultCsr->getCS(0).getUsed() - sizeUsedBefore);

    EXPECT_TRUE(ultCsr->isMadeResident(commandList->commandContainer.getCommandStream()->getGraphicsAllocation()));

    size_t offset = 0;
    if constexpr (FamilyType::isUsingMiMemFence) {
        if (ultCsr->globalFenceAllocation) {
            using STATE_SYSTEM_MEM_FENCE_ADDRESS = typename FamilyType::STATE_SYSTEM_MEM_FENCE_ADDRESS;

            NEO::HardwareParse hwParser;
            hwParser.parseCommands<FamilyType>(ultCsr->getCS(0));
            auto itorSystemMemFenceAddress = find<STATE_SYSTEM_MEM_FENCE_ADDRESS *>(hwParser.cmdList.begin(), hwParser.cmdList.end());
            ASSERT_NE(hwParser.cmdList.end(), itorSystemMemFenceAddress);

            auto sysMemFence = genCmdCast<STATE_SYSTEM_MEM_FENCE_ADDRESS *>(*itorSystemMemFenceAddress);
            ASSERT_NE(nullptr, sysMemFence);
            EXPECT_EQ(ultCsr->globalFenceAllocation->getGpuAddress(), sysMemFence->getSystemMemoryFenceAddress());
            offset += sizeof(STATE_SYSTEM_MEM_FENCE_ADDRESS);
        }
    }

    if (hwContextProgrammingRequired) {
        auto bbStartCmd = genCmdCast<MI_BATCH_BUFFER_START *>(ptrOffset(ultCsr->getCS(0).getCpuBase(), offset));
        ASSERT_NE(nullptr, bbStartCmd);

        EXPECT_EQ(commandList->commandContainer.getCommandStream()->getGpuBase(), bbStartCmd->getBatchBufferStartAddress());
    }

    auto findTagUpdate = [](void *streamBase, size_t sizeUsed, uint64_t tagAddress) -> bool {
        GenCmdList genCmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, streamBase, sizeUsed));

        auto itor = find<MI_FLUSH_DW *>(genCmdList.begin(), genCmdList.end());
        bool found = false;

        while (itor != genCmdList.end()) {
            auto cmd = genCmdCast<MI_FLUSH_DW *>(*itor);
            if (cmd && cmd->getDestinationAddress() == tagAddress) {
                found = true;
                break;
            }
            itor++;
        }

        return found;
    };

    EXPECT_FALSE(findTagUpdate(commandList->commandContainer.getCommandStream()->getCpuBase(),
                               commandList->commandContainer.getCommandStream()->getUsed(),
                               ultCsr->getTagAllocation()->getGpuAddress()));

    // Dont program CSR state on next submit
    size_t csrOfffset = ultCsr->getCS(0).getUsed();
    size_t cmdListOffset = commandList->commandContainer.getCommandStream()->getUsed();

    ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->appendMemoryCopy(dst, src, transferSize, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(csrOfffset, ultCsr->getCS(0).getUsed());

    EXPECT_FALSE(findTagUpdate(ptrOffset(commandList->commandContainer.getCommandStream()->getCpuBase(), cmdListOffset),
                               commandList->commandContainer.getCommandStream()->getUsed() - cmdListOffset,
                               ultCsr->getTagAllocation()->getGpuAddress()));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(src));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(dst));
}

HWTEST_F(AppendMemoryCopyTests, givenSyncImmediateCommandListWhenAppendingMemoryCopyWithCopyEngineThenProgramCmdStreamWithFlushTask) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(device->getNEODevice()->getDefaultEngine().commandStreamReceiver);
    ultCsr->storeMakeResidentAllocations = true;
    bool heaplessPrologProgrammed = ultCsr->heaplessPrologProgrammed;

    auto cmdQueue = std::make_unique<Mock<CommandQueue>>();
    cmdQueue->csr = ultCsr;
    cmdQueue->isCopyOnlyCommandQueue = true;

    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->isSyncModeQueue = true;
    commandList->cmdQImmediate = cmdQueue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;

    // Program CSR state on first submit

    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    if (heaplessPrologProgrammed) {
        EXPECT_NE(0u, ultCsr->getCS(0).getUsed());

    } else {
        EXPECT_EQ(0u, ultCsr->getCS(0).getUsed());
    }

    auto sizeUsedBefore = ultCsr->getCS(0).getUsed();

    bool hwContextProgrammingRequired = (ultCsr->getCmdsSizeForHardwareContext() > 0);

    size_t expectedSize = 0;
    if (hwContextProgrammingRequired) {
        expectedSize = alignUp(ultCsr->getCmdsSizeForHardwareContext() + sizeof(typename FamilyType::MI_BATCH_BUFFER_START), MemoryConstants::cacheLineSize);
    }

    ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(expectedSize, ultCsr->getCS(0).getUsed() - sizeUsedBefore);
    EXPECT_TRUE(ultCsr->isMadeResident(commandList->commandContainer.getCommandStream()->getGraphicsAllocation()));

    size_t offset = 0;
    if constexpr (FamilyType::isUsingMiMemFence) {
        if (ultCsr->globalFenceAllocation) {
            using STATE_SYSTEM_MEM_FENCE_ADDRESS = typename FamilyType::STATE_SYSTEM_MEM_FENCE_ADDRESS;

            NEO::HardwareParse hwParser;
            hwParser.parseCommands<FamilyType>(ultCsr->getCS(0));
            auto itorSystemMemFenceAddress = find<STATE_SYSTEM_MEM_FENCE_ADDRESS *>(hwParser.cmdList.begin(), hwParser.cmdList.end());
            ASSERT_NE(hwParser.cmdList.end(), itorSystemMemFenceAddress);

            auto sysMemFence = genCmdCast<STATE_SYSTEM_MEM_FENCE_ADDRESS *>(*itorSystemMemFenceAddress);
            ASSERT_NE(nullptr, sysMemFence);
            EXPECT_EQ(ultCsr->globalFenceAllocation->getGpuAddress(), sysMemFence->getSystemMemoryFenceAddress());
            offset += sizeof(STATE_SYSTEM_MEM_FENCE_ADDRESS);
        }
    }

    if (hwContextProgrammingRequired) {
        auto bbStartCmd = genCmdCast<MI_BATCH_BUFFER_START *>(ptrOffset(ultCsr->getCS(0).getCpuBase(), offset));
        ASSERT_NE(nullptr, bbStartCmd);
        EXPECT_EQ(commandList->commandContainer.getCommandStream()->getGpuBase(), bbStartCmd->getBatchBufferStartAddress());
    }

    auto findTagUpdate = [](void *streamBase, size_t sizeUsed, uint64_t tagAddress) -> bool {
        GenCmdList genCmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, streamBase, sizeUsed));

        auto itor = find<MI_FLUSH_DW *>(genCmdList.begin(), genCmdList.end());
        bool found = false;

        while (itor != genCmdList.end()) {
            auto cmd = genCmdCast<MI_FLUSH_DW *>(*itor);
            if (cmd && cmd->getDestinationAddress() == tagAddress) {
                found = true;
                break;
            }
            itor++;
        }

        return found;
    };

    EXPECT_TRUE(findTagUpdate(commandList->commandContainer.getCommandStream()->getCpuBase(),
                              commandList->commandContainer.getCommandStream()->getUsed(),
                              ultCsr->getTagAllocation()->getGpuAddress()));

    // Dont program CSR state on next submit
    size_t csrOfffset = ultCsr->getCS(0).getUsed();
    size_t cmdListOffset = commandList->commandContainer.getCommandStream()->getUsed();

    ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(csrOfffset, ultCsr->getCS(0).getUsed());

    EXPECT_TRUE(findTagUpdate(ptrOffset(commandList->commandContainer.getCommandStream()->getCpuBase(), cmdListOffset),
                              commandList->commandContainer.getCommandStream()->getUsed() - cmdListOffset,
                              ultCsr->getTagAllocation()->getGpuAddress()));
}

HWTEST_F(AppendMemoryCopyTests, givenSyncModeImmediateCommandListWhenAppendingMemoryCopyWithCopyEngineThenSuccessIsReturned) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    queue->isCopyOnlyCommandQueue = true;
    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->cmdQImmediate = queue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    commandList->isSyncModeQueue = true;
    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    auto taskCountBefore = queue->getTaskCount();
    auto result = commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, queue->executeCommandListsCalled);
    EXPECT_GT(queue->getTaskCount(), taskCountBefore);

    commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().freeAllGraphicsAllocations(device->getNEODevice());
}

HWTEST_F(AppendMemoryCopyTests, givenImmediateCommandListWhenAppendingMemoryCopyThenNBlitsIsSuccessfullyCalculated) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    queue->isCopyOnlyCommandQueue = true;
    size_t src = 0;
    size_t dst = 0;

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    ASSERT_NE(nullptr, commandList);
    commandList->device = device;
    commandList->cmdQImmediate = queue.get();
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    ze_result_t ret = commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);

    auto result = commandList->appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams);
    EXPECT_TRUE(commandList->isCopyOnly(false));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().freeAllGraphicsAllocations(device->getNEODevice());
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListWhenTimestampPassedToMemoryCopyThenAppendProfilingCalledOnceBeforeAndAfterCommand) {

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    size_t src = 0;
    size_t dst = 0;
    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    eventPoolDesc.count = 1;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = 0;
    eventDesc.wait = 0;

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    commandList.appendMemoryCopy(&dst, &src, sizeof(size_t), event->toHandle(), 0, nullptr, copyParams);
    EXPECT_EQ(commandList.appendMemoryCopyBlitCalled, 1u);
    EXPECT_EQ(1u, event->getPacketsInUse());

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.commandContainer.getCommandStream()->getCpuBase(), 0), commandList.commandContainer.getCommandStream()->getUsed()));
    auto baseAddr = event->getGpuAddress(device);
    auto itor = cmdList.begin();
    validateTimestampRegisters<FamilyType>(cmdList,
                                           itor,
                                           RegisterOffsets::bcs0Base + RegisterOffsets::globalTimestampLdw, ptrOffset(baseAddr, event->getGlobalStartOffset()),
                                           RegisterOffsets::bcs0Base + ContextTimestampRegister<FamilyType>::getRegisterOffsetLow(), ptrOffset(baseAddr, event->getContextStartOffset()),
                                           false,
                                           true);
    itor = find<MI_FLUSH_DW *>(itor, cmdList.end());
    ASSERT_NE(cmdList.end(), itor);
    validateTimestampRegisters<FamilyType>(cmdList,
                                           itor,
                                           RegisterOffsets::bcs0Base + RegisterOffsets::globalTimestampLdw, ptrOffset(baseAddr, event->getGlobalEndOffset()),
                                           RegisterOffsets::bcs0Base + ContextTimestampRegister<FamilyType>::getRegisterOffsetLow(), ptrOffset(baseAddr, event->getContextEndOffset()),
                                           false,
                                           true);
    EXPECT_EQ(cmdList.end(), itor);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListWhenForcingTlbFlushBeforeCopyThenMiFlushProgrammedAndTlbFlushDetected) {
    DebugManagerStateRestore restorer;

    NEO::debugManager.flags.FlushTlbBeforeCopy.set(1);

    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    size_t src = 0;
    size_t dst = 0;

    commandList.appendMemoryCopy(&dst, &src, sizeof(size_t), nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(commandList.appendMemoryCopyBlitCalled, 1u);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.commandContainer.getCommandStream()->getCpuBase(), 0), commandList.commandContainer.getCommandStream()->getUsed()));

    bool tlbFlushFound = false;
    for (auto cmdIterator = cmdList.begin(); cmdIterator != cmdList.end(); cmdIterator++) {
        auto miFlushCmd = genCmdCast<MI_FLUSH_DW *>(*cmdIterator);
        if (miFlushCmd && miFlushCmd->getTlbInvalidate()) {
            tlbFlushFound = true;
            break;
        }
    }
    EXPECT_TRUE(tlbFlushFound);
}

HWTEST2_F(AppendMemoryCopyTests,
          givenCommandListUsesTimestampPassedToMemoryCopyWhenTwoKernelsAreUsedThenAppendProfilingCalledForSinglePacket, IsGen12LP) {
    using GPGPU_WALKER = typename FamilyType::GPGPU_WALKER;
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> commandList;
    commandList.appendMemoryCopyKernelWithGACallBase = true;

    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1234);
    void *dstPtr = reinterpret_cast<void *>(0x2345);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    uint64_t globalStartAddress = event->getGpuAddress(device) + event->getGlobalStartOffset();
    uint64_t contextStartAddress = event->getGpuAddress(device) + event->getContextStartOffset();
    uint64_t globalEndAddress = event->getGpuAddress(device) + event->getGlobalEndOffset();
    uint64_t contextEndAddress = event->getGpuAddress(device) + event->getContextEndOffset();

    commandList.appendMemoryCopy(dstPtr, srcPtr, 0x100, event->toHandle(), 0, nullptr, copyParams);
    EXPECT_EQ(2u, commandList.appendMemoryCopyKernelWithGACalled);
    EXPECT_EQ(0u, commandList.appendMemoryCopyBlitCalled);
    EXPECT_EQ(1u, event->getPacketsInUse());

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.commandContainer.getCommandStream()->getCpuBase(), 0),
        commandList.commandContainer.getCommandStream()->getUsed()));

    auto itorWalkers = findAll<GPGPU_WALKER *>(cmdList.begin(), cmdList.end());
    auto begin = cmdList.begin();
    ASSERT_EQ(2u, itorWalkers.size());
    auto secondWalker = itorWalkers[1];

    validateTimestampRegisters<FamilyType>(cmdList,
                                           begin,
                                           RegisterOffsets::globalTimestampLdw, globalStartAddress,
                                           RegisterOffsets::gpThreadTimeRegAddressOffsetLow, contextStartAddress,
                                           false,
                                           true);

    validateTimestampRegisters<FamilyType>(cmdList,
                                           secondWalker,
                                           RegisterOffsets::globalTimestampLdw, globalEndAddress,
                                           RegisterOffsets::gpThreadTimeRegAddressOffsetLow, contextEndAddress,
                                           false,
                                           true);
}

HWTEST2_F(AppendMemoryCopyTests,
          givenCommandListUsesTimestampPassedToMemoryCopyWhenThreeKernelsAreUsedThenAppendProfilingCalledForSinglePacket, IsGen12LP) {
    using GPGPU_WALKER = typename FamilyType::GPGPU_WALKER;
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> commandList;
    commandList.appendMemoryCopyKernelWithGACallBase = true;

    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1231);
    void *dstPtr = reinterpret_cast<void *>(0x200002345);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    uint64_t globalStartAddress = event->getGpuAddress(device) + event->getGlobalStartOffset();
    uint64_t contextStartAddress = event->getGpuAddress(device) + event->getContextStartOffset();
    uint64_t globalEndAddress = event->getGpuAddress(device) + event->getGlobalEndOffset();
    uint64_t contextEndAddress = event->getGpuAddress(device) + event->getContextEndOffset();

    commandList.appendMemoryCopy(dstPtr, srcPtr, 0x100002345, event->toHandle(), 0, nullptr, copyParams);
    EXPECT_EQ(3u, commandList.appendMemoryCopyKernelWithGACalled);
    EXPECT_EQ(0u, commandList.appendMemoryCopyBlitCalled);
    EXPECT_EQ(1u, event->getPacketsInUse());

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.commandContainer.getCommandStream()->getCpuBase(), 0),
        commandList.commandContainer.getCommandStream()->getUsed()));

    auto itorWalkers = findAll<GPGPU_WALKER *>(cmdList.begin(), cmdList.end());
    auto begin = cmdList.begin();
    ASSERT_EQ(3u, itorWalkers.size());
    auto thirdWalker = itorWalkers[2];

    validateTimestampRegisters<FamilyType>(cmdList,
                                           begin,
                                           RegisterOffsets::globalTimestampLdw, globalStartAddress,
                                           RegisterOffsets::gpThreadTimeRegAddressOffsetLow, contextStartAddress,
                                           false,
                                           true);

    validateTimestampRegisters<FamilyType>(cmdList,
                                           thirdWalker,
                                           RegisterOffsets::globalTimestampLdw, globalEndAddress,
                                           RegisterOffsets::gpThreadTimeRegAddressOffsetLow, contextEndAddress,
                                           false,
                                           true);
}

HWTEST2_PRODUCT_F(AppendMemoryCopyTests, givenCopyCommandListImmediateWithDummyBlitWaWhenCopyMemoryRegionThenDummyBlitIsNotProgrammedButIsRequiredForNextFlushProgramming, IsAtLeastXeCore) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;

    DebugManagerStateRestore restorer;

    NEO::debugManager.flags.ForceDummyBlitWa.set(1);

    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    queue->isCopyOnlyCommandQueue = true;

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = MemoryConstants::pageSize64k;
    void *buffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    auto result = context->allocHostMem(&hostDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = ptrOffset(buffer, offset);
    void *dstPtr = buffer;
    const auto numSlices = 32u;
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, numSlices};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, numSlices};

    constexpr auto dstPitch = 32u;
    constexpr auto dstSlicePitch = 1024u;
    constexpr auto srcPitch = 64u;
    constexpr auto srcSlicePitch = 2048u;
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, dstPitch, dstSlicePitch, srcPtr, &srcRegion, srcPitch, srcSlicePitch, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itors = findAll<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());

    EXPECT_EQ(numSlices, itors.size());
    for (auto i = 0u; i < numSlices; i++) {

        auto itor = itors[i];
        ASSERT_NE(genCmdList.end(), itor);

        auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
        EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(ptrOffset(srcPtr, srcSlicePitch * i)));
        EXPECT_EQ(bltCmd->getSourcePitch(), srcPitch);
        EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(ptrOffset(dstPtr, dstSlicePitch * i)));
        EXPECT_EQ(bltCmd->getDestinationPitch(), dstPitch);
    }

    if constexpr (IsPVC::isMatched<productFamily>()) {
        EXPECT_EQ(itors.back(), find<typename FamilyType::MEM_SET *>(genCmdList.begin(), itors.back()));
    }
    EXPECT_EQ(itors.back(), find<XY_COLOR_BLT *>(genCmdList.begin(), itors.back()));

    EXPECT_TRUE(cmdList.dummyBlitWa.isWaRequired);

    context->freeMem(buffer);
}

HWTEST2_PRODUCT_F(AppendMemoryCopyTests, givenCopyCommandListWithDummyBlitWaWhenCopyMemoryRegionThenDummyBlitIsNotProgrammedButIsRequiredForNextFlushProgramming, IsAtLeastXeCore) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;

    DebugManagerStateRestore restorer;

    NEO::debugManager.flags.ForceDummyBlitWa.set(1);

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = MemoryConstants::pageSize64k;
    void *buffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    auto result = context->allocHostMem(&hostDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = ptrOffset(buffer, offset);
    void *dstPtr = buffer;
    const auto numSlices = 32u;
    ze_copy_region_t dstRegion = {0, 0, 0, 8, 4, numSlices};
    ze_copy_region_t srcRegion = {0, 0, 0, 8, 4, numSlices};

    constexpr auto dstPitch = 32u;
    constexpr auto dstSlicePitch = 1024u;
    constexpr auto srcPitch = 64u;
    constexpr auto srcSlicePitch = 2048u;
    cmdList.appendMemoryCopyRegion(dstPtr, &dstRegion, dstPitch, dstSlicePitch, srcPtr, &srcRegion, srcPitch, srcSlicePitch, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itors = findAll<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());

    EXPECT_EQ(numSlices, itors.size());
    for (auto i = 0u; i < numSlices; i++) {

        auto itor = itors[i];
        ASSERT_NE(genCmdList.end(), itor);

        auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
        EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(ptrOffset(srcPtr, srcSlicePitch * i)));
        EXPECT_EQ(bltCmd->getSourcePitch(), srcPitch);
        EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(ptrOffset(dstPtr, dstSlicePitch * i)));
        EXPECT_EQ(bltCmd->getDestinationPitch(), dstPitch);
    }

    if constexpr (IsPVC::isMatched<productFamily>()) {
        EXPECT_EQ(itors.back(), find<typename FamilyType::MEM_SET *>(genCmdList.begin(), itors.back()));
    }
    EXPECT_EQ(itors.back(), find<XY_COLOR_BLT *>(genCmdList.begin(), itors.back()));

    EXPECT_TRUE(cmdList.dummyBlitWa.isWaRequired);

    context->freeMem(buffer);
}

struct AppendMemoryCopyFenceTest : public AppendMemoryCopyTests {
    void SetUp() override {
        debugManager.flags.EnableLocalMemory.set(1);
        AppendMemoryCopyTests::SetUp();
    }
    DebugManagerStateRestore restore;
};

HWTEST2_F(AppendMemoryCopyFenceTest, givenDeviceToHostCopyWhenProgrammingThenAddFence, IsAtLeastXeHpcCore) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    using MI_MEM_FENCE = typename FamilyType::MI_MEM_FENCE;

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 2;

    ze_event_desc_t eventDesc = {};
    ze_event_desc_t eventDescHostVisible = {};
    eventDescHostVisible.signal = ZE_EVENT_SCOPE_FLAG_HOST;

    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));

    auto hostVisibleEvent = DestroyableZeUniquePtr<L0::Event>(Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDescHostVisible, device, result));
    auto regularEvent = DestroyableZeUniquePtr<L0::Event>(Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;
    ze_command_queue_desc_t desc = {};

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdListRegular;
    cmdListRegular.initialize(device, NEO::EngineGroupType::copy, 0u);

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdListRegularInOrder;
    cmdListRegularInOrder.initialize(device, NEO::EngineGroupType::copy, 0u);
    cmdListRegularInOrder.enableInOrderExecution();

    auto queue1 = std::make_unique<Mock<CommandQueue>>(device, csr, &desc);
    auto queue2 = std::make_unique<Mock<CommandQueue>>(device, csr, &desc);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdListImmediate;
    cmdListImmediate.cmdListType = CommandList::CommandListType::typeImmediate;
    cmdListImmediate.cmdQImmediate = queue1.get();
    cmdListImmediate.initialize(device, NEO::EngineGroupType::copy, 0u);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdListImmediateInOrder;
    cmdListImmediateInOrder.cmdListType = CommandList::CommandListType::typeImmediate;
    cmdListImmediateInOrder.cmdQImmediate = queue2.get();
    cmdListImmediateInOrder.initialize(device, NEO::EngineGroupType::copy, 0u);
    cmdListImmediateInOrder.enableInOrderExecution();

    constexpr size_t allocSize = 1;
    void *hostBuffer = nullptr;
    void *deviceBuffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    result = context->allocHostMem(&hostDesc, allocSize, allocSize, &hostBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    result = context->allocDeviceMem(device->toHandle(), &deviceDesc, allocSize, allocSize, &deviceBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_copy_region_t dstRegion = {0, 0, 0, 1, 1, 1};
    ze_copy_region_t srcRegion = {0, 0, 0, 1, 1, 1};

    LinearStream *cmdStream = nullptr;
    size_t offset = 0;

    auto verify = [&](bool expected) {
        expected &= device->getProductHelper().isDeviceToHostCopySignalingFenceRequired();

        GenCmdList genCmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
        itor = find<MI_MEM_FENCE *>(itor, genCmdList.end());

        EXPECT_EQ(expected, genCmdList.end() != itor);

        return !::testing::Test::HasFailure();
    };

    for (bool inOrderCmdList : {true, false}) {
        for (bool immediateCmdList : {true, false}) {
            L0::CommandListCoreFamily<FamilyType::gfxCoreFamily> *cmdList = nullptr;

            if (immediateCmdList) {
                cmdList = inOrderCmdList ? &cmdListImmediateInOrder : &cmdListImmediate;
            } else {
                cmdList = inOrderCmdList ? &cmdListRegularInOrder : &cmdListRegular;
            }
            cmdStream = cmdList->getCmdContainer().getCommandStream();

            bool isImmediateInOrder = immediateCmdList && inOrderCmdList;

            // device to host - host visible event
            {
                offset = cmdStream->getUsed();
                cmdList->appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, hostVisibleEvent->toHandle(), 0, nullptr, copyParams);

                EXPECT_TRUE(verify(true));
            }

            // device to host - regular event
            {
                offset = cmdStream->getUsed();
                cmdList->appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, regularEvent->toHandle(), 0, nullptr, copyParams);

                EXPECT_TRUE(verify(isImmediateInOrder));
            }

            // device to host - no event
            {
                offset = cmdStream->getUsed();
                cmdList->appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, nullptr, 0, nullptr, copyParams);

                EXPECT_TRUE(verify(isImmediateInOrder));
            }

            // device to device - host visible event
            {
                offset = cmdStream->getUsed();
                cmdList->appendMemoryCopyRegion(deviceBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, hostVisibleEvent->toHandle(), 0, nullptr, copyParams);

                EXPECT_TRUE(verify(false));
            }

            // host to device - host visible event
            {
                offset = cmdStream->getUsed();
                cmdList->appendMemoryCopyRegion(deviceBuffer, &dstRegion, 1, 1, hostBuffer, &srcRegion, 1, 1, hostVisibleEvent->toHandle(), 0, nullptr, copyParams);

                EXPECT_TRUE(verify(false));
            }

            // host to host - host visible event
            {
                offset = cmdStream->getUsed();
                cmdList->appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, hostBuffer, &srcRegion, 1, 1, hostVisibleEvent->toHandle(), 0, nullptr, copyParams);

                EXPECT_TRUE(verify(false));
            }
        }
    }

    context->freeMem(hostBuffer);
    context->freeMem(deviceBuffer);
}

HWTEST2_F(AppendMemoryCopyFenceTest, givenAppendMemAdviseWithRegularAndHeapLessCmdListThenMemAdvicesAreDispatched, IsAtLeastXeHpcCore) {

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_command_queue_desc_t desc = {};
    auto mockCmdQHw = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &desc);
    mockCmdQHw->initialize(false, false, false);

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    constexpr size_t allocSize = 1;
    void *deviceBuffer = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    result = context->allocDeviceMem(device->toHandle(), &deviceDesc, allocSize, allocSize, &deviceBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto cmdListHandle = cmdList.toHandle();

    {
        cmdList.appendMemAdvise(device->toHandle(), deviceBuffer, allocSize, ZE_MEMORY_ADVICE_CLEAR_SYSTEM_MEMORY_PREFERRED_LOCATION);
        cmdList.close();
        CommandListExecutionInternalOptions internalOptions = {};
        mockCmdQHw->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);
        EXPECT_EQ(1u, cmdList.executeMemAdviseCallCount);
        EXPECT_EQ(1u, cmdList.getMemAdviseOperations().size());
    }

    {
        mockCmdQHw->heaplessModeEnabled = true;
        cmdList.reset();
        cmdList.appendMemAdvise(device->toHandle(), deviceBuffer, allocSize, ZE_MEMORY_ADVICE_CLEAR_SYSTEM_MEMORY_PREFERRED_LOCATION);
        cmdList.close();
        CommandListExecutionInternalOptions internalOptions = {};
        mockCmdQHw->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);
        EXPECT_EQ(2u, cmdList.executeMemAdviseCallCount);
        EXPECT_EQ(1u, cmdList.getMemAdviseOperations().size());
    }

    context->freeMem(deviceBuffer);
}

HWTEST2_F(AppendMemoryCopyFenceTest, givenRegularCmdListWhenDeviceToHostCopyProgrammedWithoutEventThenAddFenceDuringTagUpdate, IsAtLeastXeHpcCore) {

    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_MEM_FENCE = typename FamilyType::MI_MEM_FENCE;

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 2;

    ze_event_desc_t eventDesc = {};
    ze_event_desc_t eventDescHostVisible = {};
    eventDescHostVisible.signal = ZE_EVENT_SCOPE_FLAG_HOST;

    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));

    auto hostVisibleEvent = DestroyableZeUniquePtr<L0::Event>(Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDescHostVisible, device, result));
    auto regularEvent = DestroyableZeUniquePtr<L0::Event>(Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    ze_command_queue_desc_t desc = {};
    auto mockCmdQHw = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &desc);
    mockCmdQHw->initialize(true, false, false);

    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 1;
    void *hostBuffer = nullptr;
    void *deviceBuffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    ze_device_mem_alloc_desc_t deviceDesc = {};
    result = context->allocHostMem(&hostDesc, allocSize, allocSize, &hostBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    result = context->allocDeviceMem(device->toHandle(), &deviceDesc, allocSize, allocSize, &deviceBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_copy_region_t dstRegion = {0, 0, 0, 1, 1, 1};
    ze_copy_region_t srcRegion = {0, 0, 0, 1, 1, 1};

    size_t offset = 0;

    auto cmdStream = &mockCmdQHw->commandStream;
    auto cmdListHandle = cmdList.toHandle();

    const bool fenceSupported = device->getProductHelper().isDeviceToHostCopySignalingFenceRequired();

    auto verify = [&](bool expected) {
        expected &= fenceSupported;

        EXPECT_EQ(expected, cmdList.taskCountUpdateFenceRequired);

        GenCmdList genCmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto itorBegin = genCmdList.begin();
        auto miFence = find<MI_MEM_FENCE *>(itorBegin, genCmdList.end());
        EXPECT_EQ(expected, genCmdList.end() != miFence);

        if (expected) {
            itorBegin = miFence;
        }

        auto miFlush = find<MI_FLUSH_DW *>(itorBegin, genCmdList.end());
        EXPECT_NE(genCmdList.end(), miFlush);

        return !::testing::Test::HasFailure();
    };

    // device to host - host visible event
    {
        offset = cmdStream->getUsed();
        cmdList.appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, hostVisibleEvent->toHandle(), 0, nullptr, copyParams);
        cmdList.close();
        CommandListExecutionInternalOptions internalOptions = {};
        mockCmdQHw->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);

        EXPECT_TRUE(verify(false));
    }

    // device to host - regular event
    {
        cmdList.reset();
        offset = cmdStream->getUsed();
        cmdList.appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, regularEvent->toHandle(), 0, nullptr, copyParams);
        cmdList.close();
        CommandListExecutionInternalOptions internalOptions = {};
        mockCmdQHw->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);

        EXPECT_TRUE(verify(true));
    }

    // device to host - without event
    {
        cmdList.reset();
        offset = cmdStream->getUsed();
        cmdList.appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, nullptr, 0, nullptr, copyParams);
        cmdList.close();
        CommandListExecutionInternalOptions internalOptions = {};
        mockCmdQHw->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);

        EXPECT_TRUE(verify(true));
    }

    // reset requirement on cmdlist fence
    {
        cmdList.reset();
        offset = cmdStream->getUsed();
        cmdList.appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, nullptr, 0, nullptr, copyParams);
        EXPECT_EQ(fenceSupported, cmdList.taskCountUpdateFenceRequired);

        cmdList.appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, hostVisibleEvent->toHandle(), 0, nullptr, copyParams);
        EXPECT_FALSE(cmdList.taskCountUpdateFenceRequired);

        cmdList.close();
        CommandListExecutionInternalOptions internalOptions = {};
        mockCmdQHw->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);

        EXPECT_TRUE(verify(false));
    }

    context->freeMem(hostBuffer);
    context->freeMem(deviceBuffer);
}

HWTEST2_PRODUCT_F(AppendMemoryCopyTests, givenCopyCommandListImmediateWithDummyBlitWaWhenCopyMemoryThenDummyBlitIsNotProgrammedButIsRequiredForNextFlushProgramming, IsAtLeastXeCore) {

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;

    DebugManagerStateRestore restorer;

    NEO::debugManager.flags.ForceDummyBlitWa.set(1);

    ze_command_queue_desc_t queueDesc = {};
    auto queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    queue->isCopyOnlyCommandQueue = true;

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocSize = 4096;
    void *buffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    auto result = context->allocHostMem(&hostDesc, allocSize, allocSize, &buffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t offset = 64u;
    void *srcPtr = ptrOffset(buffer, offset);
    void *dstPtr = buffer;
    constexpr auto size = 1;
    cmdList.appendMemoryCopy(dstPtr, srcPtr, size, nullptr, 0, nullptr, copyParams);

    auto &cmdContainer = cmdList.getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0), cmdContainer.getCommandStream()->getUsed()));
    auto itors = findAll<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());

    EXPECT_EQ(1u, itors.size());
    auto itor = itors[0];
    ASSERT_NE(genCmdList.end(), itor);

    auto bltCmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(bltCmd->getSourceBaseAddress(), reinterpret_cast<uintptr_t>(srcPtr));
    EXPECT_EQ(bltCmd->getDestinationBaseAddress(), reinterpret_cast<uintptr_t>(dstPtr));

    if constexpr (IsPVC::isMatched<productFamily>()) {
        EXPECT_EQ(genCmdList.end(), find<typename FamilyType::MEM_SET *>(genCmdList.begin(), genCmdList.end()));
    }
    EXPECT_EQ(genCmdList.end(), find<XY_COLOR_BLT *>(genCmdList.begin(), genCmdList.end()));

    EXPECT_TRUE(cmdList.dummyBlitWa.isWaRequired);

    context->freeMem(buffer);
}

HWTEST_F(AppendMemoryCopyTests, givenInvalidExtWhenAppendMemoryCopyWithParametersCalledThenErrorIsReturned) {
    MockCommandListCoreFamily<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);

    uint32_t srcBuffer = 1;
    uint32_t dstBuffer = 0;
    ze_base_desc_t desc{};
    CmdListMemoryCopyParams memoryCopyParams{};
    ze_result_t result = cmdList.appendMemoryCopyWithParameters(&dstBuffer, &srcBuffer, sizeof(srcBuffer), &desc, nullptr, 0, nullptr, memoryCopyParams);
    EXPECT_NE(ZE_RESULT_SUCCESS, result);
}

struct StagingBuffersFixture : public AppendMemoryCopyTests {
    void SetUp() override {
        debugManager.flags.EnableCopyWithStagingBuffers.set(1);
        AppendMemoryCopyTests::SetUp();
        if (device->getProductHelper().useAdditionalBlitProperties()) {
            GTEST_SKIP();
        }
        ze_command_queue_desc_t queueDesc = {};
        this->queue = std::make_unique<Mock<CommandQueue>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
        this->queue->setTaskCount(1);

        ze_device_mem_alloc_desc_t deviceDesc = {};
        auto result = context->allocDeviceMem(device->toHandle(), &deviceDesc, size, size, &usmDevice);
        ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    }
    void TearDown() override {
        context->freeMem(usmDevice);
        AppendMemoryCopyTests::TearDown();
    }

    constexpr static size_t size = MemoryConstants::pageSize * 2;
    std::unique_ptr<Mock<CommandQueue>> queue;
    void *usmDevice;
    DebugManagerStateRestore restore;
};

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithoutStagingThenImportAllocation) {
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_FALSE(cmdList.getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());
}

HWTEST_F(StagingBuffersFixture, givenStagingCopiesNotAllowedWhenAppendMemoryCopyThenImportAllocation) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.setStagingCopiesAllowed(false);

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_FALSE(cmdList.getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithStagingAndNonUsmDstThenImportAllocation) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t src[size] = {};
    size_t dst[size] = {};
    auto res = cmdList.appendMemoryCopy(&dst, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_FALSE(cmdList.getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithStagingThenDontImportAllocation) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.callBaseExecute = true;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(2u, cmdList.appendMemoryCopyKernelWithGACalledCount);
    auto csr = cmdList.getCsr(false);
    EXPECT_TRUE(csr->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());
    auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(csr);
    if (L0GfxCoreHelper::useImmediateComputeFlushTask(device->getNEODevice()->getRootDeviceEnvironment())) {
        ImmediateDispatchFlags &recordedImmediateDispatchFlags = ultCsr->recordedImmediateDispatchFlags;
        EXPECT_TRUE(recordedImmediateDispatchFlags.requireTaskCountUpdate);
    } else {
        DispatchFlags &recordedDispatchFlags = ultCsr->recordedDispatchFlags;
        EXPECT_TRUE(recordedDispatchFlags.guardCommandBufferWithPipeControl);
    }
}

HWTEST_F(StagingBuffersFixture, givenMappedTimestampEventWhenAppendMemoryCopyWithStagingThenReferenceTimestampIsStored) {
    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE | ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP;
    eventPoolDesc.count = 1;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = 0;
    eventDesc.wait = 0;

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_NE(nullptr, event);

    auto referenceTs = event->peekReferenceTs();
    referenceTs->cpuTimeinNS = 0;
    referenceTs->gpuTimeStamp = 0;

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.callBaseExecute = true;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
    EXPECT_NE(0u, referenceTs->cpuTimeinNS);
}

HWTEST_F(StagingBuffersFixture, givenSharedSystemAllowedAndInOrderCmdListWithPendingWorkWhenAppendMemoryCopyThenStagingUsed) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0xf};

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.callBaseExecute = true;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.enableInOrderExecution();
    cmdList.inOrderExecInfo->addCounterValue(1);
    cmdList.inOrderExecInfo->setProgrammedCounterValue(cmdList.inOrderExecInfo->getCounterValue());
    *cmdList.inOrderExecInfo->getBaseHostAddress(0) = 0;

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersFixture, givenSharedSystemAllowedAndCmdListWithDependenciesPresentWhenAppendMemoryCopyThenStagingUsed) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0xf};

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.callBaseExecute = true;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.dependenciesPresent = true;

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

template <typename BaseFixture>
struct StagingHostSignaledEventFixture : public BaseFixture {
    void SetUp() override {
        BaseFixture::SetUp();
        if (this->IsSkipped()) {
            return;
        }
        ze_event_pool_desc_t eventPoolDesc = {ZE_STRUCTURE_TYPE_EVENT_POOL_DESC};
        eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
        eventPoolDesc.count = 1;
        ze_result_t result = ZE_RESULT_SUCCESS;
        this->eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(this->driverHandle.get(), this->context, 0, nullptr, &eventPoolDesc, result));
        ASSERT_EQ(ZE_RESULT_SUCCESS, result);

        ze_event_desc_t eventDesc = {ZE_STRUCTURE_TYPE_EVENT_DESC};
        eventDesc.index = 0;
        eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
        eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
        ASSERT_EQ(ZE_RESULT_SUCCESS, this->eventPool->createEvent(&eventDesc, &this->hostSignaledEvent));
    }

    void TearDown() override {
        if (this->hostSignaledEvent) {
            L0::Event::fromHandle(this->hostSignaledEvent)->destroy();
        }
        this->eventPool.reset();
        BaseFixture::TearDown();
    }

    template <typename CmdListT>
    void initializeCmdList(CmdListT &cmdList, bool inOrder) {
        cmdList.cmdQImmediate = this->queue.get();
        cmdList.initialize(this->device, NEO::EngineGroupType::compute, 0u);
        if (inOrder) {
            cmdList.enableInOrderExecution();
        }
    }

    template <typename CmdListT>
    ze_result_t appendApiWaitOnHostSignaledEvent(CmdListT &cmdList) {
        CmdListWaitEventParameters waitEventsParameters{.apiRequest = true};
        return cmdList.appendWaitOnEvents(1, &this->hostSignaledEvent, waitEventsParameters);
    }

    std::unique_ptr<L0::EventPool> eventPool;
    ze_event_handle_t hostSignaledEvent = nullptr;
};

struct StagingBuffersExternalDependencyFixture : public StagingHostSignaledEventFixture<StagingBuffersFixture> {
    void SetUp() override {
        StagingHostSignaledEventFixture<StagingBuffersFixture>::SetUp();
        if (IsSkipped()) {
            return;
        }
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, size, size, &usmDeviceDst));
    }

    void TearDown() override {
        if (usmDeviceDst) {
            context->freeMem(usmDeviceDst);
        }
        StagingHostSignaledEventFixture<StagingBuffersFixture>::TearDown();
    }

    template <typename CmdListT>
    void completeInOrderWork(CmdListT &cmdList) {
        *cmdList.inOrderExecInfo->getBaseHostAddress(0) = cmdList.inOrderExecInfo->getCounterValue();
    }

    template <typename CmdListT>
    void makeQueueTaskCountPending(CmdListT &cmdList) {
        queue->setTaskCount(static_cast<TaskCountType>(*cmdList.getCsr(false)->getTagAddress()) + 1);
    }

    void *usmDeviceDst = nullptr;
};

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithPendingWaitOnEventWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithPendingBarrierOnEventWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    CmdListWaitEventParameters waitEventsParameters{};
    CmdListSignalEventParameters signalEventParameters{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendBarrier(nullptr, 1, &hostSignaledEvent, waitEventsParameters, signalEventParameters));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithPendingDeviceCopyWaitingOnEventWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    makeQueueTaskCountPending(cmdList);
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendMemoryCopy(usmDeviceDst, usmDevice, size, nullptr, 1, &hostSignaledEvent, copyParams));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithPendingHostFunctionWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    auto pHostFunction = reinterpret_cast<ze_host_function_callback_t>(0xa'0000);
    CmdListHostFunctionParameters parameters{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendHostFunction(pHostFunction, nullptr, nullptr, nullptr, 0, nullptr, parameters));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithPendingWaitOnMemoryWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    zex_wait_on_mem_desc_t desc = {};
    desc.actionFlag = ZEX_WAIT_ON_MEMORY_FLAG_NOT_EQUAL;
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendWaitOnMemory(reinterpret_cast<void *>(&desc), usmDevice, 1, nullptr, false));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithCompletedWaitOnEventWhenAppendMemoryCopyFromHostThenStagingUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));
    completeInOrderWork(cmdList);

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithWaitOnAlreadySignaledEventWhenAppendMemoryCopyFromHostThenStagingUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    L0::Event::fromHandle(hostSignaledEvent)->hostSignal(false);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithPendingWaitOnEventWhenAppendMemoryCopyToHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));

    size_t dst[size] = {};
    auto res = cmdList.appendMemoryCopy(&dst, usmDevice, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCmdListWithPendingWorkWithoutExternalWaitWhenAppendMemoryCopyFromHostThenStagingUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendMemoryCopy(usmDeviceDst, usmDevice, size, nullptr, 0, nullptr, copyParams));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCounterRestartedAfterRecordedWaitWhenAppendMemoryCopyFromHostThenStagingUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));
    cmdList.inOrderExecInfo->resetCounterValue();

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCounterMovedToNewOffsetAfterRecordedWaitAndWaitPendingWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));
    cmdList.inOrderExecInfo->setAllocationOffset(MemoryConstants::cacheLineSize * 4);
    cmdList.inOrderExecInfo->resetCounterValue();

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenInOrderCounterMovedToNewOffsetAfterRecordedWaitAndWaitCompletedWhenAppendMemoryCopyFromHostThenStagingUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));
    completeInOrderWork(cmdList);
    cmdList.inOrderExecInfo->setAllocationOffset(MemoryConstants::cacheLineSize * 4);
    cmdList.inOrderExecInfo->resetCounterValue();

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenOutOfOrderCmdListWithPendingWaitOnEventWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, false);
    makeQueueTaskCountPending(cmdList);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenOutOfOrderCmdListWithCompletedWaitOnEventWhenAppendMemoryCopyFromHostThenStagingUsed) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, false);
    auto csr = cmdList.getCsr(false);
    makeQueueTaskCountPending(cmdList);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));
    *csr->getTagAddress() = cmdList.cmdQImmediate->getTaskCount();

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenRegularCmdListWithWaitOnEventAppendedToInOrderCmdListWhenAppendMemoryCopyFromHostThenStagingNotUsed) {
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> regularCmdList(CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    CmdListWaitEventParameters waitEventsParameters{.apiRequest = true};
    ASSERT_EQ(ZE_RESULT_SUCCESS, regularCmdList->appendWaitOnEvents(1, &hostSignaledEvent, waitEventsParameters));
    regularCmdList->close();

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    auto regularCmdListHandle = regularCmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendCommandLists(1, &regularCmdListHandle, nullptr, 0, nullptr, internalOptions));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);
}

HWTEST_F(StagingBuffersExternalDependencyFixture, givenRegularCmdListWithWaitOnEventAppendedToOutOfOrderDualStreamCmdListAndOnlyCopyOffloadTaskCountPendingWhenAppendMemoryCopyFromHostThenStagingUsedOnlyAfterCopyOffloadTaskCountCompletes) {
    auto copyOffloadCsr = device->getNEODevice()->getInternalEngine().commandStreamReceiver;
    ASSERT_NE(queue->getCsr(), copyOffloadCsr);
    ze_command_queue_desc_t queueDesc = {};
    auto copyOffloadQueue = std::make_unique<Mock<CommandQueue>>(device, copyOffloadCsr, &queueDesc);
    copyOffloadQueue->setTaskCount(static_cast<TaskCountType>(*copyOffloadCsr->getTagAddress()) + 1);

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> regularCmdList(CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    CmdListWaitEventParameters waitEventsParameters{.apiRequest = true};
    ASSERT_EQ(ZE_RESULT_SUCCESS, regularCmdList->appendWaitOnEvents(1, &hostSignaledEvent, waitEventsParameters));
    regularCmdList->close();

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, false);
    cmdList.cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = copyOffloadQueue.get();
    cmdList.copyOffloadMode = CopyOffloadModes::dualStream;

    auto regularCmdListHandle = regularCmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendCommandLists(1, &regularCmdListHandle, nullptr, 0, nullptr, internalOptions));
    *cmdList.getCsr(false)->getTagAddress() = cmdList.cmdQImmediate->getTaskCount();

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingMemoryCopyCalledCount);

    *copyOffloadCsr->getTagAddress() = copyOffloadQueue->getTaskCount();

    auto srcNotImported = alignedMalloc(size, MemoryConstants::cacheLineSize);
    res = cmdList.appendMemoryCopy(usmDevice, srcNotImported, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingMemoryCopyCalledCount);

    alignedFree(srcNotImported);
    cmdList.cmdQImmediateCopyOffload = {};
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithDstNonUsmThenDontImportAllocation) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.callBaseExecute = true;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t dst[size] = {};
    auto res = cmdList.appendMemoryCopy(&dst, usmDevice, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(2u, cmdList.appendMemoryCopyKernelWithGACalledCount);
    auto csr = cmdList.getCsr(false);
    EXPECT_TRUE(csr->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());
    auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(csr);
    if (L0GfxCoreHelper::useImmediateComputeFlushTask(device->getNEODevice()->getRootDeviceEnvironment())) {
        ImmediateDispatchFlags &recordedImmediateDispatchFlags = ultCsr->recordedImmediateDispatchFlags;
        EXPECT_TRUE(recordedImmediateDispatchFlags.requireTaskCountUpdate);
    } else {
        DispatchFlags &recordedDispatchFlags = ultCsr->recordedDispatchFlags;
        EXPECT_TRUE(recordedDispatchFlags.guardCommandBufferWithPipeControl);
    }
}

HWTEST_F(StagingBuffersFixture, givenLowThrottleCmdListWhenAppendMemoryCopyWithStagingToNonUsmDstThenKmdNotifyFallbackWaitUsesCmdListThrottle) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.callBaseExecute = true;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.queueThrottle = NEO::QueueThrottle::LOW;

    auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(cmdList.getCsr(false));
    ultCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;

    size_t dst[size] = {};
    auto res = cmdList.appendMemoryCopy(&dst, usmDevice, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_FALSE(ultCsr->waitForTaskCountCalled);
    ASSERT_FALSE(ultCsr->waitForTaskCountWithKmdNotifyInputParams.empty());
    for (const auto &waitParams : ultCsr->waitForTaskCountWithKmdNotifyInputParams) {
        EXPECT_EQ(NEO::QueueThrottle::LOW, waitParams.throttle);
    }
}

HWTEST_F(StagingBuffersFixture, givenSharedSystemUsmThenDontUseStagingBuffers) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);
    debugManager.flags.EmitMemAdvisePriorToCopyForNonUsm.set(1);
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};
    sharedSystemMemCapabilities = 0xf;

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.getMemAdviseOperations().size());
}

HWTEST_F(StagingBuffersFixture, givenStagingBufferManagerDestroyedAndHostSynchronizeCalledThenSuccessReturned) {
    driverHandle->stagingBufferManager.reset();
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    auto res = cmdList.hostSynchronize(std::numeric_limits<uint64_t>::max());
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
}

HWTEST_F(StagingBuffersFixture, givenStagingBufferAllocationFailureWhenAppendMemoryCopyThenReturnOutOfHostMemory) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);

    auto memoryManager = static_cast<NEO::MockMemoryManager *>(device->getNEODevice()->getMemoryManager());
    memoryManager->isMockHostMemoryManager = true;
    memoryManager->forceFailureInPrimaryAllocation = true;
    driverHandle->svmAllocsManager->cleanupUSMAllocCaches();
    driverHandle->stagingBufferManager.reset(new NEO::StagingBufferManager{driverHandle->svmAllocsManager, driverHandle->rootDeviceIndices, driverHandle->deviceBitfields, false});

    res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, res);
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithStagingWhenAppendFailedThenPropagateError) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t src[size] = {};
    cmdList.callAppendMemoryCopyKernelWithGABase = false;
    cmdList.appendMemoryCopyKernelWithGACalledCountReturnValue = ZE_RESULT_ERROR_UNKNOWN;
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_ERROR_UNKNOWN, res);
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithImportedDstAllocationThenDontUseStaging) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    auto dst = reinterpret_cast<void *>(0x100000);
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->importExternalPointer(dst, size));
    auto res = cmdList.appendMemoryCopy(dst, usmDevice, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendMemoryCopyKernelWithGACalledCount);
    EXPECT_TRUE(cmdList.getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());

    driverHandle->releaseImportedPointer(dst);
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithImportedAllocationThenDontUseStaging) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    size_t src[size] = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->importExternalPointer(&src, size));
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_TRUE(cmdList.getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());

    driverHandle->releaseImportedPointer(src);
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithStagingAndProfilingThenProfilingApplied) {
    using DefaultWalkerType = FamilyType::DefaultWalkerType;
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    auto cmdStream = cmdList.getCmdContainer().getCommandStream();

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, event->getPacketsInUse());

    uint64_t globalStartAddress = event->getGpuAddress(device) + event->getGlobalStartOffset();
    uint64_t contextStartAddress = event->getGpuAddress(device) + event->getContextStartOffset();
    uint64_t globalEndAddress = event->getGpuAddress(device) + event->getGlobalEndOffset();
    uint64_t contextEndAddress = event->getGpuAddress(device) + event->getContextEndOffset();
    GenCmdList parsedCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(parsedCmdList, ptrOffset(cmdStream->getCpuBase(), 0), cmdStream->getUsed()));
    auto begin = parsedCmdList.begin();
    validateTimestampRegisters<FamilyType>(parsedCmdList,
                                           begin,
                                           RegisterOffsets::globalTimestampLdw, globalStartAddress,
                                           ContextTimestampRegister<FamilyType>::getRegisterOffsetLow(), contextStartAddress,
                                           false,
                                           true);

    auto itorWalkers = findAll<DefaultWalkerType *>(parsedCmdList.begin(), parsedCmdList.end());
    ASSERT_EQ(2u, itorWalkers.size());
    validateTimestampRegisters<FamilyType>(parsedCmdList,
                                           itorWalkers[1],
                                           RegisterOffsets::globalTimestampLdw, globalEndAddress,
                                           ContextTimestampRegister<FamilyType>::getRegisterOffsetLow(), contextEndAddress,
                                           false,
                                           true);
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithStagingAndEventWithoutProfilingThenBarrierSubmitted) {
    using DefaultWalkerType = FamilyType::DefaultWalkerType;
    using PIPE_CONTROL = FamilyType::PIPE_CONTROL;
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    auto cmdStream = cmdList.getCmdContainer().getCommandStream();

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, event->getPacketsInUse());

    uint64_t contextStartAddress = event->getGpuAddress(device) + event->getContextStartOffset();
    GenCmdList parsedCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(parsedCmdList, ptrOffset(cmdStream->getCpuBase(), 0), cmdStream->getUsed()));
    auto itorWalkers = findAll<DefaultWalkerType *>(parsedCmdList.begin(), parsedCmdList.end());
    ASSERT_EQ(2u, itorWalkers.size());
    auto itorPipeControl = findAll<PIPE_CONTROL *>(itorWalkers[1], parsedCmdList.end());

    bool isEventSignaled = false;
    for (auto &it : itorPipeControl) {
        auto pipeControl = genCmdCast<PIPE_CONTROL *>(*it);
        if (pipeControl->getPostSyncOperation() == PIPE_CONTROL::POST_SYNC_OPERATION::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA) {
            auto barrierNodeAddress = pipeControl->getAddress();
            isEventSignaled |= (barrierNodeAddress == contextStartAddress);
        }
    }
    EXPECT_TRUE(isEventSignaled);
}

HWTEST2_F(StagingBuffersFixture, givenSingleTransferStagingAndEventWithoutProfilingThenBarrierNotSubmitted, IsAtLeastXeCore) {
    using DefaultWalkerType = FamilyType::DefaultWalkerType;
    using PIPE_CONTROL = FamilyType::PIPE_CONTROL;
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    auto cmdStream = cmdList.getCmdContainer().getCommandStream();

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    constexpr static auto transferSize = MemoryConstants::pageSize;
    size_t src[transferSize] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, transferSize, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, event->getPacketsInUse());

    uint64_t contextStartAddress = event->getGpuAddress(device) + event->getContextStartOffset();
    GenCmdList parsedCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(parsedCmdList, ptrOffset(cmdStream->getCpuBase(), 0), cmdStream->getUsed()));
    auto itorWalkers = findAll<DefaultWalkerType *>(parsedCmdList.begin(), parsedCmdList.end());
    ASSERT_EQ(1u, itorWalkers.size());
    auto itorPipeControl = findAll<PIPE_CONTROL *>(itorWalkers[0], parsedCmdList.end());

    bool isEventSignaled = false;
    for (auto &it : itorPipeControl) {
        auto pipeControl = genCmdCast<PIPE_CONTROL *>(*it);
        if (pipeControl->getPostSyncOperation() == PIPE_CONTROL::POST_SYNC_OPERATION::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA) {
            auto barrierNodeAddress = pipeControl->getAddress();
            isEventSignaled |= (barrierNodeAddress == contextStartAddress);
        }
    }
    EXPECT_FALSE(isEventSignaled);
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithOOQCmdListAndCounterBasedEventThenReturnFail) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;
    ze_event_pool_counter_based_exp_desc_t counterBasedExtension = {ZE_STRUCTURE_TYPE_COUNTER_BASED_EVENT_POOL_EXP_DESC};
    counterBasedExtension.flags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE | ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_NON_IMMEDIATE;
    eventPoolDesc.pNext = &counterBasedExtension;
    ze_event_desc_t eventDesc = {};
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);
}

HWTEST_F(StagingBuffersFixture, givenAppendMemoryCopyWithCounterBasedEventThenCounterSetCorrectly) {
    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;
    ze_command_queue_desc_t desc = {};
    desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    auto cmdQueue = std::make_unique<Mock<CommandQueue>>(device, csr, &desc);
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = cmdQueue.get();
    cmdList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    cmdList.enableInOrderExecution();

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;
    ze_event_pool_counter_based_exp_desc_t counterBasedExtension = {ZE_STRUCTURE_TYPE_COUNTER_BASED_EVENT_POOL_EXP_DESC};
    counterBasedExtension.flags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE | ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_NON_IMMEDIATE;
    eventPoolDesc.pNext = &counterBasedExtension;
    ze_event_desc_t eventDesc = {};
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    size_t src[size] = {};
    auto res = cmdList.appendMemoryCopy(usmDevice, &src, size, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(cmdList.inOrderExecInfo->getCounterValue(), event->getInOrderExecBaseSignalValue());
}

HWTEST2_F(StagingBuffersFixture, givenAppendMemoryCopyAndRegularEventWithProfilingThenCounterSetCorrectly, IsAtLeastXeCore) {
    using MI_LOAD_REGISTER_REG = typename FamilyType::MI_LOAD_REGISTER_REG;
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    debugManager.flags.EnableWalkerPostSyncSkip.set(1);

    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;
    ze_command_queue_desc_t desc = {};
    desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    auto cmdQueue = std::make_unique<Mock<CommandQueue>>(device, csr, &desc);
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> commandList;
    commandList.cmdQImmediate = cmdQueue.get();
    commandList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    commandList.enableInOrderExecution();

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    eventPoolDesc.count = 1;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = 0;
    eventDesc.wait = 0;

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    size_t src[size] = {};
    auto commandStreamOffset = commandList.getCmdContainer().getCommandStream()->getUsed();
    auto res = commandList.appendMemoryCopy(usmDevice, &src, size, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(commandList.getCmdContainer().getCommandStream()->getCpuBase(), commandStreamOffset),
        commandList.getCmdContainer().getCommandStream()->getUsed() - commandStreamOffset));
    {
        auto itor = find<MI_LOAD_REGISTER_REG *>(cmdList.begin(), cmdList.end());
        ASSERT_NE(cmdList.end(), itor);
        auto cmd = genCmdCast<MI_LOAD_REGISTER_REG *>(*itor);
        EXPECT_EQ(RegisterOffsets::globalTimestampLdw, cmd->getSourceRegisterAddress());
    }

    {
        auto signalCounterFound = false;
        auto itor = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
        ASSERT_NE(0u, itor.size());
        for (auto it : itor) {
            auto cmd = genCmdCast<PIPE_CONTROL *>(*it);
            if (cmd->getPostSyncOperation() != PIPE_CONTROL::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA) {
                continue;
            }
            EXPECT_EQ(commandList.inOrderExecInfo->getBaseDeviceAddress(), NEO::UnitTestHelper<FamilyType>::getPipeControlPostSyncAddress(*cmd));
            EXPECT_FALSE(cmd->getDcFlushEnable());
            signalCounterFound = true;
        }
        EXPECT_TRUE(signalCounterFound);
    }
}

using ImageStagingSupport = IsNotAnyGfxCores<IGFX_XE_HPC_CORE>;

struct StagingImageBuffersFixture : public StagingBuffersFixture {
    void SetUp() override {
        StagingBuffersFixture::SetUp();
        if (device->getDeviceInfo().imageSupport == false) {
            GTEST_SKIP();
        }
        auto kernel = device->getBuiltinFunctionsLib()->getImageFunction(ImageBuiltIn::copyBufferToImage3dBytes, getDefaultBuiltInMode());
        auto mockBuiltinKernel = static_cast<Mock<::L0::KernelImp> *>(kernel);
        mockBuiltinKernel->setArgRedescribedImageCallBase = false;
    }
};

HWTEST2_F(StagingImageBuffersFixture, givenAppendImageCopyFromMemoryWithNonUsmPtrThenStagingUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenSpaceCheckFailsForStagingChunkWhenAppendImageCopyFromMemoryThenErrorIsReturned, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.checkAvailableSpaceFailFromCall = 2u;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
    EXPECT_EQ(2u, cmdList.checkAvailableSpaceCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenSpaceCheckFailsForStagingChunkWhenAppendImageCopyToMemoryThenErrorIsReturned, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.checkAvailableSpaceFailFromCall = 2u;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), &region, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
    EXPECT_EQ(2u, cmdList.checkAvailableSpaceCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenAppendImageCopyToMemoryWithNonUsmPtrThenStagingUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenSharedSystemAllowedAndInOrderCmdListWithPendingWorkWhenAppendImageCopyFromMemoryThenStagingNotUsed, ImageStagingSupport) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0xf};

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.enableInOrderExecution();
    cmdList.inOrderExecInfo->addCounterValue(1);
    cmdList.inOrderExecInfo->setProgrammedCounterValue(cmdList.inOrderExecInfo->getCounterValue());
    *cmdList.inOrderExecInfo->getBaseHostAddress(0) = 0;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBuf = reinterpret_cast<void *>(0x100000);
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);
}

struct StagingImageBuffersExternalDependencyFixture : public StagingHostSignaledEventFixture<StagingImageBuffersFixture> {
    void SetUp() override {
        StagingHostSignaledEventFixture<StagingImageBuffersFixture>::SetUp();
        if (IsSkipped()) {
            return;
        }
        auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
        sharedSystemMemCapabilitiesBackup = std::make_unique<VariableBackup<uint64_t>>(&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0);
        hostBuf = alignedMalloc(size, MemoryConstants::cacheLineSize);
    }

    void TearDown() override {
        alignedFree(hostBuf);
        sharedSystemMemCapabilitiesBackup.reset();
        StagingHostSignaledEventFixture<StagingImageBuffersFixture>::TearDown();
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    std::unique_ptr<WhiteBox<::L0::ImageCoreFamily<gfxCoreFamily>>> createImage() {
        ze_image_desc_t imgDesc = {};
        imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
        imgDesc.type = ZE_IMAGE_TYPE_3D;
        imgDesc.width = 8;
        imgDesc.height = 4;
        imgDesc.depth = 1;
        auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<gfxCoreFamily>>>();
        imageHw->initialize(device, &imgDesc);
        return imageHw;
    }

    std::unique_ptr<VariableBackup<uint64_t>> sharedSystemMemCapabilitiesBackup;
    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    void *hostBuf = nullptr;
};

HWTEST2_F(StagingImageBuffersExternalDependencyFixture, givenSharedSystemNotAllowedAndInOrderCmdListWithPendingWaitOnEventWhenAppendImageCopyFromMemoryThenStagingNotUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));
    auto imageHw = createImage<FamilyType::gfxCoreFamily>();

    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersExternalDependencyFixture, givenSharedSystemNotAllowedAndInOrderCmdListWithPendingWaitOnEventWhenAppendImageCopyToMemoryThenStagingNotUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    initializeCmdList(cmdList, true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, appendApiWaitOnHostSignaledEvent(cmdList));
    auto imageHw = createImage<FamilyType::gfxCoreFamily>();

    auto res = cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenSharedSystemNotAllowedAndInOrderCmdListWithPendingWorkWhenAppendImageCopyFromMemoryThenStagingUsed, ImageStagingSupport) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0};

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.enableInOrderExecution();
    cmdList.inOrderExecInfo->addCounterValue(1);
    cmdList.inOrderExecInfo->setProgrammedCounterValue(cmdList.inOrderExecInfo->getCounterValue());
    *cmdList.inOrderExecInfo->getBaseHostAddress(0) = 0;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenSharedSystemAllowedAndInOrderCmdListWithCompletedWorkWhenAppendImageCopyFromMemoryThenStagingUsed, ImageStagingSupport) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0xf};

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.enableInOrderExecution();
    cmdList.inOrderExecInfo->addCounterValue(1);
    *cmdList.inOrderExecInfo->getBaseHostAddress(0) = cmdList.inOrderExecInfo->getCounterValue();

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenSharedSystemAllowedAndCmdListWithDependenciesPresentWhenAppendImageCopyFromMemoryThenStagingNotUsed, ImageStagingSupport) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0xf};

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.dependenciesPresent = true;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBuf = reinterpret_cast<void *>(0x100000);
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenSharedSystemNotAllowedAndCmdListWithDependenciesPresentWhenAppendImageCopyFromMemoryThenStagingUsed, ImageStagingSupport) {
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities, 0};

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.dependenciesPresent = true;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenStagingCopiesNotAllowedWhenAppendImageCopyFromMemoryThenStagingNotUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.setStagingCopiesAllowed(false);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBuf = reinterpret_cast<void *>(0x100000);
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenStagingCopiesNotAllowedWhenAppendImageCopyToMemoryThenStagingNotUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.setStagingCopiesAllowed(false);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBuf = reinterpret_cast<void *>(0x100000);
    auto res = cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenBufferImageOnUserMemoryAndRegionWithRowsBeyondImageWhenAppendImageCopyFromAndToMemoryWithNonUsmPtrThenInvalidArgumentReturnedWithoutStaging, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_pitched_exp_desc_t pitchedDesc = {ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC};
    pitchedDesc.ptr = usmDevice;
    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.pNext = &pitchedDesc;
    imgDesc.type = ZE_IMAGE_TYPE_BUFFER;
    imgDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    imgDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    imgDesc.width = size;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHw->initialize(device, &imgDesc));

    const ze_image_region_t region = {0, 0, 0, static_cast<uint32_t>(imgDesc.width / sizeof(uint32_t)), 2, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    const auto cmdStreamUsed = cmdList.getCmdContainer().getCommandStream()->getUsed();

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), &region, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);
    EXPECT_EQ(cmdStreamUsed, cmdList.getCmdContainer().getCommandStream()->getUsed());
}

HWTEST2_F(StagingImageBuffersFixture, givenBufferImageTransferLargerThanStagingChunkWhenAppendImageCopyFromAndToMemoryWithNonUsmPtrThenStagingNotUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_BUFFER;
    imgDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    imgDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    imgDesc.width = NEO::getDefaultStagingBufferSize() * 2;
    ASSERT_LE(imgDesc.width, size);
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHw->initialize(device, &imgDesc));

    auto hostBuf = alignedMalloc(size, MemoryConstants::cacheLineSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, nullptr, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), nullptr, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(0u, cmdList.appendStagingImageTransferCalledCount);

    alignedFree(hostBuf);
}

HWTEST2_F(StagingImageBuffersFixture, givenBufferImageTransferWithinStagingChunkWhenAppendImageCopyFromMemoryWithNonUsmPtrThenStagingUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_BUFFER;
    imgDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    imgDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    imgDesc.width = NEO::getDefaultStagingBufferSize();
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHw->initialize(device, &imgDesc));

    auto hostBuf = alignedMalloc(size, MemoryConstants::cacheLineSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, nullptr, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);

    alignedFree(hostBuf);
}

HWTEST2_F(StagingImageBuffersFixture, givenAppendImageCopyFromMemoryExtWithNonUsmPtrThenStagingUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyFromMemoryExt(imageHw->toHandle(), hostBuf, &region, 0, 0, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenAppendImageCopyToMemoryExtWithNonUsmPtrThenStagingUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyToMemoryExt(hostBuf, imageHw->toHandle(), &region, 0, 0, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenAppendImageCopyFromMemoryWithNullRegionAndNonUsmPtrThenStagingUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, nullptr, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenAppendImageCopyFromMemoryWithoutStagingEnabledThenStagingNotUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    auto hostBuf = alignedMalloc(size, MemoryConstants::cacheLineSize);
    EXPECT_TRUE(cmdList.isValidForStagingImageTransfer(hostBuf, size, 0u));

    debugManager.flags.EnableCopyWithStagingBuffers.set(0);
    EXPECT_FALSE(cmdList.isValidForStagingImageTransfer(hostBuf, size, 0u));

    alignedFree(hostBuf);
}

HWTEST2_F(StagingImageBuffersFixture, givenSharedSystemUsmThenDontUseStagingBuffersForImage, ImageStagingSupport) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};
    sharedSystemMemCapabilities = 0xf;

    auto hostBuf = alignedMalloc(size, MemoryConstants::cacheLineSize);
    EXPECT_FALSE(cmdList.isValidForStagingImageTransfer(hostBuf, size, 0u));
    alignedFree(hostBuf);
}

HWTEST2_F(StagingImageBuffersFixture, givenAppendImageCopyFromMemoryWithUsmPtrThenStagingNotUsed, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    EXPECT_FALSE(cmdList.isValidForStagingImageTransfer(usmDevice, size, 0u));
}

using ImageStagingBaseSupport = IsNotAnyGfxCores<IGFX_GEN12LP_CORE, IGFX_XE_HPC_CORE>;

HWTEST2_F(StagingImageBuffersFixture, givenMappedTimestampEventWhenMultiChunkStagingImageTransferThenReferenceTimestampIsStored, ImageStagingBaseSupport) {
    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE | ZE_EVENT_POOL_FLAG_KERNEL_MAPPED_TIMESTAMP;
    eventPoolDesc.count = 1;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = 0;
    eventDesc.wait = 0;

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_NE(nullptr, event);

    auto referenceTs = event->peekReferenceTs();
    referenceTs->cpuTimeinNS = 0;
    referenceTs->gpuTimeStamp = 0;

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.callBaseExecute = true;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 256;
    imgDesc.height = 16;
    imgDesc.depth = 2;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 256, 16, 2};
    constexpr size_t hostBufSize = 256 * 16 * 2 * 4;
    auto hostBufStorage = allocateAlignedMemory(hostBufSize, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();

    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
    EXPECT_NE(0u, referenceTs->cpuTimeinNS);
}

HWTEST2_F(StagingImageBuffersFixture, givenInterruptModeEventAndMultiChunkStagingImageTransferThenEncodeUserInterruptIsProgrammed, ImageStagingBaseSupport) {
    using MI_USER_INTERRUPT = typename FamilyType::MI_USER_INTERRUPT;

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    auto cmdStream = cmdList.getCmdContainer().getCommandStream();

    auto mockProductHelper = new MockProductHelper;
    mockProductHelper->isInterruptSupportedResult = true;
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[0]->productHelper.reset(mockProductHelper);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    zex_intel_event_sync_mode_exp_desc_t syncModeDesc = {ZEX_INTEL_STRUCTURE_TYPE_EVENT_SYNC_MODE_EXP_DESC};
    syncModeDesc.syncModeFlags = ZEX_INTEL_EVENT_SYNC_MODE_EXP_FLAG_SIGNAL_INTERRUPT;
    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.pNext = &syncModeDesc;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_TRUE(event->isInterruptModeEnabled());

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 256;
    imgDesc.height = 16;
    imgDesc.depth = 2;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 256, 16, 2};
    constexpr size_t hostBufSize = 256 * 16 * 2 * 4;
    auto hostBufStorage = allocateAlignedMemory(hostBufSize, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();

    auto offset = cmdStream->getUsed();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);

    GenCmdList parsedCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(parsedCmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
    auto userInterruptCmds = findAll<MI_USER_INTERRUPT *>(parsedCmdList.begin(), parsedCmdList.end());
    EXPECT_EQ(1u, userInterruptCmds.size());
}

HWTEST2_F(StagingImageBuffersFixture, givenSignalWithUserInterruptTimestampEventAndMultiChunkStagingImageTransferThenEncodeUserInterruptIsProgrammed, ImageStagingBaseSupport) {
    using MI_USER_INTERRUPT = typename FamilyType::MI_USER_INTERRUPT;

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    auto cmdStream = cmdList.getCmdContainer().getCommandStream();

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    eventPoolDesc.count = 1;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    event->setSignalWithUserInterrupt(true);
    ASSERT_FALSE(event->isInterruptModeEnabled());
    ASSERT_TRUE(event->isEventTimestampFlagSet());

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 256;
    imgDesc.height = 16;
    imgDesc.depth = 2;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 256, 16, 2};
    constexpr size_t hostBufSize = 256 * 16 * 2 * 4;
    auto hostBufStorage = allocateAlignedMemory(hostBufSize, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();

    auto offset = cmdStream->getUsed();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);

    GenCmdList parsedCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(parsedCmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
    auto userInterruptCmds = findAll<MI_USER_INTERRUPT *>(parsedCmdList.begin(), parsedCmdList.end());
    EXPECT_EQ(1u, userInterruptCmds.size());
}

HWTEST2_F(StagingImageBuffersFixture, givenOOQCmdListAndCounterBasedEventWhenMultiChunkStagingImageTransferThenInvalidArgumentReturned, ImageStagingBaseSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;
    ze_event_pool_counter_based_exp_desc_t counterBasedExtension = {ZE_STRUCTURE_TYPE_COUNTER_BASED_EVENT_POOL_EXP_DESC};
    counterBasedExtension.flags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE | ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_NON_IMMEDIATE;
    eventPoolDesc.pNext = &counterBasedExtension;
    ze_event_desc_t eventDesc = {};
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 256;
    imgDesc.height = 16;
    imgDesc.depth = 2;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 256, 16, 2};
    constexpr size_t hostBufSize = 256 * 16 * 2 * 4;
    auto hostBuf = alignedMalloc(hostBufSize, MemoryConstants::cacheLineSize);

    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, event->toHandle(), 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);

    alignedFree(hostBuf);
}

HWTEST2_F(StagingImageBuffersFixture, givenAggregatedEventAndMultiChunkStagingImageTransferThenAppendSignalAggregatedEventAtomicCalled, ImageStagingBaseSupport) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;
    ze_command_queue_desc_t desc = {};
    desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    auto cmdQueue = std::make_unique<Mock<CommandQueue>>(device, csr, &desc);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = cmdQueue.get();
    cmdList.initialize(device, NEO::EngineGroupType::renderCompute, 0u);
    cmdList.enableInOrderExecution();

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;
    ze_event_pool_counter_based_exp_desc_t counterBasedExtension = {ZE_STRUCTURE_TYPE_COUNTER_BASED_EVENT_POOL_EXP_DESC};
    counterBasedExtension.flags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE | ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_NON_IMMEDIATE;
    eventPoolDesc.pNext = &counterBasedExtension;
    ze_event_desc_t eventDesc = {};
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_TRUE(event->isCounterBased());

    event->getInOrderExecEventHelper().assignData(1, 0, 1, 1, nullptr, nullptr, 0, 0, nullptr, 2, 0, false, false);
    ASSERT_TRUE(Event::isAggregatedEvent(event.get()));

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 256;
    imgDesc.height = 16;
    imgDesc.depth = 2;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ze_image_region_t region = {0, 0, 0, 256, 16, 2};
    constexpr size_t hostBufSize = 256 * 16 * 2 * 4;
    auto hostBufStorage = allocateAlignedMemory(hostBufSize, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();

    auto cmdStream = cmdList.getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();
    auto res = cmdList.appendImageCopyFromMemory(imageHw->toHandle(), hostBuf, &region, event->toHandle(), 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);

    GenCmdList parsedCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(parsedCmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
    auto miAtomics = findAll<MI_ATOMIC *>(parsedCmdList.begin(), parsedCmdList.end());
    EXPECT_EQ(1u, miAtomics.size());
}

HWTEST2_F(StagingImageBuffersFixture, givenCustomSlicePitchWhenResolveImagePitchesAndBufferSizeCalledThenCustomSlicePitchIsReturned, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    constexpr size_t expectedCustomSlicePitch = 4096u;
    constexpr size_t expectedCustomRowPitch = 256u;

    ze_custom_pitch_exp_desc_t customPitchDesc = {};
    customPitchDesc.stype = ZE_STRUCTURE_TYPE_CUSTOM_PITCH_EXP_DESC;
    customPitchDesc.pNext = nullptr;
    customPitchDesc.rowPitch = expectedCustomRowPitch;
    customPitchDesc.slicePitch = expectedCustomSlicePitch;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 2;
    imgDesc.pNext = &customPitchDesc;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    ASSERT_EQ(expectedCustomSlicePitch, imageHw->getCustomSlicePitch());

    ze_image_region_t region = {0, 0, 0, 8, 4, 2};
    uint32_t rowPitch = 0;
    uint64_t slicePitch = 0;
    uint64_t bufferSize = 0;

    cmdList.resolveImagePitchesAndBufferSize(imageHw.get(), &region, rowPitch, slicePitch, bufferSize);

    EXPECT_EQ(expectedCustomSlicePitch, slicePitch);
}

HWTEST2_F(StagingImageBuffersFixture, givenNullSrcRegionWhenAppendImageCopyToMemoryExtCalledThenRegionBuiltFromImageDescAndSuccessReturned, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_3D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyToMemoryExt(hostBuf, imageHw->toHandle(), nullptr, 0, 0, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
}

HWTEST2_F(StagingImageBuffersFixture, givenMimickedImageWhenAppendImageCopyToMemoryWithStagingThenHostMemoryOutsideOfRegionIsNotModified, ImageStagingSupport) {
    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_2D;
    imgDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->setMimickedImage(true);
    imageHw->initialize(device, &imgDesc);

    constexpr size_t hostRegionSize = 8 * 4 * 3;
    constexpr size_t guardSize = 64;
    constexpr uint8_t guardPattern = 0xCD;
    auto hostBufStorage = allocateAlignedMemory(hostRegionSize + guardSize, MemoryConstants::cacheLineSize);
    auto hostBuf = static_cast<uint8_t *>(hostBufStorage.get());
    memset(hostBuf + hostRegionSize, guardPattern, guardSize);

    ze_image_region_t region = {0, 0, 0, 8, 4, 1};
    auto res = cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);

    for (size_t i = 0; i < guardSize; i++) {
        EXPECT_EQ(guardPattern, hostBuf[hostRegionSize + i]);
    }
}

HWTEST2_F(StagingImageBuffersFixture, givenMipMappedImageAndDualStreamCopyOffloadWhenAppendImageCopyToMemoryWithStagingThenStagingWaitsOnComputeCsr, ImageStagingSupport) {
    auto copyOffloadCsr = device->getNEODevice()->getInternalEngine().commandStreamReceiver;
    ASSERT_NE(queue->getCsr(), copyOffloadCsr);
    ze_command_queue_desc_t queueDesc = {};
    auto copyOffloadQueue = std::make_unique<Mock<CommandQueue>>(device, copyOffloadCsr, &queueDesc);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = copyOffloadQueue.get();
    cmdList.copyOffloadMode = CopyOffloadModes::dualStream;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_2D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    imgDesc.miplevels = 2;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->initialize(device, &imgDesc);

    auto computeUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(queue->getCsr());
    auto copyOffloadUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(copyOffloadCsr);
    computeUltCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;
    copyOffloadUltCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;

    ze_image_region_mip_level_exp_desc_t region = {{0, 0, 0, 8, 4, 1}, 0};
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    auto res = cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), &region, nullptr, 0, nullptr, copyParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
    EXPECT_FALSE(copyParams.copyOffloadAllowed);
    EXPECT_FALSE(computeUltCsr->waitForTaskCountWithKmdNotifyInputParams.empty());
    EXPECT_TRUE(copyOffloadUltCsr->waitForTaskCountWithKmdNotifyInputParams.empty());

    cmdList.cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = nullptr;
}

struct RemoteReadDeniedCopyFixture : public AppendMemoryCopyFixture {
    void setUp() {
        NEO::debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
        NEO::debugManager.flags.EnableHostUsmAllocationPool.set(0);
        AppendMemoryCopyFixture::setUp();

        ze_device_mem_alloc_desc_t deviceDesc = {};
        ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, allocSize, 0u, &deniedBuffer));
        ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, allocSize, 0u, &regularBuffer));
        ze_host_mem_alloc_desc_t hostDesc = {};
        ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocHostMem(&hostDesc, allocSize, 0u, &hostBuffer));

        driverHandle->getSvmAllocsManager()->getSVMAlloc(static_cast<const void *>(deniedBuffer))->remoteReadDenied = true;
    }

    void tearDown() {
        context->freeMem(hostBuffer);
        context->freeMem(regularBuffer);
        context->freeMem(deniedBuffer);
        AppendMemoryCopyFixture::tearDown();
    }

    std::unique_ptr<L0::CommandList> createRegularCmdList(NEO::EngineGroupType engineGroupType) {
        ze_result_t returnValue = ZE_RESULT_ERROR_UNINITIALIZED;
        std::unique_ptr<L0::CommandList> cmdList(CommandList::create(device, engineGroupType, 0u, returnValue, false));
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
        return cmdList;
    }

    std::unique_ptr<L0::CommandList> createImmediateCmdList(NEO::EngineGroupType engineGroupType) {
        ze_command_queue_desc_t queueDesc = {};
        ze_result_t returnValue = ZE_RESULT_ERROR_UNINITIALIZED;
        std::unique_ptr<L0::CommandList> cmdList(CommandList::createImmediate(device, &queueDesc, false, engineGroupType, returnValue));
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->ensureImmediateResourcesInitialized());
        return cmdList;
    }

    static size_t getUsedCmdBufferSize(L0::CommandList &cmdList) {
        return cmdList.getCmdContainer().getCommandStream()->getUsed();
    }

    ze_result_t appendRegionCopy(L0::CommandList &cmdList, void *dstPtr, const void *srcPtr) {
        const ze_copy_region_t region = {0, 0, 0, 8, 4, 1};
        return cmdList.appendMemoryCopyRegion(dstPtr, &region, 8, 0, srcPtr, &region, 8, 0, nullptr, 0, nullptr, copyParams);
    }

    static constexpr size_t allocSize = MemoryConstants::pageSize;
    static constexpr size_t copySize = 64u;
    DebugManagerStateRestore restorer;
    void *deniedBuffer = nullptr;
    void *regularBuffer = nullptr;
    void *hostBuffer = nullptr;
};
using RemoteReadDeniedCopyTest = Test<RemoteReadDeniedCopyFixture>;

HWTEST_F(RemoteReadDeniedCopyTest, givenRegularCmdListAndRemoteReadDeniedSourceWhenAppendingMemoryCopyThenErrorIsReturnedAndNothingIsProgrammed) {
    for (auto engineGroupType : {NEO::EngineGroupType::compute, NEO::EngineGroupType::copy}) {
        auto cmdList = createRegularCmdList(engineGroupType);
        const auto usedBefore = getUsedCmdBufferSize(*cmdList);

        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList->appendMemoryCopy(regularBuffer, deniedBuffer, copySize, nullptr, 0, nullptr, copyParams));
        EXPECT_EQ(usedBefore, getUsedCmdBufferSize(*cmdList));
    }
}

HWTEST_F(RemoteReadDeniedCopyTest, givenRegularCmdListAndRemoteReadDeniedSourceWhenAppendingMemoryCopyRegionThenErrorIsReturnedAndNothingIsProgrammed) {
    for (auto engineGroupType : {NEO::EngineGroupType::compute, NEO::EngineGroupType::copy}) {
        auto cmdList = createRegularCmdList(engineGroupType);
        const auto usedBefore = getUsedCmdBufferSize(*cmdList);

        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, appendRegionCopy(*cmdList, regularBuffer, deniedBuffer));
        EXPECT_EQ(usedBefore, getUsedCmdBufferSize(*cmdList));
    }
}

HWTEST_F(RemoteReadDeniedCopyTest, givenRegularCmdListAndRemoteReadDeniedSourceWhenAppendingMemoryCopyFromContextThenErrorIsReturnedAndNothingIsProgrammed) {
    auto cmdList = createRegularCmdList(NEO::EngineGroupType::compute);
    const auto usedBefore = getUsedCmdBufferSize(*cmdList);

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList->appendMemoryCopyFromContext(regularBuffer, context->toHandle(), deniedBuffer, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(usedBefore, getUsedCmdBufferSize(*cmdList));
}

HWTEST_F(RemoteReadDeniedCopyTest, givenImmediateCmdListAndRemoteReadDeniedSourceWhenAppendingMemoryCopyThenErrorIsReturnedAndNothingIsProgrammed) {
    for (auto engineGroupType : {NEO::EngineGroupType::renderCompute, NEO::EngineGroupType::copy}) {
        auto cmdList = createImmediateCmdList(engineGroupType);
        const auto usedBefore = getUsedCmdBufferSize(*cmdList);

        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList->appendMemoryCopy(regularBuffer, deniedBuffer, copySize, nullptr, 0, nullptr, copyParams));
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList->appendMemoryCopy(hostBuffer, deniedBuffer, copySize, nullptr, 0, nullptr, copyParams));
        EXPECT_EQ(usedBefore, getUsedCmdBufferSize(*cmdList));
    }
}

HWTEST_F(RemoteReadDeniedCopyTest, givenImmediateCmdListAndRemoteReadDeniedSourceWhenAppendingMemoryCopyRegionThenErrorIsReturnedAndNothingIsProgrammed) {
    for (auto engineGroupType : {NEO::EngineGroupType::renderCompute, NEO::EngineGroupType::copy}) {
        auto cmdList = createImmediateCmdList(engineGroupType);
        const auto usedBefore = getUsedCmdBufferSize(*cmdList);

        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, appendRegionCopy(*cmdList, regularBuffer, deniedBuffer));
        EXPECT_EQ(usedBefore, getUsedCmdBufferSize(*cmdList));
    }
}

HWTEST_F(RemoteReadDeniedCopyTest, givenImmediateCmdListAndRemoteReadDeniedSourceWhenAppendingMemoryCopyFromContextThenErrorIsReturnedAndNothingIsProgrammed) {
    auto cmdList = createImmediateCmdList(NEO::EngineGroupType::renderCompute);
    const auto usedBefore = getUsedCmdBufferSize(*cmdList);

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList->appendMemoryCopyFromContext(regularBuffer, context->toHandle(), deniedBuffer, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(usedBefore, getUsedCmdBufferSize(*cmdList));
}

HWTEST2_F(RemoteReadDeniedCopyTest, givenRemoteReadDeniedSourceWhenAppendingImageCopyFromMemoryThenErrorIsReturnedAndNothingIsProgrammed, ImageSupport) {
    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_2D;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, image->initialize(device, &imgDesc));
    const ze_image_region_t region = {0, 0, 0, 8, 4, 1};

    for (auto engineGroupType : {NEO::EngineGroupType::compute, NEO::EngineGroupType::copy}) {
        std::unique_ptr<L0::CommandList> cmdLists[] = {createRegularCmdList(engineGroupType), createImmediateCmdList(engineGroupType)};
        for (auto &cmdList : cmdLists) {
            const auto usedBefore = getUsedCmdBufferSize(*cmdList);

            EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, cmdList->appendImageCopyFromMemory(image->toHandle(), deniedBuffer, &region, nullptr, 0, nullptr, copyParams));
            EXPECT_EQ(usedBefore, getUsedCmdBufferSize(*cmdList));
        }
    }
}

HWTEST_F(RemoteReadDeniedCopyTest, givenRegularCmdListAndRemoteReadDeniedDestinationWhenAppendingCopiesFromUnmarkedSourceThenSuccessIsReturned) {
    auto cmdList = createRegularCmdList(NEO::EngineGroupType::compute);

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(deniedBuffer, regularBuffer, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_SUCCESS, appendRegionCopy(*cmdList, deniedBuffer, regularBuffer));
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopyFromContext(deniedBuffer, context->toHandle(), regularBuffer, copySize, nullptr, 0, nullptr, copyParams));
}

HWTEST_F(RemoteReadDeniedCopyTest, givenImmediateCmdListAndRemoteReadDeniedDestinationWhenAppendingCopiesFromUnmarkedSourceThenSuccessIsReturned) {
    auto cmdList = createImmediateCmdList(NEO::EngineGroupType::renderCompute);

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(deniedBuffer, regularBuffer, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_SUCCESS, appendRegionCopy(*cmdList, deniedBuffer, regularBuffer));
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopyFromContext(deniedBuffer, context->toHandle(), regularBuffer, copySize, nullptr, 0, nullptr, copyParams));
}

HWTEST_F(RemoteReadDeniedCopyTest, givenBcsSplitEnabledWhenSourceIsRemoteReadDeniedThenSplitIsNotNeededAndMarkedDestinationDoesNotChangeSplit) {
    auto cmdList = std::make_unique<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->initialize(device, NEO::EngineGroupType::copy, 0u));
    cmdList->bcsSplitMode = BcsSplitParams::BcsSplitMode::recorded;
    cmdList->minimalSizeForBcsSplit = copySize;

    NEO::TransferDirection direction = NEO::TransferDirection::localToLocal;
    EXPECT_FALSE(cmdList->isAppendSplitNeeded(hostBuffer, deniedBuffer, copySize, direction));
    EXPECT_EQ(cmdList->isAppendSplitNeeded(regularBuffer, hostBuffer, copySize, direction), cmdList->isAppendSplitNeeded(deniedBuffer, hostBuffer, copySize, direction));

    cmdList->bcsSplitMode = BcsSplitParams::BcsSplitMode::disabled;
}

HWTEST2_F(StagingImageBuffersFixture, givenImageCopyOffloadDisallowedAndPreferredDualStreamCopyOffloadWhenAppendImageCopyToMemoryWithStagingThenStagingWaitsOnComputeCsr, ImageStagingSupport) {
    debugManager.flags.EnableBlitterForEnqueueOperations.set(1);

    auto copyOffloadCsr = device->getNEODevice()->getInternalEngine().commandStreamReceiver;
    ASSERT_NE(queue->getCsr(), copyOffloadCsr);
    ze_command_queue_desc_t queueDesc = {};
    auto copyOffloadQueue = std::make_unique<Mock<CommandQueue>>(device, copyOffloadCsr, &queueDesc);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = copyOffloadQueue.get();
    cmdList.copyOffloadMode = CopyOffloadModes::dualStream;
    cmdList.setImageCopyOffloadAllowed(false);

    auto computeUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(queue->getCsr());
    auto copyOffloadUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(copyOffloadCsr);
    computeUltCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;
    copyOffloadUltCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;

    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_2D;
    imgDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    imgDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    imgDesc.width = 8;
    imgDesc.height = 4;
    imgDesc.depth = 1;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHw->initialize(device, &imgDesc));

    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), nullptr, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
    EXPECT_FALSE(copyParams.copyOffloadAllowed);
    EXPECT_FALSE(computeUltCsr->waitForTaskCountWithKmdNotifyInputParams.empty());
    EXPECT_TRUE(copyOffloadUltCsr->waitForTaskCountWithKmdNotifyInputParams.empty());

    cmdList.cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = nullptr;
}

HWTEST2_F(StagingImageBuffersFixture, givenMimickedBufferImageAndImageCopyOffloadAllowedWhenAppendImageCopyToMemoryWithStagingThenStagingWaitsOnComputeCsr, ImageStagingSupport) {
    debugManager.flags.EnableBlitterForEnqueueOperations.set(1);

    auto copyOffloadCsr = device->getNEODevice()->getInternalEngine().commandStreamReceiver;
    ASSERT_NE(queue->getCsr(), copyOffloadCsr);
    ze_command_queue_desc_t queueDesc = {};
    auto copyOffloadQueue = std::make_unique<Mock<CommandQueue>>(device, copyOffloadCsr, &queueDesc);

    MockCommandListImmediateHw<FamilyType::gfxCoreFamily> cmdList;
    cmdList.cmdQImmediate = queue.get();
    cmdList.initialize(device, NEO::EngineGroupType::compute, 0u);
    cmdList.cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = copyOffloadQueue.get();
    cmdList.copyOffloadMode = CopyOffloadModes::dualStream;
    cmdList.setImageCopyOffloadAllowed(true);

    auto computeUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(queue->getCsr());
    auto copyOffloadUltCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(copyOffloadCsr);
    computeUltCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;
    copyOffloadUltCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;
    auto hostBufStorage = allocateAlignedMemory(size, MemoryConstants::cacheLineSize);
    auto hostBuf = hostBufStorage.get();

    constexpr uint64_t widthInTexels = 64;
    constexpr uint64_t hostTexelSize = 3;
    ze_image_desc_t imgDesc = {};
    imgDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imgDesc.type = ZE_IMAGE_TYPE_BUFFER;
    imgDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    imgDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    imgDesc.width = widthInTexels * hostTexelSize;
    auto imageHw = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHw->setMimickedImage(true);
    ASSERT_EQ(ZE_RESULT_SUCCESS, imageHw->initialize(device, &imgDesc));

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList.appendImageCopyToMemory(hostBuf, imageHw->toHandle(), nullptr, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(1u, cmdList.appendStagingImageTransferCalledCount);
    EXPECT_FALSE(copyParams.copyOffloadAllowed);
    EXPECT_FALSE(computeUltCsr->waitForTaskCountWithKmdNotifyInputParams.empty());
    EXPECT_TRUE(copyOffloadUltCsr->waitForTaskCountWithKmdNotifyInputParams.empty());

    cmdList.cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = nullptr;
}

} // namespace ult
} // namespace L0
