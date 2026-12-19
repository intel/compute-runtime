/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/blit_commands_helper.h"
#include "shared/source/helpers/blit_helper.h"
#include "shared/source/helpers/blit_properties.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/definitions/command_encoder_args.h"
#include "shared/source/helpers/fence_type.h"
#include "shared/test/common/cmd_parse/hw_parse.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/mock_product_helper_hw.h"
#include "shared/test/common/helpers/raii_product_helper.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_timestamp_container.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test_checks_shared.h"

#include "gtest/gtest.h"

using namespace NEO;

TEST(BlitCommandsHelperTest, GivenBufferParamsWhenConstructingPropertiesForReadWriteThenPropertiesCreatedCorrectly) {
    uint32_t src[] = {1, 2, 3, 4};
    uint32_t dst[] = {4, 3, 2, 1};
    uint64_t srcGpuAddr = 0x12345;
    std::unique_ptr<MockGraphicsAllocation> srcAlloc(new MockGraphicsAllocation(src, srcGpuAddr, sizeof(src)));

    Vec3<size_t> srcOffsets{1, 2, 3};
    Vec3<size_t> dstOffsets{3, 2, 1};
    Vec3<size_t> copySize{2, 2, 2};

    size_t srcRowPitch = 2;
    size_t srcSlicePitch = 3;

    size_t dstRowPitch = 2;
    size_t dstSlicePitch = 3;

    UltDeviceFactory deviceFactory{1, 0};

    auto csr = deviceFactory.rootDevices[0]->getDefaultEngine().commandStreamReceiver;

    auto blitProperties = NEO::BlitProperties::constructPropertiesForReadWrite(BlitterConstants::BlitDirection::bufferToHostPtr,
                                                                               *csr, srcAlloc.get(), nullptr,
                                                                               dst,
                                                                               srcGpuAddr,
                                                                               0, dstOffsets, srcOffsets, copySize, dstRowPitch, dstSlicePitch, srcRowPitch, srcSlicePitch);

    EXPECT_EQ(blitProperties.blitDirection, BlitterConstants::BlitDirection::bufferToHostPtr);
    EXPECT_NE(blitProperties.dstAllocation, nullptr);
    EXPECT_EQ(blitProperties.dstAllocation->getUnderlyingBufferSize(), copySize.x * copySize.y * copySize.z);
    EXPECT_EQ(blitProperties.srcAllocation, srcAlloc.get());
    EXPECT_EQ(blitProperties.clearColorAllocation, csr->getClearColorAllocation());
    EXPECT_EQ(blitProperties.dstGpuAddress, blitProperties.dstAllocation->getGpuAddress());
    EXPECT_EQ(blitProperties.srcGpuAddress, srcGpuAddr);
    EXPECT_EQ(blitProperties.copySize, copySize);
    EXPECT_EQ(blitProperties.dstOffset, dstOffsets);
    EXPECT_EQ(blitProperties.srcOffset, srcOffsets);
    EXPECT_EQ(blitProperties.dstRowPitch, dstRowPitch);
    EXPECT_EQ(blitProperties.dstSlicePitch, dstSlicePitch);
    EXPECT_EQ(blitProperties.srcRowPitch, srcRowPitch);
    EXPECT_EQ(blitProperties.srcSlicePitch, srcSlicePitch);
    EXPECT_FALSE(blitProperties.isWriteSplitCandidate);

    EXPECT_EQ(1u, blitProperties.dstAllocation->getHostPtrTaskCountAssignment());
    blitProperties.dstAllocation->decrementHostPtrTaskCountAssignment();
}

TEST(BlitCommandsHelperTest, GivenSourceGraphicAllocationAndDestinationIsSystemAllocatedConstructPropertiesForCopyCreatedCorrectly) {
    uint32_t src[] = {1, 2, 3, 4};
    uint32_t clear[] = {5, 6, 7, 8};
    uint64_t srcGpuAddr = 0x12345;
    uint64_t dstGpuAddr = 0x54321;
    uint64_t clearGpuAddr = 0x5678;
    std::unique_ptr<MockGraphicsAllocation> srcAlloc(new MockGraphicsAllocation(src, srcGpuAddr, sizeof(src)));
    GraphicsAllocation *dstAlloc = nullptr;
    std::unique_ptr<GraphicsAllocation> clearColorAllocation(new MockGraphicsAllocation(clear, clearGpuAddr, sizeof(clear)));

    Vec3<size_t> srcOffsets{1, 2, 3};
    Vec3<size_t> dstOffsets{0, 0, 0};
    Vec3<size_t> copySize{2, 0, 0};

    size_t srcRowPitch = 0;
    size_t srcSlicePitch = 0;

    size_t dstRowPitch = 0;
    size_t dstSlicePitch = 0;

    auto blitProperties = NEO::BlitProperties::constructPropertiesForCopy(dstAlloc, dstGpuAddr, srcAlloc.get(), srcGpuAddr,
                                                                          dstOffsets, srcOffsets, copySize, srcRowPitch, srcSlicePitch,
                                                                          dstRowPitch, dstSlicePitch, clearColorAllocation.get(), false);

    EXPECT_EQ(blitProperties.blitDirection, BlitterConstants::BlitDirection::bufferToBuffer);
    EXPECT_EQ(blitProperties.dstAllocation, nullptr);
    EXPECT_EQ(blitProperties.srcAllocation, srcAlloc.get());
    EXPECT_EQ(blitProperties.clearColorAllocation, clearColorAllocation.get());
    EXPECT_EQ(blitProperties.dstGpuAddress, dstGpuAddr);
    EXPECT_EQ(blitProperties.srcGpuAddress, srcGpuAddr);
    EXPECT_EQ(blitProperties.dstOffset, dstOffsets);
    EXPECT_EQ(blitProperties.srcOffset, srcOffsets);
    EXPECT_EQ(blitProperties.dstRowPitch, dstRowPitch);
    EXPECT_EQ(blitProperties.dstSlicePitch, dstSlicePitch);
    EXPECT_EQ(blitProperties.srcRowPitch, srcRowPitch);
    EXPECT_EQ(blitProperties.srcSlicePitch, srcSlicePitch);
    EXPECT_TRUE(blitProperties.isSystemMemoryPoolUsed);
    EXPECT_FALSE(blitProperties.isWriteSplitCandidate);
}

TEST(BlitCommandsHelperTest, GivenDestinationGraphicAllocationAndSrcIsSystemAllocatedConstructPropertiesForCopyCreatedCorrectly) {
    uint32_t dst[] = {1, 2, 3, 4};
    uint32_t clear[] = {5, 6, 7, 8};
    uint64_t srcGpuAddr = 0x12345;
    uint64_t dstGpuAddr = 0x54321;
    uint64_t clearGpuAddr = 0x5678;
    GraphicsAllocation *srcAlloc = nullptr;
    std::unique_ptr<MockGraphicsAllocation> dstAlloc(new MockGraphicsAllocation(dst, dstGpuAddr, sizeof(dst)));
    std::unique_ptr<GraphicsAllocation> clearColorAllocation(new MockGraphicsAllocation(clear, clearGpuAddr, sizeof(clear)));

    Vec3<size_t> srcOffsets{0, 0, 0};
    Vec3<size_t> dstOffsets{3, 2, 1};
    Vec3<size_t> copySize{2, 2, 2};

    size_t srcRowPitch = 2;
    size_t srcSlicePitch = 3;

    size_t dstRowPitch = 2;
    size_t dstSlicePitch = 3;

    auto blitProperties = NEO::BlitProperties::constructPropertiesForCopy(dstAlloc.get(), dstGpuAddr, srcAlloc, srcGpuAddr,
                                                                          dstOffsets, srcOffsets, copySize, srcRowPitch, srcSlicePitch,
                                                                          dstRowPitch, dstSlicePitch, clearColorAllocation.get(), false);

    EXPECT_EQ(blitProperties.blitDirection, BlitterConstants::BlitDirection::bufferToBuffer);
    EXPECT_EQ(blitProperties.dstAllocation, dstAlloc.get());
    EXPECT_EQ(blitProperties.srcAllocation, nullptr);
    EXPECT_EQ(blitProperties.clearColorAllocation, clearColorAllocation.get());
    EXPECT_EQ(blitProperties.dstGpuAddress, dstGpuAddr);
    EXPECT_EQ(blitProperties.srcGpuAddress, srcGpuAddr);
    EXPECT_EQ(blitProperties.copySize, copySize);
    EXPECT_EQ(blitProperties.dstOffset, dstOffsets);
    EXPECT_EQ(blitProperties.srcOffset, srcOffsets);
    EXPECT_EQ(blitProperties.dstRowPitch, dstRowPitch);
    EXPECT_EQ(blitProperties.dstSlicePitch, dstSlicePitch);
    EXPECT_EQ(blitProperties.srcRowPitch, srcRowPitch);
    EXPECT_EQ(blitProperties.srcSlicePitch, srcSlicePitch);
    EXPECT_TRUE(blitProperties.isSystemMemoryPoolUsed);
}

TEST(BlitCommandsHelperTest, GivenBufferParamsWhenConstructingPropertiesForBufferRegionsThenPropertiesCreatedCorrectly) {
    uint32_t src[] = {1, 2, 3, 4};
    uint32_t dst[] = {4, 3, 2, 1};
    uint32_t clear[] = {5, 6, 7, 8};
    uint64_t srcGpuAddr = 0x12345;
    uint64_t dstGpuAddr = 0x54321;
    uint64_t clearGpuAddr = 0x5678;
    std::unique_ptr<MockGraphicsAllocation> srcAlloc(new MockGraphicsAllocation(src, srcGpuAddr, sizeof(src)));
    std::unique_ptr<MockGraphicsAllocation> dstAlloc(new MockGraphicsAllocation(dst, dstGpuAddr, sizeof(dst)));
    std::unique_ptr<GraphicsAllocation> clearColorAllocation(new MockGraphicsAllocation(clear, clearGpuAddr, sizeof(clear)));

    Vec3<size_t> srcOffsets{1, 2, 3};
    Vec3<size_t> dstOffsets{3, 2, 1};
    Vec3<size_t> copySize{2, 2, 2};

    size_t srcRowPitch = 2;
    size_t srcSlicePitch = 3;

    size_t dstRowPitch = 2;
    size_t dstSlicePitch = 3;

    auto blitProperties = NEO::BlitProperties::constructPropertiesForCopy(dstAlloc.get(), 0, srcAlloc.get(), 0,
                                                                          dstOffsets, srcOffsets, copySize, srcRowPitch, srcSlicePitch,
                                                                          dstRowPitch, dstSlicePitch, clearColorAllocation.get(), false);

    EXPECT_EQ(blitProperties.blitDirection, BlitterConstants::BlitDirection::bufferToBuffer);
    EXPECT_EQ(blitProperties.dstAllocation, dstAlloc.get());
    EXPECT_EQ(blitProperties.srcAllocation, srcAlloc.get());
    EXPECT_EQ(blitProperties.clearColorAllocation, clearColorAllocation.get());
    EXPECT_EQ(blitProperties.dstGpuAddress, dstGpuAddr);
    EXPECT_EQ(blitProperties.srcGpuAddress, srcGpuAddr);
    EXPECT_EQ(blitProperties.copySize, copySize);
    EXPECT_EQ(blitProperties.dstOffset, dstOffsets);
    EXPECT_EQ(blitProperties.srcOffset, srcOffsets);
    EXPECT_EQ(blitProperties.dstRowPitch, dstRowPitch);
    EXPECT_EQ(blitProperties.dstSlicePitch, dstSlicePitch);
    EXPECT_EQ(blitProperties.srcRowPitch, srcRowPitch);
    EXPECT_EQ(blitProperties.srcSlicePitch, srcSlicePitch);
}

TEST(BlitCommandsHelperTest, GivenCopySizeYAndZEqual0WhenConstructingPropertiesForBufferRegionsThenCopyZAndZEqual1) {
    uint32_t src[] = {1, 2, 3, 4};
    uint32_t dst[] = {4, 3, 2, 1};
    uint32_t clear[] = {5, 6, 7, 8};
    uint64_t srcGpuAddr = 0x12345;
    uint64_t dstGpuAddr = 0x54321;
    uint64_t clearGpuAddr = 0x5678;
    std::unique_ptr<MockGraphicsAllocation> srcAlloc(new MockGraphicsAllocation(src, srcGpuAddr, sizeof(src)));
    std::unique_ptr<MockGraphicsAllocation> dstAlloc(new MockGraphicsAllocation(dst, dstGpuAddr, sizeof(dst)));
    std::unique_ptr<GraphicsAllocation> clearColorAllocation(new MockGraphicsAllocation(clear, clearGpuAddr, sizeof(clear)));
    Vec3<size_t> srcOffsets{1, 2, 3};
    Vec3<size_t> dstOffsets{3, 2, 1};
    Vec3<size_t> copySize{2, 0, 0};

    size_t srcRowPitch = 2;
    size_t srcSlicePitch = 3;

    size_t dstRowPitch = 2;
    size_t dstSlicePitch = 3;

    auto blitProperties = NEO::BlitProperties::constructPropertiesForCopy(dstAlloc.get(), 0, srcAlloc.get(), 0,
                                                                          dstOffsets, srcOffsets, copySize, srcRowPitch, srcSlicePitch,
                                                                          dstRowPitch, dstSlicePitch, clearColorAllocation.get(), false);
    Vec3<size_t> expectedSize{copySize.x, 1, 1};
    EXPECT_EQ(blitProperties.copySize, expectedSize);
}

using BlitTests = Test<DeviceFixture>;

HWTEST_F(BlitTests, givenBlitPauseWhenDispatchingBeforeAndAfterPausesThenEachWritesTriggerAndWaitsForMatchingConfirmation) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    constexpr uint64_t pauseAddress = 0x1234000;

    for (const bool beforeBlit : {true, false}) {
        uint32_t buffer[256] = {};
        LinearStream stream(buffer, sizeof(buffer));

        BlitCommandsHelper<FamilyType>::dispatchDebugPauseCommands(stream, pauseAddress, beforeBlit, pDevice->getRootDeviceEnvironmentRef());

        GenCmdList commands;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(commands, stream.getCpuBase(), stream.getUsed()));
        size_t writes = 0;
        size_t waits = 0;
        for (auto command : commands) {
            if (auto flush = genCmdCast<MI_FLUSH_DW *>(command); flush && flush->getDestinationAddress() == pauseAddress) {
                EXPECT_EQ(0u, waits);
                EXPECT_EQ(MI_FLUSH_DW::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA_QWORD, flush->getPostSyncOperation());
                EXPECT_EQ(static_cast<uint32_t>(beforeBlit ? DebugPauseState::waitingForUserStartConfirmation : DebugPauseState::waitingForUserEndConfirmation), flush->getImmediateData());
                writes++;
            }
            if (auto semaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(command)) {
                EXPECT_EQ(1u, writes);
                EXPECT_EQ(pauseAddress, UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphore));
                EXPECT_EQ(static_cast<uint32_t>(beforeBlit ? DebugPauseState::hasUserStartConfirmation : DebugPauseState::hasUserEndConfirmation), UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore));
                EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION_SAD_EQUAL_SDD, semaphore->getCompareOperation());
                EXPECT_TRUE(NEO::UnitTestHelper<FamilyType>::isSemaphoreWaitPollingMode(semaphore));
                waits++;
            }
        }
        EXPECT_EQ(1u, writes);
        EXPECT_EQ(1u, waits);
    }
}

HWTEST_F(BlitTests, givenDebugVariablesWhenGettingMaxBlitSizeThenHonorUseProvidedValues) {
    DebugManagerStateRestore restore{};

    ASSERT_EQ(BlitterConstants::maxBlitWidth, BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironment()));
    ASSERT_EQ(BlitterConstants::maxBlitHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeight(pDevice->getRootDeviceEnvironment(), false));

    debugManager.flags.LimitBlitterMaxWidth.set(50);
    EXPECT_EQ(50u, BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironment()));

    debugManager.flags.LimitBlitterMaxHeight.set(60);
    EXPECT_EQ(60u, BlitCommandsHelper<FamilyType>::getMaxBlitHeight(pDevice->getRootDeviceEnvironment(), false));
}

HWTEST_F(BlitTests, givenDebugVariablesWhenGettingMaxBlitSetSizeThenHonorUseProvidedValues) {
    DebugManagerStateRestore restore{};

    ASSERT_EQ(BlitterConstants::maxBlitSetWidth, BlitCommandsHelper<FamilyType>::getMaxBlitSetWidth(pDevice->getRootDeviceEnvironment()));
    ASSERT_EQ(BlitterConstants::maxBlitSetHeight, BlitCommandsHelper<FamilyType>::getMaxBlitSetHeight(pDevice->getRootDeviceEnvironment()));

    debugManager.flags.LimitBlitterMaxSetWidth.set(50);
    EXPECT_EQ(50u, BlitCommandsHelper<FamilyType>::getMaxBlitSetWidth(pDevice->getRootDeviceEnvironment()));

    debugManager.flags.LimitBlitterMaxSetHeight.set(60);
    EXPECT_EQ(60u, BlitCommandsHelper<FamilyType>::getMaxBlitSetHeight(pDevice->getRootDeviceEnvironment()));
}

HWTEST_F(BlitTests, givenDebugVariableWhenEstimatingPostBlitsCommandSizeThenReturnCorrectResult) {
    const bool isFlushBetweenBlitsRequired = this->getHelper<ProductHelper>().isFlushBetweenBlitsRequired();
    EncodeDummyBlitWaArgs waArgs{false, &(pDevice->getRootDeviceEnvironmentRef())};
    DebugManagerStateRestore restore{};

    size_t arbCheckSize = EncodeMiArbCheck<FamilyType>::getCommandSize();
    size_t expectedDefaultSize = arbCheckSize;

    if (isFlushBetweenBlitsRequired) {
        expectedDefaultSize += EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs);
    }

    EXPECT_EQ(expectedDefaultSize, BlitCommandsHelper<FamilyType>::estimatePostBlitCommandSize(isFlushBetweenBlitsRequired));

    debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::miArbCheck);
    EXPECT_EQ(arbCheckSize, BlitCommandsHelper<FamilyType>::estimatePostBlitCommandSize(isFlushBetweenBlitsRequired));

    debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::miFlush);
    EXPECT_EQ(EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs), BlitCommandsHelper<FamilyType>::estimatePostBlitCommandSize(isFlushBetweenBlitsRequired));

    debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::none);
    EXPECT_EQ(0u, BlitCommandsHelper<FamilyType>::estimatePostBlitCommandSize(isFlushBetweenBlitsRequired));

    debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::semaphore);
    EXPECT_EQ(EncodeSemaphore<FamilyType>::getSizeMiSemaphoreWait(), BlitCommandsHelper<FamilyType>::estimatePostBlitCommandSize(isFlushBetweenBlitsRequired));
}

