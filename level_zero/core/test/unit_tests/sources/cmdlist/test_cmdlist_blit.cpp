/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/direct_submission/dispatchers/render_dispatcher.h"
#include "shared/source/helpers/blit_commands_helper.h"
#include "shared/source/helpers/blit_properties.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/pause_on_gpu_properties.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/helpers/raii_gfx_core_helper.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_allocations_list.h"
#include "shared/test/common/mocks/mock_direct_submission_hw.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/api/internal/l0_event.h"
#include "level_zero/core/source/builtin/builtin_functions_lib.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_hw.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/image/image_hw.h"
#include "level_zero/core/test/unit_tests/fixtures/cmdlist_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/cmdlist_fixture.inl"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/in_order_cmd_list_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"
#include "level_zero/core/test/unit_tests/sources/helper/ze_object_utils.h"
#include "level_zero/driver_experimental/zex_event.h"

#include "test_traits_common.h"

#include <algorithm>
#include <array>
#include <list>
#include <optional>
#include <vector>

namespace L0 {
namespace ult {

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListForMemFill : public WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>> {
  public:
    using BaseClass = WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>>;

    MockCommandListForMemFill() : BaseClass() {}

    using BaseClass::getAllocationOffsetForAppendBlitFill;

    AlignedAllocationData resolveAlignedAllocation(L0::Device *device, const void *buffer, uint64_t bufferSize, const L0::MemAllocInfo *bufferAllocInfo, const L0::ResolveAlignedAllocationFlags &flags) override {
        auto allocationData = BaseClass::resolveAlignedAllocation(device, buffer, bufferSize, bufferAllocInfo, flags);
        if ((allocationData.alloc) || (flags.sharedSystemEnabled)) {
            resolveAlignedAllocationCalledTimes++;
            if ((allocationData.alloc == nullptr) && (flags.sharedSystemEnabled)) {
                sharedSystemUsmSeen++;
                if (allocationData.offset) {
                    sharedSystemUsmNonZeroOffset++;
                }
            }
            return allocationData;
        }
        return {nullptr, 0, 0, nullptr, true};
    }

    size_t getRegionOffsetForAppendMemoryCopyBlitRegion(AlignedAllocationData *allocationData) override {
        size_t offset = BaseClass::getRegionOffsetForAppendMemoryCopyBlitRegion(allocationData);
        getRegionOffsetForAppendMemoryCopyBlitRegionCalledTimes++;
        if ((allocationData->alloc == nullptr) && (offset)) {
            sharedSystemUsmNonZeroBlitRegionOffset++;
        }
        return offset;
    }

    ze_result_t appendMemoryCopyBlit(uintptr_t dstPtr,
                                     NEO::GraphicsAllocation *dstPtrAlloc,
                                     uint64_t dstOffset, uintptr_t srcPtr,
                                     NEO::GraphicsAllocation *srcPtrAlloc,
                                     uint64_t srcOffset,
                                     uint64_t size, L0::Event *signalEvent, CmdListMemoryCopyParams &memoryCopyParams) override {
        appendMemoryCopyBlitCalledTimes++;
        return ZE_RESULT_SUCCESS;
    }
    uint32_t appendMemoryCopyBlitCalledTimes = 0;
    uint32_t resolveAlignedAllocationCalledTimes = 0;
    uint32_t sharedSystemUsmSeen = 0;
    uint32_t sharedSystemUsmNonZeroOffset = 0;
    uint32_t getRegionOffsetForAppendMemoryCopyBlitRegionCalledTimes = 0;
    uint32_t sharedSystemUsmNonZeroBlitRegionOffset = 0;
};
class MockDriverHandle : public L0::DriverHandle {
  public:
    bool findAllocationDataForRange(const void *buffer,
                                    size_t size,
                                    NEO::SvmAllocationData *&allocData) override {
        mockAllocation.reset(new NEO::MockGraphicsAllocation(rootDeviceIndex, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                             reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                             MemoryPool::system4KBPages, MemoryManager::maxOsContextCount));
        data.gpuAllocations.addAllocation(mockAllocation.get());
        allocData = &data;
        return true;
    }
    const uint32_t rootDeviceIndex = 0u;
    std::unique_ptr<NEO::GraphicsAllocation> mockAllocation;
    NEO::SvmAllocationData data{rootDeviceIndex};
};

using AppendMemoryCopyTests = Test<AppendMemoryCopyFixture>;

struct PauseOnBlitCopyTests : CopyOffloadInOrderFixture {
    enum class Phase { startWrite,
                       startWait,
                       blit,
                       endWrite,
                       endWait };

    template <typename FamilyType>
    void verifyPauseCommands(NEO::LinearStream &stream, size_t offset, uint64_t pauseAddress, bool isBcs, bool before, bool after, bool expectBlit) {
        using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
        using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
        using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
        using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;
        using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;

        GenCmdList commands;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(commands, ptrOffset(stream.getCpuBase(), offset), stream.getUsed() - offset));
        const auto fill = this->findBltFillCmd<FamilyType>(commands.begin(), commands.end());
        std::vector<Phase> phases;
        for (auto it = commands.begin(); it != commands.end(); ++it) {
            if (genCmdCast<XY_COPY_BLT *>(*it) || genCmdCast<XY_BLOCK_COPY_BLT *>(*it) || it == fill) {
                if (phases.empty() || phases.back() != Phase::blit) {
                    phases.push_back(Phase::blit);
                }
            }

            std::optional<uint64_t> trigger;
            if (auto flush = genCmdCast<MI_FLUSH_DW *>(*it); flush && flush->getDestinationAddress() == pauseAddress) {
                EXPECT_TRUE(isBcs);
                EXPECT_EQ(MI_FLUSH_DW::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA_QWORD, flush->getPostSyncOperation());
                trigger = flush->getImmediateData();
            }
            if (auto pipeControl = genCmdCast<PIPE_CONTROL *>(*it); pipeControl && UnitTestHelper<FamilyType>::getPipeControlPostSyncAddress(*pipeControl) == pauseAddress) {
                EXPECT_FALSE(isBcs);
                EXPECT_TRUE(pipeControl->getCommandStreamerStallEnable());
                EXPECT_EQ(PIPE_CONTROL::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA, pipeControl->getPostSyncOperation());
                trigger = pipeControl->getImmediateData();
            }
            if (trigger.has_value()) {
                if (trigger.value() == static_cast<uint32_t>(DebugPauseState::waitingForUserStartConfirmation)) {
                    phases.push_back(Phase::startWrite);
                } else {
                    EXPECT_EQ(static_cast<uint32_t>(DebugPauseState::waitingForUserEndConfirmation), trigger.value());
                    phases.push_back(Phase::endWrite);
                }
            }

            auto semaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(*it);
            if (semaphore && UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphore) == pauseAddress) {
                EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION_SAD_EQUAL_SDD, semaphore->getCompareOperation());
                EXPECT_TRUE(NEO::UnitTestHelper<FamilyType>::isSemaphoreWaitPollingMode(semaphore));
                if (UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore) == static_cast<uint32_t>(DebugPauseState::hasUserStartConfirmation)) {
                    phases.push_back(Phase::startWait);
                } else {
                    EXPECT_EQ(static_cast<uint32_t>(DebugPauseState::hasUserEndConfirmation), UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore));
                    phases.push_back(Phase::endWait);
                }
            }
        }
        std::vector<Phase> expected;
        if (before) {
            expected.insert(expected.end(), {Phase::startWrite, Phase::startWait});
        }
        if (expectBlit) {
            expected.push_back(Phase::blit);
        }
        if (after) {
            expected.insert(expected.end(), {Phase::endWrite, Phase::endWait});
        }
        EXPECT_EQ(expected, phases);
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    auto createCopyList() {
        debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::disabled);
        auto cmdList = this->createCopyOnlyImmCmdList<gfxCoreFamily>();
        static_cast<Mock<CommandQueue> *>(cmdList->cmdQImmediate)->isCopyOnlyCommandQueue = true;
        return cmdList;
    }
};

HWTEST2_F(PauseOnBlitCopyTests, givenImmediateCopyOffloadWhenPauseOnBlitCopyIsEnabledThenPauseSemaphoresSurroundCopy, IsAtLeastXeHpcCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    auto cmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnBlitCopy.set(-2);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();
    const auto pauseAddress = cmdList->getCsr(true)->getDebugPauseStateGPUAddress();

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_TRUE(copyParams.copyOffloadAllowed);
    EXPECT_NE(cmdList->getCsr(false), cmdList->getCsr(true));
    verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, true, true, true);
}

HWTEST2_F(PauseOnBlitCopyTests, givenCopyOnlyImmediateListWhenSelectingPauseModesThenEachCopyHasOnlyRequestedPauses, IsAtLeastXeHpcCore) {
    auto cmdList = createCopyList<FamilyType::gfxCoreFamily>();
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto pauseAddress = cmdList->getCsr(false)->getDebugPauseStateGPUAddress();

    for (const auto flag : {-1, -2}) {
        debugManager.flags.PauseOnBlitCopy.set(flag);
        for (const auto mode : {PauseOnGpuProperties::BeforeAndAfterWorkload, PauseOnGpuProperties::BeforeWorkload, PauseOnGpuProperties::AfterWorkload}) {
            debugManager.flags.PauseOnGpuMode.set(mode);
            const auto offset = stream->getUsed();

            ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

            verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, flag == -2 && mode != PauseOnGpuProperties::AfterWorkload,
                                            flag == -2 && mode != PauseOnGpuProperties::BeforeWorkload, true);
        }
    }
}

HWTEST2_F(PauseOnBlitCopyTests, givenNumberedPauseWithEitherOrBothFlagsWhenCopyCallsAreSubmittedThenOnlySelectedCallPausesAndSharedCounterAdvancesOnce, IsAtLeastXeHpcCore) {
    auto cmdList = createCopyList<FamilyType::gfxCoreFamily>();
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto pauseAddress = cmdList->getCsr(false)->getDebugPauseStateGPUAddress();

    for (const auto enqueueFlag : {-1, 1}) {
        debugManager.flags.PauseOnEnqueue.set(enqueueFlag);
        for (const auto blitFlag : {0, 1, 3}) {
            debugManager.flags.PauseOnBlitCopy.set(blitFlag);
            device->getNEODevice()->debugExecutionCounter.store(0);
            for (uint32_t call = 0; call < 3; call++) {
                const auto offset = stream->getUsed();
                ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
                const bool selected = call == static_cast<uint32_t>(blitFlag);
                verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, selected, selected, true);
                EXPECT_EQ(call + 1, device->getNEODevice()->debugExecutionCounter.load());
            }
        }
    }
}

HWTEST2_F(PauseOnBlitCopyTests, givenSingleStreamCopyOffloadWhenPauseOnBlitCopyIsEnabledThenNoPauseIsEmitted, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    auto cmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    cmdList->useAdditionalBlitProperties = true;
    debugManager.flags.PauseOnBlitCopy.set(-2);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();
    const auto pauseAddress = cmdList->getCsr(false)->getDebugPauseStateGPUAddress();

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_TRUE(copyParams.copyOffloadAllowed);
    EXPECT_EQ(cmdList->getCsr(false), cmdList->getCsr(true));
    verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, false, false, false, true);
    EXPECT_TRUE(cmdList->getCommandsToPatch().empty());
}

HWTEST2_F(PauseOnBlitCopyTests, givenPauseOnBlitCopyWhenCopyUsesBuiltinKernelThenNoBlitPauseIsEmitted, IsAtLeastXeHpcCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::disabled);
    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnBlitCopy.set(-2);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_FALSE(copyParams.copyOffloadAllowed);
    verifyPauseCommands<FamilyType>(*stream, offset, cmdList->getCsr(false)->getDebugPauseStateGPUAddress(), false, false, false, false);
    GenCmdList commands;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(commands, ptrOffset(stream->getCpuBase(), offset), stream->getUsed() - offset));
    EXPECT_NE(commands.end(), UnitTestHelper<FamilyType>::findWalkerTypeCmd(commands.begin(), commands.end()));
}

HWTEST2_F(PauseOnBlitCopyTests, givenPauseOnBlitCopyWhenRecordingRegularCopyListThenPauseSpaceIsReservedAsNoopUntilExecution, IsAtLeastXeHpcCore) {
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    debugManager.flags.PauseOnBlitCopy.set(-2);
    ASSERT_EQ(nullptr, cmdList->cmdQImmediate);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();
    const auto singleSize = BlitCommandsHelper<FamilyType>::getSizeForSingleDebugPause(device->getNEODevice()->getRootDeviceEnvironment());

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    const auto patches = cmdList->getCommandsToPatch();
    ASSERT_EQ(2u, patches.size());
    EXPECT_TRUE(std::get<PatchDebugPause>(patches[0]).beforeWorkload);
    EXPECT_FALSE(std::get<PatchDebugPause>(patches[1]).beforeWorkload);
    EXPECT_TRUE(std::get<PatchDebugPause>(patches[0]).isBlit);
    EXPECT_TRUE(std::get<PatchDebugPause>(patches[1]).isBlit);
    for (const auto &patch : patches) {
        const auto begin = static_cast<const uint8_t *>(std::get<PatchDebugPause>(patch).pCommand);
        EXPECT_TRUE(std::all_of(begin, begin + singleSize, [](uint8_t value) { return value == 0; }));
    }
    verifyPauseCommands<FamilyType>(*stream, offset, device->getNEODevice()->getDefaultEngine().commandStreamReceiver->getDebugPauseStateGPUAddress(), true, false, false, true);

    cmdList->clearCommandsToPatch();
    EXPECT_TRUE(cmdList->getCommandsToPatch().empty());
}

HWTEST2_F(PauseOnBlitCopyTests, givenPauseOnBlitCopyWhenRegularCopyListIsExecutedThenPausesUseExecutingQueueCsrAddress, IsAtLeastXeHpcCore) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->initialize(true, false, false));
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    debugManager.flags.PauseOnBlitCopy.set(-2);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->close());

    auto cmdListHandle = cmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->executeCommandLists(1u, &cmdListHandle, nullptr, internalOptions));

    verifyPauseCommands<FamilyType>(*stream, offset, queue->getCsr()->getDebugPauseStateGPUAddress(), true, true, true, true);
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());
}

HWTEST2_F(PauseOnBlitCopyTests, givenRegularCopyListRecordedBeforeSelectedSubmissionWhenExecutedRepeatedlyThenOnlySelectedExecutionPauses, IsAtLeastXeHpcCore) {
    debugManager.flags.DispatchCmdlistCmdBufferPrimary.set(1);
    ze_command_queue_desc_t queueDesc = {};
    auto queue = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->initialize(true, false, false));
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    debugManager.flags.PauseOnBlitCopy.set(1);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();
    const auto pauseAddress = queue->getCsr()->getDebugPauseStateGPUAddress();

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->close());
    EXPECT_EQ(2u, cmdList->getCommandsToPatch().size());

    auto cmdListHandle = cmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    for (uint32_t execution = 0; execution < 3; execution++) {
        const auto queueOffset = queue->commandStream.getUsed();
        ASSERT_EQ(ZE_RESULT_SUCCESS, queue->executeCommandLists(1u, &cmdListHandle, nullptr, internalOptions));
        verifyPauseCommands<FamilyType>(queue->commandStream, queueOffset, pauseAddress, true, execution == 1, execution == 1, false);
        verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, false, false, true);
        EXPECT_EQ(execution + 1, device->getNEODevice()->debugExecutionCounter.load());
    }
}

HWTEST2_F(PauseOnBlitCopyTests, givenNumberedBlitPauseWhenSubmissionContainsMultipleCopiesThenOnlyOnePausePairSurroundsWholeSubmission, IsAtLeastXeHpcCore) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->initialize(true, false, false));
    auto firstCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    auto secondCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    debugManager.flags.PauseOnBlitCopy.set(0);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto firstStream = firstCmdList->getCmdContainer().getCommandStream();
    auto secondStream = secondCmdList->getCmdContainer().getCommandStream();
    const auto firstOffset = firstStream->getUsed();
    const auto secondOffset = secondStream->getUsed();
    const auto pauseAddress = queue->getCsr()->getDebugPauseStateGPUAddress();

    ASSERT_EQ(ZE_RESULT_SUCCESS, firstCmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, firstCmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, firstCmdList->close());
    ASSERT_EQ(ZE_RESULT_SUCCESS, secondCmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, secondCmdList->close());

    ze_command_list_handle_t cmdListHandles[] = {firstCmdList->toHandle(), secondCmdList->toHandle()};
    CommandListExecutionInternalOptions internalOptions = {};
    const auto queueOffset = queue->commandStream.getUsed();
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->executeCommandLists(2u, cmdListHandles, nullptr, internalOptions));

    verifyPauseCommands<FamilyType>(queue->commandStream, queueOffset, pauseAddress, true, true, true, false);
    verifyPauseCommands<FamilyType>(*firstStream, firstOffset, pauseAddress, true, false, false, true);
    verifyPauseCommands<FamilyType>(*secondStream, secondOffset, pauseAddress, true, false, false, true);
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());
}

HWTEST2_F(PauseOnBlitCopyTests, givenNumberedBlitPauseWhenSameRegularListIsSubmittedTwiceThenOnlyOnePausePairIsProgrammed, IsAtLeastXeHpcCore) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->initialize(true, false, false));
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    debugManager.flags.PauseOnBlitCopy.set(0);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();
    const auto pauseAddress = queue->getCsr()->getDebugPauseStateGPUAddress();

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->close());

    ze_command_list_handle_t cmdListHandles[] = {cmdList->toHandle(), cmdList->toHandle()};
    CommandListExecutionInternalOptions internalOptions = {};
    const auto queueOffset = queue->commandStream.getUsed();
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->executeCommandLists(2u, cmdListHandles, nullptr, internalOptions));

    verifyPauseCommands<FamilyType>(queue->commandStream, queueOffset, pauseAddress, true, true, true, false);
    verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, false, false, true);
}

HWTEST2_F(PauseOnBlitCopyTests, givenRegularCopySubmissionFailureWhenPauseOnBlitCopyIsEnabledThenCounterDoesNotAdvance, IsAtLeastXeHpcCore) {
    ze_command_queue_desc_t queueDesc = {};
    auto queue = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->initialize(true, false, false));
    auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(queue->getCsr());
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    debugManager.flags.PauseOnBlitCopy.set(-2);
    device->getNEODevice()->debugExecutionCounter.store(0);

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->close());

    auto cmdListHandle = cmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    csr->flushReturnValue = SubmissionStatus::outOfMemory;
    EXPECT_NE(ZE_RESULT_SUCCESS, queue->executeCommandLists(1u, &cmdListHandle, nullptr, internalOptions));
    EXPECT_EQ(0u, device->getNEODevice()->debugExecutionCounter.load());
    csr->flushReturnValue.reset();

    EXPECT_EQ(ZE_RESULT_SUCCESS, queue->executeCommandLists(1u, &cmdListHandle, nullptr, internalOptions));
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());
}

HWTEST2_F(PauseOnBlitCopyTests, givenAppendCommandListsOnImmediateCopyListWhenNumberedBlitPauseIsSetThenEachAppendIsCountedOnceAndSelectsItsExecution, IsAtLeastXeHpcCore) {
    auto immCmdList = createCopyList<FamilyType::gfxCoreFamily>();
    ze_command_queue_desc_t queueDesc = {};
    auto queue = new MockCommandQueueHw<FamilyType::gfxCoreFamily>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &queueDesc);
    immCmdList->cmdQImmediate = queue;
    ASSERT_EQ(ZE_RESULT_SUCCESS, queue->initialize(true, false, true));

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    debugManager.flags.PauseOnBlitCopy.set(1);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto stream = regularCmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();

    ASSERT_EQ(ZE_RESULT_SUCCESS, regularCmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, regularCmdList->close());

    auto immStream = immCmdList->getCmdContainer().getCommandStream();
    const auto pauseAddress = queue->getCsr()->getDebugPauseStateGPUAddress();
    auto cmdListHandle = regularCmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    for (uint32_t call = 0; call < 3; call++) {
        const auto immOffset = immStream->getUsed();
        ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendCommandLists(1u, &cmdListHandle, nullptr, 0u, nullptr, internalOptions));
        EXPECT_EQ(call + 1, device->getNEODevice()->debugExecutionCounter.load());
        verifyPauseCommands<FamilyType>(*immStream, immOffset, pauseAddress, true, call == 1, call == 1, false);
        verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, false, false, true);
    }
}

HWTEST2_F(PauseOnBlitCopyTests, givenNumberedPauseOnEnqueueWhenImmediateSubmissionRecordsSeveralKernelsThenOnlyFirstStartAndLastEndPausesAreProgrammed, IsAtLeastXeHpcCore) {
    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnEnqueue.set(0);
    const auto pauseSize = EncodeDebugPause<FamilyType>::getSize(device->getNEODevice()->getRootDeviceEnvironment(), false);
    std::vector<std::vector<uint8_t>> slots(4, std::vector<uint8_t>(pauseSize, 0));
    auto isNoop = [](const std::vector<uint8_t> &slot) { return std::all_of(slot.begin(), slot.end(), [](uint8_t value) { return value == 0; }); };

    cmdList->programPauseOnEnqueueCommands(slots[0].data(), slots[1].data());
    cmdList->programPauseOnEnqueueCommands(slots[2].data(), slots[3].data());

    EXPECT_FALSE(isNoop(slots[0]));
    EXPECT_TRUE(isNoop(slots[1]));
    EXPECT_TRUE(isNoop(slots[2]));
    EXPECT_FALSE(isNoop(slots[3]));
    EXPECT_TRUE(cmdList->getCommandsToPatch().empty());
}

HWTEST2_F(PauseOnBlitCopyTests, givenNumberedPauseOnEnqueueWhenImmediateCopySplitsIntoSeveralKernelsThenOnePausePairSurroundsTheFlush, IsAtLeastXeHpcCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::disabled);
    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnEnqueue.set(0);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();

    alignas(MemoryConstants::cacheLineSize) uint8_t srcData[4 * MemoryConstants::cacheLineSize] = {};
    alignas(MemoryConstants::cacheLineSize) uint8_t dstData[4 * MemoryConstants::cacheLineSize] = {};
    constexpr size_t unalignedOffset = 4;
    constexpr size_t copySize = (MemoryConstants::cacheLineSize - unalignedOffset) + MemoryConstants::cacheLineSize + 8;

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(dstData + unalignedOffset, srcData + unalignedOffset, copySize, nullptr, 0, nullptr, copyParams));

    GenCmdList commands;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(commands, ptrOffset(stream->getCpuBase(), offset), stream->getUsed() - offset));
    ASSERT_GT(UnitTestHelper<FamilyType>::findAllWalkerTypeCmds(commands.begin(), commands.end()).size(), 1u);
    verifyPauseCommands<FamilyType>(*stream, offset, cmdList->getCsr(false)->getDebugPauseStateGPUAddress(), false, true, true, false);
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());
}

HWTEST2_F(PauseOnBlitCopyTests, givenPauseOnEnqueueOnEachEnqueueWhenImmediateSubmissionRecordsSeveralKernelsThenAllPausesAreProgrammed, IsAtLeastXeHpcCore) {
    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnEnqueue.set(-2);
    const auto pauseSize = EncodeDebugPause<FamilyType>::getSize(device->getNEODevice()->getRootDeviceEnvironment(), false);
    std::vector<std::vector<uint8_t>> slots(4, std::vector<uint8_t>(pauseSize, 0));
    auto isNoop = [](const std::vector<uint8_t> &slot) { return std::all_of(slot.begin(), slot.end(), [](uint8_t value) { return value == 0; }); };

    cmdList->programPauseOnEnqueueCommands(slots[0].data(), slots[1].data());
    cmdList->programPauseOnEnqueueCommands(slots[2].data(), slots[3].data());

    for (const auto &slot : slots) {
        EXPECT_FALSE(isNoop(slot));
    }
    EXPECT_FALSE(cmdList->pendingSubmissionPauses.beforeWorkloadProgrammed);
    EXPECT_EQ(nullptr, cmdList->pendingSubmissionPauses.afterWorkloadCommand);
}

HWTEST2_F(PauseOnBlitCopyTests, givenPauseOnEnqueueOnEachEnqueueWhenOnlyOnePauseSlotIsReservedThenOnlyThatPauseIsProgrammed, IsAtLeastXeHpcCore) {
    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnEnqueue.set(-2);
    const auto pauseSize = EncodeDebugPause<FamilyType>::getSize(device->getNEODevice()->getRootDeviceEnvironment(), false);
    std::vector<uint8_t> beforeSlot(pauseSize, 0);
    std::vector<uint8_t> afterSlot(pauseSize, 0);
    auto isNoop = [](const std::vector<uint8_t> &slot) { return std::all_of(slot.begin(), slot.end(), [](uint8_t value) { return value == 0; }); };

    cmdList->programPauseOnEnqueueCommands(beforeSlot.data(), nullptr);
    EXPECT_FALSE(isNoop(beforeSlot));
    EXPECT_TRUE(isNoop(afterSlot));

    cmdList->programPauseOnEnqueueCommands(nullptr, afterSlot.data());
    EXPECT_FALSE(isNoop(afterSlot));
}

HWTEST2_F(PauseOnBlitCopyTests, givenPendingSubmissionPausesWhenImmediateListFlushesThenNextSubmissionStartsNewPausePair, IsAtLeastXeHpcCore) {
    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnEnqueue.set(0);
    const auto pauseSize = EncodeDebugPause<FamilyType>::getSize(device->getNEODevice()->getRootDeviceEnvironment(), false);
    std::vector<uint8_t> beforeSlot(pauseSize, 0);
    std::vector<uint8_t> afterSlot(pauseSize, 0);
    cmdList->programPauseOnEnqueueCommands(beforeSlot.data(), afterSlot.data());
    EXPECT_TRUE(cmdList->pendingSubmissionPauses.beforeWorkloadProgrammed);
    EXPECT_EQ(afterSlot.data(), cmdList->pendingSubmissionPauses.afterWorkloadCommand);

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));

    EXPECT_FALSE(cmdList->pendingSubmissionPauses.beforeWorkloadProgrammed);
    EXPECT_EQ(nullptr, cmdList->pendingSubmissionPauses.afterWorkloadCommand);
}

HWTEST2_F(PauseOnBlitCopyTests, givenPauseOnBlitCopyWhenAppendingRegionAndFillThenEachOperationHasOnePausePair, IsAtLeastXeHpcCore) {
    auto cmdList = createCopyList<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnBlitCopy.set(-2);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto pauseAddress = cmdList->getCsr(false)->getDebugPauseStateGPUAddress();
    const ze_copy_region_t region = {0, 0, 0, sizeof(copyData1), 1, 1};
    const uint8_t pattern = 7;
    auto allocation = allocDeviceMem(MemoryConstants::pageSize);
    ASSERT_NE(nullptr, allocation);

    auto offset = stream->getUsed();
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopyRegion(&copyData1, &region, sizeof(copyData1), sizeof(copyData1), &copyData2, &region,
                                                                 sizeof(copyData2), sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, true, true, true);

    offset = stream->getUsed();
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryFill(allocation, &pattern, sizeof(pattern), MemoryConstants::pageSize, nullptr, 0, nullptr, copyParams));
    verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, true, true, true);
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
}

HWTEST2_F(PauseOnBlitCopyTests, givenPauseOnBlitCopyWhenAppendingImageCopyThenPausePairSurroundsImageBlit, ImageSupport) {
    auto cmdList = createCopyList<FamilyType::gfxCoreFamily>();
    cmdList->inOrderExecInfo.reset();
    ze_image_desc_t imageDesc = {};
    imageDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    imageDesc.type = ZE_IMAGE_TYPE_3D;
    imageDesc.width = 8;
    imageDesc.height = 4;
    imageDesc.depth = 2;
    auto src = std::make_unique<WhiteBox<ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto dst = std::make_unique<WhiteBox<ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, src->initialize(device, &imageDesc));
    ASSERT_EQ(ZE_RESULT_SUCCESS, dst->initialize(device, &imageDesc));
    debugManager.flags.PauseOnBlitCopy.set(-2);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto offset = stream->getUsed();

    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendImageCopyRegion(dst->toHandle(), src->toHandle(), nullptr, nullptr, nullptr, 0, nullptr, copyParams));

    verifyPauseCommands<FamilyType>(*stream, offset, cmdList->getCsr(false)->getDebugPauseStateGPUAddress(), true, true, true, true);
}

HWTEST2_F(PauseOnBlitCopyTests, givenNumberedBlitPauseWhenBarrierPrecedesCopyThenSelectionUsesSubmissionIndex, IsAtLeastXeHpcCore) {
    auto cmdList = createCopyList<FamilyType::gfxCoreFamily>();
    cmdList->inOrderExecInfo.reset();
    debugManager.flags.PauseOnBlitCopy.set(1);
    device->getNEODevice()->debugExecutionCounter.store(0);
    CmdListWaitEventParameters waitParams{};
    CmdListSignalEventParameters signalParams{};
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendBarrier(nullptr, 0, nullptr, waitParams, signalParams));
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto pauseAddress = cmdList->getCsr(false)->getDebugPauseStateGPUAddress();

    for (uint32_t call = 1; call < 3; call++) {
        const auto offset = stream->getUsed();
        ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
        verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, call == 1, call == 1, true);
        EXPECT_EQ(call + 1, device->getNEODevice()->debugExecutionCounter.load());
    }
}

HWTEST2_F(PauseOnBlitCopyTests, givenCommandBufferWithOnlyNormalSpaceRemainingWhenBlitPauseIsEnabledThenReserveAnotherBuffer, IsAtLeastXeHpcCore) {
    auto cmdList = createCopyList<FamilyType::gfxCoreFamily>();
    cmdList->checkAvailableSpace(0, false, commonImmediateCommandSize, false);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    auto allocation = stream->getGraphicsAllocation();
    ASSERT_GE(stream->getAvailableSpace(), commonImmediateCommandSize);
    stream->getSpace(stream->getAvailableSpace() - commonImmediateCommandSize);
    debugManager.flags.PauseOnBlitCopy.set(-2);

    cmdList->checkAvailableSpace(0, false, commonImmediateCommandSize, false);

    EXPECT_NE(allocation, cmdList->getCmdContainer().getCommandStream()->getGraphicsAllocation());
    EXPECT_GT(cmdList->getCmdContainer().getCommandStream()->getAvailableSpace(), commonImmediateCommandSize);
}

HWTEST2_F(PauseOnBlitCopyTests, givenSingleStreamOffloadWithOnlyNormalSpaceRemainingWhenBlitPauseIsEnabledThenKeepCommandBuffer, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);
    auto cmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    cmdList->useAdditionalBlitProperties = true;
    cmdList->checkAvailableSpace(0, false, commonImmediateCommandSize, false);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    auto allocation = stream->getGraphicsAllocation();
    ASSERT_GE(stream->getAvailableSpace(), commonImmediateCommandSize);
    stream->getSpace(stream->getAvailableSpace() - commonImmediateCommandSize);
    debugManager.flags.PauseOnBlitCopy.set(-2);

    cmdList->checkAvailableSpace(0, false, commonImmediateCommandSize, false);

    EXPECT_EQ(allocation, cmdList->getCmdContainer().getCommandStream()->getGraphicsAllocation());
    EXPECT_EQ(commonImmediateCommandSize, cmdList->getCmdContainer().getCommandStream()->getAvailableSpace());
}

HWTEST2_F(PauseOnBlitCopyTests, givenComputeAndDualStreamSubmissionsWhenBothPauseFlagsAreEnabledThenSharedCounterSelectsAndPauseAddressesStayIndependent, IsAtLeastXeHpcCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    auto cmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    debugManager.flags.PauseOnEnqueue.set(0);
    debugManager.flags.PauseOnBlitCopy.set(-2);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto computePauseAddress = cmdList->getCsr(false)->getDebugPauseStateGPUAddress();
    const auto bcsPauseAddress = cmdList->getCsr(true)->getDebugPauseStateGPUAddress();
    ASSERT_NE(computePauseAddress, bcsPauseAddress);

    auto findStartPause = [&](size_t offset, uint64_t address) -> MI_SEMAPHORE_WAIT * {
        GenCmdList commands;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(commands, ptrOffset(stream->getCpuBase(), offset), stream->getUsed() - offset));
        for (auto command : commands) {
            auto semaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(command);
            if (semaphore && UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphore) == address &&
                UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore) == static_cast<uint32_t>(DebugPauseState::hasUserStartConfirmation)) {
                return semaphore;
            }
        }
        return nullptr;
    };

    auto offset = stream->getUsed();
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    auto computePause = findStartPause(offset, computePauseAddress);
    ASSERT_NE(nullptr, computePause);
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());

    offset = stream->getUsed();
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    verifyPauseCommands<FamilyType>(*stream, offset, bcsPauseAddress, true, true, true, true);
    auto bcsPause = findStartPause(offset, bcsPauseAddress);
    ASSERT_NE(nullptr, bcsPause);
    EXPECT_EQ(computePauseAddress, UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(computePause));
    const auto counterAfterCopy = device->getNEODevice()->debugExecutionCounter.load();
    EXPECT_GT(counterAfterCopy, 1u);

    offset = stream->getUsed();
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    EXPECT_EQ(nullptr, findStartPause(offset, computePauseAddress));
    EXPECT_EQ(bcsPauseAddress, UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(bcsPause));
    EXPECT_EQ(computePauseAddress, UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(computePause));
    EXPECT_GT(device->getNEODevice()->debugExecutionCounter.load(), counterAfterCopy);
}

HWTEST2_F(PauseOnBlitCopyTests, givenBlitPausesOnImmediateListThenPausesAreEmittedInlineAndCounterAdvancesOnlyOnSuccess, IsAtLeastXeHpcCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    auto cmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(cmdList->getCsr(true));
    debugManager.flags.PauseOnBlitCopy.set(-2);
    device->getNEODevice()->debugExecutionCounter.store(0);
    auto stream = cmdList->getCmdContainer().getCommandStream();
    const auto pauseAddress = cmdList->getCsr(true)->getDebugPauseStateGPUAddress();

    auto offset = stream->getUsed();
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, true, true, true);
    EXPECT_TRUE(cmdList->getCommandsToPatch().empty());
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());

    offset = stream->getUsed();
    csr->flushReturnValue = SubmissionStatus::outOfMemory;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, cmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    verifyPauseCommands<FamilyType>(*stream, offset, pauseAddress, true, true, true, true);
    EXPECT_TRUE(cmdList->getCommandsToPatch().empty());
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());
    csr->flushReturnValue.reset();

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->reset());
    EXPECT_TRUE(cmdList->getCommandsToPatch().empty());
    EXPECT_EQ(1u, device->getNEODevice()->debugExecutionCounter.load());
}

struct ImmediateCopyRegionSpaceTests : CopyOffloadInOrderFixture {
    static constexpr uint32_t rowSize = 64;
    static constexpr uint32_t rowCount = 256;

    // Appends a region copy with only a little space left in the command buffer. Returns true if a new command buffer was used.
    template <typename FamilyType>
    bool appendRegionWithLittleSpaceLeft(uint32_t srcPitch, uint32_t dstPitch, size_t &blitCount) {
        using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;
        constexpr size_t spaceLeft = 2 * commonImmediateCommandSize;

        debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::disabled);
        auto cmdList = this->createCopyOnlyImmCmdList<FamilyType::gfxCoreFamily>();
        static_cast<Mock<CommandQueue> *>(cmdList->cmdQImmediate)->isCopyOnlyCommandQueue = true;
        auto src = allocHostMem(static_cast<size_t>(srcPitch) * rowCount);
        auto dst = allocHostMem(static_cast<size_t>(dstPitch) * rowCount);

        cmdList->checkAvailableSpace(0, false, commonImmediateCommandSize, false);
        auto stream = cmdList->getCmdContainer().getCommandStream();
        auto allocation = stream->getGraphicsAllocation();
        EXPECT_GT(stream->getAvailableSpace(), spaceLeft);
        stream->getSpace(stream->getAvailableSpace() - spaceLeft);
        const auto usedBefore = stream->getUsed();

        const ze_copy_region_t region = {0, 0, 0, rowSize, rowCount, 1};
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopyRegion(dst, &region, dstPitch, 0, src, &region, srcPitch, 0, nullptr, 0, nullptr, copyParams));

        stream = cmdList->getCmdContainer().getCommandStream();
        const bool newCommandBuffer = stream->getGraphicsAllocation() != allocation;
        const auto offset = newCommandBuffer ? 0u : usedBefore;
        GenCmdList commands;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(commands, ptrOffset(stream->getCpuBase(), offset), stream->getUsed() - offset));
        blitCount = findAll<XY_COPY_BLT *>(commands.begin(), commands.end()).size();

        context->freeMem(src);
        context->freeMem(dst);
        return newCommandBuffer;
    }
};

HWTEST2_F(ImmediateCopyRegionSpaceTests, givenPitchAboveBlitterLimitWhenAppendingRegionCopyThenSpaceForBlitPerRowIsReserved, IsAtLeastXeHpcCore) {
    constexpr uint32_t pitchAboveLimit = static_cast<uint32_t>(BlitterConstants::maxBlitPitch) + 1;
    size_t blitCount = 0;

    EXPECT_TRUE(appendRegionWithLittleSpaceLeft<FamilyType>(pitchAboveLimit, rowSize, blitCount));
    EXPECT_EQ(rowCount, blitCount);

    EXPECT_TRUE(appendRegionWithLittleSpaceLeft<FamilyType>(rowSize, pitchAboveLimit, blitCount));
    EXPECT_EQ(rowCount, blitCount);
}

HWTEST2_F(ImmediateCopyRegionSpaceTests, givenPitchWithinBlitterLimitWhenAppendingRegionCopyThenCommandBufferIsKept, IsAtLeastXeHpcCore) {
    size_t blitCount = 0;

    EXPECT_FALSE(appendRegionWithLittleSpaceLeft<FamilyType>(2 * rowSize, rowSize, blitCount));
    EXPECT_EQ(1u, blitCount);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenAppendBlitFillCalledWithLargePatternSizeThenInvalidSizeReturned) {
    MockCommandListForMemFill<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t pattern32bytes[4] = {1, 2, 3, 4};
    void *ptr = reinterpret_cast<void *>(0x1234);
    auto ret = cmdList.appendMemoryFill(ptr, reinterpret_cast<void *>(&pattern32bytes), sizeof(pattern32bytes), 0x1000, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, ret);
}