HWTEST_F(BlitTests, givenDebugVariableWhenDispatchingPostBlitsCommandThenUseCorrectCommands) {
    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    for (bool isFlushBetweenBlitsRequired : {false, true}) {
        raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = isFlushBetweenBlitsRequired;
        EXPECT_EQ(isFlushBetweenBlitsRequired, this->getHelper<ProductHelper>().isFlushBetweenBlitsRequired());
        using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
        using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
        using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
        DebugManagerStateRestore restore{};
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream{streamBuffer, sizeof(streamBuffer)};
        GenCmdList commands{};
        auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
        EncodeDummyBlitWaArgs waArgs{false, &rootDeviceEnvironment};
        size_t expectedDefaultSize = EncodeMiArbCheck<FamilyType>::getCommandSize() + BlitCommandsHelper<FamilyType>::getDummyBlitSize(waArgs);

        if (isFlushBetweenBlitsRequired) {
            expectedDefaultSize += EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs);
        }

        // -1: default
        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, false, nullptr);

        EXPECT_EQ(expectedDefaultSize, linearStream.getUsed());
        CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());

        auto iterator = commands.begin();
        if (isFlushBetweenBlitsRequired) {
            iterator = find<MI_FLUSH_DW *>(commands.begin(), commands.end());
            EXPECT_NE(commands.end(), iterator);
            if (EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs) == 2 * sizeof(MI_FLUSH_DW)) {
                iterator = find<MI_FLUSH_DW *>(++iterator, commands.end());
                EXPECT_NE(commands.end(), iterator);
            }
        }

        auto arbCheck = find<MI_ARB_CHECK *>(iterator, commands.end());
        EXPECT_NE(commands.end(), arbCheck);

        // 0: MI_ARB_CHECK
        memset(streamBuffer, 0, sizeof(streamBuffer));
        linearStream.replaceBuffer(streamBuffer, sizeof(streamBuffer));
        commands.clear();
        debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::miArbCheck);
        waArgs.isWaRequired = true;
        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, false, nullptr);

        CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());
        arbCheck = find<MI_ARB_CHECK *>(commands.begin(), commands.end());
        EXPECT_NE(commands.end(), arbCheck);

        // 1: MI_FLUSH_DW
        memset(streamBuffer, 0, sizeof(streamBuffer));
        linearStream.replaceBuffer(streamBuffer, sizeof(streamBuffer));
        commands.clear();
        debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::miFlush);
        waArgs.isWaRequired = true;
        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, false, nullptr);

        CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());
        auto miFlush = find<MI_FLUSH_DW *>(commands.begin(), commands.end());
        EXPECT_NE(commands.end(), miFlush);

        // 2: Nothing
        memset(streamBuffer, 0, sizeof(streamBuffer));
        linearStream.replaceBuffer(streamBuffer, sizeof(streamBuffer));
        commands.clear();
        debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::none);
        waArgs.isWaRequired = true;
        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, false, nullptr);

        EXPECT_EQ(0u, linearStream.getUsed());

        memset(streamBuffer, 0, sizeof(streamBuffer));
        linearStream.replaceBuffer(streamBuffer, sizeof(streamBuffer));
        commands.clear();
        constexpr uint64_t streamGpuBase = 0x10000;
        linearStream.setGpuBase(streamGpuBase);
        debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::semaphore);
        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, false, nullptr);

        EXPECT_EQ(EncodeSemaphore<FamilyType>::getSizeMiSemaphoreWait(), linearStream.getUsed());
        EXPECT_EQ(BlitCommandsHelper<FamilyType>::estimatePostBlitCommandSize(isFlushBetweenBlitsRequired), linearStream.getUsed());
        CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());
        auto semaphore = find<MI_SEMAPHORE_WAIT *>(commands.begin(), commands.end());
        ASSERT_NE(commands.end(), semaphore);
        EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION::COMPARE_OPERATION_SAD_GREATER_THAN_OR_EQUAL_SDD, UnitTestHelper<FamilyType>::getSemaphoreWaitCompareOperation(*semaphore));
        EXPECT_EQ(0u, UnitTestHelper<FamilyType>::getSemaphoreWaitData(*semaphore));
        EXPECT_EQ(streamGpuBase, UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(*semaphore));
    }
}

HWTEST_F(BlitTests, givenFlushBetweenBlitsRequiredWhenDispatchPostBlitCommandWithDifferentHasAdditionalBlitPropertiesThenVerifyMiFlushBehavior) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = true;

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    {
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream(streamBuffer, sizeof(streamBuffer));

        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, false, nullptr);

        HardwareParse hwParserWithoutAdditionalProps;
        hwParserWithoutAdditionalProps.parseCommands<FamilyType>(linearStream, 0);
        auto miFlushCount = hwParserWithoutAdditionalProps.getCommandCount<MI_FLUSH_DW>();
        auto miArbCheckCount = hwParserWithoutAdditionalProps.getCommandCount<MI_ARB_CHECK>();

        EXPECT_GT(miFlushCount, 0u);
        EXPECT_GT(miArbCheckCount, 0u);
    }

    {
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream(streamBuffer, sizeof(streamBuffer));

        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, true, false, false, nullptr);

        HardwareParse hwParserWithAdditionalProps;
        hwParserWithAdditionalProps.parseCommands<FamilyType>(linearStream, 0);
        auto miFlushCount = hwParserWithAdditionalProps.getCommandCount<MI_FLUSH_DW>();
        auto miArbCheckCount = hwParserWithAdditionalProps.getCommandCount<MI_ARB_CHECK>();

        EXPECT_EQ(0u, miFlushCount);
        EXPECT_GT(miArbCheckCount, 0u);
    }
}

HWTEST_F(BlitTests, givenIsLastCmdTrueWhenDispatchPostBlitCommandThenFlushEmittedUnlessHasAdditionalBlitProperties) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    // isLastCmd=true, hasAdditionalBlitProperties=false -> flush should be emitted (last command requires flush)
    {
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream(streamBuffer, sizeof(streamBuffer));

        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, true, false, nullptr);

        HardwareParse hwParser;
        hwParser.parseCommands<FamilyType>(linearStream, 0);
        EXPECT_GT(hwParser.getCommandCount<MI_FLUSH_DW>(), 0u);
        EXPECT_GT(hwParser.getCommandCount<MI_ARB_CHECK>(), 0u);
    }

    // isLastCmd=true, hasAdditionalBlitProperties=true -> flush suppressed by additional blit properties
    {
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream(streamBuffer, sizeof(streamBuffer));

        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, true, true, false, nullptr);

        HardwareParse hwParser;
        hwParser.parseCommands<FamilyType>(linearStream, 0);
        EXPECT_EQ(0u, hwParser.getCommandCount<MI_FLUSH_DW>());
        EXPECT_GT(hwParser.getCommandCount<MI_ARB_CHECK>(), 0u);
    }

    // isLastCmd=false, hasAdditionalBlitProperties=false, isFlushBetweenBlitsRequired=false -> no flush
    {
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream(streamBuffer, sizeof(streamBuffer));

        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, false, nullptr);

        HardwareParse hwParser;
        hwParser.parseCommands<FamilyType>(linearStream, 0);
        EXPECT_EQ(0u, hwParser.getCommandCount<MI_FLUSH_DW>());
        EXPECT_GT(hwParser.getCommandCount<MI_ARB_CHECK>(), 0u);
    }
}
HWTEST_F(BlitTests, givenWriteSplitNotRequiredWhenCheckingFlushBetweenBlitsThenOnlyProductHelperFlushSettingIsHonored) {
    DebugManagerStateRestore restorer;
    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    debugManager.flags.OverrideBcsWriteSplit.set(0);
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    for (bool isFlushBetweenBlitsRequired : {false, true}) {
        raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = isFlushBetweenBlitsRequired;
        for (bool isWriteSplitCandidate : {false, true}) {
            EXPECT_EQ(isFlushBetweenBlitsRequired, BlitCommandsHelper<FamilyType>::isFlushBetweenBlitsRequired(rootDeviceEnvironment, isWriteSplitCandidate));
        }
    }
}

HWTEST_F(BlitTests, givenWriteSplitRequiredWhenCheckingFlushBetweenBlitsThenTrueReturnedOnlyForDstInRemoteMemory) {
    DebugManagerStateRestore restorer;
    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    EXPECT_FALSE(BlitCommandsHelper<FamilyType>::isFlushBetweenBlitsRequired(rootDeviceEnvironment, false));
    EXPECT_TRUE(BlitCommandsHelper<FamilyType>::isFlushBetweenBlitsRequired(rootDeviceEnvironment, true));
}

HWTEST_F(BlitTests, givenFlushBetweenBlitsNotRequiredWhenDispatchPostBlitCommandThenFlushEmittedOnlyWhenWriteSplitFlushIsRequired) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    for (bool writeSplitFlushRequired : {false, true}) {
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream(streamBuffer, sizeof(streamBuffer));

        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, false, false, writeSplitFlushRequired, nullptr);

        HardwareParse hwParser;
        hwParser.parseCommands<FamilyType>(linearStream, 0);
        EXPECT_EQ(writeSplitFlushRequired, hwParser.getCommandCount<MI_FLUSH_DW>() > 0u);
        EXPECT_GT(hwParser.getCommandCount<MI_ARB_CHECK>(), 0u);
    }
}

template <typename FamilyType>
std::vector<bool> getFlushesAfterBlits(LinearStream &stream) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    GenCmdList cmdList;
    EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));

    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    std::vector<bool> flushesAfterBlits;
    for (size_t i = 0; i < blits.size(); i++) {
        auto nextBlit = (i + 1 < blits.size()) ? blits[i + 1] : cmdList.end();
        flushesAfterBlits.push_back(find<MI_FLUSH_DW *>(blits[i], nextBlit) != nextBlit);
    }
    return flushesAfterBlits;
}

template <typename FamilyType>
void verifyEachBlitIsFollowedByFlush(LinearStream &stream, size_t expectedBlitsCount, uint64_t expectedMaxHeight) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));

    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(expectedBlitsCount, blits.size());

    for (auto &blit : blits) {
        EXPECT_LE(genCmdCast<XY_COPY_BLT *>(*blit)->getDestinationY2CoordinateBottom(), expectedMaxHeight);
    }
    EXPECT_EQ(std::vector<bool>(expectedBlitsCount, true), getFlushesAfterBlits<FamilyType>(stream));
}

HWTEST_F(BlitTests, givenWriteSplitRequiredAndDstInRemoteMemoryWhenDispatchBlitCommandsForBufferPerRowThenCopyIsSplitInto2MBChunksEachFollowedByFlush) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    debugManager.flags.OverrideBcsCopyChunkSize.set(0);
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    const size_t copySize = 2 * BlitterConstants::writeSplitChunkSize + 1;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {copySize, 1, 1}, 0, 0, 0, 0, nullptr, true);
    ASSERT_TRUE(blitProperties.isWriteSplitCandidate);

    uint32_t streamBuffer[400] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, rootDeviceEnvironment);

    verifyEachBlitIsFollowedByFlush<FamilyType>(stream, 3u, 128u);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(3u, blits.size());
    for (size_t i = 0; i < 2; i++) {
        auto blitCmd = genCmdCast<XY_COPY_BLT *>(*blits[i]);
        EXPECT_EQ(BlitterConstants::maxBlitWidth, blitCmd->getDestinationX2CoordinateRight());
        EXPECT_EQ(128u, blitCmd->getDestinationY2CoordinateBottom());
        EXPECT_EQ(dstAlloc.getGpuAddress() + i * BlitterConstants::writeSplitChunkSize, blitCmd->getDestinationBaseAddress());
    }
    auto lastBlitCmd = genCmdCast<XY_COPY_BLT *>(*blits[2]);
    EXPECT_EQ(1u, lastBlitCmd->getDestinationX2CoordinateRight());
    EXPECT_EQ(1u, lastBlitCmd->getDestinationY2CoordinateBottom());

    auto estimatedSize = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(blitProperties.copySize, blitProperties.csrDependencies, false, false, false,
                                                                                 rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, false, true,
                                                                                 blitProperties.isWriteSplitCandidate, false);
    EXPECT_GE(estimatedSize, stream.getUsed());
}

HWTEST_F(BlitTests, givenWriteSplitRequiredAndDstInRemoteMemoryWhenDispatchHighPriorityBlitCommandsForBufferPerRowThenCopyIsSplitInto2MBChunksEachFollowedByFlush) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(512 * MemoryConstants::kiloByte));

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    const size_t copySize = 2 * BlitterConstants::writeSplitChunkSize + 1;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {copySize, 1, 1}, 0, 0, 0, 0, nullptr, true);
    blitProperties.highPriority = true;
    ASSERT_TRUE(blitProperties.isWriteSplitCandidate);

    uint32_t streamBuffer[400] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, rootDeviceEnvironment);

    verifyEachBlitIsFollowedByFlush<FamilyType>(stream, 3u, 128u);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(3u, blits.size());
    for (size_t i = 0; i < 2; i++) {
        auto blitCmd = genCmdCast<XY_COPY_BLT *>(*blits[i]);
        EXPECT_EQ(BlitterConstants::maxBlitWidth, blitCmd->getDestinationX2CoordinateRight());
        EXPECT_EQ(128u, blitCmd->getDestinationY2CoordinateBottom());
        EXPECT_EQ(dstAlloc.getGpuAddress() + i * BlitterConstants::writeSplitChunkSize, blitCmd->getDestinationBaseAddress());
    }
    auto lastBlitCmd = genCmdCast<XY_COPY_BLT *>(*blits[2]);
    EXPECT_EQ(1u, lastBlitCmd->getDestinationX2CoordinateRight());
    EXPECT_EQ(1u, lastBlitCmd->getDestinationY2CoordinateBottom());

    auto estimatedSize = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(blitProperties.copySize, blitProperties.csrDependencies, false, false, false,
                                                                                 rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, false, true,
                                                                                 blitProperties.isWriteSplitCandidate, blitProperties.queueSwitchPointsRequired);
    EXPECT_GE(estimatedSize, stream.getUsed());
}

HWTEST_F(BlitTests, givenWriteSplitRequiredAndDstInSystemMemoryAndNotRemoteWhenDispatchHighPriorityBlitCommandsForBufferPerRowThenCopyIsNotSplitInto2MBChunks) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);
    debugManager.flags.OverrideBcsWriteSplit.set(1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::system4KBPages);

    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {2 * BlitterConstants::writeSplitChunkSize, 1, 1}, 0, 0, 0, 0, nullptr, false);
    blitProperties.highPriority = true;
    ASSERT_FALSE(blitProperties.isWriteSplitCandidate);

    uint32_t streamBuffer[400] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());

    HardwareParse hwParser;
    hwParser.parseCommands<FamilyType>(stream, 0);
    EXPECT_EQ(1u, hwParser.getCommandCount<XY_COPY_BLT>());
}

HWTEST_F(BlitTests, givenCopyChunkSizeAndWriteSplitRequiredWhenDispatchBlitCommandsForBufferPerRowToRemoteMemoryThenFlushIsProgrammedAfterEach2MBAndAfterLastBlit) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    constexpr size_t copyChunkSize = 512 * MemoryConstants::kiloByte;
    debugManager.flags.PostBlitCommand.set(-1);
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(copyChunkSize));

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    const size_t copySize = 2 * BlitterConstants::writeSplitChunkSize + copyChunkSize;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {copySize, 1, 1}, 0, 0, 0, 0, nullptr, true);
    blitProperties.queueSwitchPointsRequired = true;

    uint32_t streamBuffer[1024] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, rootDeviceEnvironment);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(9u, blits.size());
    for (auto &blit : blits) {
        EXPECT_EQ(copyChunkSize / BlitterConstants::maxBlitWidth, genCmdCast<XY_COPY_BLT *>(*blit)->getDestinationY2CoordinateBottom());
    }
    EXPECT_EQ((std::vector<bool>{false, false, false, true, false, false, false, true, true}), getFlushesAfterBlits<FamilyType>(stream));

    auto estimatedSize = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(blitProperties.copySize, blitProperties.csrDependencies, false, false, false,
                                                                                 rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, false, true,
                                                                                 blitProperties.isWriteSplitCandidate, blitProperties.queueSwitchPointsRequired);
    EXPECT_GE(estimatedSize, stream.getUsed());
}

HWTEST_F(BlitTests, givenCopyChunkSizeAndWriteSplitRequiredWhenDispatchBlitCommandsForBufferRegionToRemoteMemoryThenFlushIsProgrammedAfterEach2MBAndAfterLastBlit) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    constexpr size_t copyChunkSize = 512 * MemoryConstants::kiloByte;
    debugManager.flags.PostBlitCommand.set(-1);
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(copyChunkSize));

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    const size_t width = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(rootDeviceEnvironment));
    const size_t rowsPerChunk = copyChunkSize / width;
    const size_t height = 9 * rowsPerChunk;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {width, height, 1}, width, width * height, width, width * height, nullptr, true);
    blitProperties.queueSwitchPointsRequired = true;

    EXPECT_EQ(9u, BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyRegion(blitProperties.copySize, rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, true, true));

    uint32_t streamBuffer[1024] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion(blitProperties, stream, rootDeviceEnvironment);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(9u, blits.size());
    for (auto &blit : blits) {
        EXPECT_EQ(rowsPerChunk, genCmdCast<XY_COPY_BLT *>(*blit)->getDestinationY2CoordinateBottom());
    }
    EXPECT_EQ((std::vector<bool>{false, false, false, true, false, false, false, true, true}), getFlushesAfterBlits<FamilyType>(stream));
}