HWTEST2_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenAppendBlitFillCalledWithLargePatternSizeThenInvalidSizeReturned, IsWithinXeHpcCoreAndXe3pCore) {
    MockCommandListForMemFill<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    uint8_t pattern2bytes[2] = {1, 2};
    void *ptr = reinterpret_cast<void *>(0x1234);
    auto ret = cmdList.appendMemoryFill(ptr, reinterpret_cast<void *>(&pattern2bytes), sizeof(pattern2bytes), 0x1000, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, ret);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenAppendBlitFillToNotDeviceMemThenInvalidArgumentReturned) {
    MockCommandListForMemFill<FamilyType::gfxCoreFamily> cmdList;
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(0);
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    uint8_t pattern = 1;
    void *ptr = reinterpret_cast<void *>(0x1234);
    auto ret = cmdList.appendMemoryFill(ptr, reinterpret_cast<void *>(&pattern), sizeof(pattern), 0x1000, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ret, ZE_RESULT_ERROR_INVALID_ARGUMENT);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenAppendBlitFillToExternalHostPointerThenSuccessReturned) {
    MockCommandListForMemFill<FamilyType::gfxCoreFamily> cmdList;
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(0);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};
    sharedSystemMemCapabilities = 0xf;

    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    uint8_t pattern = 1;
    void *ptr = reinterpret_cast<void *>(0x1234);
    auto ret = cmdList.appendMemoryFill(ptr, reinterpret_cast<void *>(&pattern), sizeof(pattern), 0x1000, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ret, ZE_RESULT_SUCCESS);
}

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListForMemFillAdditionalTimestamp : public MockCommandListForMemFill<gfxCoreFamily> {
  public:
    using BaseClass = MockCommandListForMemFill<gfxCoreFamily>;
    using BaseClass::useAdditionalBlitProperties;

    void setAdditionalBlitProperties(NEO::BlitProperties &blitProperties, L0::Event *signalEvent, uint64_t forceAggregatedEventIncValue, bool useAdditionalTimestamp) override {
        useAdditionalTimestampPassed = useAdditionalTimestamp;
    }
    std::optional<bool> useAdditionalTimestampPassed;
};

HWTEST_F(AppendMemoryCopyTests, givenNonHighPriorityCopyOnlyCommandListWhenAppendBlitFillSplitIntoQueueSwitchChunksThenAdditionalTimestampIsUsed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(0);
    debugManager.flags.LimitBlitterMaxWidth.set(static_cast<int32_t>(BlitterConstants::maxBlitWidth));
    debugManager.flags.LimitBlitterMaxHeight.set(static_cast<int32_t>(BlitterConstants::maxBlitHeight));
    debugManager.flags.LimitBlitterMaxSetWidth.set(static_cast<int32_t>(64 * MemoryConstants::kiloByte));
    debugManager.flags.LimitBlitterMaxSetHeight.set(static_cast<int32_t>(BlitterConstants::maxBlitHeight));
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};
    sharedSystemMemCapabilities = 0xf;

    uint8_t pattern = 1;
    void *ptr = reinterpret_cast<void *>(0x1234);
    constexpr size_t fillSize = 4 * BlitterConstants::queueSwitchCopyChunkSize;

    for (int32_t programQueueSwitchPoint : {0, 1}) {
        debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(programQueueSwitchPoint);
        MockCommandListForMemFillAdditionalTimestamp<FamilyType::gfxCoreFamily> cmdList;
        cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
        cmdList.useAdditionalBlitProperties = true;

        auto ret = cmdList.appendMemoryFill(ptr, &pattern, sizeof(pattern), fillSize, nullptr, 0, nullptr, copyParams);
        EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
        ASSERT_TRUE(cmdList.useAdditionalTimestampPassed.has_value());
        EXPECT_EQ(programQueueSwitchPoint == 1, cmdList.useAdditionalTimestampPassed.value());
    }
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenAppendBlitFillToSharedSystemUsmThenSuccessReturned) {
    MockCommandListForMemFill<FamilyType::gfxCoreFamily> cmdList;
    cmdList.initialize(device, NEO::EngineGroupType::copy, 0u);
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);

    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};

    sharedSystemMemCapabilities = 0xf; // enables return true for Device::areSharedSystemAllocationsAllowed()

    uint8_t pattern = 1;
    size_t size = 0x1000;
    uint8_t data{};
    auto ret = cmdList.appendMemoryFill(&data, reinterpret_cast<void *>(&pattern), sizeof(pattern), size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ret, ZE_RESULT_SUCCESS);
}

HWTEST2_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenAppendBlitFillThenCopyBltIsProgrammed, IsAtMostDg2) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;
    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;
    MockDriverHandle driverHandleMock;
    NEO::DeviceVector neoDevices;
    neoDevices.push_back(std::unique_ptr<NEO::Device>(neoDevice));
    driverHandleMock.initialize(std::move(neoDevices));
    device->setDriverHandle(&driverHandleMock);
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    uint16_t pattern = 1;
    void *ptr = reinterpret_cast<void *>(0x1234);
    commandList.appendMemoryFill(ptr, reinterpret_cast<void *>(&pattern), sizeof(pattern), 0x1000, nullptr, 0, nullptr, copyParams);
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList.getCmdContainer().getCommandStream()->getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    device->setDriverHandle(driverHandle.get());
}

HWTEST2_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenAppendBlitFillThenCopyBltIsProgrammed, IsAtLeastXeHpcCore) {
    using MEM_SET = typename FamilyType::MEM_SET;
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    debugManager.flags.EnableHostUsmAllocationPool.set(0);
    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;
    MockDriverHandle driverHandleMock;
    NEO::DeviceVector neoDevices;
    neoDevices.push_back(std::unique_ptr<NEO::Device>(neoDevice));
    driverHandleMock.initialize(std::move(neoDevices));
    device->setDriverHandle(&driverHandleMock);
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    uint8_t pattern = 1;
    void *ptr = reinterpret_cast<void *>(0x1234);
    commandList.appendMemoryFill(ptr, reinterpret_cast<void *>(&pattern), sizeof(pattern), 0x1000, nullptr, 0, nullptr, copyParams);
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList.getCmdContainer().getCommandStream()->getUsed()));
    auto itor = find<MEM_SET *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    device->setDriverHandle(driverHandle.get());
}

HWTEST_F(AppendMemoryCopyTests, givenDriverAllocationOutsideUsmAndSharedSystemUsmDisabledWhenAppendMemoryFillCalledThenFillSucceedsOnlyWithExplicitDestinationAllocation) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(0);

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    NEO::AllocationProperties properties(device->getRootDeviceIndex(), MemoryConstants::pageSize, NEO::AllocationType::buffer, device->getNEODevice()->getDeviceBitfield());
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);
    ASSERT_NE(nullptr, allocation);
    auto ptr = reinterpret_cast<void *>(allocation->getGpuAddress());
    uint8_t pattern = 1;

    for (auto engineGroupType : {NEO::EngineGroupType::renderCompute, NEO::EngineGroupType::copy}) {
        auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
        ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->initialize(device, engineGroupType, 0u));

        CmdListMemoryCopyParams fillParams = {};
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, commandList->appendMemoryFill(ptr, &pattern, sizeof(pattern), MemoryConstants::pageSize, nullptr, 0, nullptr, fillParams));

        fillParams = {};
        fillParams.dstAllocInfo.explicitAlloc = allocation;
        EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->appendMemoryFill(ptr, &pattern, sizeof(pattern), MemoryConstants::pageSize, nullptr, 0, nullptr, fillParams));
        const auto &residencyContainer = commandList->getCmdContainer().getResidencyContainer();
        EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), allocation));
    }
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_F(AppendMemoryCopyTests, givenExplicitDestinationAllocationWhenAppendMemoryFillCalledOnComputeCommandListAtOffsetAbove4GbThenKernelOffsetIsRelativeToFilledPointer) {
    auto memoryManager = device->getNEODevice()->getMemoryManager();
    NEO::AllocationProperties properties(device->getRootDeviceIndex(), MemoryConstants::pageSize, NEO::AllocationType::buffer, device->getNEODevice()->getDeviceBitfield());
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);
    ASSERT_NE(nullptr, allocation);

    auto fillKernel = static_cast<Mock<::L0::KernelImp> *>(device->getBuiltinFunctionsLib()->getFunction(BufferBuiltIn::fillBufferImmediate, getDefaultBuiltInMode()));
    fillKernel->checkPassedArgumentValues = true;
    fillKernel->passedArgumentValues.clear();
    fillKernel->passedArgumentValues.resize(3);

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->initialize(device, NEO::EngineGroupType::renderCompute, 0u));

    const auto ptr = reinterpret_cast<void *>(allocation->getGpuAddress() + 4 * MemoryConstants::gigaByte + MemoryConstants::cacheLineSize);
    const uint32_t pattern = 0x12345678;
    CmdListMemoryCopyParams fillParams = {};
    fillParams.dstAllocInfo.explicitAlloc = allocation;
    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->appendMemoryFill(ptr, &pattern, sizeof(pattern), MemoryConstants::cacheLineSize, nullptr, 0, nullptr, fillParams));
    EXPECT_EQ(fillKernel, commandList->kernelUsed);

    uint64_t passedOffset = 0;
    ASSERT_EQ(sizeof(passedOffset), fillKernel->passedArgumentValues[1].size());
    memcpy(&passedOffset, fillKernel->passedArgumentValues[1].data(), fillKernel->passedArgumentValues[1].size());
    EXPECT_EQ(0u, passedOffset);

    const auto &residencyContainer = commandList->getCmdContainer().getResidencyContainer();
    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), allocation));

    fillKernel->checkPassedArgumentValues = false;
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST2_F(AppendMemoryCopyTests, givenExternalHostPointerAllocationWhenPassedToAppendBlitFillThenProgramDestinationAddressCorrectly, IsAtMostDg2) {
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;

    L0::Device *device = driverHandle->devices[0];

    size_t size = 1024;
    auto hostPointer = std::make_unique<uint8_t[]>(size);
    auto ret = driverHandle->importExternalPointer(hostPointer.get(), MemoryConstants::pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto gpuAllocation = device->getDriverHandle()->findHostPointerAllocation(hostPointer.get(), size, 0);
    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_EQ(NEO::AllocationType::externalHostPtr, gpuAllocation->getAllocationType());

    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);

    uint32_t pattern = 1;
    ze_result_t result = commandList.appendMemoryFill(hostPointer.get(), reinterpret_cast<void *>(&pattern), sizeof(pattern), size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList.getCmdContainer().getCommandStream()->getUsed()));
    auto itor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);

    auto cmd = genCmdCast<XY_COLOR_BLT *>(*itor);
    uint64_t offset = commandList.getAllocationOffsetForAppendBlitFill(hostPointer.get(), *gpuAllocation);
    EXPECT_EQ(cmd->getDestinationBaseAddress(), ptrOffset(gpuAllocation->getGpuAddress(), offset));

    ret = driverHandle->releaseImportedPointer(hostPointer.get());
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST2_F(AppendMemoryCopyTests, givenExternalHostPointerAllocationWhenPassedToAppendBlitFillThenProgramDestinationAddressCorrectly, IsAtLeastXeHpcCore) {
    using MEM_SET = typename FamilyType::MEM_SET;

    L0::Device *device = driverHandle->devices[0];

    size_t size = 1024;
    auto hostPointer = std::make_unique<uint8_t[]>(size);
    auto ret = driverHandle->importExternalPointer(hostPointer.get(), MemoryConstants::pageSize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);

    auto gpuAllocation = device->getDriverHandle()->findHostPointerAllocation(hostPointer.get(), size, 0);
    ASSERT_NE(nullptr, gpuAllocation);
    EXPECT_EQ(NEO::AllocationType::externalHostPtr, gpuAllocation->getAllocationType());

    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);

    uint8_t pattern = 1;
    ze_result_t result = commandList.appendMemoryFill(hostPointer.get(), reinterpret_cast<void *>(&pattern), sizeof(pattern), size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList.getCmdContainer().getCommandStream()->getUsed()));
    auto itor = find<MEM_SET *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);

    auto cmd = genCmdCast<MEM_SET *>(*itor);
    uint64_t offset = commandList.getAllocationOffsetForAppendBlitFill(hostPointer.get(), *gpuAllocation);
    EXPECT_EQ(cmd->getDestinationStartAddress(), ptrOffset(gpuAllocation->getGpuAddress(), offset));

    ret = driverHandle->releaseImportedPointer(hostPointer.get());
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListAndHostPointersWhenMemoryCopyCalledThenPipeControlWithDcFlushAddedIsNotAddedAfterBlitCopy) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1234);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    CmdListMemoryCopyParams copyParams = {};
    commandList->appendMemoryCopy(dstPtr, srcPtr, 8, nullptr, 0, nullptr, copyParams);

    auto &commandContainer = commandList->getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(commandContainer.getCommandStream()->getCpuBase(), 0), commandContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    itor = find<PIPE_CONTROL *>(++itor, genCmdList.end());

    EXPECT_EQ(genCmdList.end(), itor);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListAndHostPointersWhenMemoryCopyRegionCalledThenPipeControlWithDcFlushAddedIsNotAddedAfterBlitCopy) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1234);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t dstRegion = {4, 4, 0, 2, 2, 1};
    ze_copy_region_t srcRegion = {4, 4, 0, 2, 2, 1};
    CmdListMemoryCopyParams copyParams = {};
    commandList->appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    auto &commandContainer = commandList->getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(commandContainer.getCommandStream()->getCpuBase(), 0), commandContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);

    itor = find<PIPE_CONTROL *>(++itor, genCmdList.end());

    EXPECT_EQ(genCmdList.end(), itor);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListAndSharedSystemUsmInputWithEvenAlignmentWhenMemoryCopyRegionCalledThenVerifyZeroOffset) {

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};
    sharedSystemMemCapabilities = 0xf;

    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;

    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1000);
    void *dstPtr = reinterpret_cast<void *>(0x2000);
    ze_copy_region_t dstRegion = {4, 4, 0, 2, 2, 1};
    ze_copy_region_t srcRegion = {4, 4, 0, 2, 2, 1};
    CmdListMemoryCopyParams copyParams = {};
    commandList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(2u, commandList.resolveAlignedAllocationCalledTimes);
    EXPECT_EQ(2u, commandList.sharedSystemUsmSeen);
    EXPECT_EQ(0u, commandList.sharedSystemUsmNonZeroOffset);
    EXPECT_EQ(2u, commandList.getRegionOffsetForAppendMemoryCopyBlitRegionCalledTimes);
    EXPECT_EQ(0u, commandList.sharedSystemUsmNonZeroBlitRegionOffset);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListAndSharedSystemUsmInputWithOddAlignmentWhenMemoryCopyRegionCalledThenVerifyNonzeroOffset) {

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSharedSystemUsmSupport.set(1);
    debugManager.flags.TreatNonUsmForTransfersAsSharedSystem.set(1);
    auto &hwInfo = *device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    VariableBackup<uint64_t> sharedSystemMemCapabilities{&hwInfo.capabilityTable.sharedSystemMemCapabilities};
    sharedSystemMemCapabilities = 0xf;

    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;

    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1237);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t dstRegion = {4, 4, 0, 2, 2, 1};
    ze_copy_region_t srcRegion = {4, 4, 0, 2, 2, 1};
    CmdListMemoryCopyParams copyParams = {};
    commandList.appendMemoryCopyRegion(dstPtr, &dstRegion, 0, 0, srcPtr, &srcRegion, 0, 0, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(2u, commandList.resolveAlignedAllocationCalledTimes);
    EXPECT_EQ(2u, commandList.sharedSystemUsmSeen);
    EXPECT_EQ(2u, commandList.sharedSystemUsmNonZeroOffset);
    EXPECT_EQ(2u, commandList.getRegionOffsetForAppendMemoryCopyBlitRegionCalledTimes);
    EXPECT_EQ(2u, commandList.sharedSystemUsmNonZeroBlitRegionOffset);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenMemoryCopyRegionBlitCalledWithZeroDepthThenCopyRegionPathSelected) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x2345), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    AlignedAllocationData srcAllocationData = {nullptr, mockAllocationSrc.gpuAddress, 0, &mockAllocationSrc, false};
    AlignedAllocationData dstAllocationData = {nullptr, mockAllocationDst.gpuAddress, 0, &mockAllocationDst, false};

    ze_copy_region_t srcRegion = {0, 0, 0, 16, 16, 0};
    ze_copy_region_t dstRegion = {0, 0, 0, 16, 16, 0};
    Vec3<size_t> copySize = {16, 16, 0};
    Vec3<size_t> srcSize = {16, 16, 0};
    Vec3<size_t> dstSize = {16, 16, 0};

    auto result = commandList->appendMemoryCopyBlitRegion(&srcAllocationData, &dstAllocationData, srcRegion, dstRegion,
                                                          copySize, 0, 0, 0, 0, srcSize, dstSize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &commandContainer = commandList->getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(commandContainer.getCommandStream()->getCpuBase(), 0), commandContainer.getCommandStream()->getUsed()));

    auto blitCommands = findAll<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_FALSE(blitCommands.empty());

    // With width=16, height=16, depth=0 (normalized to 1), the region path emits 1 blit.
    // The per-row path would emit 16 blits (one per row). Verify region path was selected.
    EXPECT_EQ(1u, blitCommands.size());
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWhenMemoryCopyRegionBlitCalledWithNonZeroPitchThenCopyRegionPathSelected) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x2345), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    AlignedAllocationData srcAllocationData = {nullptr, mockAllocationSrc.gpuAddress, 0, &mockAllocationSrc, false};
    AlignedAllocationData dstAllocationData = {nullptr, mockAllocationDst.gpuAddress, 0, &mockAllocationDst, false};

    ze_copy_region_t srcRegion = {0, 0, 0, 16, 16, 0};
    ze_copy_region_t dstRegion = {0, 0, 0, 16, 16, 0};
    Vec3<size_t> copySize = {16, 16, 0};
    Vec3<size_t> srcSize = {16, 16, 0};
    Vec3<size_t> dstSize = {16, 16, 0};

    auto result = commandList->appendMemoryCopyBlitRegion(&srcAllocationData, &dstAllocationData, srcRegion, dstRegion,
                                                          copySize, 16, 0, 16, 0, srcSize, dstSize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &commandContainer = commandList->getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(commandContainer.getCommandStream()->getCpuBase(), 0), commandContainer.getCommandStream()->getUsed()));

    auto blitCommands = findAll<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_FALSE(blitCommands.empty());

    EXPECT_EQ(1u, blitCommands.size());
}

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListThenDcFlushIsNotAddedAfterBlitCopy) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uintptr_t srcPtr = 0x5001;
    uintptr_t dstPtr = 0x7001;
    uint64_t srcOffset = 0x101;
    uint64_t dstOffset = 0x201;
    uint64_t copySize = 0x301;
    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(srcPtr), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(dstPtr), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    CmdListMemoryCopyParams memoryCopyParams{};
    commandList->appendMemoryCopyBlit(ptrOffset(dstPtr, dstOffset), &mockAllocationDst, 0, ptrOffset(srcPtr, srcOffset), &mockAllocationSrc, 0, copySize, nullptr, memoryCopyParams);

    auto &commandContainer = commandList->getCmdContainer();
    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        genCmdList, ptrOffset(commandContainer.getCommandStream()->getCpuBase(), 0), commandContainer.getCommandStream()->getUsed()));
    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    ASSERT_NE(genCmdList.end(), itor);
    auto cmd = genCmdCast<XY_COPY_BLT *>(*itor);
    EXPECT_EQ(cmd->getDestinationBaseAddress(), ptrOffset(dstPtr, dstOffset));
    EXPECT_EQ(cmd->getSourceBaseAddress(), ptrOffset(srcPtr, srcOffset));
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListWhenTimestampPassedToMemoryCopyRegionBlitThenTimeStampRegistersAreAdded) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    ze_copy_region_t srcRegion = {4, 4, 4, 2, 2, 2};
    ze_copy_region_t dstRegion = {4, 4, 4, 2, 2, 2};
    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    AlignedAllocationData srcAllocationData = {nullptr, mockAllocationSrc.gpuAddress, 0, &mockAllocationSrc, false};
    AlignedAllocationData dstAllocationData = {nullptr, mockAllocationDst.gpuAddress, 0, &mockAllocationDst, false};
    commandList->appendMemoryCopyBlitRegion(&srcAllocationData, &dstAllocationData, srcRegion, dstRegion, {0, 0, 0}, 0, 0, 0, 0, 0, 0, event.get(), 0, nullptr, copyParams);
    GenCmdList cmdList;

    auto baseAddr = event->getGpuAddress(device);
    auto contextStartOffset = event->getContextStartOffset();
    auto globalStartOffset = event->getGlobalStartOffset();
    auto contextEndOffset = event->getContextEndOffset();
    auto globalEndOffset = event->getGlobalEndOffset();

    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList->getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList->getCmdContainer().getCommandStream()->getUsed()));
    auto itor = cmdList.begin();
    validateCopyTimestampRegisters<FamilyType>(cmdList,
                                               itor,
                                               ptrOffset(baseAddr, globalStartOffset),
                                               ptrOffset(baseAddr, contextStartOffset),
                                               false);
    validateCopyTimestampRegisters<FamilyType>(cmdList,
                                               itor,
                                               ptrOffset(baseAddr, globalEndOffset),
                                               ptrOffset(baseAddr, contextEndOffset),
                                               true);
    EXPECT_EQ(cmdList.end(), itor);
}