HWTEST_F(BlitTests, givenCopyChunkSizeAndWriteSplitRequiredWhenDispatchBlitCommandsForBufferRegionWithWidthNotDividingChunkThenFlushIsProgrammedBeforeWriteSplitChunkIsExceeded) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    constexpr size_t copyChunkSize = 512 * MemoryConstants::kiloByte;
    debugManager.flags.PostBlitCommand.set(-1);
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(copyChunkSize));

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    constexpr size_t width = 3000;
    constexpr size_t rowsPerChunk = copyChunkSize / width;
    const size_t height = 9 * rowsPerChunk;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {width, height, 1}, width, width * height, width, width * height, nullptr, true);
    blitProperties.queueSwitchPointsRequired = true;

    uint32_t streamBuffer[1024] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion(blitProperties, stream, rootDeviceEnvironment);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(9u, blits.size());
    for (auto &blit : blits) {
        EXPECT_EQ(rowsPerChunk, genCmdCast<XY_COPY_BLT *>(*blit)->getDestinationY2CoordinateBottom());
    }
    EXPECT_EQ((std::vector<bool>{false, false, false, true, false, false, false, true, true}), getFlushesAfterBlits<FamilyType>(stream));
}

HWTEST_F(BlitTests, givenCopyChunkSizeWhenDispatchBlitCommandsForBufferPerRowThenOnlyCopyWithQueueSwitchPointsIsChunked) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    constexpr size_t copyChunkSize = 512 * MemoryConstants::kiloByte;
    debugManager.flags.OverrideBcsWriteSplit.set(0);
    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(copyChunkSize));
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::system4KBPages);

    const size_t copySize = 4 * copyChunkSize;
    for (bool queueSwitchPointsRequired : {false, true}) {
        auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                         0, 0, {copySize, 1, 1}, 0, 0, 0, 0, nullptr, false);
        blitProperties.queueSwitchPointsRequired = queueSwitchPointsRequired;
        const size_t expectedBlitsCount = queueSwitchPointsRequired ? 4u : 1u;
        EXPECT_EQ(expectedBlitsCount, BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyPerRow(blitProperties.copySize, rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, false, queueSwitchPointsRequired));

        uint32_t streamBuffer[400] = {};
        LinearStream stream(streamBuffer, sizeof(streamBuffer));
        BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, rootDeviceEnvironment);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
        EXPECT_EQ(expectedBlitsCount, findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end()).size());
    }
}

HWTEST_F(BlitTests, givenWriteSplitAndCopyChunkNotRequiredWhenGettingMaxBlitHeightForCopyThenDefaultMaxBlitHeightReturned) {
    DebugManagerStateRestore restorer;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    debugManager.flags.OverrideBcsWriteSplit.set(0);
    debugManager.flags.OverrideBcsCopyChunkSize.set(0);

    for (bool isSystemMemoryPoolUsed : {false, true}) {
        const auto defaultHeight = BlitCommandsHelper<FamilyType>::getMaxBlitHeight(rootDeviceEnvironment, isSystemMemoryPoolUsed);
        for (bool isWriteSplitCandidate : {false, true}) {
            for (bool queueSwitchPointsRequired : {false, true}) {
                for (uint64_t blitWidth : {1u, 256u, 16384u}) {
                    EXPECT_EQ(defaultHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, isSystemMemoryPoolUsed, isWriteSplitCandidate, queueSwitchPointsRequired, blitWidth));
                }
            }
        }
    }
}

HWTEST_F(BlitTests, givenWriteSplitRequiredWhenGettingMaxBlitHeightForCopyThenHeightLimitsBlitTo2MBOnlyForDstInRemoteMemory) {
    DebugManagerStateRestore restorer;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    debugManager.flags.OverrideBcsCopyChunkSize.set(0);
    const auto defaultHeight = BlitCommandsHelper<FamilyType>::getMaxBlitHeight(rootDeviceEnvironment, false);

    for (bool queueSwitchPointsRequired : {false, true}) {
        EXPECT_EQ(defaultHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, false, queueSwitchPointsRequired, 256u));

        EXPECT_EQ(128u, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, queueSwitchPointsRequired, BlitterConstants::maxBlitWidth));
        EXPECT_EQ(std::min<uint64_t>(BlitterConstants::writeSplitChunkSize / 256u, defaultHeight), BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, queueSwitchPointsRequired, 256u));
        EXPECT_EQ(std::min<uint64_t>(BlitterConstants::writeSplitChunkSize / 3000u, defaultHeight), BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, queueSwitchPointsRequired, 3000u));
        EXPECT_EQ(defaultHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, queueSwitchPointsRequired, 1u));
        EXPECT_EQ(defaultHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, queueSwitchPointsRequired, 0u));
        EXPECT_EQ(1u, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, queueSwitchPointsRequired, 2 * BlitterConstants::writeSplitChunkSize));
    }
}

HWTEST_F(BlitTests, givenQueueSwitchPointsRequiredWhenGettingMaxBlitHeightForCopyThenCopyIsLimitedTo512KBByDefault) {
    DebugManagerStateRestore restorer;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    debugManager.flags.OverrideBcsWriteSplit.set(0);
    const auto defaultHeight = BlitCommandsHelper<FamilyType>::getMaxBlitHeight(rootDeviceEnvironment, false);
    const auto maxWidth = BlitterConstants::maxBlitWidth;

    EXPECT_EQ(BlitterConstants::queueSwitchCopyChunkSize / maxWidth, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, false, true, maxWidth));
    EXPECT_EQ(defaultHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, false, false, maxWidth));
}

HWTEST_F(BlitTests, givenCopyChunkSizeWhenGettingMaxBlitHeightForCopyThenCopyWithQueueSwitchPointsIsLimitedToSmallerOfCopyChunkAndWriteSplitChunk) {
    DebugManagerStateRestore restorer;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    const auto defaultHeight = BlitCommandsHelper<FamilyType>::getMaxBlitHeight(rootDeviceEnvironment, false);
    const auto maxWidth = BlitterConstants::maxBlitWidth;
    const auto writeSplitHeight = BlitterConstants::writeSplitChunkSize / maxWidth;

    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(512 * MemoryConstants::kiloByte));
    debugManager.flags.OverrideBcsWriteSplit.set(0);
    EXPECT_EQ(32u, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, true, maxWidth));
    EXPECT_EQ(defaultHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, false, maxWidth));

    debugManager.flags.OverrideBcsWriteSplit.set(1);
    EXPECT_EQ(32u, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, true, maxWidth));
    EXPECT_EQ(writeSplitHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, false, maxWidth));
    EXPECT_EQ(32u, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, false, true, maxWidth));
    EXPECT_EQ(defaultHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, false, false, maxWidth));

    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(2 * BlitterConstants::writeSplitChunkSize));
    EXPECT_EQ(writeSplitHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, true, true, maxWidth));
    EXPECT_EQ(2 * writeSplitHeight, BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(rootDeviceEnvironment, false, false, true, maxWidth));
}

HWTEST_F(BlitTests, givenWriteSplitRequiredAndDstInRemoteMemoryWhenDispatchBlitCommandsForBufferRegionWithFullWidthRowsThenEachBlitIs2MBAndIsFollowedByFlush) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    const size_t width = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(rootDeviceEnvironment));
    const size_t expectedMaxHeight = static_cast<size_t>(std::min<uint64_t>(BlitterConstants::writeSplitChunkSize / width, BlitCommandsHelper<FamilyType>::getMaxBlitHeight(rootDeviceEnvironment, false)));
    const size_t height = 2 * expectedMaxHeight + 44;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {width, height, 1}, width, width * height, width, width * height, nullptr, true);
    ASSERT_TRUE(blitProperties.isWriteSplitCandidate);

    EXPECT_EQ(3u, BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyRegion(blitProperties.copySize, rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, true, false));

    uint32_t streamBuffer[400] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion(blitProperties, stream, rootDeviceEnvironment);

    verifyEachBlitIsFollowedByFlush<FamilyType>(stream, 3u, expectedMaxHeight);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(3u, blits.size());
    EXPECT_EQ(expectedMaxHeight, genCmdCast<XY_COPY_BLT *>(*blits[0])->getDestinationY2CoordinateBottom());
    EXPECT_EQ(expectedMaxHeight, genCmdCast<XY_COPY_BLT *>(*blits[1])->getDestinationY2CoordinateBottom());
    EXPECT_EQ(44u, genCmdCast<XY_COPY_BLT *>(*blits[2])->getDestinationY2CoordinateBottom());
}

HWTEST_F(BlitTests, givenWriteSplitRequiredAndDstInRemoteMemoryWhenDispatchBlitCommandsForBufferRegionWithNarrowRowsThenBlitHeightIsAdjustedToWriteAtMost2MBPerBlit) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    debugManager.flags.OverrideBcsWriteSplit.set(1);
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    const size_t width = 4096;
    const size_t rowPitch = 8192;
    const size_t expectedMaxHeight = static_cast<size_t>(std::min<uint64_t>(BlitterConstants::writeSplitChunkSize / width, BlitCommandsHelper<FamilyType>::getMaxBlitHeight(rootDeviceEnvironment, false)));
    ASSERT_GT(expectedMaxHeight, 128u);
    const size_t height = 2 * expectedMaxHeight + 5;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {width, height, 1}, rowPitch, rowPitch * height, rowPitch, rowPitch * height, nullptr, true);

    EXPECT_EQ(3u, BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyRegion(blitProperties.copySize, rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, true, false));

    uint32_t streamBuffer[400] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion(blitProperties, stream, rootDeviceEnvironment);

    verifyEachBlitIsFollowedByFlush<FamilyType>(stream, 3u, expectedMaxHeight);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(3u, blits.size());
    for (size_t i = 0; i < 2; i++) {
        auto blitCmd = genCmdCast<XY_COPY_BLT *>(*blits[i]);
        EXPECT_EQ(width, blitCmd->getDestinationX2CoordinateRight());
        EXPECT_EQ(expectedMaxHeight, blitCmd->getDestinationY2CoordinateBottom());
        EXPECT_LE(static_cast<uint64_t>(blitCmd->getDestinationX2CoordinateRight()) * blitCmd->getDestinationY2CoordinateBottom(), BlitterConstants::writeSplitChunkSize);
    }
    EXPECT_EQ(5u, genCmdCast<XY_COPY_BLT *>(*blits[2])->getDestinationY2CoordinateBottom());

    auto estimatedSize = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(blitProperties.copySize, blitProperties.csrDependencies, false, false, false,
                                                                                 rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, false, true,
                                                                                 blitProperties.isWriteSplitCandidate, false);
    EXPECT_GE(estimatedSize, stream.getUsed());
}

HWTEST_F(BlitTests, givenWriteSplitRequiredWhenEstimatingBlitCommandsSizeThenEstimateCoversDispatchedCommands) {
    DebugManagerStateRestore restorer;
    debugManager.flags.PostBlitCommand.set(-1);

    RAIIProductHelperFactory<MockProductHelper> raii(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
    raii.mockProductHelper->isFlushBetweenBlitsRequiredResult = false;
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    srcAlloc.overrideMemoryPool(MemoryPool::localMemory);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    dstAlloc.overrideMemoryPool(MemoryPool::localMemory);

    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {4 * BlitterConstants::writeSplitChunkSize, 1, 1}, 0, 0, 0, 0, nullptr, true);
    BlitPropertiesContainer container;
    container.push_back(blitProperties);

    debugManager.flags.OverrideBcsWriteSplit.set(0);
    auto estimatedSizeWithoutWriteSplit = BlitCommandsHelper<FamilyType>::estimateBlitCommandsSize(container, false, false, false, false, rootDeviceEnvironment);

    debugManager.flags.OverrideBcsWriteSplit.set(1);
    auto estimatedSizeWithWriteSplit = BlitCommandsHelper<FamilyType>::estimateBlitCommandsSize(container, false, false, false, false, rootDeviceEnvironment);
    EXPECT_GT(estimatedSizeWithWriteSplit, estimatedSizeWithoutWriteSplit);

    uint32_t streamBuffer[400] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommands(blitProperties, stream, rootDeviceEnvironment);
    EXPECT_GE(estimatedSizeWithWriteSplit, stream.getUsed());
}

HWTEST2_F(BlitTests, givenSmallPatternWhenDispatchBlitCommandsThenMemSetCommandIsProgrammed, IsAtLeastXeHpcCore) {
    using MEM_SET = typename FamilyType::MEM_SET;
    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint8_t), 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitCommands(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<MEM_SET *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
}

HWTEST2_F(BlitTests, givenSmallPatternWhenDispatchBlitCommandsThenColorBltCommandIsProgrammed, IsAtMostXeHpgCore) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint8_t), 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitCommands(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
}

HWTEST2_F(BlitTests, givenLargePatternWhenDispatchBlitCommandsThenColorBltCommandIsProgrammed, IsAtMostXe3pCore) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint32_t), 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitCommands(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
}

HWTEST2_F(BlitTests, givenMemoryWhenFillPatternWithBlitThenCommandIsProgrammed, IsAtMostXe3pCore) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint32_t), 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
}

HWTEST_F(BlitTests, givenSystemAllocatedMemoryWhenConstructPropertiesForMemoryFillIsCalledThenVerifyPropertiesAreCreatedSuccessfully) {
    uint32_t pattern[4] = {1, 0, 0, 0};
    uint64_t dstPtr = 0x1234;
    size_t size = 0x1000;

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(nullptr, dstPtr, size, pattern, sizeof(uint32_t), 0);

    EXPECT_EQ(blitProperties.dstAllocation, nullptr);
    EXPECT_EQ(blitProperties.dstGpuAddress, dstPtr);
    EXPECT_EQ(blitProperties.isSystemMemoryPoolUsed, true);
}

HWTEST2_F(BlitTests, givenUnalignedPatternSizeWhenDispatchingBlitFillThenSetCorrectColorDepth, IsAtMostXe3pCore) {
    DebugManagerStateRestore restore;
    debugManager.flags.OverrideBcsCopyChunkSize.set(0);
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    size_t copySize = 0x800'0000;

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, copySize, pattern, 3, 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;

    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    ASSERT_NE(cmdList.end(), itor);

    auto cmd = genCmdCast<XY_COLOR_BLT *>(*itor);
    EXPECT_EQ(cmd->getColorDepth(), XY_COLOR_BLT::COLOR_DEPTH::COLOR_DEPTH_128_BIT_COLOR);
    EXPECT_EQ(cmd->getDestinationX2CoordinateRight(), 0x4000u);
    EXPECT_EQ(cmd->getDestinationY2CoordinateBottom(), 0x200u);
    EXPECT_EQ(cmd->getDestinationPitch(), 0x4000u * 16u);
}

HWTEST2_F(BlitTests, givenMemorySizeBiggerThanMaxWidthButLessThanTwiceMaxWidthWhenFillPatternWithBlitThenHeightIsOne, IsAtMostXe3pCore) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, (2 * BlitterConstants::maxBlitWidth) - 1,
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint32_t), 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    {
        auto cmd = genCmdCast<XY_COLOR_BLT *>(*itor);
        EXPECT_EQ(cmd->getDestinationY2CoordinateBottom(), 1u);
    }
}

HWTEST2_F(BlitTests, givenMemoryPointerOffsetVerifyCorrectDestinationBaseAddress, IsAtMostXe3pCore) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    uint32_t pattern[4] = {5, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint32_t), 0x234);

    BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    {
        auto cmd = genCmdCast<XY_COLOR_BLT *>(*itor);
        EXPECT_EQ(cmd->getDestinationBaseAddress(), static_cast<uint64_t>(0x1234));
    }
}

HWTEST_F(BlitTests, givenMemorySizeTwiceBiggerThanMaxWidthWhenFillPatternWithBlitThenHeightIsTwo) {
    if (pDevice->getHardwareInfo().caps.memSetExtendedPayloadSupported) {
        GTEST_SKIP();
    }

    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;

    HardwareInfo *hwInfo = pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.blitterOperationsSupported = true;

    REQUIRE_BLITTER_OR_SKIP(pDevice->getRootDeviceEnvironment());

    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, (2 * BlitterConstants::maxBlitWidth * sizeof(uint32_t)),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint32_t), 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    {
        auto cmd = genCmdCast<XY_COLOR_BLT *>(*itor);
        EXPECT_EQ(cmd->getDestinationY2CoordinateBottom(), 2u);
        EXPECT_EQ(cmd->getDestinationPitch(), BlitterConstants::maxBlitWidth * sizeof(uint32_t));
    }
}

HWTEST_F(BlitTests, givenMemorySizeIsLessThanTwicenMaxWidthWhenFillPatternWithBlitThenHeightIsOne) {
    if (pDevice->getHardwareInfo().caps.memSetExtendedPayloadSupported) {
        GTEST_SKIP();
    }

    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;

    HardwareInfo *hwInfo = pDevice->getRootDeviceEnvironment().getMutableHardwareInfo();
    hwInfo->capabilityTable.blitterOperationsSupported = true;

    REQUIRE_BLITTER_OR_SKIP(pDevice->getRootDeviceEnvironment());

    uint32_t pattern[4] = {1, 0, 0, 0};
    uint32_t streamBuffer[100] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                          reinterpret_cast<void *>(0x1234), 0x1000, 0, ((BlitterConstants::maxBlitWidth + 1) * sizeof(uint32_t)),
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, mockAllocation.getUnderlyingBufferSize(), pattern, sizeof(uint32_t), 0);

    BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(stream.getCpuBase(), 0), stream.getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    {
        auto cmd = genCmdCast<XY_COLOR_BLT *>(*itor);
        EXPECT_EQ(cmd->getDestinationY2CoordinateBottom(), 1u);
    }
}