HWTEST_F(AppendMemoryCopyTests, givenCopyCommandListWhenTimestampPassedToImageCopyBlitThenTimeStampRegistersAreAdded) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    commandList->useAdditionalBlitProperties = false;
    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    CmdListMemoryCopyParams copyParams = {};
    commandList->appendCopyImageBlit(mockAllocationSrc.getGpuAddress(), &mockAllocationSrc, mockAllocationDst.getGpuAddress(), &mockAllocationDst, {0, 0, 0}, {0, 0, 0}, 1, 1, 1, 1, 1, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, event.get(), 0, nullptr, copyParams, false);
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList->getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList->getCmdContainer().getCommandStream()->getUsed()));
    auto baseAddr = event->getGpuAddress(device);
    auto itor = cmdList.begin();
    validateCopyTimestampRegisters<FamilyType>(cmdList,
                                               itor,
                                               ptrOffset(baseAddr, event->getGlobalStartOffset()),
                                               ptrOffset(baseAddr, event->getContextStartOffset()),
                                               false);
}

HWTEST_F(AppendMemoryCopyTests, givenWaitWhenWhenAppendBlitCalledThenProgramSemaphore) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(0);
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    ze_result_t result = ZE_RESULT_SUCCESS;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));

    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    auto cmdStream = commandList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    CmdListMemoryCopyParams copyParams = {};

    {
        commandList->appendCopyImageBlit(mockAllocationSrc.getGpuAddress(), &mockAllocationSrc, mockAllocationDst.getGpuAddress(), &mockAllocationDst, {0, 0, 0}, {0, 0, 0}, 1, 1, 1, 1, 1, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, event.get(), 0, nullptr, copyParams, false);
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));

        auto itor = find<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(cmdList.end(), itor);
    }

    {
        offset = cmdStream->getUsed();
        auto eventHandle = event->toHandle();

        commandList->appendCopyImageBlit(mockAllocationSrc.getGpuAddress(), &mockAllocationSrc, mockAllocationDst.getGpuAddress(), &mockAllocationDst, {0, 0, 0}, {0, 0, 0}, 1, 1, 1, 1, 1, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, nullptr, 1, &eventHandle, copyParams, false);
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
        auto itor = find<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), itor);
    }
}

HWTEST2_F(AppendMemoryCopyTests, givenCopyCommandListWhenCopyFromImagBlitThenCommandAddedToStream, ImageSupport) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::copy, 0u, returnValue, false));
    ze_image_desc_t zeDesc = {};
    zeDesc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    zeDesc.type = ZE_IMAGE_TYPE_3D;
    zeDesc.width = 8;
    zeDesc.height = 4;
    zeDesc.depth = 1;
    auto imageHWSrc = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto imageHWDst = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHWSrc->initialize(device, &zeDesc);
    imageHWDst->initialize(device, &zeDesc);
    CmdListMemoryCopyParams copyParams = {};
    commandList->appendImageCopyRegion(imageHWDst->toHandle(), imageHWSrc->toHandle(), nullptr, nullptr, nullptr, 0, nullptr, copyParams);
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList->getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList->getCmdContainer().getCommandStream()->getUsed()));
    auto itor = find<XY_BLOCK_COPY_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
}

using AppendMemoryCopyFromContext = AppendMemoryCopyTests;

HWTEST_F(AppendMemoryCopyFromContext, givenCommandListThenUpOnPerformingAppendMemoryCopyFromContextSuccessIsReturned) {

    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    void *srcPtr = reinterpret_cast<void *>(0x1234);
    void *dstPtr = reinterpret_cast<void *>(0x2345);
    CmdListMemoryCopyParams memoryCopyParams = {};
    auto result = commandList->appendMemoryCopyFromContext(dstPtr, nullptr, srcPtr, 8, nullptr, 0, nullptr, memoryCopyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

struct IsAtLeastXeCoreAndNotXe2HpgCoreWith2DArrayImageSupport {
    template <PRODUCT_FAMILY productFamily>
    static constexpr bool isMatched() {
        return IsAtLeastGfxCore<IGFX_XE_HP_CORE>::isMatched<productFamily>() && !IsXe2HpgCore::isMatched<productFamily>() && NEO::HwMapper<productFamily>::GfxProduct::supportsSampler;
    }
};
HWTEST2_F(AppendMemoryCopyTests, givenCopyCommandListWhenTiled1DArrayImagePassedToImageCopyBlitThenTransformedTo2DArrayCopy, IsAtLeastXeCoreAndNotXe2HpgCoreWith2DArrayImageSupport) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    for (auto mockAllocation : {&mockAllocationSrc, &mockAllocationDst}) {
        auto gmm = std::make_unique<MockGmm>(device->getNEODevice()->getGmmHelper());
        auto resourceInfo = static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get());
        resourceInfo->mockResourceCreateParams.Flags.Info.Tile64 = 1;
        resourceInfo->mockResourceCreateParams.Type = GMM_RESOURCE_TYPE::RESOURCE_1D;
        resourceInfo->mockResourceCreateParams.ArraySize = 8;
        mockAllocation->setGmm(std::move(gmm), 0);
    }

    size_t arrayLevels = 8;
    size_t depth = 1;
    CmdListMemoryCopyParams copyParams = {};
    commandList->appendCopyImageBlit(mockAllocationSrc.getGpuAddress(), &mockAllocationSrc, mockAllocationDst.getGpuAddress(), &mockAllocationDst, {0, 0, 0}, {0, 0, 0}, 4, 4, 4, 4, 1, {1, arrayLevels, depth}, {1, arrayLevels, depth}, {1, arrayLevels, depth}, nullptr, 0, nullptr, copyParams, false);
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList->getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList->getCmdContainer().getCommandStream()->getUsed()));
    auto itor = find<XY_BLOCK_COPY_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    auto cmd = genCmdCast<XY_BLOCK_COPY_BLT *>(*itor);
    EXPECT_EQ(cmd->getSourceSurfaceDepth(), arrayLevels);
    EXPECT_EQ(cmd->getSourceSurfaceHeight(), depth);
}

HWTEST2_F(AppendMemoryCopyTests, givenCopyCommandListWhenNotTiled1DArrayImagePassedToImageCopyBlitThenNotTransformedTo2DArrayCopy, IsAtLeastXeCoreAndNotXe2HpgCoreWith2DArrayImageSupport) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    for (auto mockAllocation : {&mockAllocationSrc, &mockAllocationDst}) {
        auto gmm = std::make_unique<MockGmm>(device->getNEODevice()->getGmmHelper());
        auto resourceInfo = static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get());
        resourceInfo->mockResourceCreateParams.Flags.Info.Tile64 = 0;
        resourceInfo->mockResourceCreateParams.Type = GMM_RESOURCE_TYPE::RESOURCE_1D;
        resourceInfo->mockResourceCreateParams.ArraySize = 8;
        mockAllocation->setGmm(std::move(gmm), 0);
    }

    size_t arrayLevels = 8;
    size_t depth = 1;
    CmdListMemoryCopyParams copyParams = {};
    commandList->appendCopyImageBlit(mockAllocationSrc.getGpuAddress(), &mockAllocationSrc, mockAllocationDst.getGpuAddress(), &mockAllocationDst, {0, 0, 0}, {0, 0, 0}, 1, 1, 1, 1, 1, {1, arrayLevels, depth}, {1, arrayLevels, depth}, {1, arrayLevels, depth}, nullptr, 0, nullptr, copyParams, false);
    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList->getCmdContainer().getCommandStream()->getCpuBase(), 0), commandList->getCmdContainer().getCommandStream()->getUsed()));
    auto itor = find<XY_BLOCK_COPY_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
    auto cmd = genCmdCast<XY_BLOCK_COPY_BLT *>(*itor);
    EXPECT_EQ(cmd->getSourceSurfaceDepth(), depth);
    EXPECT_EQ(cmd->getSourceSurfaceHeight(), arrayLevels);
}

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListForAdditionalBlitProperties : public WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>> {
  public:
    using BaseClass = WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>>;
    using BaseClass::setAdditionalBlitProperties;
    using BaseClass::useAdditionalBlitProperties;
};

HWTEST2_F(AppendMemoryCopyTests, givenBlitPropertiesWhenCallingSetAdditionalBlitPropertiesThenSyncPropertiesExtRemainsUnchanged, IsAtMostXe3pCore) {
    NEO::BlitProperties blitProperties{}, blitProperties2{}, blitPropertiesExpected{};
    EncodePostSyncArgs &postSyncArgs = blitProperties.blitSyncProperties.postSyncArgs;
    EncodePostSyncArgs &postSyncArgs2 = blitProperties2.blitSyncProperties.postSyncArgs;
    EncodePostSyncArgs &postSyncArgsExpected = blitPropertiesExpected.blitSyncProperties.postSyncArgs;

    auto commandList = std::make_unique<MockCommandListForAdditionalBlitProperties<FamilyType::gfxCoreFamily>>();
    EXPECT_FALSE(commandList->useAdditionalBlitProperties);
    commandList->setAdditionalBlitProperties(blitProperties, nullptr, 0, false);
    EXPECT_EQ(postSyncArgs.isTimestampEvent, postSyncArgsExpected.isTimestampEvent);
    EXPECT_EQ(postSyncArgs.postSyncImmValue, postSyncArgsExpected.postSyncImmValue);
    EXPECT_EQ(postSyncArgs.interruptEvent, postSyncArgsExpected.interruptEvent);
    EXPECT_EQ(postSyncArgs.eventAddress, postSyncArgsExpected.eventAddress);

    commandList->useAdditionalBlitProperties = true;
    commandList->setAdditionalBlitProperties(blitProperties2, nullptr, 0, false);
    EXPECT_EQ(postSyncArgs2.isTimestampEvent, postSyncArgsExpected.isTimestampEvent);
    EXPECT_EQ(postSyncArgs2.postSyncImmValue, postSyncArgsExpected.postSyncImmValue);
    EXPECT_EQ(postSyncArgs2.interruptEvent, postSyncArgsExpected.interruptEvent);
    EXPECT_EQ(postSyncArgs2.eventAddress, postSyncArgsExpected.eventAddress);
    EXPECT_EQ(nullptr, postSyncArgs2.inOrderExecInfo);
}

HWTEST2_F(AppendMemoryCopyTests, givenBlitPropertiesWhenCallingDoParamsRequireCopyOnlyThenReturnFalse, IsAtMostXe3pCore) {
    L0::CmdListMemoryCopyParams memoryCopyParams;
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_FALSE(commandList->doParamsRequireCopyOnly(memoryCopyParams));
}

template <GFXCORE_FAMILY gfxCoreFamily>
class MockCommandListForAdditionalBlitProperties2 : public WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>> {
  public:
    using BaseClass = WhiteBox<::L0::CommandListCoreFamily<gfxCoreFamily>>;
    using BaseClass::useAdditionalBlitProperties;
    void setAdditionalBlitProperties(NEO::BlitProperties &blitProperties, L0::Event *signalEvent, uint64_t forceAggregatedEventIncValue, bool useAdditionalTimestamp) override {
        additionalBlitPropertiesCalled++;
        BaseClass::setAdditionalBlitProperties(blitProperties, signalEvent, forceAggregatedEventIncValue, useAdditionalTimestamp);
    }
    void appendSignalInOrderDependencyCounter(L0::Event *signalEvent, bool copyOffloadOperation, bool stall, bool textureFlushRequired, bool skipAggregatedEventSignaling) override {
        appendSignalInOrderDependencyCounterCalled++;
        BaseClass::appendSignalInOrderDependencyCounter(signalEvent, copyOffloadOperation, stall, textureFlushRequired, skipAggregatedEventSignaling);
    }
    uint32_t additionalBlitPropertiesCalled = 0;
    uint32_t appendSignalInOrderDependencyCounterCalled = 0;
};

HWTEST_F(AppendMemoryCopyTests, givenCopyOnlyCommandListWithNonZeroNumWaitEventsAndNullEventHandlesWhenCallingAppendCopyImageBlitThenErrorIsReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u /*num gmms*/, NEO::AllocationType::buffer, reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u /*num gmms*/, NEO::AllocationType::image, reinterpret_cast<void *>(0x2345), 0x1000, 0, sizeof(uint32_t), MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    CmdListMemoryCopyParams copyParams = {};
    auto result = commandList->appendCopyImageBlit(mockAllocationSrc.getGpuAddress(), &mockAllocationSrc, mockAllocationDst.getGpuAddress(), &mockAllocationDst, {0, 0, 0}, {0, 0, 0}, 1, 1, 1, 1, 1, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, nullptr, 1, nullptr, copyParams, false);

    EXPECT_EQ(result, ZE_RESULT_ERROR_INVALID_ARGUMENT);
}

HWTEST2_F(AggregatedBcsSplitTests, givenLimitedEnginesCountWhenCreatingBcsSplitThenCreateCorrectQueues, IsAtLeastXeHpcCore) {
    expectedEnginesCount = 2;
    debugManager.flags.SplitBcsRequiredEnginesCount.set(expectedEnginesCount);

    BcsSplit bcsSplit(static_cast<L0::Device &>(*device));

    bcsSplit.setupDevice(cmdList->getCsr(false), false, false);

    EXPECT_EQ(expectedEnginesCount, bcsSplit.cmdLists.size());

    bcsSplit.releaseResources(false);
}

HWTEST2_F(AggregatedBcsSplitTests, givenMaxCopySizePerEngineSetToOneWhenSelectingQueueThenReturnAllQueues, IsAtLeastXeHpcCore) {
    debugManager.flags.SplitBcsPerEngineMaxSize.set(1);

    BcsSplit bcsSplit(static_cast<L0::Device &>(*device));
    bcsSplit.setupDevice(cmdList->getCsr(false), false, false);

    constexpr TransferDirection direction = TransferDirection::hostToLocal;
    const auto numQueues = bcsSplit.h2dCmdLists.size();
    const auto minimalSize = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get())->minimalSizeForBcsSplit;

    const std::array<size_t, 4> sizes = {minimalSize, minimalSize * 2, minimalSize * numQueues, minimalSize * numQueues * 5};

    for (const auto size : sizes) {
        auto queues = bcsSplit.getCmdListsForSplit(direction, size, false);
        EXPECT_EQ(numQueues, queues.size());
    }

    bcsSplit.releaseResources(false);
}

HWTEST2_F(AggregatedBcsSplitTests, givenMaxCopySizePerEngineGreaterThanOneWhenSelectingQueueThenReturnAllQueues, IsAtLeastXeHpcCore) {
    debugManager.flags.SplitBcsPerEngineMaxSize.set(static_cast<int32_t>(MemoryConstants::megaByte));
    debugManager.flags.SplitBcsMaskH2D.set(static_cast<int32_t>(0b11110));
    debugManager.flags.SplitBcsMask.set(static_cast<int32_t>(0b11110));

    BcsSplit bcsSplit(static_cast<L0::Device &>(*device));
    bcsSplit.setupDevice(cmdList->getCsr(false), false, false);

    constexpr TransferDirection direction = TransferDirection::hostToLocal;
    const auto numQueues = bcsSplit.h2dCmdLists.size();

    auto &minimalSize = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get())->minimalSizeForBcsSplit;

    minimalSize = static_cast<size_t>(MemoryConstants::megaByte * 2);

    {
        auto queues = bcsSplit.getCmdListsForSplit(direction, minimalSize, false);
        EXPECT_EQ(2u, queues.size());
    }

    {
        auto queues = bcsSplit.getCmdListsForSplit(direction, 2 * minimalSize, false);
        EXPECT_EQ(4u, queues.size());
    }

    {
        auto queues = bcsSplit.getCmdListsForSplit(direction, (2 * minimalSize) + 2, false);
        EXPECT_EQ(4u, queues.size());
    }

    {
        auto queues = bcsSplit.getCmdListsForSplit(direction, minimalSize * numQueues, false);
        EXPECT_EQ(numQueues, queues.size());
    }

    {
        auto queues = bcsSplit.getCmdListsForSplit(direction, minimalSize * numQueues * 5, false);
        EXPECT_EQ(numQueues, queues.size());
    }

    bcsSplit.releaseResources(false);
}

HWTEST2_F(AggregatedBcsSplitTests, givenUninitializedBcsSplitCallingZeDeviceGetAggregatedCopyOffloadIncrementValueThenInitialize, IsAtLeastXeHpcCore) {
    uint32_t incValue = 0;
    bcsSplit->releaseResources(false);
    EXPECT_TRUE(bcsSplit->cmdLists.empty());

    auto deviceIncValue = device->getAggregatedCopyOffloadIncrementValue();
    EXPECT_NE(0u, deviceIncValue);
    EXPECT_FALSE(bcsSplit->cmdLists.empty());

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetAggregatedCopyOffloadIncrementValue(device->toHandle(), &incValue));

    EXPECT_NE(0u, incValue);
    EXPECT_EQ(deviceIncValue, incValue);
    EXPECT_EQ(device->getAggregatedCopyOffloadIncrementValue(), incValue);

    for (uint32_t i = 1; i <= bcsSplit->cmdLists.size(); i++) {
        EXPECT_TRUE(incValue % i == 0);
    }

    auto cachedIncValue = incValue;
    incValue = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetAggregatedCopyOffloadIncrementValue(device->toHandle(), &incValue));
    EXPECT_EQ(cachedIncValue, incValue);
    EXPECT_EQ(cachedIncValue, device->getAggregatedCopyOffloadIncrementValue());
}

HWTEST2_F(AggregatedBcsSplitTests, givenBcsSplitDisabledWhenCallingZeDeviceGetAggregatedCopyOffloadIncrementValueThenRetrunOne, IsAtLeastXeHpcCore) {
    uint32_t incValue = 0;

    debugManager.flags.SplitBcsCopy.set(0);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetAggregatedCopyOffloadIncrementValue(device->toHandle(), &incValue));
    EXPECT_EQ(incValue, 1u); // single tile
}

HWTEST2_F(AggregatedBcsSplitTests, givenCopyOffloadEnabledWhenCreatingCmdListThenEnableBcsSplit, IsAtLeastXeHpcCore) {
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    ze_result_t returnValue;
    ze_command_queue_desc_t desc = {
        .flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER,
    };
    std::unique_ptr<L0::CommandList> commandList1(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::compute, returnValue));
    auto mockCmdList1 = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList1.get());

    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto copyOffloadEnabled = !device->getGfxCoreHelper().crossEngineCacheFlushRequired() && device->getProductHelper().blitEnqueuePreferred(false);
    EXPECT_EQ(copyOffloadEnabled, commandList1->isCopyOffloadEnabled());
    EXPECT_EQ(commandList1->isCopyOffloadEnabled(), mockCmdList1->isBcsSplitEnabled());

    debugManager.flags.SplitBcsForCopyOffload.set(0);

    std::unique_ptr<L0::CommandList> commandList2(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::compute, returnValue));
    auto mockCmdList2 = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList2.get());

    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);

    EXPECT_FALSE(mockCmdList2->isBcsSplitEnabled());
}

HWTEST2_F(AggregatedBcsSplitTests, givenSplitAllowedOnlyForCopyOffloadWhenCreatingImmediateCmdListThenSplitIsEnabledOnlyWithCopyOffload, IsAtLeastXeHpcCore) {
    debugManager.flags.SplitBcsCopyOffloadOnly.set(1);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    auto copyOnlyCmdList = createCmdList(true);
    EXPECT_FALSE(static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(copyOnlyCmdList.get())->isBcsSplitEnabled());

    auto computeCmdList = createCmdList(false);
    EXPECT_EQ(computeCmdList->isCopyOffloadEnabled(), static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(computeCmdList.get())->isBcsSplitEnabled());
}

HWTEST2_F(AggregatedBcsSplitTests, givenCopyOffloadEnabledWhenAppendWithEventCalledThenDontProgramBarriers, IsAtLeastXeHpcCore) {
    if (device->getGfxCoreHelper().crossEngineCacheFlushRequired()) {
        GTEST_SKIP();
    }

    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    ze_result_t returnValue;
    auto computeCommandList = createCmdList(false);

    auto computeCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(computeCommandList->getCsr(false));
    auto directSubmission = std::make_unique<MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>>(*computeCsr);
    ASSERT_TRUE(directSubmission->initialize(false));
    computeCsr->directSubmission = std::move(directSubmission);
    computeCsr->directSubmissionAvailable = true;

    auto ptr = allocHostMem();

    ze_event_pool_desc_t eventPoolDesc = {.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP, .count = 1};
    ze_event_desc_t eventDesc = {};

    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, returnValue));

    auto cmdStream = computeCommandList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    computeCommandList->appendMemoryCopy(ptr, ptr, copySize, event->toHandle(), 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto itor = find<typename FamilyType::PIPE_CONTROL *>(cmdList.begin(), cmdList.end());

    if (computeCommandList->isCopyOffloadEnabled() && !computeCommandList->isDualStreamCopyOffloadOperation(true)) {
        EXPECT_NE(cmdList.end(), itor);
    } else {
        EXPECT_EQ(cmdList.end(), itor);
    }

    context->freeMem(ptr);
}

HWTEST2_F(AggregatedBcsSplitTests, givenEventAllocationWhenAppendCalledThenMakeResident, IsAtLeastXeHpcCore) {
    if (device->getGfxCoreHelper().crossEngineCacheFlushRequired()) {
        GTEST_SKIP();
    }

    for (auto &subCmdList : bcsSplit->cmdLists) {
        auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(subCmdList);
        static_cast<UltCommandStreamReceiver<FamilyType> *>(cmdListHw->getCsr(false))->storeMakeResidentAllocations = true;
    }

    auto ptr = allocHostMem();

    cmdList->appendMemoryCopy(ptr, ptr, copySize, nullptr, 0, nullptr, copyParams);

    auto eventAlloc = bcsSplit->events.getEventResources().packages[0]->subcopyEvents[0]->getInOrderExecEventHelper().getDeviceCounterAllocation();

    for (auto &subCmdList : bcsSplit->cmdLists) {
        auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(subCmdList);
        auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(cmdListHw->getCsr(false));
        EXPECT_TRUE(ultCsr->isMadeResident(eventAlloc));
    }

    context->freeMem(ptr);
}

HWTEST2_F(AggregatedBcsSplitTests, givenCmdListWithQueueThrottleWhenSplitCopyIsAppendedThenSubCopiesAreSubmittedWithThisThrottle, IsAtLeastXeHpcCore) {
    auto ptr = allocHostMem();

    for (const auto throttle : {NEO::QueueThrottle::LOW, NEO::QueueThrottle::HIGH}) {
        cmdList->setQueueThrottle(throttle);
        for (auto &subCmdList : bcsSplit->cmdLists) {
            auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(subCmdList->getCsr(false));
            ultCsr->recordFlushedBatchBuffer = true;
            ultCsr->latestFlushedBatchBuffer.throttle = NEO::QueueThrottle::MEDIUM;
        }

        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(ptr, ptr, copySize, nullptr, 0, nullptr, copyParams));

        for (auto &subCmdList : bcsSplit->cmdLists) {
            auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(subCmdList->getCsr(false));
            EXPECT_EQ(throttle, ultCsr->latestFlushedBatchBuffer.throttle);
        }
    }

    context->freeMem(ptr);
}

HWTEST2_F(AggregatedBcsSplitTests, givenTemporaryHostPtrAllocationsReservedByOtherUserWhenSplitCopyIsAppendedThenReservationIsNotConsumed, IsAtLeastXeHpcCore) {
    auto srcHostPtr = reinterpret_cast<void *>(0x12340000);
    auto dstHostPtr = reinterpret_cast<void *>(0x23450000);
    auto mainCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    auto srcAllocation = mainCmdList->getHostPtrAlloc(srcHostPtr, copySize, false, false);
    auto dstAllocation = mainCmdList->getHostPtrAlloc(dstHostPtr, copySize, false, false);

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(dstHostPtr, srcHostPtr, copySize, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(1u, srcAllocation->getHostPtrTaskCountAssignment());
    EXPECT_EQ(1u, dstAllocation->getHostPtrTaskCountAssignment());

    srcAllocation->decrementHostPtrTaskCountAssignment();
    dstAllocation->decrementHostPtrTaskCountAssignment();
}

HWTEST2_F(AggregatedBcsSplitTests, givenSameHostPtrAsSourceAndDestinationWhenSplitCopyIsAppendedThenReservationIsNotLeaked, IsAtLeastXeHpcCore) {
    auto hostPtr = reinterpret_cast<void *>(0x12340000);
    auto mainCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    auto allocation = mainCmdList->getHostPtrAlloc(hostPtr, copySize, false, false);

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(hostPtr, hostPtr, copySize, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(1u, allocation->getHostPtrTaskCountAssignment());

    allocation->decrementHostPtrTaskCountAssignment();
}

HWTEST2_F(AggregatedBcsSplitTests, givenTemporaryHostPtrAllocationWhenSubCopyAppendFailsThenReservationIsNotLeaked, IsAtLeastXeHpcCore) {
    auto srcHostPtr = reinterpret_cast<void *>(0x12340000);
    auto dstHostPtr = reinterpret_cast<void *>(0x23450000);
    auto mainCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    auto srcAllocation = mainCmdList->getHostPtrAlloc(srcHostPtr, copySize, false, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(reinterpret_cast<void *>(0x34560000), reinterpret_cast<void *>(0x45670000), copySize, nullptr, 0, nullptr, copyParams));

    auto memoryManager = static_cast<NEO::MockMemoryManager *>(device->getNEODevice()->getMemoryManager());
    VariableBackup<bool> mockHostMemoryManagerBackup{&memoryManager->isMockHostMemoryManager, true};
    VariableBackup<bool> failureBackup{&memoryManager->forceFailureInAllocationWithHostPointer, true};

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, cmdList->appendMemoryCopy(dstHostPtr, srcHostPtr, copySize, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(1u, srcAllocation->getHostPtrTaskCountAssignment());

    srcAllocation->decrementHostPtrTaskCountAssignment();
}

HWTEST2_F(AggregatedBcsSplitTests, givenAggregatedEventWithMatchingCounterValueWhenAppendCopyCalledThenDontUseSubCopyEvents, IsAtLeastXeHpcCore) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    auto cmdListHw = static_cast<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily> *>(cmdList.get());

    auto ptr = allocHostMem();
    auto devAddress = castToUint64(allocDeviceMem(device));

    uint64_t incValue = 5 * bcsSplit->cmdLists.size();
    uint64_t finalValue = 9 * incValue;

    auto event = createAggregatedEvent(finalValue, incValue, reinterpret_cast<uint64_t *>(devAddress));

    auto mainCmdStream = cmdListHw->getCmdContainer().getCommandStream();
    auto mainOffset = mainCmdStream->getUsed();

    cmdListHw->appendMemoryCopy(ptr, ptr, copySize, event->toHandle(), 0, nullptr, copyParams);

    EXPECT_EQ(cmdListHw->isUsingAdditionalBlitProperties(), bcsSplit->events.getEventResources().packages.empty());

    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, ptrOffset(mainCmdStream->getCpuBase(), mainOffset), (mainCmdStream->getUsed() - mainOffset)));

    bool miFlushFound = false;
    auto itor = find<MI_FLUSH_DW *>(genCmdList.begin(), genCmdList.end());
    while (itor != genCmdList.end()) {
        auto miFlushCmd = genCmdCast<MI_FLUSH_DW *>(*itor);
        ASSERT_NE(nullptr, miFlushCmd);
        if (devAddress == miFlushCmd->getDestinationAddress()) {
            miFlushFound = true;
            break;
        }

        itor = find<MI_FLUSH_DW *>(++itor, genCmdList.end());
    }

    bool miAtomicFound = false;
    itor = find<MI_ATOMIC *>(genCmdList.begin(), genCmdList.end());
    while (itor != genCmdList.end()) {
        auto miAtomicCmd = genCmdCast<MI_ATOMIC *>(*itor);
        ASSERT_NE(nullptr, miAtomicCmd);
        if (devAddress == miAtomicCmd->getMemoryAddress()) {
            miAtomicFound = true;
            break;
        }
        itor = find<MI_ATOMIC *>(++itor, genCmdList.end());
    }

    bool found = miFlushFound || miAtomicFound;

    EXPECT_NE(cmdListHw->isUsingAdditionalBlitProperties(), found);

    auto event2 = createAggregatedEvent((incValue + 1) * 9, incValue + 1, reinterpret_cast<uint64_t *>(devAddress));

    cmdListHw->appendMemoryCopy(ptr, ptr, copySize, event2->toHandle(), 0, nullptr, copyParams);

    EXPECT_FALSE(bcsSplit->events.getEventResources().packages.empty());

    context->freeMem(ptr);
    context->freeMem(reinterpret_cast<void *>(devAddress));
}

HWTEST2_F(AggregatedBcsSplitTests, givenCopyOffloadEnabledWhenAppendThenUseCopyQueue, IsAtLeastXeHpcCore) {
    if (device->getGfxCoreHelper().crossEngineCacheFlushRequired()) {
        GTEST_SKIP();
    }

    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    debugManager.flags.CopyOffloadWriteEngine.set(0);

    ze_result_t returnValue;
    auto computeCommandList = createCmdList(false);

    auto ptr = allocHostMem();

    ze_event_pool_desc_t eventPoolDesc = {.flags = ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP, .count = 1};
    ze_event_desc_t eventDesc = {};

    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, returnValue));

    auto cmdStream = computeCommandList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    auto computeTaskCount = computeCommandList->getCsr(false)->peekTaskCount();
    TaskCountType copyTaskCount = 0;
    if (computeCommandList->isDualStreamCopyOffloadOperation(true)) {
        copyTaskCount = computeCommandList->getCsr(true)->peekTaskCount();
    }

    computeCommandList->appendMemoryCopy(ptr, ptr, copySize, event->toHandle(), 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));
    auto itor = find<typename FamilyType::MI_FLUSH_DW *>(cmdList.begin(), cmdList.end());

    if (computeCommandList->isDualStreamCopyOffloadOperation(true)) {
        EXPECT_EQ(computeTaskCount, computeCommandList->getCsr(false)->peekTaskCount());
        EXPECT_EQ(copyTaskCount + 1, computeCommandList->getCsr(true)->peekTaskCount());

        EXPECT_NE(cmdList.end(), itor);
    } else {
        EXPECT_EQ(computeTaskCount + 1, computeCommandList->getCsr(false)->peekTaskCount());
        EXPECT_EQ(cmdList.end(), itor);
    }

    context->freeMem(ptr);
}

HWTEST_F(AggregatedBcsSplitTests, givenTransferDirectionWhenAskingIfSplitIsNeededThenReturnCorrectValue) {
    debugManager.flags.SplitBcsTransferDirectionMask.set(-1);

    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());

    for (auto transferDirection : {TransferDirection::localToLocal, TransferDirection::localToHost, TransferDirection::hostToLocal, TransferDirection::hostToHost, TransferDirection::remote}) {
        for (auto isRemoteRead : {false, true}) {
            bool required = cmdListHw->transferDirectionRequiresBcsSplit(transferDirection, isRemoteRead);
            EXPECT_EQ(transferDirection != TransferDirection::localToLocal, required);
        }
    }
}

HWTEST2_F(AggregatedBcsSplitTests, givenHostUsmWithCpuInaccessiblePoolWhenCheckingIfSplitIsNeededThenHostUsmIsTreatedAsSystemMemory, IsAtLeastXeHpcCore) {
    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());

    auto hostPtr = allocHostMem();
    auto devicePtr = allocDeviceMem(device);

    auto hostAllocData = driverHandle->getSvmAllocsManager()->getSVMAlloc(hostPtr);
    ASSERT_NE(nullptr, hostAllocData);
    static_cast<NEO::MemoryAllocation *>(hostAllocData->gpuAllocations.getDefaultGraphicsAllocation())->overrideMemoryPool(NEO::MemoryPool::systemCpuInaccessible);

    NEO::TransferDirection direction;
    EXPECT_TRUE(cmdListHw->isAppendSplitNeeded(devicePtr, hostPtr, copySize, direction));
    EXPECT_EQ(NEO::TransferDirection::hostToLocal, direction);

    EXPECT_TRUE(cmdListHw->isAppendSplitNeeded(hostPtr, devicePtr, copySize, direction));
    EXPECT_EQ(NEO::TransferDirection::localToHost, direction);

    context->freeMem(hostPtr);
    context->freeMem(devicePtr);
}

HWTEST2_F(AggregatedBcsSplitTests, givenAggregatedSplitModeCapWhenInitializingThenAggregatedModeInBcsSplitObjectMatchesCap, IsAtLeastXeHpcCore) {
    debugManager.flags.SplitBcsAggregatedEventsMode.set(-1);

    auto &caps = device->getNEODevice()->getRootDeviceEnvironmentRef().getMutableHardwareInfo()->caps;

    for (const bool aggregatedModeEnabled : {false, true}) {
        caps.bcsSplitAggregatedModeEnabled = aggregatedModeEnabled;

        BcsSplit bcsSplit(static_cast<L0::Device &>(*device));

        bcsSplit.setupDevice(cmdList->getCsr(false), false, false);

        EXPECT_EQ(aggregatedModeEnabled, bcsSplit.events.isAggregatedEventMode());

        bcsSplit.releaseResources(false);
    }
}

struct SingleH2DEngineAggregatedBcsSplitTests : public AggregatedBcsSplitTests {
    void SetUp() override {
        debugManager.flags.SplitBcsMaskH2D.set(0b10);
        AggregatedBcsSplitTests::SetUp();
    }

    template <typename FamilyType>
    void expectFullSplitIncrementInAggregatedEventAtomic(LinearStream &subCmdStream, size_t subOffset) {
        using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

        auto &packages = bcsSplit->events.getEventResources().packages;
        ASSERT_FALSE(packages.empty());
        auto aggregatedEventAddress = packages[0]->subcopyEvents[0]->getInOrderExecEventHelper().getBaseDeviceAddress();
        const auto expectedIncValue = static_cast<uint64_t>(device->getAggregatedCopyOffloadIncrementValue());

        GenCmdList genCmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, ptrOffset(subCmdStream.getCpuBase(), subOffset), (subCmdStream.getUsed() - subOffset)));

        bool miAtomicFound = false;
        for (auto itor = find<MI_ATOMIC *>(genCmdList.begin(), genCmdList.end()); itor != genCmdList.end(); itor = find<MI_ATOMIC *>(++itor, genCmdList.end())) {
            auto miAtomicCmd = genCmdCast<MI_ATOMIC *>(*itor);
            if (aggregatedEventAddress == miAtomicCmd->getMemoryAddress()) {
                EXPECT_EQ(getLowPart(expectedIncValue), miAtomicCmd->getOperand1DataDword0());
                EXPECT_EQ(getHighPart(expectedIncValue), miAtomicCmd->getOperand1DataDword1());
                miAtomicFound = true;
            }
        }
        EXPECT_TRUE(miAtomicFound);
    }
};