HWTEST_F(BlitTests, givenXyCopyBltCommandWhenAppendBlitCommandsMemCopyIsCalledThenNothingChanged) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    auto bltCmdBefore = bltCmd;
    BlitProperties properties = {};
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(memcmp(&bltCmd, &bltCmdBefore, sizeof(XY_COPY_BLT)), 0);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenAppendBlitCommandsMemCopyIsCalledThenNothingChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    properties.dstAllocation = nullptr;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), 0);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenAppendBlitCommandsMemCopyIsCalledWithDebugFlagSetThenCompFormatChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    DebugManagerStateRestore restore{};
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(1);
    BlitProperties properties = {};
    properties.dstAllocation = nullptr;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), 1u);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenDstGraphicAlloctionWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 2;
    debugManager.flags.ForceBufferCompressionFormat.set(static_cast<int32_t>(newCompressionFormat));

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = &mockAllocation;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenDstGraphicAlloctionAndStatelessFlagSetWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 1;
    uint32_t statelessCompressionFormat = 15u;
    debugManager.flags.ForceBufferCompressionFormat.set(static_cast<int32_t>(newCompressionFormat));
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(statelessCompressionFormat);

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = &mockAllocation;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), statelessCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenDstGraphicAlloctionAndStatelessFlagSetAndSystemMemoryPoolWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 2;
    debugManager.flags.FormatForStatelessCompressionWithUnifiedMemory.set(static_cast<int32_t>(newCompressionFormat));

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = &mockAllocation;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenSrcGraphicAlloctionWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 2;
    debugManager.flags.ForceBufferCompressionFormat.set(static_cast<int32_t>(newCompressionFormat));

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = nullptr;
    properties.srcAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenSrcGraphicAlloctionAndStatelessFlagSetWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t statelessCompressionFormat = 15u;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(statelessCompressionFormat);

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = nullptr;
    properties.srcAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), statelessCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenSrcGraphicAlloctionAndStatelessFlagSetAndSystemMemoryPoolWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 2;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(static_cast<int32_t>(newCompressionFormat));

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = nullptr;
    properties.srcAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe3CoreWhenAppendBlitCommandsMemCopyIsCalledThenNothingChanged, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    properties.dstAllocation = nullptr;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), 0);
}

HWTEST2_F(BlitTests, givenXe3CoreWhenDstGraphicAlloctionWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    uint32_t newCompressionFormat = 2;

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = &mockAllocation;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe3CoreWhenDstGraphicAlloctionAndStatelessFlagSetWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 1;
    uint32_t statelessCompressionFormat = 15u;
    debugManager.flags.ForceBufferCompressionFormat.set(static_cast<int32_t>(newCompressionFormat));
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(statelessCompressionFormat);

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = &mockAllocation;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), statelessCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe3CoreWhenDstGraphicAlloctionAndStatelessFlagSetAndSystemMemoryPoolWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 1;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(static_cast<int32_t>(newCompressionFormat));

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = &mockAllocation;
    properties.srcAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe3CoreWhenSrcGraphicAlloctionWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 1;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(static_cast<int32_t>(newCompressionFormat));

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = nullptr;
    properties.srcAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe3CoreWhenSrcGraphicAlloctionAndStatelessFlagSetWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t statelessCompressionFormat = 15u;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(statelessCompressionFormat);

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = nullptr;
    properties.srcAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), statelessCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe3CoreWhenSrcGraphicAlloctionAndStatelessFlagSetAndSystemMemoryPoolWhenAppendBlitCommandsMemCopyIsCalledThenCompressionChanged, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyCopyBlt;
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t newCompressionFormat = 1;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(static_cast<int32_t>(newCompressionFormat));

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = nullptr;
    properties.srcAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsMemCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(bltCmd.getCompressionFormat(), newCompressionFormat);
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenSrcAllocationCompressedWhenAppendBlitCommandsBlockCopyThenSrcCompressionFormatIs0x2, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyBlockCopyBlt;
    bltCmd.setDestinationX2CoordinateRight(1);
    bltCmd.setDestinationY2CoordinateBottom(1);
    BlitProperties properties = {};

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.srcAllocation = &mockAllocation;
    properties.dstAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(0x2u, bltCmd.getSourceCompressionFormat());
    EXPECT_EQ(0u, bltCmd.getDestinationCompressionFormat());
}

HWTEST2_F(BlitTests, givenXe2HpgCoreWhenDstAllocationCompressedWhenAppendBlitCommandsBlockCopyThenDstCompressionFormatIs0x2, IsXe2HpgCore) {
    auto bltCmd = FamilyType::cmdInitXyBlockCopyBlt;
    bltCmd.setDestinationX2CoordinateRight(1);
    bltCmd.setDestinationY2CoordinateBottom(1);
    BlitProperties properties = {};

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.srcAllocation = nullptr;
    properties.dstAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(0u, bltCmd.getSourceCompressionFormat());
    EXPECT_EQ(0x2u, bltCmd.getDestinationCompressionFormat());
}

HWTEST2_F(BlitTests, givenXe3CoreWhenSrcAllocationCompressedWhenAppendBlitCommandsBlockCopyThenSrcCompressionFormatIs0x2, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyBlockCopyBlt;
    bltCmd.setDestinationX2CoordinateRight(1);
    bltCmd.setDestinationY2CoordinateBottom(1);
    BlitProperties properties = {};

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.srcAllocation = &mockAllocation;
    properties.dstAllocation = nullptr;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(0x2u, bltCmd.getSourceCompressionFormat());
    EXPECT_EQ(0u, bltCmd.getDestinationCompressionFormat());
}

HWTEST2_F(BlitTests, givenXe3CoreWhenDstAllocationCompressedWhenAppendBlitCommandsBlockCopyThenDstCompressionFormatIs0x2, IsXe3Core) {
    auto bltCmd = FamilyType::cmdInitXyBlockCopyBlt;
    bltCmd.setDestinationX2CoordinateRight(1);
    bltCmd.setDestinationY2CoordinateBottom(1);
    BlitProperties properties = {};

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    MockGraphicsAllocation mockAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                          0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    mockAllocation.setGmm(std::move(gmm), 0);

    properties.srcAllocation = nullptr;
    properties.dstAllocation = &mockAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(0u, bltCmd.getSourceCompressionFormat());
    EXPECT_EQ(0x2u, bltCmd.getDestinationCompressionFormat());
}

HWTEST2_F(BlitTests, givenBothAllocationsCompressedAndBcsCompressionFormatForXe2PlusSetWhenAppendBlitCommandsBlockCopyThenDebugFlagOverridesBothFormats, IsWithinXe2HpgCoreAndXe3pCore) {
    auto bltCmd = FamilyType::cmdInitXyBlockCopyBlt;
    bltCmd.setDestinationX2CoordinateRight(1);
    bltCmd.setDestinationY2CoordinateBottom(1);
    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    constexpr int32_t bcsCompressionFormat = 6;
    constexpr int32_t bufferCompressionFormat = 7;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(bcsCompressionFormat);
    debugManager.flags.ForceBufferCompressionFormat.set(bufferCompressionFormat);

    MockGraphicsAllocation mockSrcAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                             0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    MockGraphicsAllocation mockDstAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x2345),
                                             0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    for (auto mockAllocation : {&mockSrcAllocation, &mockDstAllocation}) {
        auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
        gmm->setCompressionEnabled(true);
        mockAllocation->setGmm(std::move(gmm), 0);
    }

    properties.srcAllocation = &mockSrcAllocation;
    properties.dstAllocation = &mockDstAllocation;
    NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
    EXPECT_EQ(static_cast<uint32_t>(bcsCompressionFormat), bltCmd.getSourceCompressionFormat());
    EXPECT_EQ(static_cast<uint32_t>(bcsCompressionFormat), bltCmd.getDestinationCompressionFormat());
}

HWTEST2_F(BlitTests, givenNullOrUncompressedAllocationsAndBcsCompressionFormatForXe2PlusSetWhenAppendBlitCommandsBlockCopyThenCompressionFormatsAreNotProgrammed, IsWithinXe2HpgCoreAndXe3pCore) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.BcsCompressionFormatForXe2Plus.set(8);

    MockGraphicsAllocation mockSrcAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                             0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
    MockGraphicsAllocation mockDstAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x2345),
                                             0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);

    for (auto useNullAllocations : {true, false}) {
        auto bltCmd = FamilyType::cmdInitXyBlockCopyBlt;
        bltCmd.setDestinationX2CoordinateRight(1);
        bltCmd.setDestinationY2CoordinateBottom(1);
        BlitProperties properties = {};
        properties.srcAllocation = useNullAllocations ? nullptr : &mockSrcAllocation;
        properties.dstAllocation = useNullAllocations ? nullptr : &mockDstAllocation;

        NEO::BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, bltCmd, pDevice->getRootDeviceEnvironment());
        EXPECT_EQ(0u, bltCmd.getSourceCompressionFormat()) << useNullAllocations;
        EXPECT_EQ(0u, bltCmd.getDestinationCompressionFormat()) << useNullAllocations;
    }
}

HWTEST_F(BlitTests, givenXyBlockCopyBltCommandAndSliceIndex0WhenAppendBaseAddressOffsetIsCalledThenNothingChanged) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    auto bltCmd = FamilyType::cmdInitXyBlockCopyBlt;
    auto bltCmdBefore = bltCmd;
    BlitProperties properties{};

    NEO::BlitCommandsHelper<FamilyType>::appendBaseAddressOffset(properties, bltCmd, false);
    EXPECT_EQ(memcmp(&bltCmd, &bltCmdBefore, sizeof(XY_BLOCK_COPY_BLT)), 0);

    NEO::BlitCommandsHelper<FamilyType>::appendBaseAddressOffset(properties, bltCmd, true);
    EXPECT_EQ(memcmp(&bltCmd, &bltCmdBefore, sizeof(XY_BLOCK_COPY_BLT)), 0);
}

using WithoutGen12Lp = IsNotGfxCore<IGFX_GEN12LP_CORE>;

HWTEST2_F(BlitTests, givenPlatformWhenCallingPreBlitCommandWARequiredThenReturnsFalse, WithoutGen12Lp) {
    EXPECT_FALSE(BlitCommandsHelper<FamilyType>::preBlitCommandWARequired());
}

HWTEST2_F(BlitTests, givenPlatformWhenCallingEstimatePreBlitCommandSizeThenZeroIsReturned, WithoutGen12Lp) {
    EXPECT_EQ(0u, BlitCommandsHelper<FamilyType>::estimatePreBlitCommandSize());
}

HWTEST2_F(BlitTests, givenPlatformWhenCallingDispatchPreBlitCommandThenNoneMiFlushDwIsProgramed, WithoutGen12Lp) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    auto miFlushBuffer = std::make_unique<MI_FLUSH_DW>();
    EncodeDummyBlitWaArgs waArgs{true, &pDevice->getRootDeviceEnvironmentRef()};
    LinearStream linearStream(miFlushBuffer.get(), EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs));

    BlitCommandsHelper<FamilyType>::dispatchPreBlitCommand(linearStream, *waArgs.rootDeviceEnvironment);

    HardwareParse hwParser;
    hwParser.parseCommands<FamilyType>(linearStream);
    auto cmdIterator = find<typename FamilyType::MI_FLUSH_DW *>(hwParser.cmdList.begin(), hwParser.cmdList.end());
    ASSERT_EQ(hwParser.cmdList.end(), cmdIterator);
}

HWTEST_F(BlitTests, givenBlitPropertiesContainerWithNullSrcOrDstAllocationWhenEstimatingCommandsSizeThenCalculateForAllAttachedProperties) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(0);
    debugManager.flags.OverrideBcsCopyChunkSize.set(0);
    const auto max2DBlitSize = BlitterConstants::maxBlitWidth * BlitterConstants::maxBlitHeight;
    const uint32_t numberOfBlts = 3;
    const size_t bltSize = (3 * max2DBlitSize);
    const uint32_t numberOfBlitOperations = 4;

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironment();

    EncodeDummyBlitWaArgs waArgs{false, &(pDevice->getRootDeviceEnvironmentRef())};

    size_t cmdsSizePerBlit = sizeof(typename FamilyType::XY_COPY_BLT) + EncodeMiArbCheck<FamilyType>::getCommandSize();
    if (this->getHelper<ProductHelper>().isFlushBetweenBlitsRequired()) {
        cmdsSizePerBlit += EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs);
    }
    auto expectedBlitInstructionsSize = cmdsSizePerBlit * numberOfBlts;

    if (BlitCommandsHelper<FamilyType>::preBlitCommandWARequired()) {
        expectedBlitInstructionsSize += EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs);
    }

    if (!this->getHelper<ProductHelper>().isFlushBetweenBlitsRequired()) {
        expectedBlitInstructionsSize += EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs);
    }

    waArgs.isWaRequired = true;
    auto baseSize = EncodeMiFlushDW<FamilyType>::getCommandSizeWithWa(waArgs) + sizeof(typename FamilyType::MI_BATCH_BUFFER_END);
    auto syncSize = 2 * MemorySynchronizationCommands<FamilyType>::getSizeForAdditionalSynchronization(NEO::FenceType::release, pDevice->getRootDeviceEnvironment());

    // Test both scenarios: dstAllocation=nullptr, srcAllocation=nullptr
    for (auto isSourceAllocationNullptr : ::testing::Bool()) {
        size_t expectedAlignedSize = baseSize + syncSize;

        MockGraphicsAllocation bufferMockAllocation(0, 1u, AllocationType::buffer, reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t), MemoryPool::localMemory, MemoryManager::maxOsContextCount);
        MockGraphicsAllocation hostMockAllocation(0, 1u, AllocationType::externalHostPtr, reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t), MemoryPool::system64KBPages, MemoryManager::maxOsContextCount);

        BlitPropertiesContainer blitPropertiesContainer;
        for (uint32_t i = 0; i < numberOfBlitOperations; i++) {
            BlitProperties blitProperties;
            blitProperties.blitDirection = BlitterConstants::BlitDirection::bufferToHostPtr;
            blitProperties.auxTranslationDirection = AuxTranslationDirection::none;
            blitProperties.copySize = {bltSize, 1, 1};

            if (isSourceAllocationNullptr) {
                blitProperties.dstAllocation = &hostMockAllocation;
                blitProperties.srcAllocation = nullptr;
            } else {
                blitProperties.dstAllocation = nullptr;
                blitProperties.srcAllocation = &bufferMockAllocation;
            }

            blitPropertiesContainer.push_back(blitProperties);

            expectedAlignedSize += expectedBlitInstructionsSize;

            bool deviceToHostPostSyncFenceRequired = rootDeviceEnvironment.getProductHelper().isDeviceToHostCopySignalingFenceRequired() &&
                                                     ((blitProperties.srcAllocation && blitProperties.srcAllocation->isAllocatedInLocalMemoryPool()) &&
                                                      (blitProperties.dstAllocation && !blitProperties.dstAllocation->isAllocatedInLocalMemoryPool()));
            if (deviceToHostPostSyncFenceRequired) {
                expectedAlignedSize += MemorySynchronizationCommands<FamilyType>::getSizeForAdditionalSynchronization(NEO::FenceType::release, rootDeviceEnvironment);
            }
        }

        expectedAlignedSize = alignUp(expectedAlignedSize, MemoryConstants::cacheLineSize);

        auto alignedEstimatedSize = BlitCommandsHelper<FamilyType>::estimateBlitCommandsSize(
            blitPropertiesContainer, false, false, false, false, pDevice->getRootDeviceEnvironment());

        EXPECT_EQ(expectedAlignedSize, alignedEstimatedSize);
    }
}

HWTEST_F(BlitTests, givenCopySplitIntoManyBlitsAcrossRowsWhenDispatchBlitCommandsForBufferPerRowThenBlitsOfSameSizeDifferOnlyInAddresses) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    constexpr size_t copyChunkSize = 512 * MemoryConstants::kiloByte;
    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(copyChunkSize));
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    constexpr size_t rowSize = 3 * copyChunkSize + 1;
    constexpr size_t rowCount = 2;
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {rowSize, rowCount, 1}, rowSize, 0, rowSize, 0, nullptr, false);
    blitProperties.queueSwitchPointsRequired = true;

    uint32_t streamBuffer[1024] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, rootDeviceEnvironment);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
    auto blits = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());

    auto withoutAddresses = [](const XY_COPY_BLT &blit) {
        auto blitWithoutAddresses = blit;
        blitWithoutAddresses.setSourceBaseAddress(0);
        blitWithoutAddresses.setDestinationBaseAddress(0);
        return blitWithoutAddresses;
    };

    std::vector<XY_COPY_BLT> firstBlitOfEachSize;
    size_t blitIndex = 0;
    for (size_t row = 0; row < rowCount; row++) {
        uint64_t offsetInRow = 0;
        while (offsetInRow < rowSize) {
            ASSERT_LT(blitIndex, blits.size());
            const auto blit = genCmdCast<XY_COPY_BLT *>(*blits[blitIndex++]);
            EXPECT_EQ(blitProperties.srcGpuAddress + row * blitProperties.srcRowPitch + offsetInRow, blit->getSourceBaseAddress());
            EXPECT_EQ(blitProperties.dstGpuAddress + row * blitProperties.dstRowPitch + offsetInRow, blit->getDestinationBaseAddress());

            const auto blitWithoutAddresses = withoutAddresses(*blit);
            auto sameSizeBlit = std::find_if(firstBlitOfEachSize.begin(), firstBlitOfEachSize.end(), [&](const XY_COPY_BLT &firstBlit) {
                return firstBlit.getDestinationX2CoordinateRight() == blit->getDestinationX2CoordinateRight() &&
                       firstBlit.getDestinationY2CoordinateBottom() == blit->getDestinationY2CoordinateBottom();
            });
            if (sameSizeBlit == firstBlitOfEachSize.end()) {
                firstBlitOfEachSize.push_back(blitWithoutAddresses);
            } else {
                EXPECT_EQ(0, memcmp(&*sameSizeBlit, &blitWithoutAddresses, sizeof(XY_COPY_BLT))) << blitIndex;
            }
            offsetInRow += static_cast<uint64_t>(blit->getDestinationX2CoordinateRight()) * blit->getDestinationY2CoordinateBottom();
        }
        EXPECT_EQ(rowSize, offsetInRow);
    }
    EXPECT_EQ(blits.size(), blitIndex);
    EXPECT_LT(firstBlitOfEachSize.size() + rowCount, blits.size());
}

HWTEST2_PRODUCT_F(BlitTests, givenPlatformWithBlitSyncPropertiesWithAndWithoutUseAdditionalPropertiesWhenCallingDispatchBlitCommandForBufferPerRowThenValidateMiFlushBehavior, WithoutGen12Lp) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    uint32_t src[] = {1, 2, 3, 4};
    uint32_t dst[] = {4, 3, 2, 1};
    uint32_t clear[] = {5, 6, 7, 8};
    uint64_t srcGpuAddr = 0x12345;
    uint64_t dstGpuAddr = 0x54321;
    uint64_t clearGpuAddr = 0x5678;
    size_t maxBlitWidth = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironmentRef()));
    size_t maxBlitHeight = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(pDevice->getRootDeviceEnvironmentRef(), false, false, false, BlitterConstants::maxBlitWidth));
    std::unique_ptr<MockGraphicsAllocation> srcAlloc(new MockGraphicsAllocation(src, srcGpuAddr, sizeof(src)));
    std::unique_ptr<MockGraphicsAllocation> dstAlloc(new MockGraphicsAllocation(dst, dstGpuAddr, sizeof(dst)));
    std::unique_ptr<GraphicsAllocation> clearColorAllocation(new MockGraphicsAllocation(clear, clearGpuAddr, sizeof(clear)));

    Vec3<size_t> srcOffsets{1, 0, 0};
    Vec3<size_t> dstOffsets{1, 0, 0};
    Vec3<size_t> copySize{(maxBlitWidth * maxBlitHeight) + 1, 2, 2};

    size_t srcRowPitch = 0;
    size_t srcSlicePitch = 0;

    size_t dstRowPitch = 0;
    size_t dstSlicePitch = 0;

    auto blitProperties = NEO::BlitProperties::constructPropertiesForCopy(dstAlloc.get(), 0, srcAlloc.get(), 0,
                                                                          dstOffsets, srcOffsets, copySize, srcRowPitch, srcSlicePitch,
                                                                          dstRowPitch, dstSlicePitch, clearColorAllocation.get(), false);
    ASSERT_FALSE(blitProperties.isSystemMemoryPoolUsed);

    uint32_t streamBuffer[400] = {};
    LinearStream streamWithoutAdditionalProps(streamBuffer, sizeof(streamBuffer));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, streamWithoutAdditionalProps, pDevice->getRootDeviceEnvironmentRef());

    HardwareParse hwParserWithoutAdditionalProps;
    hwParserWithoutAdditionalProps.parseCommands<FamilyType>(streamWithoutAdditionalProps, 0);
    auto miFlushCountWithoutAdditionalProps = hwParserWithoutAdditionalProps.getCommandCount<MI_FLUSH_DW>();

    pDevice->getRootDeviceEnvironmentRef().productHelper.reset(new MockProductHelperHw<productFamily>);
    auto *mockProductHelper = static_cast<MockProductHelperHw<productFamily> *>(pDevice->getRootDeviceEnvironmentRef().productHelper.get());
    mockProductHelper->enableAdditionalBlitProperties = true;

    uint32_t streamBuffer2[400] = {};
    LinearStream streamWithAdditionalProps(streamBuffer2, sizeof(streamBuffer2));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, streamWithAdditionalProps, pDevice->getRootDeviceEnvironmentRef());

    HardwareParse hwParserWithAdditionalProps;
    hwParserWithAdditionalProps.parseCommands<FamilyType>(streamWithAdditionalProps, 0);
    auto miFlushCountWithAdditionalProps = hwParserWithAdditionalProps.getCommandCount<MI_FLUSH_DW>();

    EXPECT_EQ(0u, miFlushCountWithAdditionalProps);
    EXPECT_GT(miFlushCountWithoutAdditionalProps, 0u);
    EXPECT_LT(streamWithAdditionalProps.getUsed(), streamWithoutAdditionalProps.getUsed());
}

HWTEST2_PRODUCT_F(BlitTests, givenAdditionalBlitPropertiesWhenDispatchBlitCommandsForBufferPerRowWithManyBlitsThenMiddleBlitsMatchBlitsDispatchedWithoutAdditionalProperties, WithoutGen12Lp) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    DebugManagerStateRestore restorer;
    constexpr size_t copyChunkSize = 512 * MemoryConstants::kiloByte;
    debugManager.flags.OverrideBcsCopyChunkSize.set(static_cast<int32_t>(copyChunkSize));
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    MockGraphicsAllocation srcAlloc(nullptr, 0x100000, 0);
    MockGraphicsAllocation dstAlloc(nullptr, 0x40000000, 0);
    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     0, 0, {4 * copyChunkSize, 1, 1}, 0, 0, 0, 0, nullptr, false);
    blitProperties.queueSwitchPointsRequired = true;

    auto dispatchBlits = [&](uint32_t *streamBuffer, size_t streamBufferSize) {
        LinearStream stream(streamBuffer, streamBufferSize);
        BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, rootDeviceEnvironment);

        GenCmdList cmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
        std::vector<XY_COPY_BLT> blits;
        for (auto &blit : findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end())) {
            blits.push_back(*genCmdCast<XY_COPY_BLT *>(*blit));
        }
        return blits;
    };

    uint32_t streamBufferWithoutAdditionalProps[1024] = {};
    const auto blitsWithoutAdditionalProps = dispatchBlits(streamBufferWithoutAdditionalProps, sizeof(streamBufferWithoutAdditionalProps));

    rootDeviceEnvironment.productHelper.reset(new MockProductHelperHw<productFamily>);
    static_cast<MockProductHelperHw<productFamily> *>(rootDeviceEnvironment.productHelper.get())->enableAdditionalBlitProperties = true;
    ASSERT_TRUE(rootDeviceEnvironment.getProductHelper().useAdditionalBlitProperties(blitProperties));

    uint32_t streamBufferWithAdditionalProps[1024] = {};
    const auto blitsWithAdditionalProps = dispatchBlits(streamBufferWithAdditionalProps, sizeof(streamBufferWithAdditionalProps));

    ASSERT_EQ(blitsWithoutAdditionalProps.size(), blitsWithAdditionalProps.size());
    ASSERT_LE(4u, blitsWithAdditionalProps.size());
    for (size_t i = 1; i < blitsWithAdditionalProps.size() - 1; i++) {
        EXPECT_EQ(0, memcmp(&blitsWithoutAdditionalProps[i], &blitsWithAdditionalProps[i], sizeof(XY_COPY_BLT))) << i;
    }
}

HWTEST2_PRODUCT_F(BlitTests, givenPlatformWithBlitSyncPropertiesWithAndWithoutUseAdditionalPropertiesWhenCallingDispatchBlitCommandForBufferRegionThenValidateMiFlushBehavior, WithoutGen12Lp) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    uint32_t src[] = {1, 2, 3, 4};
    uint32_t dst[] = {4, 3, 2, 1};
    uint32_t clear[] = {5, 6, 7, 8};
    uint64_t srcGpuAddr = 0x12345;
    uint64_t dstGpuAddr = 0x54321;
    uint64_t clearGpuAddr = 0x5678;
    size_t maxBlitWidth = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironmentRef()));
    size_t maxBlitHeight = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitHeightForCopy(pDevice->getRootDeviceEnvironmentRef(), false, false, false, BlitterConstants::maxBlitWidth));
    std::unique_ptr<MockGraphicsAllocation> srcAlloc(new MockGraphicsAllocation(src, srcGpuAddr, sizeof(src)));
    std::unique_ptr<MockGraphicsAllocation> dstAlloc(new MockGraphicsAllocation(dst, dstGpuAddr, sizeof(dst)));
    std::unique_ptr<GraphicsAllocation> clearColorAllocation(new MockGraphicsAllocation(clear, clearGpuAddr, sizeof(clear)));

    Vec3<size_t> srcOffsets{1, 0, 0};
    Vec3<size_t> dstOffsets{1, 0, 0};
    Vec3<size_t> copySize{(maxBlitWidth + 1), (maxBlitHeight + 1), 3};

    size_t srcRowPitch = copySize.x;
    size_t srcSlicePitch = 0;

    size_t dstRowPitch = copySize.x;
    size_t dstSlicePitch = 0;

    auto blitProperties = NEO::BlitProperties::constructPropertiesForCopy(dstAlloc.get(), 0, srcAlloc.get(), 0,
                                                                          dstOffsets, srcOffsets, copySize, srcRowPitch, srcSlicePitch,
                                                                          dstRowPitch, dstSlicePitch, clearColorAllocation.get(), false);
    ASSERT_FALSE(blitProperties.isSystemMemoryPoolUsed);

    uint32_t streamBuffer[400] = {};
    LinearStream streamWithoutAdditionalProps(streamBuffer, sizeof(streamBuffer));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion(blitProperties, streamWithoutAdditionalProps, pDevice->getRootDeviceEnvironmentRef());

    HardwareParse hwParserWithoutAdditionalProps;
    hwParserWithoutAdditionalProps.parseCommands<FamilyType>(streamWithoutAdditionalProps, 0);
    auto miFlushCountWithoutAdditionalProps = hwParserWithoutAdditionalProps.getCommandCount<MI_FLUSH_DW>();

    pDevice->getRootDeviceEnvironmentRef().productHelper.reset(new MockProductHelperHw<productFamily>);
    auto *mockProductHelper = static_cast<MockProductHelperHw<productFamily> *>(pDevice->getRootDeviceEnvironmentRef().productHelper.get());
    mockProductHelper->enableAdditionalBlitProperties = true;

    uint32_t streamBuffer2[400] = {};
    LinearStream streamWithAdditionalProps(streamBuffer2, sizeof(streamBuffer2));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion(blitProperties, streamWithAdditionalProps, pDevice->getRootDeviceEnvironmentRef());

    HardwareParse hwParserWithAdditionalProps;
    hwParserWithAdditionalProps.parseCommands<FamilyType>(streamWithAdditionalProps, 0);
    auto miFlushCountWithAdditionalProps = hwParserWithAdditionalProps.getCommandCount<MI_FLUSH_DW>();

    EXPECT_EQ(0u, miFlushCountWithAdditionalProps);
    EXPECT_GT(miFlushCountWithoutAdditionalProps, 0u);
    EXPECT_LT(streamWithAdditionalProps.getUsed(), streamWithoutAdditionalProps.getUsed());
}

HWTEST2_PRODUCT_F(BlitTests, givenPlatformWithBlitSyncPropertiesWithAndWithoutUseAdditionalPropertiesWhenCallingDispatchBlitCommandForImageRegionThenValidateMiFlushBehavior, WithoutGen12Lp) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    MockGraphicsAllocation srcAlloc;
    MockGraphicsAllocation dstAlloc;
    MockGraphicsAllocation clearColorAllocation;

    Vec3<size_t> dstOffsets = {0, 0, 0};
    Vec3<size_t> srcOffsets = {0, 0, 0};

    size_t maxBlitWidth = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironmentRef()));
    size_t maxBlitHeight = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitHeight(pDevice->getRootDeviceEnvironmentRef(), false));
    size_t copySizeX = maxBlitWidth - 1;
    size_t copySizeY = maxBlitHeight - 1;
    Vec3<size_t> copySize = {copySizeX, copySizeY, 0x3};
    Vec3<size_t> srcSize = {copySizeX, copySizeY, 0x3};
    Vec3<size_t> dstSize = {copySizeX, copySizeY, 0x3};

    size_t srcRowPitch = srcSize.x;
    size_t srcSlicePitch = srcSize.y;
    size_t dstRowPitch = dstSize.x;
    size_t dstSlicePitch = dstSize.y;

    auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAlloc, 0, &srcAlloc, 0,
                                                                     dstOffsets, srcOffsets, copySize, srcRowPitch, srcSlicePitch,
                                                                     dstRowPitch, dstSlicePitch, &clearColorAllocation, false);
    ASSERT_FALSE(blitProperties.isSystemMemoryPoolUsed);
    blitProperties.bytesPerPixel = 4;
    blitProperties.srcSize = srcSize;
    blitProperties.dstSize = dstSize;

    pDevice->getRootDeviceEnvironmentRef().productHelper.reset(new MockProductHelperHw<productFamily>);
    auto *mockProductHelper = static_cast<MockProductHelperHw<productFamily> *>(pDevice->getRootDeviceEnvironmentRef().productHelper.get());

    uint32_t streamBuffer[400] = {};
    LinearStream streamWithoutAdditionalProps(streamBuffer, sizeof(streamBuffer));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForImageRegion(blitProperties, streamWithoutAdditionalProps, pDevice->getRootDeviceEnvironmentRef());

    HardwareParse hwParserWithoutAdditionalProps;
    hwParserWithoutAdditionalProps.parseCommands<FamilyType>(streamWithoutAdditionalProps, 0);
    auto miFlushCountWithoutAdditionalProps = hwParserWithoutAdditionalProps.getCommandCount<MI_FLUSH_DW>();

    mockProductHelper->enableAdditionalBlitProperties = true;

    uint32_t streamBuffer2[400] = {};
    LinearStream streamWithAdditionalProps(streamBuffer2, sizeof(streamBuffer2));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForImageRegion(blitProperties, streamWithAdditionalProps, pDevice->getRootDeviceEnvironmentRef());

    HardwareParse hwParserWithAdditionalProps;
    hwParserWithAdditionalProps.parseCommands<FamilyType>(streamWithAdditionalProps, 0);
    auto miFlushCountWithAdditionalProps = hwParserWithAdditionalProps.getCommandCount<MI_FLUSH_DW>();

    EXPECT_EQ(0u, miFlushCountWithAdditionalProps);
    EXPECT_GT(miFlushCountWithoutAdditionalProps, 0u);
    EXPECT_LT(streamWithAdditionalProps.getUsed(), streamWithoutAdditionalProps.getUsed());
}

HWTEST2_PRODUCT_F(BlitTests, givenPlatformWithBlitSyncPropertiesAndSingleBytePatternWithAndWithoutUseAdditionalPropertiesWhenCallingDispatchBlitMemoryFillThenTheResultsAreTheSame, MatchAny) {
    DebugManagerStateRestore restore{};

    constexpr int32_t setWidth = 50;
    constexpr int32_t setHeight = 60;
    debugManager.flags.LimitBlitterMaxSetWidth.set(setWidth);
    debugManager.flags.LimitBlitterMaxSetHeight.set(setHeight);
    debugManager.flags.LimitBlitterMaxWidth.set(setWidth);
    debugManager.flags.LimitBlitterMaxHeight.set(setHeight);

    size_t dstSize = 3 * setWidth * setHeight + 1;
    MockGraphicsAllocation dstAlloc(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                    reinterpret_cast<void *>(0x1234), 0x1000, 0, dstSize,
                                    MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    uint32_t pattern[4] = {};
    pattern[0] = 0x1;
    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&dstAlloc, 0, dstSize, pattern, sizeof(uint8_t), 0);
    EXPECT_EQ(1u, blitProperties.fillPatternSize);

    auto nBlits = NEO::BlitCommandsHelper<FamilyType>::getNumberOfBlitsForColorFill(blitProperties.copySize, sizeof(uint8_t), pDevice->getRootDeviceEnvironmentRef(), blitProperties.isSystemMemoryPoolUsed, blitProperties.queueSwitchPointsRequired);
    EXPECT_EQ(4u, nBlits);

    uint32_t streamBuffer[400] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());

    uint32_t streamBuffer2[400] = {};
    LinearStream stream2(streamBuffer2, sizeof(streamBuffer2));
    auto blitResult2 = NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream2, pDevice->getRootDeviceEnvironmentRef());
    EXPECT_NE(nullptr, blitResult2.lastBlitCommand);

    pDevice->getRootDeviceEnvironmentRef().productHelper.reset(new MockProductHelperHw<productFamily>);
    auto *mockProductHelper = static_cast<MockProductHelperHw<productFamily> *>(pDevice->getRootDeviceEnvironmentRef().productHelper.get());
    mockProductHelper->enableAdditionalBlitProperties = true;

    uint32_t streamBuffer3[400] = {};
    LinearStream stream3(streamBuffer3, sizeof(streamBuffer3));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream3, pDevice->getRootDeviceEnvironmentRef());

    EXPECT_EQ(stream.getUsed(), stream3.getUsed());
    EXPECT_EQ(0, memcmp(ptrOffset(stream.getCpuBase(), 0), ptrOffset(stream3.getCpuBase(), 0), std::min(stream.getUsed(), stream3.getUsed())));
}