HWTEST2_F(SingleH2DEngineAggregatedBcsSplitTests, givenFewerEnginesUsedThanCreatedWhenSubCopySignalsAggregatedEventWithAtomicThenFullSplitIncrementIsProgrammed, IsAtLeastXeHpcCore) {
    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    if (cmdListHw->isUsingAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    ASSERT_EQ(1u, bcsSplit->h2dCmdLists.size());
    ASSERT_LT(bcsSplit->h2dCmdLists.size(), bcsSplit->cmdLists.size());

    auto hostPtr = allocHostMem();
    auto devicePtr = allocDeviceMem(device);

    auto subCmdList = static_cast<CommandListCoreFamily<FamilyType::gfxCoreFamily> *>(bcsSplit->h2dCmdLists[0]);
    auto subCmdStream = subCmdList->getCmdContainer().getCommandStream();
    auto subOffset = subCmdStream->getUsed();

    cmdListHw->appendMemoryCopy(devicePtr, hostPtr, copySize, nullptr, 0, nullptr, copyParams);

    expectFullSplitIncrementInAggregatedEventAtomic<FamilyType>(*subCmdStream, subOffset);

    context->freeMem(hostPtr);
    context->freeMem(devicePtr);
}

HWTEST2_F(SingleH2DEngineAggregatedBcsSplitTests, givenFewerEnginesUsedThanCreatedWhenRegionSubCopySignalsAggregatedEventWithAtomicThenFullSplitIncrementIsProgrammed, IsAtLeastXeHpcCore) {
    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    if (cmdListHw->isUsingAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    ASSERT_EQ(1u, bcsSplit->h2dCmdLists.size());
    ASSERT_LT(bcsSplit->h2dCmdLists.size(), bcsSplit->cmdLists.size());

    auto hostPtr = allocHostMem();
    auto devicePtr = allocDeviceMem(device);

    auto subCmdList = static_cast<CommandListCoreFamily<FamilyType::gfxCoreFamily> *>(bcsSplit->h2dCmdLists[0]);
    auto subCmdStream = subCmdList->getCmdContainer().getCommandStream();
    auto subOffset = subCmdStream->getUsed();

    ze_copy_region_t region = {0, 0, 0, static_cast<uint32_t>(copySize), 1, 1};
    cmdListHw->appendMemoryCopyRegion(devicePtr, &region, 0, 0, hostPtr, &region, 0, 0, nullptr, 0, nullptr, copyParams);

    expectFullSplitIncrementInAggregatedEventAtomic<FamilyType>(*subCmdStream, subOffset);

    context->freeMem(hostPtr);
    context->freeMem(devicePtr);
}

HWTEST2_F(AggregatedBcsSplitTests, whenObtainCalledThenAggregatedEventsCreated, IsAtLeastXeHpcCore) {
    auto &eventResources = bcsSplit->events.getEventResources();
    EXPECT_EQ(0u, eventResources.packages.size());
    EXPECT_TRUE(bcsSplit->events.isAggregatedEventMode());

    const auto deviceIncValue = static_cast<uint64_t>(device->getAggregatedCopyOffloadIncrementValue());
    const auto subCopySplitValue = deviceIncValue / static_cast<uint64_t>(bcsSplit->cmdLists.size());

    for (size_t i = 0; i < 8; i++) {
        auto package = bcsSplit->events.obtainForImmediateSplit(context, 123);
        ASSERT_NE(nullptr, package);
        EXPECT_EQ(package, eventResources.packages[i].get());

        auto subcopyEvent = eventResources.packages[i]->subcopyEvents[0];
        EXPECT_EQ(0u, *subcopyEvent->getInOrderExecEventHelper().getBaseHostCpuAddress());
        EXPECT_FALSE(subcopyEvent->isSignalScope(ZE_EVENT_SCOPE_FLAG_HOST));
        EXPECT_TRUE(subcopyEvent->isSignalScope(ZE_EVENT_SCOPE_FLAG_DEVICE));
        EXPECT_EQ(subCopySplitValue, subcopyEvent->getInOrderIncrementValue(1));
        EXPECT_EQ(deviceIncValue, subcopyEvent->getInOrderExecBaseSignalValue());

        auto markerEvent = eventResources.packages[i]->marker;
        EXPECT_TRUE(markerEvent->isCounterBased());
        EXPECT_TRUE(markerEvent->isSignalScope(ZE_EVENT_SCOPE_FLAG_HOST));
        EXPECT_FALSE(markerEvent->isSignalScope(ZE_EVENT_SCOPE_FLAG_DEVICE));

        // already reserved for this obtainForImmediateSplit() call
        EXPECT_EQ(ZE_RESULT_NOT_READY, markerEvent->queryStatus(0));
        EXPECT_EQ(nullptr, eventResources.packages[i]->barrier);
        EXPECT_EQ(8u, eventResources.packages.size());
        EXPECT_EQ(1u, eventResources.allocsForAggregatedEvents.size());
    }

    auto package = bcsSplit->events.obtainForImmediateSplit(context, 123);
    ASSERT_NE(nullptr, package);
    EXPECT_EQ(package, eventResources.packages[8].get());
    EXPECT_EQ(16u, eventResources.packages.size());
    EXPECT_EQ(1u, eventResources.allocsForAggregatedEvents.size());

    for (size_t i = 0; i < 16; i++) {
        EXPECT_EQ(0u, *eventResources.packages[i]->subcopyEvents[0]->getInOrderExecEventHelper().getBaseHostCpuAddress());

        if (i <= 8) {
            EXPECT_EQ(ZE_RESULT_NOT_READY, eventResources.packages[i]->marker->queryStatus(0));
        } else {
            EXPECT_EQ(ZE_RESULT_SUCCESS, eventResources.packages[i]->marker->queryStatus(0));
        }
    }

    bcsSplit->events.resetAggregatedEventState(*eventResources.packages[1], true, false);

    package = bcsSplit->events.obtainForImmediateSplit(context, 123);
    ASSERT_NE(nullptr, package);
    EXPECT_EQ(package, eventResources.packages[1].get());
    EXPECT_EQ(16u, eventResources.packages.size());
    EXPECT_EQ(1u, eventResources.allocsForAggregatedEvents.size());

    for (auto &splitPackage : eventResources.packages) {
        auto event = splitPackage->subcopyEvents[0];
        EXPECT_TRUE(event->isCounterBased());
        EXPECT_EQ(subCopySplitValue, event->getInOrderIncrementValue(1));
        EXPECT_EQ(deviceIncValue, event->getInOrderExecBaseSignalValue());
    }
}

HWTEST2_F(AggregatedBcsSplitTests, givenMultipleEventsWhenObtainIsCalledTheAssignNewDeviceAlloc, IsAtLeastXeHpcCore) {
    auto &eventResources = bcsSplit->events.getEventResources();

    auto package = bcsSplit->events.obtainForImmediateSplit(context, 123);
    EXPECT_EQ(8u, eventResources.packages.size());
    ASSERT_EQ(1u, eventResources.allocsForAggregatedEvents.size());
    auto alloc = eventResources.allocsForAggregatedEvents[0];

    for (size_t i = 0; i < eventResources.packages.size(); i++) {
        auto subcopyEvent = eventResources.packages[i]->subcopyEvents[0];
        EXPECT_EQ(castToUint64(ptrOffset(alloc, (MemoryConstants::cacheLineSize * i))), subcopyEvent->getInOrderExecEventHelper().getBaseDeviceAddress());
        EXPECT_EQ(ptrOffset(alloc, (MemoryConstants::cacheLineSize * i)), subcopyEvent->getInOrderExecEventHelper().getBaseHostCpuAddress());
        EXPECT_EQ(subcopyEvent->getInOrderExecEventHelper().getBaseDeviceAddress(), subcopyEvent->getInOrderExecEventHelper().getBaseHostGpuAddress());
    }

    auto &mutableEventResources = const_cast<BcsSplitParams::EventsResources &>(eventResources);

    mutableEventResources.currentAggregatedAllocOffset = MemoryConstants::pageSize64k - (MemoryConstants::cacheLineSize - 1);

    while (eventResources.packages.size() == 8) {
        package = bcsSplit->events.obtainForImmediateSplit(context, 123);
    }

    EXPECT_EQ(16u, eventResources.packages.size());
    EXPECT_EQ(package, eventResources.packages[8].get());

    ASSERT_EQ(2u, eventResources.allocsForAggregatedEvents.size());
    auto alloc2 = eventResources.allocsForAggregatedEvents[1];

    for (size_t i = 0; i < 8; i++) {
        auto subcopyEvent = eventResources.packages[i]->subcopyEvents[0];
        EXPECT_EQ(castToUint64(ptrOffset(alloc, (MemoryConstants::cacheLineSize * i))), subcopyEvent->getInOrderExecEventHelper().getBaseDeviceAddress());
        EXPECT_EQ(ptrOffset(alloc, (MemoryConstants::cacheLineSize * i)), subcopyEvent->getInOrderExecEventHelper().getBaseHostCpuAddress());
        EXPECT_EQ(subcopyEvent->getInOrderExecEventHelper().getBaseDeviceAddress(), subcopyEvent->getInOrderExecEventHelper().getBaseHostGpuAddress());
    }

    for (size_t i = 8; i < 16; i++) {
        auto offset = MemoryConstants::cacheLineSize * (i - 8);

        auto subcopyEvent = eventResources.packages[i]->subcopyEvents[0];
        EXPECT_EQ(castToUint64(ptrOffset(alloc2, offset)), subcopyEvent->getInOrderExecEventHelper().getBaseDeviceAddress());
        EXPECT_EQ(ptrOffset(alloc2, offset), subcopyEvent->getInOrderExecEventHelper().getBaseHostCpuAddress());
        EXPECT_EQ(subcopyEvent->getInOrderExecEventHelper().getBaseDeviceAddress(), subcopyEvent->getInOrderExecEventHelper().getBaseHostGpuAddress());
    }
}

HWTEST2_F(AggregatedBcsSplitTests, givenMarkerEventWhenCheckingCompletionThenResetItsState, IsAtLeastXeHpcCore) {
    auto ptr = allocHostMem();

    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    *cmdListHw->inOrderExecInfo->getBaseHostAddress(0) = 0;

    cmdListHw->appendMemoryCopy(ptr, ptr, copySize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(cmdListHw->inOrderExecInfo->getCounterValue(), bcsSplit->events.getEventResources().packages[0]->marker->getInOrderExecBaseSignalValue());

    cmdListHw->appendMemoryCopy(ptr, ptr, copySize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(cmdListHw->inOrderExecInfo->getCounterValue(), bcsSplit->events.getEventResources().packages[1]->marker->getInOrderExecBaseSignalValue());
    *cmdListHw->inOrderExecInfo->getBaseHostAddress(0) = 2;

    cmdListHw->appendMemoryCopy(ptr, ptr, copySize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(cmdListHw->inOrderExecInfo->getCounterValue(), bcsSplit->events.getEventResources().packages[0]->marker->getInOrderExecBaseSignalValue());

    context->freeMem(ptr);

    *cmdListHw->inOrderExecInfo->getBaseHostAddress(0) = 3;
}

HWTEST2_F(AggregatedBcsSplitTests, givenUserPtrWhenAppendCalledThenCreateOnlyOneTempAlloc, IsAtLeastXeHpcCore) {
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    auto ptr = allocHostMem();
    uint64_t hostPtr = 0;

    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());

    auto &tempAllocList = MockAllocationsList::whiteboxCast(device->getNEODevice()->getMemoryManager()->getTemporaryAllocationsList());

    auto countElements = [&tempAllocList]() {
        return static_cast<uint32_t>(tempAllocList.peekSize());
    };

    EXPECT_EQ(0u, countElements());

    cmdListHw->appendMemoryCopy(ptr, &hostPtr, copySize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(1u, countElements());

    cmdListHw->hostSynchronize(1, true);
    EXPECT_EQ(0u, countElements());

    ze_copy_region_t region = {0, 0, 0, static_cast<uint32_t>(copySize), 1, 1};
    cmdListHw->appendMemoryCopyRegion(ptr, &region, 0, 0, &hostPtr, &region, 0, 0, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(1u, countElements());

    context->freeMem(ptr);
}

HWTEST2_F(AggregatedBcsSplitTests, givenNonUsmHostPtrValidForStagingWhenAppendingCopyToDeviceMemoryThenStagingIsUsedInsteadOfSplit, IsAtLeastXeHpcCore) {
    debugManager.flags.EnableCopyWithStagingBuffers.set(1);
    ASSERT_FALSE(bcsSplit->cmdLists.empty());

    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    cmdListHw->copyThroughLockedPtrEnabled = false;

    auto devicePtr = allocDeviceMem(device);
    auto hostBuffer = std::make_unique<uint8_t[]>(copySize + MemoryConstants::cacheLineSize);
    auto hostPtr = ptrOffset(hostBuffer.get(), MemoryConstants::cacheLineSize);

    auto &tempAllocList = MockAllocationsList::whiteboxCast(device->getNEODevice()->getMemoryManager()->getTemporaryAllocationsList());

    auto getSplitCmdListsUsedSpace = [this]() {
        size_t usedSpace = 0;
        for (auto subCmdList : bcsSplit->cmdLists) {
            usedSpace += subCmdList->getCmdContainer().getCommandStream()->getUsed();
        }
        return usedSpace;
    };

    NEO::TransferDirection direction;
    EXPECT_TRUE(cmdListHw->isAppendSplitNeeded(devicePtr, hostPtr, copySize, direction));

    auto splitUsedSpaceBefore = getSplitCmdListsUsedSpace();
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdListHw->appendMemoryCopy(devicePtr, hostPtr, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(splitUsedSpaceBefore, getSplitCmdListsUsedSpace());
    EXPECT_EQ(0u, tempAllocList.peekSize());

    context->freeMem(devicePtr);
}

HWTEST2_F(AggregatedBcsSplitTests, givenFullCmdBufferWhenAppendCalledThenAllocateNewBuffer, IsAtLeastXeHpcCore) {
    auto ptr = allocHostMem();

    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());

    cmdListHw->appendMemoryCopy(ptr, ptr, copySize, nullptr, 0, nullptr, copyParams);

    std::vector<void *> cmdBuffers;

    for (auto cmdList : bcsSplit->cmdLists) {
        auto cmdStream = cmdList->getCmdContainer().getCommandStream();
        cmdStream->getSpace(cmdStream->getAvailableSpace());
        cmdBuffers.push_back(cmdStream->getCpuBase());
    }

    cmdListHw->appendMemoryCopy(ptr, ptr, copySize, nullptr, 0, nullptr, copyParams);

    for (size_t i = 0; i < bcsSplit->cmdLists.size(); i++) {
        auto cmdStream = bcsSplit->cmdLists[i]->getCmdContainer().getCommandStream();
        EXPECT_NE(cmdBuffers[i], cmdStream->getCpuBase());
    }

    context->freeMem(ptr);
}

struct BcsSplitTestable : public BcsSplit {
    using BcsSplit::BcsSplit;
    using BcsSplit::clientCount;
    using BcsSplit::collectRegularCsrs;
    using BcsSplit::splitSettings;
};

HWTEST2_F(AggregatedBcsSplitTests, givenNoHighPrioritySecondaryEnginesWhenSetupDeviceWithHighPriorityThenFailWithoutCreatingCmdListsOrTakingClientReference, IsAtLeastXe2HpgCore) {
    BcsSplitTestable testedBcsSplit(static_cast<L0::Device &>(*device));

    EXPECT_FALSE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, true));
    EXPECT_EQ(0u, testedBcsSplit.clientCount);
    EXPECT_TRUE(testedBcsSplit.cmdLists.empty());
    EXPECT_TRUE(testedBcsSplit.hpCmdLists.empty());

    EXPECT_TRUE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, false));
    EXPECT_EQ(1u, testedBcsSplit.clientCount);
    EXPECT_EQ(expectedEnginesCount, testedBcsSplit.cmdLists.size());

    testedBcsSplit.releaseResources(false);
    EXPECT_TRUE(testedBcsSplit.cmdLists.empty());
}

HWTEST2_F(AggregatedBcsSplitTests, givenMultipleBcsSplitClientsNotDestroyedWhenDeviceBcsSplitResourcesAreReleasedThenAllResourcesAreReleasedAndFurtherReleasesAreIgnored, IsAtLeastXeHpcCore) {
    auto testedBcsSplit = static_cast<BcsSplitTestable *>(bcsSplit);
    auto &eventResources = testedBcsSplit->events.getEventResources();

    auto cmdList2 = createCmdList(true);
    EXPECT_EQ(2u, testedBcsSplit->clientCount);

    ASSERT_NE(nullptr, testedBcsSplit->events.obtainForImmediateSplit(context, 123));
    EXPECT_EQ(1u, eventResources.allocsForAggregatedEvents.size());

    device->bcsSplitReleaseResources();
    EXPECT_EQ(0u, testedBcsSplit->clientCount);
    EXPECT_TRUE(testedBcsSplit->cmdLists.empty());
    EXPECT_TRUE(eventResources.packages.empty());
    EXPECT_TRUE(eventResources.allocsForAggregatedEvents.empty());

    cmdList2.reset();
    EXPECT_EQ(0u, testedBcsSplit->clientCount);
}

HWTEST2_F(AggregatedBcsSplitTests, givenHighPriorityQueuesNotSupportedWhenSetupDeviceWithHighPriorityThenOnlyRegularSplitCmdListsAreCreatedAndSelected, IsXeHpcCore) {
    BcsSplitTestable testedBcsSplit(static_cast<L0::Device &>(*device));

    EXPECT_TRUE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, true));
    EXPECT_EQ(expectedEnginesCount, testedBcsSplit.cmdLists.size());
    EXPECT_TRUE(testedBcsSplit.hpCmdLists.empty());

    const size_t size = expectedEnginesCount * MemoryConstants::gigaByte;
    EXPECT_EQ(testedBcsSplit.cmdLists.size(), testedBcsSplit.getCmdListsForSplit(TransferDirection::hostToHost, size, true).size());

    testedBcsSplit.releaseResources(false);
}

struct HighPriorityBcsSplitTests : public AggregatedBcsSplitTests {
    static constexpr uint32_t splitEnginesMask = 0b11110;

    void SetUp() override {
        debugManager.flags.ContextGroupSize.set(8);
        debugManager.flags.ExperimentalUseSecondaryContextForInternalEngine.set(0);
        debugManager.flags.SplitBcsMaskH2D.set(splitEnginesMask);
        debugManager.flags.SplitBcsMaskD2H.set(splitEnginesMask);
        skipHpBcsInitialization = 1;
        AggregatedBcsSplitTests::SetUp();
    }

    std::vector<NEO::SecondaryContexts *> getSplitSecondaryContexts() {
        std::vector<NEO::SecondaryContexts *> splitSecondaryContexts;
        auto &secondaryEngines = static_cast<NEO::MockDevice *>(device->getNEODevice())->secondaryEngines;
        for (uint32_t engineId = 0; engineId < NEO::bcsInfoMaskSize; engineId++) {
            if (!(splitEnginesMask & (1u << engineId))) {
                continue;
            }
            auto it = secondaryEngines.find(NEO::EngineHelpers::getBcsEngineAtIdx(engineId));
            splitSecondaryContexts.push_back(it == secondaryEngines.end() ? nullptr : &it->second);
        }
        return splitSecondaryContexts;
    }

    bool highPrioritySecondaryEnginesAvailable() {
        auto splitSecondaryContexts = getSplitSecondaryContexts();
        return std::all_of(splitSecondaryContexts.begin(), splitSecondaryContexts.end(), [](NEO::SecondaryContexts *secondaryContexts) {
            return secondaryContexts && secondaryContexts->highPriorityEnginesTotal != 0;
        });
    }

    std::vector<uint32_t> getSplitSecondaryCsrsOwningQueueCounts() {
        std::vector<uint32_t> owningQueueCounts;
        for (auto secondaryContexts : getSplitSecondaryContexts()) {
            for (auto &engine : secondaryContexts->engines) {
                owningQueueCounts.push_back(engine.commandStreamReceiver->getOwningQueueCount());
            }
        }
        return owningQueueCounts;
    }
};