HWTEST2_PRODUCT_F(BlitTests, givenPlatformWithBlitSyncPropertiesWithAndWithoutUseAdditionalPropertiesWhenCallingDispatchBlitMemoryColorFillThenTheResultsAreTheSame, MatchAny) {
    DebugManagerStateRestore restore;
    debugManager.flags.OverrideBcsCopyChunkSize.set(0);
    size_t maxBlitWidth = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironmentRef()));
    size_t maxBlitHeight = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitHeight(pDevice->getRootDeviceEnvironmentRef(), true));
    size_t dstSize = 2 * sizeof(uint32_t) * (maxBlitWidth * maxBlitHeight) + sizeof(uint32_t);
    MockGraphicsAllocation dstAlloc(0, 1u /*num gmms*/, AllocationType::internalHostMemory,
                                    reinterpret_cast<void *>(0x1234), 0x1000, 0, dstSize,
                                    MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    uint32_t pattern[4] = {};
    pattern[0] = 0x4567;
    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&dstAlloc, 0, dstSize, pattern, sizeof(uint32_t), 0);
    ASSERT_TRUE(blitProperties.isSystemMemoryPoolUsed);

    auto nBlitsColorFill = NEO::BlitCommandsHelper<FamilyType>::getNumberOfBlitsForColorFill(blitProperties.copySize, sizeof(uint32_t), pDevice->getRootDeviceEnvironmentRef(), blitProperties.isSystemMemoryPoolUsed, blitProperties.queueSwitchPointsRequired);
    auto nBlitsFill = NEO::BlitCommandsHelper<FamilyType>::getNumberOfBlitsForFill(blitProperties.copySize, sizeof(uint32_t), pDevice->getRootDeviceEnvironmentRef(), blitProperties.isSystemMemoryPoolUsed, blitProperties.queueSwitchPointsRequired);
    EXPECT_EQ(3u, nBlitsColorFill);
    EXPECT_EQ(nBlitsFill, nBlitsColorFill);

    uint32_t streamBuffer[1200] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryColorFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());

    uint32_t streamBuffer2[1200] = {};
    LinearStream stream2(streamBuffer2, sizeof(streamBuffer2));
    auto blitResult2 = NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryColorFill(blitProperties, stream2, pDevice->getRootDeviceEnvironmentRef());
    EXPECT_NE(nullptr, blitResult2.lastBlitCommand);

    pDevice->getRootDeviceEnvironmentRef().productHelper.reset(new MockProductHelperHw<productFamily>);
    auto *mockProductHelper = static_cast<MockProductHelperHw<productFamily> *>(pDevice->getRootDeviceEnvironmentRef().productHelper.get());
    mockProductHelper->enableAdditionalBlitProperties = true;

    uint32_t streamBuffer3[1300] = {};
    LinearStream stream3(streamBuffer3, sizeof(streamBuffer3));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryColorFill(blitProperties, stream3, pDevice->getRootDeviceEnvironmentRef());

    EXPECT_EQ(stream.getUsed(), stream3.getUsed());
    EXPECT_EQ(0, memcmp(ptrOffset(stream.getCpuBase(), 0), ptrOffset(stream3.getCpuBase(), 0), std::min(stream.getUsed(), stream3.getUsed())));
}

HWTEST2_PRODUCT_F(BlitTests, givenSystemMemoryPlatformWithBlitSyncPropertiesWithAndWithoutUseAdditionalPropertiesWhenCallingDispatchBlitMemoryColorFillThenTheResultsAreTheSame, MatchAny) {
    DebugManagerStateRestore restore;
    debugManager.flags.OverrideBcsCopyChunkSize.set(0);
    debugManager.flags.LimitBlitterMaxWidth.set(1024);
    debugManager.flags.LimitBlitterMaxHeight.set(1024);
    size_t maxBlitWidth = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironmentRef()));
    size_t maxBlitHeight = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitHeight(pDevice->getRootDeviceEnvironmentRef(), true));
    size_t dstSize = 2 * sizeof(uint32_t) * (maxBlitWidth * maxBlitHeight) + sizeof(uint32_t);
    // dstPtr is only ever used as a numeric GPU address, never dereferenced.
    uint8_t dstData{};

    uint32_t pattern[4] = {};
    pattern[0] = 0x4567;
    auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(nullptr, reinterpret_cast<uint64_t>(&dstData), dstSize, pattern, sizeof(uint32_t), 0);
    ASSERT_TRUE(blitProperties.isSystemMemoryPoolUsed);

    auto nBlitsColorFill = NEO::BlitCommandsHelper<FamilyType>::getNumberOfBlitsForColorFill(blitProperties.copySize, sizeof(uint32_t), pDevice->getRootDeviceEnvironmentRef(), blitProperties.isSystemMemoryPoolUsed, blitProperties.queueSwitchPointsRequired);
    auto nBlitsFill = NEO::BlitCommandsHelper<FamilyType>::getNumberOfBlitsForFill(blitProperties.copySize, sizeof(uint32_t), pDevice->getRootDeviceEnvironmentRef(), blitProperties.isSystemMemoryPoolUsed, blitProperties.queueSwitchPointsRequired);
    EXPECT_EQ(3u, nBlitsColorFill);
    EXPECT_EQ(nBlitsFill, nBlitsColorFill);

    uint32_t streamBuffer[1200] = {};
    LinearStream stream(streamBuffer, sizeof(streamBuffer));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryColorFill(blitProperties, stream, pDevice->getRootDeviceEnvironmentRef());

    uint32_t streamBuffer2[1200] = {};
    LinearStream stream2(streamBuffer2, sizeof(streamBuffer2));
    auto blitResult2 = NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryColorFill(blitProperties, stream2, pDevice->getRootDeviceEnvironmentRef());
    EXPECT_NE(nullptr, blitResult2.lastBlitCommand);

    pDevice->getRootDeviceEnvironmentRef().productHelper.reset(new MockProductHelperHw<productFamily>);
    auto *mockProductHelper = static_cast<MockProductHelperHw<productFamily> *>(pDevice->getRootDeviceEnvironmentRef().productHelper.get());
    mockProductHelper->enableAdditionalBlitProperties = true;

    uint32_t streamBuffer3[1300] = {};
    LinearStream stream3(streamBuffer3, sizeof(streamBuffer3));
    NEO::BlitCommandsHelper<FamilyType>::dispatchBlitMemoryColorFill(blitProperties, stream3, pDevice->getRootDeviceEnvironmentRef());

    EXPECT_EQ(stream.getUsed(), stream3.getUsed());
    EXPECT_EQ(0, memcmp(ptrOffset(stream.getCpuBase(), 0), ptrOffset(stream3.getCpuBase(), 0), std::min(stream.getUsed(), stream3.getUsed())));
}

HWTEST_F(BlitTests, givenBlitPropertieswithImageOperationWhenCallingEstimateBlitCommandSizeThenBlockCopySizeIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(0);
    size_t maxBlitWidth = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(pDevice->getRootDeviceEnvironmentRef()));
    Vec3<size_t> copySize{maxBlitWidth - 1, 1, 1};
    NEO::CsrDependencies csrDependencies{};

    size_t totalSize = NEO::BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(copySize, csrDependencies, false, false, true, pDevice->getRootDeviceEnvironmentRef(), false, false, false, false, false);

    size_t expectedSize = sizeof(typename FamilyType::XY_BLOCK_COPY_BLT);
    expectedSize += NEO::BlitCommandsHelper<FamilyType>::estimatePostBlitCommandSize(true);
    expectedSize += NEO::BlitCommandsHelper<FamilyType>::estimatePreBlitCommandSize();
    EXPECT_EQ(expectedSize, totalSize);
}

HWTEST2_F(BlitTests, givenSrcAndDstAllocationWithCompressionEnabledWhenAppendBlitCommandsBlockCopyThenSetSrcAndDstTargetMemToLocalMemAndCompressionHandled, IsXeHpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    blitCmd.setSourceX1CoordinateLeft(0);
    blitCmd.setSourceY1CoordinateTop(0);
    blitCmd.setDestinationX2CoordinateRight(1);
    blitCmd.setDestinationY2CoordinateBottom(1);

    BlitProperties properties{};
    MockGraphicsAllocation mockDstAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                             0x2000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    MockGraphicsAllocation mockSrcAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x2345),
                                             0x2000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    for (auto mockAllocation : {&mockDstAllocation, &mockSrcAllocation}) {
        auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
        gmm->setCompressionEnabled(true);
        mockAllocation->setGmm(std::move(gmm), 0);
    }

    properties.dstAllocation = &mockDstAllocation;
    properties.srcAllocation = &mockSrcAllocation;

    BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, blitCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(blitCmd.getDestinationTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_LOCAL_MEM);
    EXPECT_EQ(blitCmd.getSourceTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_LOCAL_MEM);
    EXPECT_TRUE(blitCmd.getDestinationCompressionEnable());
    EXPECT_TRUE(blitCmd.getSourceCompressionEnable());
    EXPECT_EQ(blitCmd.getDestinationAuxiliarysurfacemode(), XY_BLOCK_COPY_BLT::AUXILIARY_SURFACE_MODE_AUX_CCS_E);
    EXPECT_EQ(blitCmd.getSourceAuxiliarysurfacemode(), XY_BLOCK_COPY_BLT::AUXILIARY_SURFACE_MODE_AUX_CCS_E);
}

HWTEST2_F(BlitTests, givenSrcAndDstAllocationWithoutCompressionEnabledWhenAppendBlitCommandsBlockCopyThenSetSrcAndDstTargetMemToLocalMemAndCompressionHandled, IsXeHpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    blitCmd.setSourceX1CoordinateLeft(0);
    blitCmd.setSourceY1CoordinateTop(0);
    blitCmd.setDestinationX2CoordinateRight(1);
    blitCmd.setDestinationY2CoordinateBottom(1);

    BlitProperties properties{};
    MockGraphicsAllocation mockDstAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                             0x2000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    MockGraphicsAllocation mockSrcAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x2345),
                                             0x2000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    for (auto mockAllocation : {&mockDstAllocation, &mockSrcAllocation}) {
        auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
        gmm->setCompressionEnabled(false);
        mockAllocation->setGmm(std::move(gmm), 0);
    }

    properties.dstAllocation = &mockDstAllocation;
    properties.srcAllocation = &mockSrcAllocation;

    BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, blitCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(blitCmd.getDestinationTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_LOCAL_MEM);
    EXPECT_EQ(blitCmd.getSourceTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_LOCAL_MEM);
    EXPECT_FALSE(blitCmd.getDestinationCompressionEnable());
    EXPECT_FALSE(blitCmd.getSourceCompressionEnable());
    EXPECT_EQ(blitCmd.getDestinationAuxiliarysurfacemode(), 0u);
    EXPECT_EQ(blitCmd.getSourceAuxiliarysurfacemode(), 0u);
}

HWTEST2_F(BlitTests, givenNullAllocationsWhenAppendBlitCommandsBlockCopyThenSetSrcAndDstTargetMemToLocalMemAndCompressionHandled, IsXeHpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    blitCmd.setSourceX1CoordinateLeft(0);
    blitCmd.setSourceY1CoordinateTop(0);
    blitCmd.setDestinationX2CoordinateRight(1);
    blitCmd.setDestinationY2CoordinateBottom(1);

    BlitProperties properties{};

    properties.dstAllocation = nullptr;
    properties.srcAllocation = nullptr;

    BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, blitCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(blitCmd.getDestinationTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_LOCAL_MEM);
    EXPECT_EQ(blitCmd.getSourceTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_LOCAL_MEM);
    EXPECT_FALSE(blitCmd.getDestinationCompressionEnable());
    EXPECT_FALSE(blitCmd.getSourceCompressionEnable());
    EXPECT_EQ(blitCmd.getDestinationAuxiliarysurfacemode(), 0u);
    EXPECT_EQ(blitCmd.getSourceAuxiliarysurfacemode(), 0u);
}

HWTEST2_F(BlitTests, givenNullAllocationsWhenAdjustControlSurfaceTypeThenSurfaceTypeWillNotChange, IsXeHpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    BlitProperties properties{};
    properties.srcAllocation = nullptr;
    properties.dstAllocation = nullptr;

    constexpr auto initialSrcSurface = 0; // CONTROL_SURFACE_TYPE_3D_CONTROL_SURFACE
    constexpr auto initialDstSurface = 0; // CONTROL_SURFACE_TYPE_3D_CONTROL_SURFACE

    BlitCommandsHelper<FamilyType>::adjustControlSurfaceType(properties, blitCmd);

    EXPECT_EQ(blitCmd.getSourceControlSurfaceType(), initialSrcSurface);
    EXPECT_EQ(blitCmd.getDestinationControlSurfaceType(), initialDstSurface);
}