HWTEST2_F(HighPriorityBcsSplitTests, givenHighPriorityRequestedWhenSetupDeviceThenHighPrioritySplitCmdListsAreCreatedOnHighPriorityCsrs, IsAtLeastXe2HpgCore) {
    ASSERT_TRUE(highPrioritySecondaryEnginesAvailable());

    BcsSplitTestable testedBcsSplit(static_cast<L0::Device &>(*device));

    const auto owningQueueCountsBeforeSetup = getSplitSecondaryCsrsOwningQueueCounts();

    EXPECT_TRUE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, true));
    EXPECT_EQ(1u, testedBcsSplit.clientCount);

    ASSERT_EQ(expectedEnginesCount, testedBcsSplit.cmdLists.size());
    ASSERT_EQ(expectedEnginesCount, testedBcsSplit.hpCmdLists.size());

    std::vector<NEO::CommandStreamReceiver *> hpCsrs;
    for (auto hpCmdList : testedBcsSplit.hpCmdLists) {
        hpCsrs.push_back(hpCmdList->getCsr(false));
        EXPECT_EQ(1u, hpCsrs.back()->getOwningQueueCount());
    }

    for (uint32_t i = 0; i < expectedEnginesCount; i++) {
        auto &regularOsContext = testedBcsSplit.cmdLists[i]->getCsr(false)->getOsContext();
        auto &hpOsContext = testedBcsSplit.hpCmdLists[i]->getCsr(false)->getOsContext();

        EXPECT_FALSE(regularOsContext.isHighPriority());
        EXPECT_TRUE(hpOsContext.isHighPriority());
        EXPECT_EQ(regularOsContext.getEngineType(), hpOsContext.getEngineType());
    }

    EXPECT_TRUE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, true));
    EXPECT_EQ(2u, testedBcsSplit.clientCount);
    EXPECT_EQ(expectedEnginesCount, testedBcsSplit.hpCmdLists.size());

    testedBcsSplit.releaseResources(false);
    EXPECT_EQ(expectedEnginesCount, testedBcsSplit.hpCmdLists.size());
    for (auto hpCsr : hpCsrs) {
        EXPECT_EQ(1u, hpCsr->getOwningQueueCount());
    }

    testedBcsSplit.releaseResources(false);
    EXPECT_TRUE(testedBcsSplit.cmdLists.empty());
    EXPECT_TRUE(testedBcsSplit.hpCmdLists.empty());
    EXPECT_TRUE(testedBcsSplit.hpH2dCmdLists.empty());
    EXPECT_TRUE(testedBcsSplit.hpD2hCmdLists.empty());
    EXPECT_EQ(owningQueueCountsBeforeSetup, getSplitSecondaryCsrsOwningQueueCounts());
}

HWTEST2_F(HighPriorityBcsSplitTests, givenFewerHighPrioritySecondaryEnginesThanRequiredWhenSetupDeviceWithHighPriorityThenAcquiredHighPriorityCsrsAreReleased, IsAtLeastXe2HpgCore) {
    ASSERT_TRUE(highPrioritySecondaryEnginesAvailable());

    BcsSplitTestable testedBcsSplit(static_cast<L0::Device &>(*device));
    ASSERT_TRUE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, false));

    const auto owningQueueCountsBeforeHighPrioritySetup = getSplitSecondaryCsrsOwningQueueCounts();

    debugManager.flags.SplitBcsRequiredEnginesCount.set(expectedEnginesCount + 1);
    EXPECT_FALSE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, true));
    EXPECT_EQ(1u, testedBcsSplit.clientCount);
    EXPECT_TRUE(testedBcsSplit.hpCmdLists.empty());
    EXPECT_EQ(owningQueueCountsBeforeHighPrioritySetup, getSplitSecondaryCsrsOwningQueueCounts());

    debugManager.flags.SplitBcsRequiredEnginesCount.set(expectedEnginesCount);
    ASSERT_TRUE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, true));
    ASSERT_EQ(expectedEnginesCount, testedBcsSplit.hpCmdLists.size());
    for (auto hpCmdList : testedBcsSplit.hpCmdLists) {
        EXPECT_EQ(1u, hpCmdList->getCsr(false)->getOwningQueueCount());
    }

    testedBcsSplit.releaseResources(false);
    testedBcsSplit.releaseResources(false);
}

HWTEST2_F(HighPriorityBcsSplitTests, givenHighPrioritySplitWhenGettingCmdListsForSplitThenHighPriorityCmdListsAreSelectedOnlyForHighPriority, IsAtLeastXe2HpgCore) {
    ASSERT_TRUE(highPrioritySecondaryEnginesAvailable());

    BcsSplit testedBcsSplit(static_cast<L0::Device &>(*device));
    ASSERT_TRUE(testedBcsSplit.setupDevice(cmdList->getCsr(false), false, true));

    auto contains = [](const std::vector<L0::CommandList *> &cmdLists, L0::CommandList *cmdList) {
        return std::find(cmdLists.begin(), cmdLists.end(), cmdList) != cmdLists.end();
    };

    const size_t size = expectedEnginesCount * MemoryConstants::gigaByte;

    for (auto queue : testedBcsSplit.getCmdListsForSplit(TransferDirection::hostToLocal, size, true)) {
        EXPECT_TRUE(contains(testedBcsSplit.hpH2dCmdLists, queue));
    }
    for (auto queue : testedBcsSplit.getCmdListsForSplit(TransferDirection::localToHost, size, true)) {
        EXPECT_TRUE(contains(testedBcsSplit.hpD2hCmdLists, queue));
    }
    for (auto queue : testedBcsSplit.getCmdListsForSplit(TransferDirection::hostToHost, size, true)) {
        EXPECT_TRUE(contains(testedBcsSplit.hpCmdLists, queue));
    }
    for (auto queue : testedBcsSplit.getCmdListsForSplit(TransferDirection::hostToLocal, size, false)) {
        EXPECT_TRUE(contains(testedBcsSplit.h2dCmdLists, queue));
    }
    for (auto queue : testedBcsSplit.getCmdListsForSplit(TransferDirection::localToHost, size, false)) {
        EXPECT_TRUE(contains(testedBcsSplit.d2hCmdLists, queue));
    }
    for (auto queue : testedBcsSplit.getCmdListsForSplit(TransferDirection::hostToHost, size, false)) {
        EXPECT_TRUE(contains(testedBcsSplit.cmdLists, queue));
    }

    testedBcsSplit.releaseResources(false);
}

HWTEST2_F(HighPriorityBcsSplitTests, givenHighPriorityImmediateCmdListWithBcsSplitWhenAppendingCopyThenHighPrioritySplitCmdListsAreUsed, IsAtLeastXe2HpgCore) {
    ASSERT_TRUE(highPrioritySecondaryEnginesAvailable());

    ze_result_t returnValue;
    ze_command_queue_desc_t desc = {};
    desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    desc.ordinal = queryCopyOrdinal();
    desc.priority = ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH;

    DestroyableZeUniquePtr<L0::CommandList> hpCmdList(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::copy, returnValue));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    *hpCmdList->getInOrderExecInfo()->getBaseHostAddress(0) = std::numeric_limits<uint64_t>::max();

    auto hpCmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(hpCmdList.get());
    ASSERT_TRUE(hpCmdListHw->isBcsSplitEnabled());

    ASSERT_EQ(expectedEnginesCount, bcsSplit->hpCmdLists.size());

    std::vector<TaskCountType> regularTaskCounts;
    std::vector<TaskCountType> hpTaskCounts;
    for (uint32_t i = 0; i < expectedEnginesCount; i++) {
        regularTaskCounts.push_back(bcsSplit->cmdLists[i]->getCsr(false)->peekTaskCount());
        hpTaskCounts.push_back(bcsSplit->hpCmdLists[i]->getCsr(false)->peekTaskCount());
    }

    auto hostPtr = allocHostMem();
    auto devicePtr = allocDeviceMem(device);

    hpCmdListHw->appendMemoryCopy(devicePtr, hostPtr, copySize, nullptr, 0, nullptr, copyParams);

    uint32_t usedHpEngines = 0;
    for (uint32_t i = 0; i < expectedEnginesCount; i++) {
        EXPECT_EQ(regularTaskCounts[i], bcsSplit->cmdLists[i]->getCsr(false)->peekTaskCount());
        if (bcsSplit->hpCmdLists[i]->getCsr(false)->peekTaskCount() > hpTaskCounts[i]) {
            usedHpEngines++;
        }
    }
    EXPECT_NE(0u, usedHpEngines);

    context->freeMem(hostPtr);
    context->freeMem(devicePtr);
}

template <GFXCORE_FAMILY gfxCoreFamily>
DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>> createClosedRecordedBcsSplitCmdList(L0::Device *device, BcsSplit &bcsSplit) {
    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>> cmdList(static_cast<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>> *>(
        CommandList::create(device, NEO::EngineGroupType::copy, ZE_COMMAND_LIST_FLAG_IN_ORDER, returnValue, false)));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    EXPECT_EQ(BcsSplitParams::BcsSplitMode::recorded, cmdList->bcsSplitMode);

    const auto splitCmdListsCount = bcsSplit.cmdLists.size();
    cmdList->getRegularCmdListsForSplit(splitCmdListsCount, 1, splitCmdListsCount);
    EXPECT_EQ(splitCmdListsCount, cmdList->subCmdListsForRecordedBcsSplit.size());
    cmdList->close();

    return cmdList;
}

DestroyableZeUniquePtr<L0::CommandQueue> createCopyQueue(L0::Device *device, uint32_t copyOrdinal, ze_command_queue_priority_t priority, const ze_queue_priority_desc_t *priorityDesc) {
    ze_command_queue_desc_t queueDesc = {};
    queueDesc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
    queueDesc.pNext = priorityDesc;
    queueDesc.ordinal = copyOrdinal;
    queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    queueDesc.priority = priority;

    ze_command_queue_handle_t queueHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, device->createCommandQueue(&queueDesc, &queueHandle));
    return DestroyableZeUniquePtr<L0::CommandQueue>(L0::CommandQueue::fromHandle(queueHandle));
}

DestroyableZeUniquePtr<L0::CommandQueue> createCopyQueueWithPriority(L0::Device *device, uint32_t copyOrdinal, ze_command_queue_priority_t priority) {
    return createCopyQueue(device, copyOrdinal, priority, nullptr);
}

DestroyableZeUniquePtr<L0::CommandQueue> createCopyQueueWithPriorityLevel(L0::Device *device, uint32_t copyOrdinal, int priorityLevel) {
    ze_queue_priority_desc_t priorityDesc = {};
    priorityDesc.stype = ZE_STRUCTURE_TYPE_QUEUE_PRIORITY_DESC;
    priorityDesc.priority = priorityLevel;
    return createCopyQueue(device, copyOrdinal, ZE_COMMAND_QUEUE_PRIORITY_NORMAL, &priorityDesc);
}

void executeOnQueue(L0::CommandQueue *queue, L0::CommandList *cmdList) {
    ASSERT_NE(nullptr, queue);
    auto cmdListHandle = cmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, queue->executeCommandLists(1u, &cmdListHandle, nullptr, internalOptions));
}

std::vector<TaskCountType> getSplitCsrsTaskCounts(const std::vector<L0::CommandList *> &splitCmdLists) {
    std::vector<TaskCountType> taskCounts;
    for (auto splitCmdList : splitCmdLists) {
        taskCounts.push_back(splitCmdList->getCsr(false)->peekTaskCount());
    }
    return taskCounts;
}

void expectAllTaskCountsIncreased(const std::vector<TaskCountType> &taskCountsBefore, const std::vector<TaskCountType> &taskCountsAfter) {
    ASSERT_EQ(taskCountsBefore.size(), taskCountsAfter.size());
    for (size_t i = 0; i < taskCountsBefore.size(); i++) {
        EXPECT_GT(taskCountsAfter[i], taskCountsBefore[i]);
    }
}

HWTEST2_F(HighPriorityBcsSplitTests, givenRecordedBcsSplitRegularCmdListWhenExecutedOnQueuesWithNegativePriorityLevelAndHighPriorityThenHighPrioritySplitCmdListsAreCreatedOnceAndUsed, IsAtLeastXe2HpgCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    ASSERT_TRUE(highPrioritySecondaryEnginesAvailable());

    auto testedBcsSplit = static_cast<BcsSplitTestable *>(bcsSplit);
    auto regularCmdList = createClosedRecordedBcsSplitCmdList<FamilyType::gfxCoreFamily>(device, *bcsSplit);
    EXPECT_TRUE(bcsSplit->hpCmdLists.empty());

    const auto clientCountBeforeExecute = testedBcsSplit->clientCount;
    const auto regularTaskCountsBeforeExecute = getSplitCsrsTaskCounts(bcsSplit->cmdLists);

    auto priorityLevelQueue = createCopyQueueWithPriorityLevel(device, queryCopyOrdinal(), -1);
    executeOnQueue(priorityLevelQueue.get(), regularCmdList.get());

    ASSERT_EQ(expectedEnginesCount, bcsSplit->hpCmdLists.size());
    EXPECT_EQ(clientCountBeforeExecute, testedBcsSplit->clientCount);
    EXPECT_EQ(regularTaskCountsBeforeExecute, getSplitCsrsTaskCounts(bcsSplit->cmdLists));
    for (auto hpCmdList : bcsSplit->hpCmdLists) {
        EXPECT_TRUE(hpCmdList->getCsr(false)->getOsContext().isHighPriority());
        EXPECT_NE(0u, hpCmdList->getCsr(false)->peekTaskCount());
    }

    const auto hpCmdListsAfterFirstExecute = bcsSplit->hpCmdLists;
    const auto hpTaskCountsBeforeSecondExecute = getSplitCsrsTaskCounts(bcsSplit->hpCmdLists);

    auto highPriorityQueue = createCopyQueueWithPriority(device, queryCopyOrdinal(), ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH);
    executeOnQueue(highPriorityQueue.get(), regularCmdList.get());

    EXPECT_EQ(hpCmdListsAfterFirstExecute, bcsSplit->hpCmdLists);
    expectAllTaskCountsIncreased(hpTaskCountsBeforeSecondExecute, getSplitCsrsTaskCounts(bcsSplit->hpCmdLists));
    EXPECT_EQ(regularTaskCountsBeforeExecute, getSplitCsrsTaskCounts(bcsSplit->cmdLists));
}

HWTEST2_F(HighPriorityBcsSplitTests, givenRecordedBcsSplitRegularCmdListWhenExecutedOnNormalPriorityQueuesThenRegularSplitCmdListsAreUsed, IsAtLeastXe2HpgCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto regularCmdList = createClosedRecordedBcsSplitCmdList<FamilyType::gfxCoreFamily>(device, *bcsSplit);

    auto normalPriorityQueue = createCopyQueueWithPriority(device, queryCopyOrdinal(), ZE_COMMAND_QUEUE_PRIORITY_NORMAL);
    auto nonNegativePriorityLevelQueue = createCopyQueueWithPriorityLevel(device, queryCopyOrdinal(), 0);

    for (auto queue : {normalPriorityQueue.get(), nonNegativePriorityLevelQueue.get()}) {
        const auto regularTaskCountsBeforeExecute = getSplitCsrsTaskCounts(bcsSplit->cmdLists);

        executeOnQueue(queue, regularCmdList.get());

        EXPECT_TRUE(bcsSplit->hpCmdLists.empty());
        expectAllTaskCountsIncreased(regularTaskCountsBeforeExecute, getSplitCsrsTaskCounts(bcsSplit->cmdLists));
    }
}

HWTEST2_F(HighPriorityBcsSplitTests, givenHighPrioritySplitCmdListsCountDifferentThanRegularWhenRecordedBcsSplitRegularCmdListExecutedOnHighPriorityQueueThenRegularSplitCmdListsAreUsed, IsAtLeastXe2HpgCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    ASSERT_TRUE(highPrioritySecondaryEnginesAvailable());

    auto regularCmdList = createClosedRecordedBcsSplitCmdList<FamilyType::gfxCoreFamily>(device, *bcsSplit);
    auto highPriorityQueue = createCopyQueueWithPriority(device, queryCopyOrdinal(), ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH);
    executeOnQueue(highPriorityQueue.get(), regularCmdList.get());
    ASSERT_EQ(expectedEnginesCount, bcsSplit->hpCmdLists.size());

    auto removedHpCmdList = bcsSplit->hpCmdLists.back();
    bcsSplit->hpCmdLists.pop_back();

    const auto regularTaskCountsBeforeExecute = getSplitCsrsTaskCounts(bcsSplit->cmdLists);
    const auto hpTaskCountsBeforeExecute = getSplitCsrsTaskCounts(bcsSplit->hpCmdLists);

    executeOnQueue(highPriorityQueue.get(), regularCmdList.get());

    expectAllTaskCountsIncreased(regularTaskCountsBeforeExecute, getSplitCsrsTaskCounts(bcsSplit->cmdLists));
    EXPECT_EQ(hpTaskCountsBeforeExecute, getSplitCsrsTaskCounts(bcsSplit->hpCmdLists));

    bcsSplit->hpCmdLists.push_back(removedHpCmdList);
}

HWTEST2_F(HighPriorityBcsSplitTests, givenHighPrioritySplitCsrsCollectionFailedWhenRecordedBcsSplitRegularCmdListExecutedOnHighPriorityQueueAgainThenCollectionIsNotRetried, IsAtLeastXe2HpgCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    ASSERT_TRUE(highPrioritySecondaryEnginesAvailable());

    auto testedBcsSplit = static_cast<BcsSplitTestable *>(bcsSplit);
    auto regularCmdList = createClosedRecordedBcsSplitCmdList<FamilyType::gfxCoreFamily>(device, *bcsSplit);
    auto highPriorityQueue = createCopyQueueWithPriority(device, queryCopyOrdinal(), ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH);

    const auto owningQueueCountsBeforeExecute = getSplitSecondaryCsrsOwningQueueCounts();

    testedBcsSplit->splitSettings.minRequiredTotalCsrCount = expectedEnginesCount + 1;
    executeOnQueue(highPriorityQueue.get(), regularCmdList.get());

    EXPECT_TRUE(bcsSplit->hpCmdLists.empty());
    EXPECT_EQ(owningQueueCountsBeforeExecute, getSplitSecondaryCsrsOwningQueueCounts());

    testedBcsSplit->splitSettings.minRequiredTotalCsrCount = expectedEnginesCount;
    const auto regularTaskCountsBeforeSecondExecute = getSplitCsrsTaskCounts(bcsSplit->cmdLists);

    executeOnQueue(highPriorityQueue.get(), regularCmdList.get());

    EXPECT_TRUE(bcsSplit->hpCmdLists.empty());
    EXPECT_EQ(owningQueueCountsBeforeExecute, getSplitSecondaryCsrsOwningQueueCounts());
    expectAllTaskCountsIncreased(regularTaskCountsBeforeSecondExecute, getSplitCsrsTaskCounts(bcsSplit->cmdLists));
}

HWTEST2_F(AggregatedBcsSplitTests, givenNoHighPrioritySecondaryEnginesWhenRecordedBcsSplitRegularCmdListExecutedOnHighPriorityQueueThenRegularSplitCmdListsAreUsed, IsAtLeastXe2HpgCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto regularCmdList = createClosedRecordedBcsSplitCmdList<FamilyType::gfxCoreFamily>(device, *bcsSplit);
    const auto regularTaskCountsBeforeExecute = getSplitCsrsTaskCounts(bcsSplit->cmdLists);

    auto highPriorityQueue = createCopyQueueWithPriority(device, queryCopyOrdinal(), ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH);
    executeOnQueue(highPriorityQueue.get(), regularCmdList.get());

    EXPECT_TRUE(bcsSplit->hpCmdLists.empty());
    expectAllTaskCountsIncreased(regularTaskCountsBeforeExecute, getSplitCsrsTaskCounts(bcsSplit->cmdLists));
}

struct MultiRootAggregatedBcsSplitTests : public AggregatedBcsSplitTests {
    void SetUp() override {
        expectedNumRootDevices = 2;
        debugManager.flags.CreateMultipleRootDevices.set(expectedNumRootDevices);
        AggregatedBcsSplitTests::SetUp();
    }
};