HWTEST2_F(BlitTests, givenSrcAndDstAllocationWithCompressionEnabledAndForceBufferCompressionFormatSetWhenAppendBlitCommandsBlockCopyIsCalledThenSetSrcAndDstTargetMemToSystemMemAndCompressionHandled, IsAtLeastXe2HpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    blitCmd.setSourceX1CoordinateLeft(0);
    blitCmd.setSourceY1CoordinateTop(0);
    blitCmd.setDestinationX2CoordinateRight(1);
    blitCmd.setDestinationY2CoordinateBottom(1);

    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    uint32_t compressionFormat = 1;
    debugManager.flags.ForceBufferCompressionFormat.set(static_cast<int32_t>(compressionFormat));
    MockGraphicsAllocation mockDstAllocation(0, 1u /*num gmms*/, AllocationType::buffer, reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    MockGraphicsAllocation mockSrcAllocation(0, 1u /*num gmms*/, AllocationType::buffer, reinterpret_cast<void *>(0x2345), 0x2000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    for (auto mockAllocation : {&mockDstAllocation, &mockSrcAllocation}) {
        auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
        gmm->setCompressionEnabled(true);
        mockAllocation->setGmm(std::move(gmm), 0);
    }

    properties.dstAllocation = &mockDstAllocation;
    properties.srcAllocation = &mockSrcAllocation;

    BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, blitCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(blitCmd.getDestinationCompressionFormat(), compressionFormat);
    EXPECT_EQ(blitCmd.getSourceCompressionFormat(), compressionFormat);
    EXPECT_EQ(blitCmd.getDestinationTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
    EXPECT_EQ(blitCmd.getSourceTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
}

HWTEST2_F(BlitTests, givenSrcAllocationWithoutCompressionEnabledAndForceBufferCompressionFormatSetWhenAppendBlitCommandsBlockCopyIsCalledThenSetSrcTargetMemToSystemMemAndCompressionHandled, IsAtLeastXe2HpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    blitCmd.setSourceX1CoordinateLeft(0);
    blitCmd.setSourceY1CoordinateTop(0);
    blitCmd.setDestinationX2CoordinateRight(1);
    blitCmd.setDestinationY2CoordinateBottom(1);

    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    MockGraphicsAllocation mockSrcAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                             0x2000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(false);
    mockSrcAllocation.setGmm(std::move(gmm), 0);

    properties.srcAllocation = &mockSrcAllocation;
    properties.dstAllocation = nullptr;

    debugManager.flags.ForceBufferCompressionFormat.set(1);

    auto initialDstCompressionFormat = blitCmd.getDestinationCompressionFormat();
    auto initialSrcCompressionFormat = blitCmd.getSourceCompressionFormat();

    BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, blitCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(blitCmd.getDestinationCompressionFormat(), initialDstCompressionFormat);
    EXPECT_EQ(blitCmd.getSourceCompressionFormat(), initialSrcCompressionFormat);
    EXPECT_EQ(blitCmd.getDestinationTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
    EXPECT_EQ(blitCmd.getSourceTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
}

HWTEST2_F(BlitTests, givenDstAllocationWithoutCompressionEnabledAndForceBufferCompressionFormatSetWhenAppendBlitCommandsBlockCopyIsCalledThenSetDstTargetMemToSystemMemAndCompressionHandled, IsAtLeastXe2HpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    blitCmd.setSourceX1CoordinateLeft(0);
    blitCmd.setSourceY1CoordinateTop(0);
    blitCmd.setDestinationX2CoordinateRight(1);
    blitCmd.setDestinationY2CoordinateBottom(1);

    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    MockGraphicsAllocation mockDstAllocation(0, 1u /*num gmms*/, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234),
                                             0x2000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(false);
    mockDstAllocation.setGmm(std::move(gmm), 0);

    properties.dstAllocation = &mockDstAllocation;
    properties.srcAllocation = nullptr;

    debugManager.flags.ForceBufferCompressionFormat.set(1);

    auto initialDstCompressionFormat = blitCmd.getDestinationCompressionFormat();
    auto initialSrcCompressionFormat = blitCmd.getSourceCompressionFormat();

    BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, blitCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(blitCmd.getDestinationCompressionFormat(), initialDstCompressionFormat);
    EXPECT_EQ(blitCmd.getSourceCompressionFormat(), initialSrcCompressionFormat);
    EXPECT_EQ(blitCmd.getDestinationTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
    EXPECT_EQ(blitCmd.getSourceTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
}

HWTEST2_F(BlitTests, givenNullAllocationsAndForceBufferCompressionFormatSetWhenAppendBlitCommandsBlockCopyIsCalledThenSetSrcAndDstTargetMemToSystemMemAndCompressionHandled, IsAtLeastXe2HpgCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    blitCmd.setSourceX1CoordinateLeft(0);
    blitCmd.setSourceY1CoordinateTop(0);
    blitCmd.setDestinationX2CoordinateRight(1);
    blitCmd.setDestinationY2CoordinateBottom(1);

    BlitProperties properties = {};
    DebugManagerStateRestore dbgRestore;

    properties.dstAllocation = nullptr;
    properties.srcAllocation = nullptr;

    debugManager.flags.ForceBufferCompressionFormat.set(1);

    auto initialDstCompressionFormat = blitCmd.getDestinationCompressionFormat();
    auto initialSrcCompressionFormat = blitCmd.getSourceCompressionFormat();

    BlitCommandsHelper<FamilyType>::appendBlitCommandsBlockCopy(properties, blitCmd, pDevice->getRootDeviceEnvironment());

    EXPECT_EQ(blitCmd.getDestinationCompressionFormat(), initialDstCompressionFormat);
    EXPECT_EQ(blitCmd.getSourceCompressionFormat(), initialSrcCompressionFormat);
    EXPECT_EQ(blitCmd.getDestinationTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
    EXPECT_EQ(blitCmd.getSourceTargetMemory(), XY_BLOCK_COPY_BLT::TARGET_MEMORY::TARGET_MEMORY_SYSTEM_MEM);
}

HWTEST2_F(BlitTests, givenNullAllocationsWhenAppendBlitCommandsForImagesThenSlicePitchesWillBeUpdated, IsNotPVC) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    XY_BLOCK_COPY_BLT blitCmd = FamilyType::cmdInitXyBlockCopyBlt;

    BlitProperties properties{};
    properties.dstAllocation = nullptr;
    properties.srcAllocation = nullptr;
    properties.dstSize = {8, 12, 1};
    properties.srcSize = {10, 10, 1};
    properties.dstRowPitch = 0x40;
    properties.srcRowPitch = 0x10;
    uint32_t dstSlicePitch = 0;
    uint32_t srcSlicePitch = 0;

    BlitCommandsHelper<FamilyType>::appendBlitCommandsForImages(properties, blitCmd, srcSlicePitch, dstSlicePitch);

    EXPECT_NE(dstSlicePitch, 0u);
    EXPECT_NE(srcSlicePitch, 0u);
}

TEST(BlitPropertiesTest, givenPreallocatedHostAllocationWhenConstructingPropertiesForReadWriteThenUsePreallocatedAllocation) {
    UltDeviceFactory deviceFactory{1, 0};
    auto csr = deviceFactory.rootDevices[0]->getDefaultEngine().commandStreamReceiver;

    uint32_t hostBuffer[256];
    void *hostPtr = hostBuffer;
    uint64_t memObjGpuVa = 0x12340000;
    uint64_t hostAllocGpuVa = 0x23450000;

    MockGraphicsAllocation memObjAllocation(hostBuffer, memObjGpuVa, sizeof(hostBuffer));
    MockGraphicsAllocation preallocatedHostAllocation(hostBuffer, hostAllocGpuVa, sizeof(hostBuffer));

    Vec3<size_t> hostPtrOffset{0, 0, 0};
    Vec3<size_t> copyOffset{0, 0, 0};
    Vec3<size_t> copySize{256, 1, 1};

    auto blitProperties = BlitProperties::constructPropertiesForReadWrite(
        BlitterConstants::BlitDirection::hostPtrToBuffer, *csr, &memObjAllocation, &preallocatedHostAllocation, hostPtr,
        memObjGpuVa, hostAllocGpuVa, hostPtrOffset, copyOffset, copySize, 0, 0, 0, 0);

    EXPECT_EQ(&preallocatedHostAllocation, blitProperties.srcAllocation);
    EXPECT_EQ(&memObjAllocation, blitProperties.dstAllocation);
    EXPECT_EQ(hostAllocGpuVa, blitProperties.srcGpuAddress);
    EXPECT_EQ(memObjGpuVa, blitProperties.dstGpuAddress);
    EXPECT_FALSE(blitProperties.isWriteSplitCandidate);
}

TEST(BlitPropertiesTest, givenNoMemObjAllocationAndNoPreallocatedHostAllocationWhenConstructingPropertiesForReadWriteThenNoTemporaryAllocationCreated) {
    UltDeviceFactory deviceFactory{1, 0};
    auto csr = deviceFactory.rootDevices[0]->getDefaultEngine().commandStreamReceiver;

    uint32_t hostBuffer[256];
    void *hostPtr = hostBuffer;
    uint64_t memObjGpuVa = 0x12340000;
    uint64_t hostAllocGpuVa = reinterpret_cast<uint64_t>(hostPtr);

    Vec3<size_t> hostPtrOffset{0, 0, 0};
    Vec3<size_t> copyOffset{0, 0, 0};
    Vec3<size_t> copySize{256, 1, 1};

    auto blitProperties = BlitProperties::constructPropertiesForReadWrite(
        BlitterConstants::BlitDirection::hostPtrToBuffer, *csr, nullptr, nullptr, hostPtr,
        memObjGpuVa, hostAllocGpuVa, hostPtrOffset, copyOffset, copySize, 0, 0, 0, 0);

    EXPECT_EQ(nullptr, blitProperties.srcAllocation);
    EXPECT_EQ(nullptr, blitProperties.dstAllocation);
    EXPECT_EQ(hostAllocGpuVa, blitProperties.srcGpuAddress);
    EXPECT_EQ(memObjGpuVa, blitProperties.dstGpuAddress);
}

HWTEST_F(BlitTests, givenSrcAndDstPitchesThenValidatePitchesReturnsCorrectValues) {
    size_t constexpr maxBlitPitch = static_cast<size_t>(BlitterConstants::maxBlitPitch);
    std::vector<std::pair<std::pair<size_t, size_t>, bool>> testCases =
        {
            {{maxBlitPitch, maxBlitPitch}, true}, // srcPitch, dstPitch, result
            {{maxBlitPitch, maxBlitPitch + 1}, false},
            {{maxBlitPitch + 1, maxBlitPitch}, false},
            {{maxBlitPitch + 1, maxBlitPitch + 1}, false},
        };

    for (auto &[pitches, expected] : testCases) {
        auto &[srcPitch, dstPitch] = pitches;
        EXPECT_EQ(expected, BlitCommandsHelper<FamilyType>::validatePitchesForCopyRegion(srcPitch, dstPitch));
    }
}

HWTEST_F(BlitTests, givenValidPitchesWhenEstimatingBufferCopyThenUsesMinOfRegionAndPerRow) {
    Vec3<size_t> copySize{256, 256, 1};
    NEO::CsrDependencies csrDependencies{};

    size_t nRegion = BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyRegion(
        copySize, pDevice->getRootDeviceEnvironmentRef(), false, false, false);
    size_t nPerRow = BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyPerRow(
        copySize, pDevice->getRootDeviceEnvironmentRef(), false, false, false);

    size_t sizeValid = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(
        copySize, csrDependencies, false, false, false, pDevice->getRootDeviceEnvironmentRef(), false, false, true, false, false);

    size_t sizeInvalid = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(
        copySize, csrDependencies, false, false, false, pDevice->getRootDeviceEnvironmentRef(), false, false, false, false, false);

    size_t expectedMinBlits = std::min(nRegion, nPerRow);
    if (expectedMinBlits < nPerRow) {
        EXPECT_LT(sizeValid, sizeInvalid);
    } else {
        EXPECT_EQ(sizeValid, sizeInvalid);
    }
}

HWTEST_F(BlitTests, givenInvalidPitchesWhenEstimatingBufferCopyThenUsesPerRowCountOnly) {
    Vec3<size_t> copySize{256, 256, 1};
    NEO::CsrDependencies csrDependencies{};

    size_t sizeValid = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(
        copySize, csrDependencies, false, false, false, pDevice->getRootDeviceEnvironmentRef(), false, false, true, false, false);

    size_t sizeInvalid = BlitCommandsHelper<FamilyType>::estimateBlitCommandSize(
        copySize, csrDependencies, false, false, false, pDevice->getRootDeviceEnvironmentRef(), false, false, false, false, false);

    EXPECT_GE(sizeInvalid, sizeValid);
}

HWTEST_F(BlitTests, givenValidPitchesAndRegionPreferredWhenDispatchingBufferCopyThenCopyRegionUsed) {
    Vec3<size_t> copySize{256, 256, 1};
    size_t nRegion = BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyRegion(copySize, pDevice->getRootDeviceEnvironmentRef(), false, false, false);

    BlitProperties blitProperties{};
    blitProperties.srcRowPitch = BlitterConstants::maxBlitPitch / 2; // Valid
    blitProperties.dstRowPitch = BlitterConstants::maxBlitPitch / 2; // Valid
    blitProperties.copySize = copySize;

    uint32_t streamBuffer[10000] = {};
    LinearStream linearStream{streamBuffer, sizeof(streamBuffer)};
    BlitCommandsHelper<FamilyType>::dispatchBlitCommands(
        blitProperties, linearStream, pDevice->getRootDeviceEnvironmentRef());

    GenCmdList commands{};
    CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());

    auto copyCmdList = findAll<typename FamilyType::XY_COPY_BLT *>(commands.begin(), commands.end());

    EXPECT_GT(copyCmdList.size(), 0u);
    EXPECT_EQ(copyCmdList.size(), nRegion);
}

HWTEST_F(BlitTests, givenInvalidPitchesButRegionPreferredWhenDispatchingBufferCopyThenFallsBackToPerRow) {
    Vec3<size_t> copySize{256, 256, 1};
    size_t nPerRow = BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyPerRow(
        copySize, pDevice->getRootDeviceEnvironmentRef(), false, false, false);

    BlitProperties blitProperties{};
    blitProperties.srcRowPitch = BlitterConstants::maxBlitPitch * 2; // Invalid - triggers fallback
    blitProperties.dstRowPitch = BlitterConstants::maxBlitPitch * 2; // Invalid - triggers fallback
    blitProperties.copySize = copySize;

    uint32_t streamBuffer[10000] = {};
    LinearStream linearStream{streamBuffer, sizeof(streamBuffer)};
    BlitCommandsHelper<FamilyType>::dispatchBlitCommands(
        blitProperties, linearStream, pDevice->getRootDeviceEnvironmentRef());

    GenCmdList commands{};
    CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());

    auto copyCmdList = findAll<typename FamilyType::XY_COPY_BLT *>(commands.begin(), commands.end());

    EXPECT_EQ(copyCmdList.size(), nPerRow);
}

HWTEST_F(BlitTests, givenMaxValidPitchesAndRegionPreferredWhenDispatchingBufferCopyThenCopyRegionUsedOnce) {
    Vec3<size_t> copySize{256, 256, 1};
    size_t nRegion = BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyRegion(copySize, pDevice->getRootDeviceEnvironmentRef(), false, false, false);

    BlitProperties blitProperties{};
    blitProperties.srcRowPitch = BlitterConstants::maxBlitPitch; // Max valid
    blitProperties.dstRowPitch = BlitterConstants::maxBlitPitch; // Max valid
    blitProperties.copySize = copySize;

    uint32_t streamBuffer[10000] = {};
    LinearStream linearStream{streamBuffer, sizeof(streamBuffer)};
    BlitCommandsHelper<FamilyType>::dispatchBlitCommands(
        blitProperties, linearStream, pDevice->getRootDeviceEnvironmentRef());

    GenCmdList commands{};
    CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());

    auto copyCmdList = findAll<typename FamilyType::XY_COPY_BLT *>(commands.begin(), commands.end());

    EXPECT_GT(copyCmdList.size(), 0u);
    EXPECT_EQ(1u, nRegion);
    EXPECT_EQ(copyCmdList.size(), nRegion);
}

HWTEST_F(BlitTests, givenQueueSwitchPointSemaphoreWithOrWithoutPollGpuAddressWhenDispatchingThenItPollsThatAddressOtherwiseItsOwnCommandBufferAddress) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    constexpr size_t semaphoreOffsetInStream = 0x40;

    QueueSwitchPointSemaphore<FamilyType> semaphore;
    BlitCommandsHelper<FamilyType>::initQueueSwitchPointSemaphore(semaphore, pDevice->getRootDeviceEnvironmentRef());

    for (uint64_t pollGpuAddress : {uint64_t{0u}, uint64_t{0x123450000u}}) {
        semaphore.pollGpuAddress = pollGpuAddress;
        uint32_t streamBuffer[64] = {};
        LinearStream stream(streamBuffer, sizeof(streamBuffer));
        stream.getSpace(semaphoreOffsetInStream);
        BlitCommandsHelper<FamilyType>::dispatchQueueSwitchPointSemaphore(stream, semaphore);

        uint64_t semaphoreAddress = 0;
        memcpy(&semaphoreAddress, ptrOffset(streamBuffer, semaphoreOffsetInStream + semaphore.addressOffset), sizeof(semaphoreAddress));
        const uint64_t expectedAddress = pollGpuAddress != 0 ? pollGpuAddress : stream.getGpuBase() + semaphoreOffsetInStream;
        EXPECT_EQ(alignDown(expectedAddress, MI_SEMAPHORE_WAIT::SEMAPHOREADDRESS_ALIGN_SIZE), semaphoreAddress);
    }
}

HWTEST2_F(BlitTests, givenQueueSwitchPointPollAllocationWhenDispatchingCopiesAndFillsThenEverySemaphorePollsItOtherwiseItsOwnCommandBufferAddress, IsAtLeastXe3pCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using DispatchFunction = BlitCommandsResult (*)(const BlitProperties &, LinearStream &, RootDeviceEnvironment &);

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    const bool useSemaphore64bCmd = rootDeviceEnvironment.getHelper<CompilerProductHelper>().isAvailableSemaphore64(*rootDeviceEnvironment.getHardwareInfo());
    const auto addressOffset = EncodeSemaphore<FamilyType>::getMiSemaphoreWaitAddressOffset(useSemaphore64bCmd);
    const size_t byteFillSize = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitSetWidth(rootDeviceEnvironment)) + 1;
    const size_t colorFillSize = alignUp(std::max(byteFillSize, (static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(rootDeviceEnvironment)) + 1) * sizeof(uint32_t)), sizeof(uint32_t));
    MockGraphicsAllocation srcAllocation;
    MockGraphicsAllocation dstAllocation;
    MockGraphicsAllocation clearColorAllocation;
    MockGraphicsAllocation pollAllocation(nullptr, 0x123450000u, MemoryConstants::pageSize);
    MockGraphicsAllocation fillAllocation(0, 1u, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234), 0x1000, 0, colorFillSize,
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    const Vec3<size_t> copySize = {0x100, 0x40, 0x1};
    uint32_t pattern[4] = {1, 0, 0, 0};

    auto copyProperties = BlitProperties::constructPropertiesForCopy(&dstAllocation, 0, &srcAllocation, 0, 0, 0, copySize, copySize.x, copySize.y,
                                                                     copySize.x, copySize.y, &clearColorAllocation, false);
    copyProperties.bytesPerPixel = 4;
    copyProperties.srcSize = copySize;
    copyProperties.dstSize = copySize;
    auto byteFillProperties = BlitProperties::constructPropertiesForMemoryFill(&fillAllocation, 0, byteFillSize, pattern, sizeof(uint8_t), 0);
    auto colorFillProperties = BlitProperties::constructPropertiesForMemoryFill(&fillAllocation, 0, colorFillSize, pattern, sizeof(uint32_t), 0);

    const std::pair<BlitProperties *, DispatchFunction> dispatches[] = {
        {&copyProperties, &BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow},
        {&copyProperties, &BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion},
        {&copyProperties, &BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForImageRegion},
        {&byteFillProperties, &BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill},
        {&colorFillProperties, &BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill}};

    for (GraphicsAllocation *queueSwitchPointPollAllocation : {static_cast<GraphicsAllocation *>(nullptr), static_cast<GraphicsAllocation *>(&pollAllocation)}) {
        for (size_t dispatchIndex = 0; dispatchIndex < std::size(dispatches); dispatchIndex++) {
            auto &[blitProperties, dispatch] = dispatches[dispatchIndex];
            blitProperties->queueSwitchPointsRequired = true;
            blitProperties->queueSwitchPointPollAllocation = queueSwitchPointPollAllocation;

            std::vector<uint8_t> streamBuffer(MemoryConstants::pageSize64k);
            LinearStream stream(streamBuffer.data(), streamBuffer.size());
            dispatch(*blitProperties, stream, rootDeviceEnvironment);

            GenCmdList cmdList;
            ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
            const auto semaphores = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
            ASSERT_FALSE(semaphores.empty()) << dispatchIndex;

            for (const auto &semaphore : semaphores) {
                uint64_t semaphoreAddress = 0;
                memcpy(&semaphoreAddress, ptrOffset(*semaphore, addressOffset), sizeof(semaphoreAddress));
                const uint64_t ownCommandBufferAddress = stream.getGpuBase() + ptrDiff(*semaphore, stream.getCpuBase());
                const uint64_t expectedAddress = queueSwitchPointPollAllocation ? queueSwitchPointPollAllocation->getGpuAddress() : ownCommandBufferAddress;
                EXPECT_EQ(alignDown(expectedAddress, MI_SEMAPHORE_WAIT::SEMAPHOREADDRESS_ALIGN_SIZE), semaphoreAddress) << dispatchIndex;
            }
        }
    }
}

HWTEST2_F(BlitTests, givenNoDedicatedHpCopyEngineAndContextGroupWhenDispatchingPostBlitCommandThenQueueSwitchSemaphoreIsProgrammedBeforeArbCheckOnlyForNonHighPriorityBlits, IsAtLeastXe3pCore) {
    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    DebugManagerStateRestore restore{};
    debugManager.flags.ContextGroupSize.set(8);
    debugManager.flags.SkipHpBcsInitialization.set(1);
    debugManager.flags.PostBlitCommand.set(BlitterConstants::PostBlitMode::defaultMode);

    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    EXPECT_TRUE(NEO::BlitHelper::isQueueSwitchPointAfterBlitRequired(rootDeviceEnvironment));
    EXPECT_EQ(3 * sizeof(MI_SEMAPHORE_WAIT), BlitCommandsHelper<FamilyType>::estimateQueueSwitchPointsAfterBlitsSize(NEO::BlitHelper::isQueueSwitchPointAfterBlitRequired(rootDeviceEnvironment), 3));

    QueueSwitchPointSemaphore<FamilyType> queueSwitchPointSemaphore;
    BlitCommandsHelper<FamilyType>::initQueueSwitchPointSemaphore(queueSwitchPointSemaphore, rootDeviceEnvironment);

    for (bool highPriority : {false, true}) {
        uint32_t streamBuffer[100] = {};
        LinearStream linearStream{streamBuffer, sizeof(streamBuffer)};

        BlitCommandsHelper<FamilyType>::dispatchPostBlitCommand(linearStream, rootDeviceEnvironment, true, false, false, highPriority ? nullptr : &queueSwitchPointSemaphore);

        GenCmdList commands{};
        CmdParse<FamilyType>::parseCommandBuffer(commands, linearStream.getCpuBase(), linearStream.getUsed());
        auto semaphore = find<MI_SEMAPHORE_WAIT *>(commands.begin(), commands.end());
        auto arbCheck = find<MI_ARB_CHECK *>(commands.begin(), commands.end());
        ASSERT_NE(commands.end(), arbCheck);

        if (highPriority) {
            EXPECT_EQ(commands.end(), semaphore);
            EXPECT_EQ(sizeof(MI_ARB_CHECK), linearStream.getUsed());
        } else {
            ASSERT_NE(commands.end(), semaphore);
            EXPECT_EQ(commands.begin(), semaphore);
            EXPECT_EQ(std::next(semaphore), arbCheck);
            EXPECT_EQ(sizeof(MI_SEMAPHORE_WAIT) + sizeof(MI_ARB_CHECK), linearStream.getUsed());
        }
    }
}

HWTEST_F(BlitTests, givenQueueSwitchPointSemaphoreWhenDispatchingThenSemaphoreMatchesEncoderSemaphoreWaitingOnItsOwnGpuAddress) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using COMPARE_OPERATION = typename MI_SEMAPHORE_WAIT::COMPARE_OPERATION;

    DebugManagerStateRestore restore{};
    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();

    for (const int32_t enable64BitSemaphore : {0, 1}) {
        for (const size_t streamOffset : {sizeof(uint32_t), sizeof(uint16_t)}) {
            debugManager.flags.Enable64BitSemaphore.set(enable64BitSemaphore);

            uint32_t streamBuffer[64] = {};
            MockGraphicsAllocation streamAllocation(streamBuffer, 0x123456780000ull, sizeof(streamBuffer));
            LinearStream linearStream(&streamAllocation);
            linearStream.getSpace(streamOffset);
            const uint64_t semaphoreGpuAddress = linearStream.getCurrentGpuAddressPosition();

            QueueSwitchPointSemaphore<FamilyType> queueSwitchPointSemaphore;
            BlitCommandsHelper<FamilyType>::initQueueSwitchPointSemaphore(queueSwitchPointSemaphore, rootDeviceEnvironment);
            BlitCommandsHelper<FamilyType>::dispatchQueueSwitchPointSemaphore(linearStream, queueSwitchPointSemaphore);

            MI_SEMAPHORE_WAIT expectedSemaphore = FamilyType::cmdInitMiSemaphoreWait;
            EncodeSemaphore<FamilyType>::programMiSemaphoreWait(&expectedSemaphore, semaphoreGpuAddress, 0u, COMPARE_OPERATION::COMPARE_OPERATION_SAD_GREATER_THAN_OR_EQUAL_SDD,
                                                                false, true, false, false, false, enable64BitSemaphore == 1);

            EXPECT_EQ(streamOffset + sizeof(MI_SEMAPHORE_WAIT), linearStream.getUsed());
            EXPECT_EQ(0, memcmp(&expectedSemaphore, ptrOffset(streamBuffer, streamOffset), sizeof(MI_SEMAPHORE_WAIT))) << enable64BitSemaphore << " " << streamOffset;
        }
    }
}

HWTEST2_F(BlitTests, givenContextGroupDedicatedHpCopyEngineAndDebugFlagConfigsWhenCheckingQueueSwitchPointAfterBlitThenExpectedValueIsReturned, IsAtLeastXe3pCore) {
    struct QueueSwitchPointConfig {
        int32_t contextGroupSize;
        int32_t skipHpBcsInitialization;
        int32_t programQueueSwitchPointAfterBlit;
        bool expectedRequired;
    };
    const QueueSwitchPointConfig configs[] = {
        {8, 1, -1, true},
        {8, 0, -1, false},
        {0, 1, -1, false},
        {0, 0, 1, true},
        {8, 1, 0, false},
    };

    for (const auto &config : configs) {
        DebugManagerStateRestore restore{};
        debugManager.flags.ContextGroupSize.set(config.contextGroupSize);
        debugManager.flags.SkipHpBcsInitialization.set(config.skipHpBcsInitialization);
        debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(config.programQueueSwitchPointAfterBlit);

        MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
        auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];

        EXPECT_EQ(config.expectedRequired, NEO::BlitHelper::isQueueSwitchPointAfterBlitRequired(rootDeviceEnvironment));
        EXPECT_EQ(config.expectedRequired ? 3 * EncodeSemaphore<FamilyType>::getSizeMiSemaphoreWait() : 0u,
                  BlitCommandsHelper<FamilyType>::estimateQueueSwitchPointsAfterBlitsSize(NEO::BlitHelper::isQueueSwitchPointAfterBlitRequired(rootDeviceEnvironment), 3));
    }
}