HWTEST2_F(MultiRootAggregatedBcsSplitTests, givenRemoteAllocWhenCopyRequestedThenEnableSplit, IsAtLeastXeHpcCore) {
    auto device1 = driverHandle->devices[1];

    auto ptr = allocHostMem();
    auto remoteAlloc = allocDeviceMem(device1);
    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    *cmdListHw->inOrderExecInfo->getBaseHostAddress(0) = 0;

    cmdListHw->appendMemoryCopy(remoteAlloc, ptr, copySize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(cmdListHw->inOrderExecInfo->getCounterValue(), bcsSplit->events.getEventResources().packages[0]->marker->getInOrderExecBaseSignalValue());

    cmdListHw->appendMemoryCopy(ptr, remoteAlloc, copySize, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(cmdListHw->inOrderExecInfo->getCounterValue(), bcsSplit->events.getEventResources().packages[1]->marker->getInOrderExecBaseSignalValue());

    *cmdListHw->inOrderExecInfo->getBaseHostAddress(0) = 2;

    context->freeMem(ptr);
    context->freeMem(remoteAlloc);
}

HWTEST2_F(MultiRootAggregatedBcsSplitTests, givenPeerAccessDisabledWhenCopyRequestedWithRemoteAllocThenSplitIsSkippedAndNothingIsAppended, IsAtLeastXeHpcCore) {
    auto device1 = driverHandle->devices[1];

    auto ptr = allocHostMem();
    auto remoteAlloc = allocDeviceMem(device1);
    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    auto cmdStream = cmdListHw->getCmdContainer().getCommandStream();
    device->getNEODevice()->setPeerAccess(*device1->getNEODevice(), false);
    const auto usedBefore = cmdStream->getUsed();

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, cmdListHw->appendMemoryCopy(remoteAlloc, ptr, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, cmdListHw->appendMemoryCopy(ptr, remoteAlloc, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_TRUE(bcsSplit->events.getEventResources().packages.empty());
    EXPECT_EQ(usedBefore, cmdStream->getUsed());

    context->freeMem(ptr);
    context->freeMem(remoteAlloc);
}

HWTEST2_F(MultiRootAggregatedBcsSplitTests, givenPeerAccessDisabledWhenCopyRequestedBetweenHostAllocAndLocalAllocOnSecondRootDeviceThenSplitIsNeeded, IsAtLeastXeHpcCore) {
    device = driverHandle->devices[1];
    cmdList = createCmdList(true);
    device->getNEODevice()->setPeerAccess(*driverHandle->devices[0]->getNEODevice(), false);

    auto hostAlloc = allocHostMem();
    auto localAlloc = allocDeviceMem(device);
    auto cmdListHw = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(cmdList.get());
    NEO::TransferDirection direction;

    EXPECT_TRUE(cmdListHw->isAppendSplitNeeded(localAlloc, hostAlloc, copySize, direction));
    EXPECT_TRUE(cmdListHw->isAppendSplitNeeded(hostAlloc, localAlloc, copySize, direction));

    context->freeMem(hostAlloc);
    context->freeMem(localAlloc);
}

struct MultiTileAggregatedBcsSplitTests : public AggregatedBcsSplitTests {
    void SetUp() override {
        expectedTileCount = 2;
        expectedEnginesCount *= expectedTileCount;
        debugManager.flags.CreateMultipleSubDevices.set(expectedTileCount);
        debugManager.flags.EnableImplicitScaling.set(1);
        AggregatedBcsSplitTests::SetUp();
        EXPECT_EQ(expectedTileCount, device->getNEODevice()->getNumSubDevices());
    }
};

HWTEST2_F(MultiTileAggregatedBcsSplitTests, givenMuliTileBcsSplitWhenSetupingThenCreateCorrectQueues, IsAtLeastXeHpcCore) {
    ASSERT_EQ(expectedEnginesCount, bcsSplit->cmdLists.size());

    auto perTileEngineCount = expectedEnginesCount / expectedTileCount;

    for (uint32_t tileId = 0; tileId < expectedTileCount; tileId++) {
        for (uint32_t baseEngineId = 0; baseEngineId < perTileEngineCount; baseEngineId++) {
            auto engineId = (tileId * perTileEngineCount) + baseEngineId;

            auto expectedEngineType = static_cast<aub_stream::EngineType>(aub_stream::EngineType::ENGINE_BCS1 + baseEngineId);

            auto &osContext = CommandList::fromHandle(bcsSplit->cmdLists[engineId])->getCsr(false)->getOsContext();
            EXPECT_EQ(expectedEngineType, osContext.getEngineType());
            EXPECT_EQ(1u << tileId, osContext.getDeviceBitfield().to_ulong());
            EXPECT_TRUE(bcsSplit->cmdLists[engineId]->getOrdinal() > 0);
        }
    }
}

HWTEST2_F(MultiTileAggregatedBcsSplitTests, givenMuliTileBcsSplitWhenOffloadEnabledThenProgramAtomicEventCorrectly, IsAtLeastXeHpcCore) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    ze_result_t returnValue;
    ze_command_queue_desc_t desc = {
        .flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER,
    };
    std::unique_ptr<L0::CommandList> commandList1(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::compute, returnValue));
    auto mockCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList1.get());

    if (!mockCmdList->isBcsSplitEnabled()) {
        GTEST_SKIP();
    }

    auto ptr = allocHostMem();
    auto devAddress = castToUint64(allocDeviceMem(device));

    uint32_t incValue = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetAggregatedCopyOffloadIncrementValue(device->toHandle(), &incValue));
    EXPECT_NE(0u, incValue);

    auto expectedIncValue = mockCmdList->isDualStreamCopyOffloadOperation(true) ? incValue : incValue / mockCmdList->partitionCount;

    auto event = createAggregatedEvent(incValue * 2, incValue, reinterpret_cast<uint64_t *>(devAddress));

    auto cmdStream = mockCmdList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();
    mockCmdList->appendMemoryCopy(ptr, ptr, copySize, event.get(), 0, nullptr, copyParams);

    GenCmdList genCmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    bool miAtomicFound = false;
    auto itor = find<MI_ATOMIC *>(genCmdList.begin(), genCmdList.end());
    while (itor != genCmdList.end()) {
        auto miAtomicCmd = genCmdCast<MI_ATOMIC *>(*itor);
        ASSERT_NE(nullptr, miAtomicCmd);
        if (devAddress == miAtomicCmd->getMemoryAddress()) {
            EXPECT_EQ(getLowPart(expectedIncValue), miAtomicCmd->getOperand1DataDword0());
            EXPECT_EQ(getHighPart(expectedIncValue), miAtomicCmd->getOperand1DataDword1());
            miAtomicFound = true;
            break;
        }
        itor = find<MI_ATOMIC *>(++itor, genCmdList.end());
    }

    EXPECT_EQ(miAtomicFound, mockCmdList->isDualStreamCopyOffloadOperation(true));

    context->freeMem(ptr);
    context->freeMem(reinterpret_cast<void *>(devAddress));
}

HWTEST2_F(MultiTileAggregatedBcsSplitTests, givenIncorrectNumberOfTilesWhenCreatingBcsSplitThenDontCreate, IsAtLeastXeHpcCore) {
    debugManager.flags.SplitBcsRequiredTileCount.set(expectedTileCount + 1);
    cmdList.reset();
    bcsSplit->releaseResources(false);
    EXPECT_EQ(0u, bcsSplit->cmdLists.size());

    cmdList = createCmdList(true);
    EXPECT_EQ(0u, bcsSplit->cmdLists.size());
}

HWTEST2_F(MultiTileAggregatedBcsSplitTests, givenMultiTileDeviceWhenCallingZeDeviceGetAggregatedCopyOffloadIncrementValueThenReturnCorrectValue, IsAtLeastXeHpcCore) {
    uint32_t incValue = 0;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetAggregatedCopyOffloadIncrementValue(device->toHandle(), &incValue));

    EXPECT_NE(0u, incValue);

    EXPECT_TRUE(incValue % expectedTileCount == 0);

    for (uint32_t i = 1; i <= bcsSplit->cmdLists.size(); i++) {
        EXPECT_TRUE(incValue % i == 0);
    }
}

HWTEST2_F(MultiTileAggregatedBcsSplitTests, givenBcsSplitDisabledWhenCallingZeDeviceGetAggregatedCopyOffloadIncrementValueThenReturnTileCount, IsAtLeastXeHpcCore) {
    uint32_t incValue = 0;

    debugManager.flags.SplitBcsCopy.set(0);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetAggregatedCopyOffloadIncrementValue(device->toHandle(), &incValue));
    EXPECT_EQ(incValue, expectedTileCount);
}

HWTEST2_F(AppendMemoryCopyTests, givenZeroWidthWhenAppendMemoryCopyRegionThenNoCopyBltProgrammed, IsAtLeastXeHpcCore) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    debugManager.flags.EnableHostUsmAllocationPool.set(0);

    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;
    MockDriverHandle driverHandleMock;
    NEO::DeviceVector neoDevices;
    neoDevices.push_back(std::unique_ptr<NEO::Device>(neoDevice));
    driverHandleMock.initialize(std::move(neoDevices));
    device->setDriverHandle(&driverHandleMock);
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    commandList.useAdditionalBlitProperties = true;

    ze_copy_region_t srcRegion = {0, 0, 0, 0, 1, 1};
    ze_copy_region_t dstRegion = {0, 0, 0, 0, 1, 1};
    NEO::MockGraphicsAllocation mockAllocationSrc(0, 1u, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x1234), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);
    NEO::MockGraphicsAllocation mockAllocationDst(0, 1u, NEO::AllocationType::internalHostMemory,
                                                  reinterpret_cast<void *>(0x5678), 0x1000, 0, sizeof(uint32_t),
                                                  MemoryPool::system4KBPages, MemoryManager::maxOsContextCount);

    AlignedAllocationData srcAllocationData = {nullptr, mockAllocationSrc.getGpuAddress(), 0, &mockAllocationSrc, false};
    AlignedAllocationData dstAllocationData = {nullptr, mockAllocationDst.getGpuAddress(), 0, &mockAllocationDst, false};

    commandList.appendMemoryCopyBlitRegion(&srcAllocationData, &dstAllocationData, srcRegion, dstRegion,
                                           {0, 1, 1}, 0, 0, 0, 0, {1, 1, 1}, {1, 1, 1}, nullptr, 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.getCmdContainer().getCommandStream()->getCpuBase(), 0),
        commandList.getCmdContainer().getCommandStream()->getUsed()));

    auto xyCopyBltItor = find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(cmdList.end(), xyCopyBltItor);

    device->setDriverHandle(driverHandle.get());
}

HWTEST2_F(AppendMemoryCopyTests, givenZeroSizeWhenAppendMemoryFillThenNoMemSetOrXyColorBltProgrammed, IsAtLeastXeHpcCore) {
    using MEM_SET = typename FamilyType::MEM_SET;
    using XY_COLOR_BLT = typename FamilyType::XY_COLOR_BLT;

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDeviceUsmAllocationPool.set(0);
    debugManager.flags.EnableHostUsmAllocationPool.set(0);

    MockCommandListForMemFill<FamilyType::gfxCoreFamily> commandList;
    MockDriverHandle driverHandleMock;
    NEO::DeviceVector neoDevices;
    neoDevices.push_back(std::unique_ptr<NEO::Device>(neoDevice));
    driverHandleMock.initialize(std::move(neoDevices));
    device->setDriverHandle(&driverHandleMock);
    commandList.initialize(device, NEO::EngineGroupType::copy, 0u);
    commandList.useAdditionalBlitProperties = true;

    uint8_t pattern = 0xAB;
    void *ptr = reinterpret_cast<void *>(0x1234);

    commandList.appendMemoryFill(ptr, reinterpret_cast<void *>(&pattern), sizeof(pattern), 0, nullptr, 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandList.getCmdContainer().getCommandStream()->getCpuBase(), 0),
        commandList.getCmdContainer().getCommandStream()->getUsed()));

    auto memSetItor = find<MEM_SET *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(cmdList.end(), memSetItor);

    auto xyColorBltItor = find<XY_COLOR_BLT *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(cmdList.end(), xyColorBltItor);

    device->setDriverHandle(driverHandle.get());
}

struct BcsSplitHpFallbackTests : public ::testing::Test {
    template <typename GfxFamily>
    struct BcsSplitMockGfxCoreHelper : NEO::GfxCoreHelperHw<GfxFamily> {
        uint32_t regularBcsEnginesMask = 0;
        uint32_t hpBcsEnginesMask = 0;

        const NEO::EngineInstancesContainer getGpgpuEngineInstances(const NEO::RootDeviceEnvironment &rootDeviceEnvironment) const override {
            auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();
            auto defaultEngine = NEO::getChosenEngineType(hwInfo);

            NEO::EngineInstancesContainer engines;

            engines.push_back(NEO::EngineTypeUsage{defaultEngine, NEO::EngineUsage::regular});
            engines.push_back(NEO::EngineTypeUsage{defaultEngine, NEO::EngineUsage::lowPriority});
            engines.push_back(NEO::EngineTypeUsage{defaultEngine, NEO::EngineUsage::internal});

            if (hwInfo.capabilityTable.blitterOperationsSupported && hwInfo.featureTable.ftrBcsInfo.test(0)) {
                engines.push_back(NEO::EngineTypeUsage{aub_stream::ENGINE_BCS, NEO::EngineUsage::regular});
                engines.push_back(NEO::EngineTypeUsage{aub_stream::ENGINE_BCS, NEO::EngineUsage::internal});
            }

            for (uint32_t i = 1; i < hwInfo.featureTable.ftrBcsInfo.size(); i++) {
                if (!hwInfo.featureTable.ftrBcsInfo.test(i)) {
                    continue;
                }

                auto engineType = NEO::EngineHelpers::getBcsEngineAtIdx(i);

                if (hpBcsEnginesMask & (1u << i)) {
                    engines.push_back(NEO::EngineTypeUsage{engineType, NEO::EngineUsage::highPriority});
                }
                if (regularBcsEnginesMask & (1u << i)) {
                    engines.push_back(NEO::EngineTypeUsage{engineType, NEO::EngineUsage::regular});
                }
            }

            return engines;
        }

        aub_stream::EngineType getDefaultHpCopyEngine(const NEO::HardwareInfo &hwInfo) const override {
            for (uint32_t i = static_cast<uint32_t>(hwInfo.featureTable.ftrBcsInfo.size() - 1); i > 0; i--) {
                if (hwInfo.featureTable.ftrBcsInfo.test(i) && (hpBcsEnginesMask & (1u << i))) {
                    return NEO::EngineHelpers::getBcsEngineAtIdx(i);
                }
            }
            return aub_stream::EngineType::NUM_ENGINES;
        }
    };

    void SetUp() override {
        debugManager.flags.SplitBcsAggregatedEventsMode.set(1);
        debugManager.flags.SplitBcsCopy.set(1);
        debugManager.flags.SplitBcsRequiredTileCount.set(1);
        debugManager.flags.SplitBcsMask.set(0b11110);
        debugManager.flags.SplitBcsTransferDirectionMask.set(~(1 << static_cast<int32_t>(NEO::TransferDirection::localToLocal)));
        debugManager.flags.SplitBcsRequiredEnginesCount.set(4);
    }

    template <typename HelperFamily>
    std::unique_ptr<NEO::RAIIGfxCoreHelperFactory<BcsSplitMockGfxCoreHelper<HelperFamily>>> createHwHelper(uint32_t regularMask, uint32_t hpMask) {
        hwInfo = *NEO::defaultHwInfo;
        hwInfo.featureTable.ftrBcsInfo = 0b010101011;
        hwInfo.capabilityTable.blitterOperationsSupported = true;

        mockExecutionEnvironment = std::make_unique<NEO::MockExecutionEnvironment>(&hwInfo);

        mockExecutionEnvironment->incRefInternal();
        auto raiiHwHelper = std::make_unique<NEO::RAIIGfxCoreHelperFactory<BcsSplitMockGfxCoreHelper<HelperFamily>>>(*mockExecutionEnvironment->rootDeviceEnvironments[0]);

        auto &gfxCoreHelper = mockExecutionEnvironment->rootDeviceEnvironments[0]->template getHelper<NEO::GfxCoreHelper>();
        auto &bcsSplitHelper = static_cast<BcsSplitMockGfxCoreHelper<HelperFamily> &>(gfxCoreHelper);
        bcsSplitHelper.regularBcsEnginesMask = regularMask;
        bcsSplitHelper.hpBcsEnginesMask = hpMask;

        auto neoDevice = NEO::MockDevice::createWithExecutionEnvironment<NEO::MockDevice>(&hwInfo, mockExecutionEnvironment.get(), 0);

        NEO::DeviceVector devices;
        devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

        driverHandle = std::make_unique<Mock<L0::DriverHandle>>();
        driverHandle->initialize(std::move(devices));

        device = driverHandle->devices[0];

        return raiiHwHelper;
    }

    std::unique_ptr<BcsSplitTestable> setupSplitSettings() {
        auto bcsSplit = std::make_unique<BcsSplitTestable>(*device);

        bcsSplit->splitSettings.allEngines = NEO::EngineHelpers::oddLinkedCopyEnginesMask;
        bcsSplit->splitSettings.h2dEngines = bcsSplit->splitSettings.allEngines;
        bcsSplit->splitSettings.d2hEngines = bcsSplit->splitSettings.allEngines;
        bcsSplit->splitSettings.minRequiredTotalCsrCount = static_cast<uint32_t>(bcsSplit->splitSettings.allEngines.count());
        bcsSplit->splitSettings.requiredTileCount = 1;

        return bcsSplit;
    }

    DebugManagerStateRestore restore;
    NEO::HardwareInfo hwInfo;
    std::unique_ptr<NEO::MockExecutionEnvironment> mockExecutionEnvironment;
    std::unique_ptr<Mock<L0::DriverHandle>> driverHandle;
    L0::Device *device = nullptr;
};

HWTEST2_F(BcsSplitHpFallbackTests, givenRegularEnginesEqualToRequiredCountWhenCreatingBcsSplitThenNoHpFallbackNeeded, IsAtLeastXeHpcCore) {
    auto raiiHwHelper = createHwHelper<FamilyType>(0b010101010, 0);

    auto bcsSplit = setupSplitSettings();

    BcsSplitParams::CsrContainer csrs;
    ASSERT_TRUE(bcsSplit->collectRegularCsrs(csrs));
    EXPECT_EQ(4u, csrs.size());

    for (auto csr : csrs) {
        EXPECT_TRUE(csr->getOsContext().isRegular());
    }
}

HWTEST2_F(BcsSplitHpFallbackTests, givenRegularEnginesLessThanRequiredCountWhenCreatingBcsSplitThenHpEnginesAreUsed, IsAtLeastXeHpcCore) {
    auto raiiHwHelper = createHwHelper<FamilyType>(0b000101010, 0b010000000);

    auto bcsSplit = setupSplitSettings();

    BcsSplitParams::CsrContainer csrs;
    ASSERT_TRUE(bcsSplit->collectRegularCsrs(csrs));
    EXPECT_EQ(4u, csrs.size());

    bool hasHpEngine = false;
    for (auto csr : csrs) {
        if (csr->getOsContext().isHighPriority()) {
            hasHpEngine = true;
        }
    }
    EXPECT_TRUE(hasHpEngine);
}

HWTEST2_F(BcsSplitHpFallbackTests, givenInsufficientTotalEnginesWhenCreatingBcsSplitThenSetupFails, IsAtLeastXeHpcCore) {
    auto raiiHwHelper = createHwHelper<FamilyType>(0b000001010, 0b000100000);

    debugManager.flags.SplitBcsMask.set(0b110);

    auto bcsSplit = setupSplitSettings();

    BcsSplitParams::CsrContainer csrs;
    EXPECT_FALSE(bcsSplit->collectRegularCsrs(csrs));
}

} // namespace ult
} // namespace L0