HWTEST_F(BlitTests, givenNoDedicatedHpCopyEngineAndDebugFlagConfigsWhenCheckingQueueSwitchPointProgrammingThenItIsRequiredOnlyForNonHighPriorityBlitsOfReusableCommandBuffersOrWhenHighPriorityCopyContextIsInUseOrForced) {
    struct QueueSwitchPointProgrammingConfig {
        int32_t programQueueSwitchPointAfterBlit;
        bool highPriorityCopyContextInUse;
        bool highPriority;
        bool reusableCommandBuffer;
        bool expectedProgramming;
    };
    const QueueSwitchPointProgrammingConfig configs[] = {
        {-1, false, false, false, false},
        {-1, false, false, true, true},
        {-1, false, true, true, false},
        {-1, true, false, false, true},
        {-1, true, true, false, false},
        {1, false, false, false, true},
        {1, false, true, false, false},
        {0, true, false, true, false},
    };

    for (const auto &config : configs) {
        DebugManagerStateRestore restore{};
        debugManager.flags.ContextGroupSize.set(8);
        debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(config.programQueueSwitchPointAfterBlit);

        MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
        auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
        RAIIProductHelperFactory<MockProductHelper> raii(rootDeviceEnvironment);
        raii.mockProductHelper->isDedicatedHighPriorityCopyEngineSupportedCallBase = false;
        raii.mockProductHelper->isDedicatedHighPriorityCopyEngineSupportedResult = false;
        EXPECT_EQ(config.programQueueSwitchPointAfterBlit != 0, NEO::BlitHelper::isQueueSwitchPointAfterBlitRequired(rootDeviceEnvironment));

        if (config.highPriorityCopyContextInUse) {
            rootDeviceEnvironment.setHighPriorityCopyContextInUse();
        }

        EXPECT_EQ(config.expectedProgramming, NEO::BlitHelper::isQueueSwitchPointAfterBlitProgrammingRequired(rootDeviceEnvironment, config.highPriority, config.reusableCommandBuffer));
    }
}

HWTEST_F(BlitTests, givenQueueSwitchPointsRequiredOrNotWhenDispatchingCopiesThenSemaphoreIsProgrammedOnlyWhenRequired) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    MockGraphicsAllocation srcAllocation;
    MockGraphicsAllocation dstAllocation;
    MockGraphicsAllocation clearColorAllocation;
    const Vec3<size_t> copySize = {0x100, 0x40, 0x1};

    using DispatchFunction = BlitCommandsResult (*)(const BlitProperties &, LinearStream &, RootDeviceEnvironment &);
    for (DispatchFunction dispatchCopy : {&BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow,
                                          &BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion,
                                          &BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForImageRegion}) {
        for (bool queueSwitchPointsRequired : {false, true}) {
            std::vector<uint32_t> streamBuffer(16 * MemoryConstants::kiloByte);
            LinearStream stream(streamBuffer.data(), streamBuffer.size() * sizeof(uint32_t));

            auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAllocation, 0, &srcAllocation, 0, 0, 0, copySize, copySize.x, copySize.y,
                                                                             copySize.x, copySize.y, &clearColorAllocation, false);
            blitProperties.bytesPerPixel = 4;
            blitProperties.srcSize = copySize;
            blitProperties.dstSize = copySize;
            blitProperties.queueSwitchPointsRequired = queueSwitchPointsRequired;
            dispatchCopy(blitProperties, stream, rootDeviceEnvironment);

            GenCmdList cmdList;
            ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
            const auto semaphores = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
            if (queueSwitchPointsRequired) {
                EXPECT_LT(0u, semaphores.size());
            } else {
                EXPECT_EQ(0u, semaphores.size());
            }
        }
    }
}

HWTEST2_F(BlitTests, givenQueueSwitchPointAfterBlitRequiredWhenDispatchingMultiBlitFillThenSemaphoreIsProgrammedBetweenBlitsOnlyForNonHighPriorityFill, IsAtLeastXe3pCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    DebugManagerStateRestore restore{};
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(1);

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    uint32_t pattern[4] = {1, 0, 0, 0};
    const size_t byteFillSize = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitSetWidth(rootDeviceEnvironment)) + 1;
    const size_t colorFillSize = alignUp(std::max(byteFillSize, (static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(rootDeviceEnvironment)) + 1) * sizeof(uint32_t)), sizeof(uint32_t));

    for (auto [fillSize, patternSize] : {std::make_pair(byteFillSize, sizeof(uint8_t)), std::make_pair(colorFillSize, sizeof(uint32_t))}) {
        MockGraphicsAllocation mockAllocation(0, 1u, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234), 0x1000, 0, fillSize,
                                              MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
        size_t usedSpace[2] = {};

        for (bool highPriority : {false, true}) {
            uint32_t streamBuffer[256] = {};
            LinearStream stream(streamBuffer, sizeof(streamBuffer));

            auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, fillSize, pattern, patternSize, 0);
            blitProperties.queueSwitchPointsRequired = !highPriority;
            BlitCommandsHelper<FamilyType>::dispatchBlitMemoryFill(blitProperties, stream, rootDeviceEnvironment);
            usedSpace[highPriority] = stream.getUsed();
        }

        const auto semaphoresSpace = usedSpace[false] - usedSpace[true];
        EXPECT_EQ(0u, semaphoresSpace % sizeof(MI_SEMAPHORE_WAIT)) << patternSize;
        EXPECT_LE(sizeof(MI_SEMAPHORE_WAIT), semaphoresSpace) << patternSize;
    }
}

HWTEST2_F(BlitTests, givenQueueSwitchPointAfterBlitRequiredWhenDispatchingColorFillThenOnlyNonHighPriorityFillIsSplitInto512KBChunks, IsAtMostXe3pCore) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    DebugManagerStateRestore restore{};
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(1);
    debugManager.flags.LimitBlitterMaxWidth.set(static_cast<int32_t>(BlitterConstants::maxBlitWidth));
    debugManager.flags.LimitBlitterMaxHeight.set(static_cast<int32_t>(BlitterConstants::maxBlitHeight));

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    constexpr size_t patternSize = sizeof(uint32_t);
    constexpr size_t chunksCount = 4;
    constexpr size_t fillSize = chunksCount * BlitterConstants::queueSwitchCopyChunkSize;
    constexpr uint64_t rowsPerChunk = BlitterConstants::queueSwitchCopyChunkSize / (BlitterConstants::maxBlitWidth * patternSize);
    uint32_t pattern[4] = {1, 0, 0, 0};
    MockGraphicsAllocation mockAllocation(0, 1u, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234), 0x1000, 0, fillSize,
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    for (bool highPriority : {false, true}) {
        auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, fillSize, pattern, patternSize, 0);
        blitProperties.queueSwitchPointsRequired = !highPriority;

        uint32_t streamBuffer[400] = {};
        LinearStream stream(streamBuffer, sizeof(streamBuffer));
        BlitCommandsHelper<FamilyType>::dispatchBlitMemoryColorFill(blitProperties, stream, rootDeviceEnvironment);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
        auto blits = findAll<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
        const size_t expectedBlitsCount = highPriority ? 1u : chunksCount;
        ASSERT_EQ(expectedBlitsCount, blits.size()) << highPriority;
        EXPECT_EQ(expectedBlitsCount, BlitCommandsHelper<FamilyType>::getNumberOfBlitsForColorFill(blitProperties.copySize, patternSize, rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, !highPriority));

        for (size_t i = 0; i < blits.size(); i++) {
            auto blitCmd = genCmdCast<XY_COLOR_BLT *>(*blits[i]);
            EXPECT_EQ(BlitterConstants::maxBlitWidth, blitCmd->getDestinationX2CoordinateRight());
            EXPECT_EQ(highPriority ? chunksCount * rowsPerChunk : rowsPerChunk, blitCmd->getDestinationY2CoordinateBottom());
            EXPECT_EQ(mockAllocation.getGpuAddress() + i * BlitterConstants::queueSwitchCopyChunkSize, blitCmd->getDestinationBaseAddress());
        }
    }
}

HWTEST2_F(BlitTests, givenQueueSwitchPointAfterBlitRequiredWhenDispatchingByteFillThenOnlyNonHighPriorityFillIsSplitInto512KBChunks, IsAtLeastXeHpcCore) {
    using MEM_SET = typename FamilyType::MEM_SET;
    DebugManagerStateRestore restore{};
    constexpr uint64_t maxBlitSetWidth = 64 * MemoryConstants::kiloByte;
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(1);
    debugManager.flags.LimitBlitterMaxSetWidth.set(static_cast<int32_t>(maxBlitSetWidth));
    debugManager.flags.LimitBlitterMaxSetHeight.set(static_cast<int32_t>(BlitterConstants::maxBlitHeight));

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    constexpr size_t chunksCount = 4;
    constexpr size_t fillSize = chunksCount * BlitterConstants::queueSwitchCopyChunkSize;
    constexpr uint64_t rowsPerChunk = BlitterConstants::queueSwitchCopyChunkSize / maxBlitSetWidth;
    uint32_t pattern[4] = {1, 0, 0, 0};
    MockGraphicsAllocation mockAllocation(0, 1u, AllocationType::internalHostMemory, reinterpret_cast<void *>(0x1234), 0x1000, 0, fillSize,
                                          MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    for (bool highPriority : {false, true}) {
        auto blitProperties = BlitProperties::constructPropertiesForMemoryFill(&mockAllocation, 0, fillSize, pattern, sizeof(uint8_t), 0);
        blitProperties.queueSwitchPointsRequired = !highPriority;

        uint32_t streamBuffer[400] = {};
        LinearStream stream(streamBuffer, sizeof(streamBuffer));
        BlitCommandsHelper<FamilyType>::dispatchBlitMemoryByteFill(blitProperties, stream, rootDeviceEnvironment);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
        auto blits = findAll<MEM_SET *>(cmdList.begin(), cmdList.end());
        const size_t expectedBlitsCount = highPriority ? 1u : chunksCount;
        ASSERT_EQ(expectedBlitsCount, blits.size()) << highPriority;
        EXPECT_EQ(expectedBlitsCount, BlitCommandsHelper<FamilyType>::getNumberOfBlitsForColorFill(blitProperties.copySize, sizeof(uint8_t), rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, !highPriority));

        for (size_t i = 0; i < blits.size(); i++) {
            auto blitCmd = genCmdCast<MEM_SET *>(*blits[i]);
            EXPECT_EQ(maxBlitSetWidth, blitCmd->getFillWidth());
            EXPECT_EQ(highPriority ? chunksCount * rowsPerChunk : rowsPerChunk, blitCmd->getFillHeight());
            EXPECT_EQ(mockAllocation.getGpuAddress() + i * BlitterConstants::queueSwitchCopyChunkSize, blitCmd->getDestinationStartAddress());
        }
    }
}

HWTEST2_F(BlitTests, givenQueueSwitchPointAfterBlitRequiredWhenDispatchingMultiBlitCopyPerRowThenSemaphoreIsProgrammedAfterEachBlitAndBeforeFlushOnlyForNonHighPriorityCopy, IsAtLeastXe3pCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    DebugManagerStateRestore restore{};
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(1);

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    const size_t copySize = static_cast<size_t>(BlitCommandsHelper<FamilyType>::getMaxBlitWidth(rootDeviceEnvironment)) + 1;
    MockGraphicsAllocation srcAllocation(reinterpret_cast<void *>(0x1000), copySize);
    MockGraphicsAllocation dstAllocation(reinterpret_cast<void *>(0x100000), copySize);

    for (bool highPriority : {false, true}) {
        uint32_t streamBuffer[256] = {};
        LinearStream stream(streamBuffer, sizeof(streamBuffer));

        auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAllocation, 0, &srcAllocation, 0, 0, 0, {copySize, 1, 1}, 0, 0, 0, 0, nullptr, false);
        blitProperties.queueSwitchPointsRequired = !highPriority;
        const auto numberOfBlits = BlitCommandsHelper<FamilyType>::getNumberOfBlitsForCopyPerRow(blitProperties.copySize, rootDeviceEnvironment, blitProperties.isSystemMemoryPoolUsed, blitProperties.isWriteSplitCandidate, true);
        ASSERT_LT(1u, numberOfBlits);

        BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferPerRow(blitProperties, stream, rootDeviceEnvironment);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, stream.getCpuBase(), stream.getUsed()));
        const auto semaphores = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(highPriority ? 0u : numberOfBlits, semaphores.size());

        if (!highPriority) {
            const auto lastBlit = findAll<XY_COPY_BLT *>(cmdList.begin(), cmdList.end()).back();
            const auto flushAfterLastBlit = find<MI_FLUSH_DW *>(lastBlit, cmdList.end());
            ASSERT_NE(cmdList.end(), flushAfterLastBlit);
            EXPECT_NE(flushAfterLastBlit, find<MI_SEMAPHORE_WAIT *>(lastBlit, flushAfterLastBlit));
        }
    }
}

HWTEST2_F(BlitTests, givenQueueSwitchPointAfterBlitRequiredWhenDispatchingRegionCopiesThenSemaphoreIsProgrammedOnlyForNonHighPriorityCopy, IsAtLeastXe3pCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    DebugManagerStateRestore restore{};
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(1);

    auto &rootDeviceEnvironment = pDevice->getRootDeviceEnvironmentRef();
    MockGraphicsAllocation srcAllocation;
    MockGraphicsAllocation dstAllocation;
    MockGraphicsAllocation clearColorAllocation;
    const Vec3<size_t> copySize = {0x100, 0x40, 0x1};

    using DispatchFunction = BlitCommandsResult (*)(const BlitProperties &, LinearStream &, RootDeviceEnvironment &);
    for (DispatchFunction dispatchRegionCopy : {&BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForBufferRegion, &BlitCommandsHelper<FamilyType>::dispatchBlitCommandsForImageRegion}) {
        size_t usedSpace[2] = {};
        for (bool highPriority : {false, true}) {
            uint32_t streamBuffer[256] = {};
            LinearStream stream(streamBuffer, sizeof(streamBuffer));

            auto blitProperties = BlitProperties::constructPropertiesForCopy(&dstAllocation, 0, &srcAllocation, 0, 0, 0, copySize, copySize.x, copySize.y,
                                                                             copySize.x, copySize.y, &clearColorAllocation, false);
            blitProperties.bytesPerPixel = 4;
            blitProperties.srcSize = copySize;
            blitProperties.dstSize = copySize;
            blitProperties.queueSwitchPointsRequired = !highPriority;
            dispatchRegionCopy(blitProperties, stream, rootDeviceEnvironment);
            usedSpace[highPriority] = stream.getUsed();
        }
        EXPECT_EQ(sizeof(MI_SEMAPHORE_WAIT), usedSpace[false] - usedSpace[true]);
    }
}
