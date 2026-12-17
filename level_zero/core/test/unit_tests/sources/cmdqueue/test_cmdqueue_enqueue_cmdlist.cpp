/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/built_ins/sip.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/command_stream/command_stream_receiver_hw.h"
#include "shared/source/command_stream/preemption.h"
#include "shared/source/command_stream/scratch_space_controller.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/kernel_dispatch_stats.h"
#include "shared/source/utilities/software_tags_manager.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/ult_device_factory.h"
#include "shared/test/common/test_macros/heapless_matchers.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/cmdqueue/counters_cross_sync_definitions.h"
#include "level_zero/core/source/driver/kernel_dispatch_stats_reporter.h"
#include "level_zero/core/source/fence/fence.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"
#include "level_zero/core/test/unit_tests/mocks/mock_fence.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"

namespace L0 {
namespace ult {

struct CommandQueueExecuteCommandListsFixtureInit : DeviceFixture {
    void setUp(int32_t dispatchCmdListCmdBufferPrimary) {
        debugManager.flags.DispatchCmdlistCmdBufferPrimary.set(dispatchCmdListCmdBufferPrimary);

        DeviceFixture::setUp();

        ze_result_t returnValue;
        commandLists[0] = CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false)->toHandle();
        ASSERT_NE(nullptr, commandLists[0]);
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

        commandLists[1] = CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false)->toHandle();
        ASSERT_NE(nullptr, commandLists[1]);
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

        auto commandList = CommandList::fromHandle(commandLists[0]);
        this->heaplessModeEnabled = commandList->isHeaplessModeEnabled();
        commandList->close();

        CommandList::fromHandle(commandLists[1])->close();
    }

    void tearDown() {
        auto tagAddress = device->getNEODevice()->getDefaultEngine().commandStreamReceiver->getTagAddress();
        *tagAddress = std::numeric_limits<TagAddressType>::max();

        for (auto i = 0u; i < numCommandLists; i++) {
            auto commandList = CommandList::fromHandle(commandLists[i]);
            commandList->destroy();
        }

        DeviceFixture::tearDown();
    }

    template <typename FamilyType>
    void twoCommandListCommandPreemptionTest(bool preemptionCmdProgramming);
    template <typename FamilyType>
    void testPatchPreambleAsyncPatchList(bool copyEngine);

    DebugManagerStateRestore restorer;

    const static uint32_t numCommandLists = 2;
    ze_command_list_handle_t commandLists[numCommandLists];
    bool heaplessModeEnabled = false;
};

template <int32_t dispatchCmdListCmdBufferPrimary>
struct CommandQueueExecuteCommandListsFixture : CommandQueueExecuteCommandListsFixtureInit {
    void setUp() {
        CommandQueueExecuteCommandListsFixtureInit::setUp(dispatchCmdListCmdBufferPrimary);
    }
    void tearDown() {
        CommandQueueExecuteCommandListsFixtureInit::tearDown();
    }
};

using CommandQueueExecuteCommandLists = Test<CommandQueueExecuteCommandListsFixture<0>>;

struct MultiDeviceCommandQueueExecuteCommandListsFixture : public MultiDeviceFixture {
    void setUp() {
        debugManager.flags.EnableWalkerPartition.set(1);
        debugManager.flags.DispatchCmdlistCmdBufferPrimary.set(0);

        numRootDevices = 1u;
        MultiDeviceFixture::setUp();

        uint32_t deviceCount = 1;
        ze_device_handle_t deviceHandle;
        driverHandle->getDevice(&deviceCount, &deviceHandle);
        device = Device::fromHandle(deviceHandle);
        ASSERT_NE(nullptr, device);

        ze_result_t returnValue;
        commandLists[0] = CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false)->toHandle();
        ASSERT_NE(nullptr, commandLists[0]);
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
        EXPECT_EQ(2u, CommandList::fromHandle(commandLists[0])->getPartitionCount());
        CommandList::fromHandle(commandLists[0])->close();

        commandLists[1] = CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false)->toHandle();
        ASSERT_NE(nullptr, commandLists[1]);
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
        EXPECT_EQ(2u, CommandList::fromHandle(commandLists[1])->getPartitionCount());
        CommandList::fromHandle(commandLists[1])->close();
    }

    void tearDown() {
        for (auto i = 0u; i < numCommandLists; i++) {
            auto commandList = CommandList::fromHandle(commandLists[i]);
            commandList->destroy();
        }

        MultiDeviceFixture::tearDown();
    }

    L0::Device *device = nullptr;
    const static uint32_t numCommandLists = 2;
    ze_command_list_handle_t commandLists[numCommandLists];
};

using MultiDeviceCommandQueueExecuteCommandLists = Test<MultiDeviceCommandQueueExecuteCommandListsFixture>;

HWTEST_F(CommandQueueExecuteCommandLists, whenACommandListExecutedRequiresUncachedMOCSThenSuccessisReturned) {
    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    auto commandList1 = CommandList::whiteboxCast(CommandList::fromHandle(commandLists[0]));
    auto commandList2 = CommandList::whiteboxCast(CommandList::fromHandle(commandLists[1]));
    commandList1->requiresQueueUncachedMocs = true;
    commandList2->requiresQueueUncachedMocs = true;
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    commandQueue->destroy();
}

struct KernelDispatchStatsQueueTest : public CommandQueueExecuteCommandLists {
    void TearDown() override {
        L0::kernelDispatchStatsReporter().getKernelDispatchStats().clear();
        CommandQueueExecuteCommandLists::TearDown();
    }

    NEO::KernelDispatchStats createStats(const char *kernelName) {
        NEO::KernelDispatchStats stats{};
        stats.kernelName = kernelName;
        return stats;
    }

    std::string findRow(const std::string &report, const char *kernelName) {
        auto rowStart = report.find(std::string("\"") + kernelName + "\"");
        if (rowStart == std::string::npos) {
            return {};
        }
        return report.substr(rowStart, report.find('\n', rowStart) - rowStart);
    }
};

HWTEST_F(KernelDispatchStatsQueueTest, givenLogKernelDispatchStatsWhenRegularCommandListIsExecutedTwiceThenEachExecutionIsCounted) {
    debugManager.flags.LogKernelDispatchStats.set(true);
    L0::kernelDispatchStatsReporter().getKernelDispatchStats().clear();

    auto commandList = CommandList::fromHandle(commandLists[0]);
    commandList->getCmdContainer().obtainKernelDispatchStats().trackDispatch(createStats("regularListKernel"));

    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    CommandListExecutionInternalOptions internalOptions = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, commandQueue->executeCommandLists(1, &commandLists[0], nullptr, internalOptions));
    ASSERT_EQ(ZE_RESULT_SUCCESS, commandQueue->executeCommandLists(1, &commandLists[0], nullptr, internalOptions));

    const auto report = L0::kernelDispatchStatsReporter().getKernelDispatchStats().createReport();
    EXPECT_TRUE(findRow(report, "regularListKernel").ends_with(",2"));
    EXPECT_FALSE(commandList->getCmdContainer().peekKernelDispatchStats()->isEmpty());

    commandQueue->destroy();
}

HWTEST_F(KernelDispatchStatsQueueTest, givenLogKernelDispatchStatsWhenImmediateCommandListIsExecutedThenItsStatsAreCleared) {
    debugManager.flags.LogKernelDispatchStats.set(true);
    L0::kernelDispatchStatsReporter().getKernelDispatchStats().clear();

    auto commandList = CommandList::whiteboxCast(CommandList::fromHandle(commandLists[0]));
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;
    commandList->getCmdContainer().obtainKernelDispatchStats().trackDispatch(createStats("immediateListKernel"));

    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    CommandListExecutionInternalOptions internalOptions = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, commandQueue->executeCommandLists(1, &commandLists[0], nullptr, internalOptions));

    const auto report = L0::kernelDispatchStatsReporter().getKernelDispatchStats().createReport();
    EXPECT_TRUE(findRow(report, "immediateListKernel").ends_with(",1"));
    EXPECT_TRUE(commandList->getCmdContainer().peekKernelDispatchStats()->isEmpty());

    commandList->cmdListType = CommandList::CommandListType::typeRegular;
    commandQueue->destroy();
}

HWTEST_F(KernelDispatchStatsQueueTest, givenLogKernelDispatchStatsDisabledWhenCommandListIsExecutedThenNothingIsCounted) {
    debugManager.flags.LogKernelDispatchStats.set(false);
    L0::kernelDispatchStatsReporter().getKernelDispatchStats().clear();

    auto commandList = CommandList::fromHandle(commandLists[0]);
    commandList->getCmdContainer().obtainKernelDispatchStats().trackDispatch(createStats("notCountedKernel"));

    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    CommandListExecutionInternalOptions internalOptions = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, commandQueue->executeCommandLists(1, &commandLists[0], nullptr, internalOptions));

    EXPECT_EQ(std::string::npos, L0::kernelDispatchStatsReporter().getKernelDispatchStats().createReport().find("notCountedKernel"));
    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, givenCommandListThatRequiresDisabledEUFusionWhenExecutingCommandListsThenCommandQueueHasProperStreamProperties) {
    struct WhiteBoxCommandList : public L0::CommandList {
        using CommandList::CommandList;
        using CommandList::requiredStreamState;
    };

    auto &compilerProductHelper = neoDevice->getCompilerProductHelper();
    auto heaplessEnabled = compilerProductHelper.isHeaplessModeEnabled(*defaultHwInfo);

    if (heaplessEnabled) {
        GTEST_SKIP();
    }

    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    auto commandList1 = static_cast<WhiteBoxCommandList *>(CommandList::fromHandle(commandLists[0]));
    commandList1->requiredStreamState.frontEndState.disableEUFusion.set(true);
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto &productHelper = device->getProductHelper();
    bool disableEuFusion = productHelper.getFrontEndPropertyDisableEuFusionSupport();
    int32_t expectedDisableEuFusion = (disableEuFusion || commandQueue->frontEndStateTracking) ? 1 : -1;
    EXPECT_EQ(expectedDisableEuFusion, commandQueue->getCsr()->getStreamProperties().frontEndState.disableEUFusion.value);

    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, whenASecondLevelBatchBufferPerCommandListAddedThenProperSizeExpected) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;
    using MI_BATCH_BUFFER_END = typename FamilyType::MI_BATCH_BUFFER_END;
    using Parse = typename FamilyType::Parse;

    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList,
                                          ptrOffset(commandQueue->commandStream.getCpuBase(), 0),
                                          usedSpaceAfter));

    auto itorCurrent = cmdList.begin();
    for (auto i = 0u; i < numCommandLists; i++) {
        auto commandList = CommandList::fromHandle(commandLists[i]);
        auto allocation = commandList->getCmdContainer().getCmdBufferAllocations()[0];

        itorCurrent = find<MI_BATCH_BUFFER_START *>(itorCurrent, cmdList.end());
        ASSERT_NE(cmdList.end(), itorCurrent);

        auto bbs = genCmdCast<MI_BATCH_BUFFER_START *>(*itorCurrent++);
        ASSERT_NE(nullptr, bbs);
        EXPECT_EQ(MI_BATCH_BUFFER_START::SECOND_LEVEL_BATCH_BUFFER_SECOND_LEVEL_BATCH,
                  bbs->getSecondLevelBatchBuffer());
        EXPECT_EQ(MI_BATCH_BUFFER_START::ADDRESS_SPACE_INDICATOR_PPGTT,
                  bbs->getAddressSpaceIndicator());
        EXPECT_EQ(allocation->getGpuAddress(), bbs->getBatchBufferStartAddress());
    }

    auto itorBBE = find<MI_BATCH_BUFFER_END *>(itorCurrent, cmdList.end());
    EXPECT_NE(cmdList.end(), itorBBE);

    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, givenFenceWhenExecutingCmdListThenFenceStatusIsCorrect) {
    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);
    auto &csr = neoDevice->getUltCommandStreamReceiver<FamilyType>();
    *csr.tagAddress = 10;
    csr.taskCount = 10;

    ze_fence_desc_t fenceDesc{};
    auto fence = whiteboxCast(Fence::create(commandQueue, &fenceDesc));
    ASSERT_NE(nullptr, fence);
    EXPECT_EQ(ZE_RESULT_NOT_READY, fence->queryStatus());
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, fence, internalOptions);
    *csr.tagAddress = 11;
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(*csr.tagAddress, fence->taskCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, fence->queryStatus());

    // reset fence
    fence->assignTaskCountFromCsr();
    EXPECT_EQ(ZE_RESULT_NOT_READY, fence->queryStatus());

    fence->destroy();
    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, whenExecutingCommandListsThenEndingPipeControlCommandIsExpected) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using POST_SYNC_OPERATION = typename FamilyType::PIPE_CONTROL::POST_SYNC_OPERATION;
    using Parse = typename FamilyType::Parse;

    const ze_command_queue_desc_t desc{};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList,
                                          ptrOffset(commandQueue->commandStream.getCpuBase(), 0),
                                          usedSpaceAfter));

    // Pipe control w/ Post-sync operation should be the last command
    auto pipeControls = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
    // We require at least one PIPE_CONTROL
    ASSERT_LE(1u, pipeControls.size());
    PIPE_CONTROL *taskCountToWriteCmd = genCmdCast<PIPE_CONTROL *>(*pipeControls[pipeControls.size() - 1]);

    EXPECT_EQ(POST_SYNC_OPERATION::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA, taskCountToWriteCmd->getPostSyncOperation());

    uint64_t taskCountToWrite = neoDevice->getDefaultEngine().commandStreamReceiver->peekTaskCount();
    EXPECT_EQ(taskCountToWrite, taskCountToWriteCmd->getImmediateData());

    commandQueue->destroy();
}

using CommandQueueExecuteSupport = IsGen12LP;
HWTEST2_F(CommandQueueExecuteCommandLists, givenCommandQueueHaving2CommandListsThenMVSIsProgrammedWithMaxPTSS, CommandQueueExecuteSupport) {
    using MEDIA_VFE_STATE = typename FamilyType::MEDIA_VFE_STATE;
    using STATE_BASE_ADDRESS = typename FamilyType::STATE_BASE_ADDRESS;
    using Parse = typename FamilyType::Parse;
    ze_command_queue_desc_t desc = {};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));

    CommandList::fromHandle(commandLists[0])->setCommandListPerThreadScratchSize(0u, 512u);
    CommandList::fromHandle(commandLists[1])->setCommandListPerThreadScratchSize(0u, 1024u);

    ASSERT_NE(nullptr, commandQueue);
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1024u, neoDevice->getDefaultEngine().commandStreamReceiver->getScratchSpaceController()->getPerThreadScratchSpaceSizeSlot0());

    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList,
                                          ptrOffset(commandQueue->commandStream.getCpuBase(), 0),
                                          usedSpaceAfter));

    auto mediaVfeStates = findAll<MEDIA_VFE_STATE *>(cmdList.begin(), cmdList.end());
    auto gsbaStates = findAll<STATE_BASE_ADDRESS *>(cmdList.begin(), cmdList.end());
    // We should have only 1 state added
    ASSERT_EQ(1u, mediaVfeStates.size());
    ASSERT_EQ(1u, gsbaStates.size());

    CommandList::fromHandle(commandLists[0])->reset();
    CommandList::fromHandle(commandLists[1])->reset();
    CommandList::fromHandle(commandLists[0])->setCommandListPerThreadScratchSize(0u, 2048u);
    CommandList::fromHandle(commandLists[1])->setCommandListPerThreadScratchSize(0u, 1024u);

    ASSERT_NE(nullptr, commandQueue);
    usedSpaceBefore = commandQueue->commandStream.getUsed();

    CommandList::fromHandle(commandLists[0])->close();
    CommandList::fromHandle(commandLists[1])->close();
    result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2048u, neoDevice->getDefaultEngine().commandStreamReceiver->getScratchSpaceController()->getPerThreadScratchSpaceSizeSlot0());

    usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList1;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList1,
                                          ptrOffset(commandQueue->commandStream.getCpuBase(), 0),
                                          usedSpaceAfter));

    mediaVfeStates = findAll<MEDIA_VFE_STATE *>(cmdList1.begin(), cmdList1.end());
    gsbaStates = findAll<STATE_BASE_ADDRESS *>(cmdList1.begin(), cmdList1.end());
    // We should have 2 states added
    ASSERT_EQ(2u, mediaVfeStates.size());
    ASSERT_EQ(2u, gsbaStates.size());

    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, givenMidThreadPreemptionWhenCommandsAreExecutedThenStateSipIsAdded) {
    using STATE_SIP = typename FamilyType::STATE_SIP;
    using Parse = typename FamilyType::Parse;

    ze_command_queue_desc_t desc{};
    desc.ordinal = 0u;
    desc.index = 0u;
    desc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;

    auto currentCsr = neoDevice->getDefaultEngine().commandStreamReceiver;

    if (reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(currentCsr)->heaplessPrologProgrammed) {
        GTEST_SKIP();
    }

    std::array<bool, 2> testedInternalFlags = {true, false};

    for (auto flagInternal : testedInternalFlags) {
        ze_result_t returnValue;
        currentCsr->setPreemptionMode(NEO::PreemptionMode::Initial);
        auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                              currentCsr,
                                                              &desc,
                                                              false,
                                                              flagInternal,
                                                              false,
                                                              returnValue));
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

        ASSERT_NE(nullptr, commandQueue);

        auto usedSpaceBefore = commandQueue->commandStream.getUsed();
        CommandListExecutionInternalOptions internalOptions = {};
        internalOptions.performMigration = true;
        auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
        ASSERT_EQ(ZE_RESULT_SUCCESS, result);

        auto usedSpaceAfter = commandQueue->commandStream.getUsed();
        ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

        GenCmdList cmdList;
        ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, ptrOffset(commandQueue->commandStream.getCpuBase(), 0), usedSpaceAfter));

        auto itorSip = find<STATE_SIP *>(cmdList.begin(), cmdList.end());

        auto preemptionMode = neoDevice->getPreemptionMode();
        if (preemptionMode == NEO::PreemptionMode::MidThread) {
            EXPECT_NE(cmdList.end(), itorSip);

            auto sipAllocation = SipKernel::getSipKernel(*neoDevice, nullptr).getSipAllocation();
            STATE_SIP *stateSipCmd = reinterpret_cast<STATE_SIP *>(*itorSip);
            EXPECT_EQ(sipAllocation->getGpuAddressToPatch(), stateSipCmd->getSystemInstructionPointer());
        } else {
            EXPECT_EQ(cmdList.end(), itorSip);
        }
        commandQueue->destroy();
    }
}

HWTEST_F(CommandQueueExecuteCommandLists, givenMidThreadPreemptionWhenCommandsAreExecutedTwoTimesThenStateSipIsAddedOnlyTheFirstTime) {
    using STATE_SIP = typename FamilyType::STATE_SIP;
    using Parse = typename FamilyType::Parse;

    ze_command_queue_desc_t desc{};
    desc.ordinal = 0u;
    desc.index = 0u;
    desc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;

    auto currentCsr = neoDevice->getDefaultEngine().commandStreamReceiver;
    if (reinterpret_cast<UltCommandStreamReceiver<FamilyType> *>(currentCsr)->heaplessPrologProgrammed) {
        GTEST_SKIP();
    }

    std::array<bool, 2> testedInternalFlags = {true, false};

    for (auto flagInternal : testedInternalFlags) {
        ze_result_t returnValue;
        currentCsr->setPreemptionMode(NEO::PreemptionMode::Initial);
        auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                              currentCsr,
                                                              &desc,
                                                              false,
                                                              flagInternal,
                                                              false,
                                                              returnValue));
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

        ASSERT_NE(nullptr, commandQueue);

        auto usedSpaceBefore = commandQueue->commandStream.getUsed();
        CommandListExecutionInternalOptions internalOptions = {};
        internalOptions.performMigration = true;
        auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
        ASSERT_EQ(ZE_RESULT_SUCCESS, result);

        result = commandQueue->synchronize(0);
        ASSERT_EQ(ZE_RESULT_SUCCESS, result);

        auto usedSpaceAfter1stExecute = commandQueue->commandStream.getUsed();
        ASSERT_GT(usedSpaceAfter1stExecute, usedSpaceBefore);

        GenCmdList cmdList;
        ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, commandQueue->commandStream.getCpuBase(), usedSpaceAfter1stExecute));

        auto itorSip = find<STATE_SIP *>(cmdList.begin(), cmdList.end());

        auto preemptionMode = neoDevice->getPreemptionMode();
        if (preemptionMode == NEO::PreemptionMode::MidThread) {
            EXPECT_NE(cmdList.end(), itorSip);

            auto sipAllocation = SipKernel::getSipKernel(*neoDevice, nullptr).getSipAllocation();
            STATE_SIP *stateSipCmd = reinterpret_cast<STATE_SIP *>(*itorSip);
            EXPECT_EQ(sipAllocation->getGpuAddressToPatch(), stateSipCmd->getSystemInstructionPointer());
        } else {
            EXPECT_EQ(cmdList.end(), itorSip);
        }
        result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
        ASSERT_EQ(ZE_RESULT_SUCCESS, result);

        result = commandQueue->synchronize(0);
        ASSERT_EQ(ZE_RESULT_SUCCESS, result);

        GenCmdList cmdList2;
        auto cmdBufferAddress = ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceAfter1stExecute);
        auto usedSpaceOn2ndExecute = commandQueue->commandStream.getUsed() - usedSpaceAfter1stExecute;

        ASSERT_TRUE(Parse::parseCommandBuffer(cmdList2, cmdBufferAddress, usedSpaceOn2ndExecute));

        itorSip = find<STATE_SIP *>(cmdList2.begin(), cmdList2.end());
        EXPECT_EQ(cmdList2.end(), itorSip);

        // No preemption reprogramming
        auto secondExecMmioCount = countMmio<FamilyType>(cmdList2.begin(), cmdList2.end(), 0x2580u);
        EXPECT_EQ(0u, secondExecMmioCount);

        commandQueue->destroy();
    }
}

struct CommandQueueExecuteCommandListsImplicitScalingDisabled : CommandQueueExecuteCommandLists {
    void SetUp() override {
        debugManager.flags.EnableImplicitScaling.set(0);
        CommandQueueExecuteCommandLists::SetUp();
    }
    DebugManagerStateRestore restorer{};
};

HWTEST2_F(CommandQueueExecuteCommandListsImplicitScalingDisabled, givenCommandListWithCooperativeKernelsWhenExecuteCommandListsIsCalledThenCorrectBatchBufferIsSubmitted, IsAtLeastXeCore) {
    struct MockCsr : NEO::CommandStreamReceiverHw<FamilyType> {
        using NEO::CommandStreamReceiverHw<FamilyType>::CommandStreamReceiverHw;
        NEO::SubmissionStatus submitBatchBuffer(BatchBuffer &batchBuffer, ResidencyContainer &allocationsForResidency) override {
            submitBatchBufferCalled++;
            return NEO::CommandStreamReceiver::submitBatchBuffer(batchBuffer, allocationsForResidency);
        }
        uint32_t submitBatchBufferCalled = 0;
    };

    NEO::UltDeviceFactory deviceFactory{1, 4};
    auto pNeoDevice = deviceFactory.rootDevices[0];

    ze_command_queue_desc_t desc = {};
    MockCsr *pMockCsr = new MockCsr{*pNeoDevice->getExecutionEnvironment(), pNeoDevice->getRootDeviceIndex(), pNeoDevice->getDeviceBitfield()};
    pNeoDevice->resetCommandStreamReceiver(pMockCsr);

    MockDeviceImp device{pNeoDevice};
    auto pCommandQueue = new MockCommandQueueHw<FamilyType::gfxCoreFamily>{&device, pMockCsr, &desc};
    pCommandQueue->initialize(false, false, false);

    Mock<::L0::KernelImp> kernel(pNeoDevice->getGmmHelper());
    auto pMockModule = std::unique_ptr<Module>(new Mock<Module>(&device, nullptr));
    kernel.module = pMockModule.get();

    ze_group_count_t threadGroupDimensions{1, 1, 1};
    auto pCommandListWithCooperativeKernels = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    pCommandListWithCooperativeKernels->initialize(&device, NEO::EngineGroupType::compute, 0u);

    CmdListKernelLaunchParams launchParams = {};
    launchParams.isCooperative = true;
    pCommandListWithCooperativeKernels->appendLaunchKernelWithParams(&kernel, threadGroupDimensions, nullptr, launchParams);
    pCommandListWithCooperativeKernels->close();
    ze_command_list_handle_t commandListCooperative[] = {pCommandListWithCooperativeKernels->toHandle()};
    CommandListExecutionInternalOptions internalOptions = {};
    auto result = pCommandQueue->executeCommandLists(1, commandListCooperative, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, pMockCsr->submitBatchBufferCalled);

    auto pCommandListWithNonCooperativeKernels = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    pCommandListWithNonCooperativeKernels->initialize(&device, NEO::EngineGroupType::compute, 0u);

    launchParams.isCooperative = false;
    pCommandListWithNonCooperativeKernels->appendLaunchKernelWithParams(&kernel, threadGroupDimensions, nullptr, launchParams);
    pCommandListWithNonCooperativeKernels->close();
    ze_command_list_handle_t commandListNonCooperative[] = {pCommandListWithNonCooperativeKernels->toHandle()};
    result = pCommandQueue->executeCommandLists(1, commandListNonCooperative, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2u, pMockCsr->submitBatchBufferCalled);

    pCommandQueue->destroy();
}

template <typename FamilyType>
void CommandQueueExecuteCommandListsFixtureInit::twoCommandListCommandPreemptionTest(bool preemptionCmdProgramming) {
    ze_command_queue_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
    desc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    auto currentCsr = neoDevice->getDefaultEngine().commandStreamReceiver;

    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device, currentCsr, &desc, false, false, false, returnValue));
    ASSERT_NE(nullptr, commandQueue);
    commandQueue->preemptionCmdSyncProgramming = preemptionCmdProgramming;
    preemptionCmdProgramming = NEO::PreemptionHelper::getRequiredCmdStreamSize<FamilyType>(NEO::PreemptionMode::ThreadGroup, NEO::PreemptionMode::Disabled) > 0u;
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();

    auto commandListDisabled = CommandList::whiteboxCast(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
    commandListDisabled->commandListPreemptionMode = NEO::PreemptionMode::Disabled;
    commandListDisabled->close();

    auto commandListThreadGroup = CommandList::whiteboxCast(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
    commandListThreadGroup->commandListPreemptionMode = NEO::PreemptionMode::ThreadGroup;
    commandListThreadGroup->close();

    ze_command_list_handle_t commandLists[] = {commandListDisabled->toHandle(),
                                               commandListThreadGroup->toHandle(),
                                               commandListDisabled->toHandle()};
    uint32_t numCommandLists = sizeof(commandLists) / sizeof(commandLists[0]);
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    result = commandQueue->synchronize(0);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::PreemptionMode::Disabled, currentCsr->getPreemptionMode());
    result = commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::PreemptionMode::Disabled, currentCsr->getPreemptionMode());

    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, commandQueue->commandStream.getCpuBase(), usedSpaceAfter));
    using STATE_SIP = typename FamilyType::STATE_SIP;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;
    using MI_BATCH_BUFFER_END = typename FamilyType::MI_BATCH_BUFFER_END;
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;

    auto preemptionMode = neoDevice->getPreemptionMode();
    GenCmdList::iterator itor = cmdList.begin();

    GenCmdList::iterator itorCsrCmd = NEO::UnitTestHelper<FamilyType>::findCsrBaseAddressCommand(cmdList.begin(), cmdList.end());
    if (preemptionMode == NEO::PreemptionMode::MidThread) {
        EXPECT_NE(itorCsrCmd, cmdList.end());

        itor = itorCsrCmd;
    } else {
        EXPECT_EQ(itorCsrCmd, cmdList.end());
    }

    GenCmdList::iterator itorStateSip = find<STATE_SIP *>(itor, cmdList.end());
    if (preemptionMode == NEO::PreemptionMode::MidThread) {
        EXPECT_NE(itorStateSip, cmdList.end());

        itor = itorStateSip;
    } else {
        EXPECT_EQ(itorStateSip, cmdList.end());
    }

    constexpr uint32_t registerOffset = 0x2580;
    constexpr uint32_t disabledPreemptionRegisterData = (1 << 2) | (((1 << 1) | (1 << 2)) << 16);
    constexpr uint32_t threadGroupPreemptionRegisterData = (1 << 1) | (((1 << 1) | (1 << 2)) << 16);

    // MMIO programming of 1st disabled preemption command list: initial->disabled
    MI_LOAD_REGISTER_IMM *lriCmd = nullptr;
    auto itorLri = find<MI_LOAD_REGISTER_IMM *>(itor, cmdList.end());
    if (preemptionCmdProgramming) {
        EXPECT_NE(itorLri, cmdList.end());
        lriCmd = static_cast<MI_LOAD_REGISTER_IMM *>(*itorLri);
        EXPECT_EQ(registerOffset, lriCmd->getRegisterOffset());
        EXPECT_EQ(disabledPreemptionRegisterData, lriCmd->getDataDword());

        // verify presence of sync PIPE_CONTROL just before LRI switching preemption
        auto itorPipeControl = itorLri;
        --itorPipeControl;
        auto pipeControlCmd = genCmdCast<PIPE_CONTROL *>(*itorPipeControl);
        if (commandQueue->preemptionCmdSyncProgramming) {
            EXPECT_NE(nullptr, pipeControlCmd);
        } else {
            EXPECT_EQ(nullptr, pipeControlCmd);
        }

        itor = itorLri;
    } else {
        EXPECT_EQ(itorLri, cmdList.end());
    }

    // next should be BB_START to 1st disabled preemption Cmd List
    auto itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
    EXPECT_NE(itorBBStart, cmdList.end());
    itor = itorBBStart;

    // MMIO programming of thread-group preemption command list: disabled->thread-group
    itorLri = find<MI_LOAD_REGISTER_IMM *>(itor, cmdList.end());
    if (preemptionCmdProgramming) {
        EXPECT_NE(itorLri, cmdList.end());

        lriCmd = static_cast<MI_LOAD_REGISTER_IMM *>(*itorLri);
        EXPECT_EQ(registerOffset, lriCmd->getRegisterOffset());
        EXPECT_EQ(threadGroupPreemptionRegisterData, lriCmd->getDataDword());

        // verify presence of sync PIPE_CONTROL just before LRI switching preemption
        auto itorPipeControl = itorLri;
        --itorPipeControl;
        auto pipeControlCmd = genCmdCast<PIPE_CONTROL *>(*itorPipeControl);
        if (commandQueue->preemptionCmdSyncProgramming) {
            EXPECT_NE(nullptr, pipeControlCmd);
        } else {
            EXPECT_EQ(nullptr, pipeControlCmd);
        }

        itor = itorLri;
    } else {
        EXPECT_EQ(itorLri, cmdList.end());
    }

    // start of thread-group preemption Cmd List
    itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
    EXPECT_NE(itorBBStart, cmdList.end());
    itor = itorBBStart;

    // MMIO programming of 2nd disabled preemption command list: thread-group->disabled
    itorLri = find<MI_LOAD_REGISTER_IMM *>(itor, cmdList.end());
    if (preemptionCmdProgramming) {
        EXPECT_NE(itorLri, cmdList.end());
        lriCmd = static_cast<MI_LOAD_REGISTER_IMM *>(*itorLri);
        EXPECT_EQ(registerOffset, lriCmd->getRegisterOffset());
        EXPECT_EQ(disabledPreemptionRegisterData, lriCmd->getDataDword());

        // verify presence of sync PIPE_CONTROL just before LRI switching preemption
        auto itorPipeControl = itorLri;
        --itorPipeControl;
        auto pipeControlCmd = genCmdCast<PIPE_CONTROL *>(*itorPipeControl);
        if (commandQueue->preemptionCmdSyncProgramming) {
            EXPECT_NE(nullptr, pipeControlCmd);
        } else {
            EXPECT_EQ(nullptr, pipeControlCmd);
        }

        itor = itorLri;
    } else {
        EXPECT_EQ(itorLri, cmdList.end());
    }

    // start of 2nd disabled preemption command list
    itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
    EXPECT_NE(itorBBStart, cmdList.end());
    itor = itorBBStart;

    // BB end or ULLS BB start
    if (currentCsr->isDirectSubmissionEnabled()) {
        itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
        EXPECT_NE(itorBBStart, cmdList.end());
        itor = itorBBStart;
    } else {
        auto itorBBEnd = find<MI_BATCH_BUFFER_END *>(itor, cmdList.end());
        EXPECT_NE(itorBBEnd, cmdList.end());
        itor = itorBBEnd;
    }

    GenCmdList::iterator firstExecListItor = itor;

    // second execution of command lists:

    // BB_START to 1st disabled preemption Cmd List
    itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
    EXPECT_NE(itorBBStart, cmdList.end());

    // no MMIO programming prior 1st disabled cmd list, since command queue retains disabled preemption state
    itorLri = find<MI_LOAD_REGISTER_IMM *>(itor, itorBBStart);
    EXPECT_EQ(itorLri, itorBBStart);
    itor = itorBBStart;

    // MMIO programming of thread-group preemption command list: disabled->thread-group
    itorLri = find<MI_LOAD_REGISTER_IMM *>(itor, cmdList.end());
    if (preemptionCmdProgramming) {
        EXPECT_NE(itorLri, cmdList.end());

        lriCmd = static_cast<MI_LOAD_REGISTER_IMM *>(*itorLri);
        EXPECT_EQ(registerOffset, lriCmd->getRegisterOffset());
        EXPECT_EQ(threadGroupPreemptionRegisterData, lriCmd->getDataDword());

        // verify presence of sync PIPE_CONTROL just before LRI switching preemption
        auto itorPipeControl = itorLri;
        --itorPipeControl;
        auto pipeControlCmd = genCmdCast<PIPE_CONTROL *>(*itorPipeControl);
        if (commandQueue->preemptionCmdSyncProgramming) {
            EXPECT_NE(nullptr, pipeControlCmd);
        } else {
            EXPECT_EQ(nullptr, pipeControlCmd);
        }

        itor = itorLri;
    } else {
        EXPECT_EQ(itorLri, cmdList.end());
    }

    // start of thread-group preemption Cmd List
    itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
    EXPECT_NE(itorBBStart, cmdList.end());
    itor = itorBBStart;

    // MMIO programming of 2nd disabled preemption command list: thread-group->disabled
    itorLri = find<MI_LOAD_REGISTER_IMM *>(itor, cmdList.end());
    if (preemptionCmdProgramming) {
        EXPECT_NE(itorLri, cmdList.end());
        lriCmd = static_cast<MI_LOAD_REGISTER_IMM *>(*itorLri);
        EXPECT_EQ(registerOffset, lriCmd->getRegisterOffset());
        EXPECT_EQ(disabledPreemptionRegisterData, lriCmd->getDataDword());

        // verify presence of sync PIPE_CONTROL just before LRI switching preemption
        auto itorPipeControl = itorLri;
        --itorPipeControl;
        auto pipeControlCmd = genCmdCast<PIPE_CONTROL *>(*itorPipeControl);
        if (commandQueue->preemptionCmdSyncProgramming) {
            EXPECT_NE(nullptr, pipeControlCmd);
        } else {
            EXPECT_EQ(nullptr, pipeControlCmd);
        }

        itor = itorLri;
    } else {
        EXPECT_EQ(itorLri, cmdList.end());
    }

    // start of 2nd disabled preemption command list
    itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
    EXPECT_NE(itorBBStart, cmdList.end());
    itor = itorBBStart;

    // BB end or ULLS BB start
    if (currentCsr->isDirectSubmissionEnabled()) {
        itorBBStart = find<MI_BATCH_BUFFER_START *>(itor, cmdList.end());
        EXPECT_NE(itorBBStart, cmdList.end());
    } else {
        auto itorBBEnd = find<MI_BATCH_BUFFER_END *>(itor, cmdList.end());
        EXPECT_NE(itorBBEnd, cmdList.end());
    }

    auto allCsrCmds = NEO::UnitTestHelper<FamilyType>::findAllMidThreadPreemptionAllocationCommand(cmdList.begin(), cmdList.end());
    auto allStateSips = findAll<STATE_SIP *>(cmdList.begin(), cmdList.end());
    if (preemptionMode == NEO::PreemptionMode::MidThread) {
        EXPECT_EQ(1u, allStateSips.size());
        EXPECT_EQ(1u, allCsrCmds.size());
    } else {
        EXPECT_EQ(0u, allStateSips.size());
        EXPECT_EQ(0u, allCsrCmds.size());
    }

    auto firstExecMmioCount = countMmio<FamilyType>(cmdList.begin(), firstExecListItor, registerOffset);
    size_t expectedMmioCount = preemptionCmdProgramming ? 3u : 0u;
    EXPECT_EQ(expectedMmioCount, firstExecMmioCount);

    // Count next MMIOs for preemption - only two should be present as last cmdlist from 1st exec
    // and first cmdlist from 2nd exec has the same mode - cmdQ state should remember it
    auto secondExecMmioCount = countMmio<FamilyType>(firstExecListItor, cmdList.end(), registerOffset);
    expectedMmioCount = preemptionCmdProgramming ? 2u : 0u;
    EXPECT_EQ(expectedMmioCount, secondExecMmioCount);

    commandListDisabled->destroy();
    commandListThreadGroup->destroy();
    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, GivenCmdListsWithDifferentPreemptionModesWhenExecutingThenQueuePreemptionIsSwitchedAndStateSipProgrammedOnce) {
    if (heaplessModeEnabled) {
        GTEST_SKIP();
    }
    twoCommandListCommandPreemptionTest<FamilyType>(false);
}

HWTEST_F(CommandQueueExecuteCommandLists, GivenCmdListsWithDifferentPreemptionModesWhenNoCmdStreamPreemptionRequiredThenNoCmdStreamProgrammingAndStateSipProgrammedOnce) {
    if (heaplessModeEnabled) {
        GTEST_SKIP();
    }

    twoCommandListCommandPreemptionTest<FamilyType>(true);
}

HWTEST_F(CommandQueueExecuteCommandLists, GivenCopyCommandQueueWhenExecutingCopyCommandListThenExpectNoPreemptionProgramming) {
    if (heaplessModeEnabled) {
        GTEST_SKIP();
    }

    using STATE_SIP = typename FamilyType::STATE_SIP;

    constexpr uint32_t preemptionRegisterOffset = 0x2580;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::copy, 0u, returnValue, false));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

    // force command list to have preemption state to verify this state is not used during execution
    whiteBoxCmdList->commandListPreemptionMode = NEO::PreemptionMode::MidThread;

    auto currentCsr = neoDevice->getDefaultEngine().commandStreamReceiver;
    EXPECT_EQ(NEO::PreemptionMode::Initial, currentCsr->getPreemptionMode());

    const ze_command_queue_desc_t desc{};
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          currentCsr,
                                                          &desc,
                                                          true,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    EXPECT_TRUE(commandQueue->peekIsCopyOnlyCommandQueue());

    commandList->close();
    zet_command_list_handle_t cmdListHandle = commandList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    returnValue = commandQueue->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    size_t usedSpaceAfter = commandQueue->commandStream.getUsed();

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        commandQueue->commandStream.getCpuBase(),
        usedSpaceAfter));

    size_t preemptionMmioCount = countMmio<FamilyType>(cmdList.begin(), cmdList.end(), preemptionRegisterOffset);
    constexpr size_t expectedMmioCount = 0;
    EXPECT_EQ(expectedMmioCount, preemptionMmioCount);

    auto allStateSips = findAll<STATE_SIP *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(0u, allStateSips.size());

    auto allCsrCmds = NEO::UnitTestHelper<FamilyType>::findAllMidThreadPreemptionAllocationCommand(cmdList.begin(), cmdList.end());
    EXPECT_EQ(0u, allCsrCmds.size());

    EXPECT_EQ(NEO::PreemptionMode::Initial, currentCsr->getPreemptionMode());

    commandQueue->destroy();
}

struct CommandQueueExecuteCommandListSWTagsTestsFixture : public DeviceFixture {
    void setUp() {
        debugManager.flags.EnableSWTags.set(true);
        debugManager.flags.DispatchCmdlistCmdBufferPrimary.set(0);

        DeviceFixture::setUp();

        ze_result_t returnValue;
        auto cmdList = CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false);
        commandLists[0] = cmdList->toHandle();
        ASSERT_NE(nullptr, commandLists[0]);
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
        cmdList->close();

        ze_command_queue_desc_t desc = {};
        commandQueue = whiteboxCast(CommandQueue::create(device,
                                                         neoDevice->getDefaultEngine().commandStreamReceiver,
                                                         &desc,
                                                         false,
                                                         false,
                                                         false,
                                                         returnValue));
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
        ASSERT_NE(nullptr, commandQueue);
    }

    void tearDown() {
        commandQueue->destroy();

        for (auto i = 0u; i < numCommandLists; i++) {
            auto commandList = CommandList::fromHandle(commandLists[i]);
            commandList->destroy();
        }

        DeviceFixture::tearDown();
    }

    DebugManagerStateRestore dbgRestorer;
    const static uint32_t numCommandLists = 1;
    ze_command_list_handle_t commandLists[numCommandLists];
    L0::ult::CommandQueue *commandQueue;
};

using CommandQueueExecuteCommandListSWTagsTests = Test<CommandQueueExecuteCommandListSWTagsTestsFixture>;

HWTEST_F(CommandQueueExecuteCommandListSWTagsTests, givenEnableSWTagsWhenExecutingCommandListThenHeapAddressesAreInserted) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    using Parse = typename FamilyType::Parse;

    if (commandQueue->heaplessModeEnabled) {
        GTEST_SKIP();
    }
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    auto result = commandQueue->executeCommandLists(1, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, ptrOffset(commandQueue->commandStream.getCpuBase(), 0), usedSpaceAfter));

    auto sdis = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
    ASSERT_LE(2u, sdis.size());

    auto dbgdocSDI = genCmdCast<MI_STORE_DATA_IMM *>(*sdis[0]);
    auto dbgddiSDI = genCmdCast<MI_STORE_DATA_IMM *>(*sdis[1]);

    EXPECT_EQ(dbgdocSDI->getAddress(), neoDevice->getRootDeviceEnvironment().tagsManager->getBXMLHeapAllocation()->getGpuAddress());
    EXPECT_EQ(dbgddiSDI->getAddress(), neoDevice->getRootDeviceEnvironment().tagsManager->getSWTagHeapAllocation()->getGpuAddress());
}

HWTEST_F(CommandQueueExecuteCommandListSWTagsTests, givenEnableSWTagsAndCommandListWithDifferentPreemtpionWhenExecutingCommandListThenPipeControlReasonTagIsInserted) {
    using MI_NOOP = typename FamilyType::MI_NOOP;
    using Parse = typename FamilyType::Parse;

    CommandList::whiteboxCast(CommandList::fromHandle(commandLists[0]))->commandListPreemptionMode = PreemptionMode::Disabled;
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    auto result = commandQueue->executeCommandLists(1, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, ptrOffset(commandQueue->commandStream.getCpuBase(), 0), usedSpaceAfter));

    auto noops = findAll<MI_NOOP *>(cmdList.begin(), cmdList.end());
    ASSERT_LE(2u, noops.size());

    bool tagFound = false;
    for (auto it = noops.begin(); it != noops.end() && !tagFound; ++it) {

        auto noop = genCmdCast<MI_NOOP *>(*(*it));
        if (NEO::SWTags::BaseTag::getMarkerNoopID(SWTags::OpCode::pipeControlReason) == noop->getIdentificationNumber() &&
            noop->getIdentificationNumberRegisterWriteEnable() &&
            ++it != noops.end()) {

            noop = genCmdCast<MI_NOOP *>(*(*it));
            if (noop->getIdentificationNumber() & 1 << 21 &&
                noop->getIdentificationNumberRegisterWriteEnable()) {
                tagFound = true;
            }
        }
    }
    EXPECT_TRUE(tagFound);
}

HWTEST2_F(CommandQueueExecuteCommandListSWTagsTests, givenEnableSWTagsAndHeaplessModeWhenExecutingCommandListThenHeapAddressesAreInsertedAndMadeResident, IsHeaplessRequired) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    using Parse = typename FamilyType::Parse;

    ASSERT_TRUE(commandQueue->heaplessModeEnabled);

    auto csr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(commandQueue->getCsr());
    csr->storeMakeResidentAllocations = true;
    auto tagsManager = neoDevice->getRootDeviceEnvironment().tagsManager.get();
    auto bxmlHeapAllocation = tagsManager->getBXMLHeapAllocation();
    auto swTagHeapAllocation = tagsManager->getSWTagHeapAllocation();

    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    auto result = commandQueue->executeCommandLists(1, commandLists, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList,
                                          ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore),
                                          usedSpaceAfter - usedSpaceBefore));

    auto sdis = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());

    bool bxmlHeapAddressFound = false;
    bool swTagHeapAddressFound = false;
    for (auto &sdi : sdis) {
        auto storeDataImm = genCmdCast<MI_STORE_DATA_IMM *>(*sdi);
        if (storeDataImm->getAddress() == bxmlHeapAllocation->getGpuAddress()) {
            bxmlHeapAddressFound = true;
        } else if (storeDataImm->getAddress() == swTagHeapAllocation->getGpuAddress()) {
            swTagHeapAddressFound = true;
        }
    }

    EXPECT_TRUE(bxmlHeapAddressFound);
    EXPECT_TRUE(swTagHeapAddressFound);

    EXPECT_TRUE(csr->isMadeResident(bxmlHeapAllocation));
    EXPECT_TRUE(csr->isMadeResident(swTagHeapAllocation));
}

template <typename GfxFamily>
void findPartitionRegister(GenCmdList &cmdList, bool expectToFind) {
    using MI_LOAD_REGISTER_MEM = typename GfxFamily::MI_LOAD_REGISTER_MEM;
    using MI_LOAD_REGISTER_IMM = typename GfxFamily::MI_LOAD_REGISTER_IMM;

    auto loadRegisterMemList = findAll<MI_LOAD_REGISTER_MEM *>(cmdList.begin(), cmdList.end());
    bool wparidRegisterFound = false;
    for (size_t i = 0; i < loadRegisterMemList.size(); i++) {
        auto loadRegMem = reinterpret_cast<MI_LOAD_REGISTER_MEM *>(*loadRegisterMemList[i]);
        if (NEO::PartitionRegisters<GfxFamily>::wparidCCSOffset == loadRegMem->getRegisterAddress()) {
            wparidRegisterFound = true;
        }
    }

    auto loadRegisterImmList = findAll<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), cmdList.end());
    bool offsetRegisterFound = false;
    for (size_t i = 0; i < loadRegisterImmList.size(); i++) {
        auto loadRegImm = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*loadRegisterImmList[i]);
        if (NEO::PartitionRegisters<GfxFamily>::addressOffsetCCSOffset == loadRegImm->getRegisterOffset()) {
            offsetRegisterFound = true;
        }
    }

    if (expectToFind) {
        EXPECT_TRUE(wparidRegisterFound);
        EXPECT_TRUE(offsetRegisterFound);
    } else {
        EXPECT_FALSE(wparidRegisterFound);
        EXPECT_FALSE(offsetRegisterFound);
    }
}

HWTEST2_F(MultiDeviceCommandQueueExecuteCommandLists, givenMultiplePartitionCountWhenExecutingCmdListThenExpectMmioProgrammingAndCorrectEstimation, IsAtLeastXeCore) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using POST_SYNC_OPERATION = typename FamilyType::PIPE_CONTROL::POST_SYNC_OPERATION;
    using Parse = typename FamilyType::Parse;

    auto neoDevice = device->getNEODevice();
    auto csr = reinterpret_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(neoDevice->getDefaultEngine().commandStreamReceiver);
    csr->useNotifyEnableForPostSync = true;

    ze_command_queue_desc_t desc{};
    desc.ordinal = 0u;
    desc.index = 0u;
    desc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    desc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    ze_result_t returnValue;

    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    EXPECT_EQ(2u, commandQueue->partitionCount);
    ASSERT_NE(nullptr, commandQueue);

    ze_fence_desc_t fenceDesc{};
    auto fence = whiteboxCast(Fence::create(commandQueue, &fenceDesc));
    ASSERT_NE(nullptr, fence);
    ze_fence_handle_t fenceHandle = fence->toHandle();

    // 1st execute call initialized pipeline
    auto usedSpaceBefore1stExecute = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    auto result = commandQueue->executeCommandLists(numCommandLists, commandLists, fenceHandle, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto usedSpaceOn1stExecute = commandQueue->commandStream.getUsed() - usedSpaceBefore1stExecute;

    // 1st call then initialize registers
    GenCmdList cmdList;

    if (csr->commandStreamHeaplessProlog) {
        ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, ptrOffset(csr->commandStreamHeaplessProlog->getCpuBase(), 0), csr->commandStreamHeaplessProlog->getUsed()));
    } else {
        ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore1stExecute), usedSpaceOn1stExecute));
    }
    findPartitionRegister<FamilyType>(cmdList, true);

    auto usedSpaceBefore2ndExecute = commandQueue->commandStream.getUsed();
    result = commandQueue->executeCommandLists(numCommandLists, commandLists, fenceHandle, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto usedSpaceAfter2ndExecute = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter2ndExecute, usedSpaceBefore2ndExecute);
    size_t cmdBufferSizeWithoutMmioProgramming = usedSpaceAfter2ndExecute - usedSpaceBefore2ndExecute;

    for (auto i = 0u; i < numCommandLists; i++) {
        auto commandList = CommandList::whiteboxCast(CommandList::fromHandle(commandLists[i]));
        commandList->partitionCount = 2;
    }

    cmdList.clear();
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore2ndExecute), cmdBufferSizeWithoutMmioProgramming));
    findPartitionRegister<FamilyType>(cmdList, false);

    auto usedSpaceBefore3rdExecute = commandQueue->commandStream.getUsed();
    result = commandQueue->executeCommandLists(numCommandLists, commandLists, fenceHandle, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    auto usedSpaceAfter3rdExecute = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter3rdExecute, usedSpaceBefore3rdExecute);
    size_t cmdBufferSizeWithMmioProgramming = usedSpaceAfter3rdExecute - usedSpaceBefore3rdExecute;

    EXPECT_GE(cmdBufferSizeWithMmioProgramming, cmdBufferSizeWithoutMmioProgramming);

    cmdList.clear();
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore3rdExecute), cmdBufferSizeWithMmioProgramming));
    findPartitionRegister<FamilyType>(cmdList, false);

    auto pipeControlList = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());

    uint32_t foundPostSyncPipeControl = 0u;
    for (size_t i = 0; i < pipeControlList.size(); i++) {
        auto pipeControl = reinterpret_cast<PIPE_CONTROL *>(*pipeControlList[i]);
        if (pipeControl->getPostSyncOperation() == POST_SYNC_OPERATION::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA) {
            EXPECT_TRUE(pipeControl->getWorkloadPartitionIdOffsetEnable());
            foundPostSyncPipeControl++;
            EXPECT_TRUE(pipeControl->getNotifyEnable());
        }
    }
    EXPECT_EQ(1u, foundPostSyncPipeControl);

    fence->destroy();
    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, GivenUpdateTaskCountFromWaitWhenExecutingCommandListWithFenceThenDispatchPostSyncCommandAndUpdateFlushedTaskCount) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using Parse = typename FamilyType::Parse;

    DebugManagerStateRestore restorer;
    debugManager.flags.UpdateTaskCountFromWait.set(1);

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::copy, 0u, returnValue, false));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);

    auto csr = reinterpret_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(neoDevice->getDefaultEngine().commandStreamReceiver);
    csr->useNotifyEnableForPostSync = true;

    const ze_command_queue_desc_t desc{};
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          true,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);

    ze_fence_desc_t fenceDesc{};
    auto fence = whiteboxCast(Fence::create(commandQueue, &fenceDesc));
    ASSERT_NE(nullptr, fence);
    ze_fence_handle_t fenceHandle = fence->toHandle();

    commandList->close();
    zet_command_list_handle_t cmdListHandle = commandList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    returnValue = commandQueue->executeCommandLists(1, &cmdListHandle, fenceHandle, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    size_t usedSpaceAfter = commandQueue->commandStream.getUsed();

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, commandQueue->commandStream.getCpuBase(), usedSpaceAfter));

    uint32_t foundPostSyncMiFlush = 0u;
    auto miFlushList = findAll<MI_FLUSH_DW *>(cmdList.begin(), cmdList.end());
    for (auto cmdIt : miFlushList) {
        auto miFlush = reinterpret_cast<MI_FLUSH_DW *>(*cmdIt);

        if (miFlush->getPostSyncOperation() == MI_FLUSH_DW::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA_QWORD) {
            foundPostSyncMiFlush++;
            EXPECT_TRUE(miFlush->getNotifyEnable());
        }
    }
    EXPECT_EQ(1u, foundPostSyncMiFlush);
    EXPECT_EQ(csr->peekTaskCount(), csr->peekLatestFlushedTaskCount());

    fence->destroy();
    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteCommandLists, GivenCopyCommandQueueWhenExecutingCopyCommandListWithFenceThenExpectSingleCopyPostSyncCommand) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using Parse = typename FamilyType::Parse;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::copy, 0u, returnValue, false));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);

    auto csr = reinterpret_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(neoDevice->getDefaultEngine().commandStreamReceiver);
    csr->useNotifyEnableForPostSync = true;

    const ze_command_queue_desc_t desc{};
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          neoDevice->getDefaultEngine().commandStreamReceiver,
                                                          &desc,
                                                          true,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);

    ze_fence_desc_t fenceDesc{};
    auto fence = whiteboxCast(Fence::create(commandQueue, &fenceDesc));
    ASSERT_NE(nullptr, fence);
    ze_fence_handle_t fenceHandle = fence->toHandle();

    zet_command_list_handle_t cmdListHandle = commandList->toHandle();
    commandList->close();
    CommandListExecutionInternalOptions internalOptions = {};
    returnValue = commandQueue->executeCommandLists(1, &cmdListHandle, fenceHandle, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    size_t usedSpaceAfter = commandQueue->commandStream.getUsed();

    GenCmdList cmdList;
    ASSERT_TRUE(Parse::parseCommandBuffer(cmdList, commandQueue->commandStream.getCpuBase(), usedSpaceAfter));

    uint32_t foundPostSyncMiFlush = 0u;
    auto miFlushList = findAll<MI_FLUSH_DW *>(cmdList.begin(), cmdList.end());
    for (auto cmdIt : miFlushList) {
        auto miFlush = reinterpret_cast<MI_FLUSH_DW *>(*cmdIt);

        if (miFlush->getPostSyncOperation() == MI_FLUSH_DW::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA_QWORD) {
            foundPostSyncMiFlush++;
            EXPECT_TRUE(miFlush->getNotifyEnable());
        }
    }
    EXPECT_EQ(1u, foundPostSyncMiFlush);

    fence->destroy();
    commandQueue->destroy();
}

template <typename FamilyType>
void CommandQueueExecuteCommandListsFixtureInit::testPatchPreambleAsyncPatchList(bool copyEngine) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    ze_result_t returnValue;
    ze_command_queue_desc_t queueDesc{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    queueDesc.ordinal = 0u;
    queueDesc.index = 0u;
    queueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    WhiteBox<L0::CommandQueue> *commandQueue = whiteboxCast(CommandQueue::create(device,
                                                                                 neoDevice->getDefaultEngine().commandStreamReceiver,
                                                                                 &queueDesc,
                                                                                 copyEngine,
                                                                                 false,
                                                                                 false,
                                                                                 returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

    auto engineType = copyEngine ? NEO::EngineGroupType::copy : NEO::EngineGroupType::compute;

    auto commandList = CommandList::create(device, engineType, 0u, returnValue, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

    size_t expectedEncodePatchSize = 0;
    alignas(4) uint8_t patchSource1[4] = {0xFA, 0xFB, 0xFC, 0xFD};
    constexpr uint64_t gpuDest1 = 0x1000;

    expectedEncodePatchSize += NEO::EncodeDataMemory<FamilyType>::getCommandSizeForEncode(sizeof(patchSource1));

    alignas(4) uint8_t patchSource2[12] = {0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5};
    constexpr uint64_t gpuDest2 = 0x2000;

    expectedEncodePatchSize += NEO::EncodeDataMemory<FamilyType>::getCommandSizeForEncode(sizeof(patchSource2));

    auto &asyncPatchListContainer = commandList->getAsyncPatchContainer();

    asyncPatchListContainer.push_back({gpuDest1, patchSource1, sizeof(patchSource1)});
    asyncPatchListContainer.push_back({gpuDest2, patchSource2, sizeof(patchSource2)});

    commandList->close();
    EXPECT_EQ(expectedEncodePatchSize, commandList->getAsyncPatchlistPatchSize());

    commandList->reset();
    EXPECT_EQ(0u, commandList->getAsyncPatchlistPatchSize());
    EXPECT_EQ(0u, asyncPatchListContainer.size());

    asyncPatchListContainer.push_back({gpuDest1, patchSource1, sizeof(patchSource1)});
    asyncPatchListContainer.push_back({gpuDest2, patchSource2, sizeof(patchSource2)});

    commandList->close();
    EXPECT_EQ(expectedEncodePatchSize, commandList->getAsyncPatchlistPatchSize());

    ze_command_list_handle_t commandListHandle = commandList->toHandle();

    commandQueue->setPatchingPreamble(true);

    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    CommandListExecutionInternalOptions internalOptions = {};
    returnValue = commandQueue->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore), usedSpaceAfter - usedSpaceBefore));

    auto sdiCmds = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(0u, sdiCmds.size());

    uint64_t expectedDestinations[] = {gpuDest1, gpuDest2, gpuDest2 + 8};
    uint32_t expectedDwords[] = {0xFDFCFBFA, 0x00000000, 0xEDECEBEA, 0xA1A0EFEE, 0xA5A4A3A2, 0x00000000};

    uint32_t foundPatchingSdi = 0;

    for (auto &sdiCmd : sdiCmds) {
        auto sdi = reinterpret_cast<MI_STORE_DATA_IMM *>(*sdiCmd);
        auto it = std::find(std::begin(expectedDestinations), std::end(expectedDestinations), sdi->getAddress());
        if (it != std::end(expectedDestinations)) {
            foundPatchingSdi++;
            auto index = std::distance(std::begin(expectedDestinations), it);
            EXPECT_EQ(expectedDwords[2 * index], sdi->getDataDword0());
            EXPECT_EQ(expectedDwords[2 * index + 1], sdi->getDataDword1());
        }
    }
    EXPECT_EQ(3u, foundPatchingSdi);

    EXPECT_EQ(0u, asyncPatchListContainer.size());
    EXPECT_EQ(0u, commandList->getAsyncPatchlistPatchSize());

    commandList->destroy();
    commandQueue->destroy();
}

using CommandQueueExecuteDefaultCommandLists = Test<CommandQueueExecuteCommandListsFixture<-1>>;

HWTEST_F(CommandQueueExecuteDefaultCommandLists,
         givenPatchPreambleSetToComputeQueueWhenExecutingCommandListWithAsyncPatchListThenSdiCommandWithContentDispatched) {
    testPatchPreambleAsyncPatchList<FamilyType>(false);
}

HWTEST_F(CommandQueueExecuteDefaultCommandLists,
         givenPatchPreambleSetToCopyQueueWhenExecutingCommandListWithAsyncPatchListThenSdiCommandWithContentDispatched) {
    testPatchPreambleAsyncPatchList<FamilyType>(true);
}

HWTEST_F(CommandQueueExecuteDefaultCommandLists, givenPatchPreambleCrossSyncWhenTwoCommandListsExecutedWithOwnSyncRequirementThenCommandsAreDispatchedInCorrectOrder) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using POST_SYNC_OPERATION = typename FamilyType::PIPE_CONTROL::POST_SYNC_OPERATION;
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    const bool useSemaphore64bCmd = neoDevice->getDeviceInfo().semaphore64bCmdSupport;
    const bool qwordIndirect = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(FamilyType::isQwordInOrderCounter, useSemaphore64bCmd);

    ze_result_t returnValue;
    ze_command_queue_desc_t queueDesc{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    queueDesc.ordinal = 0u;
    queueDesc.index = 0u;
    queueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    WhiteBox<L0::CommandQueue> *commandQueue = whiteboxCast(CommandQueue::create(device,
                                                                                 neoDevice->getDefaultEngine().commandStreamReceiver,
                                                                                 &queueDesc,
                                                                                 false,
                                                                                 false,
                                                                                 false,
                                                                                 returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto csr = commandQueue->getCsr();
    auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(csr);
    ultCsr->storeMakeResidentAllocations = true;

    auto commandList1 = CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ze_command_list_handle_t commandListHandle1 = commandList1->toHandle();
    commandList1->close();

    auto cmdList1StartingGpuAddress = commandList1->getCmdContainer().getCmdBufferAllocations()[0]->getGpuAddress();

    auto commandList2 = CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ze_command_list_handle_t commandListHandle2 = commandList2->toHandle();
    commandList2->close();

    auto cmdList2StartingGpuAddress = commandList2->getCmdContainer().getCmdBufferAllocations()[0]->getGpuAddress();

    PatchPreambleCounter externalCounterForCmdList1 = 0x10;
    PatchPreambleDeviceGpuAddress externalDeviceGpuAddressForCmdList1 = 0xABC000;
    MockGraphicsAllocation externalAllocForCmdList1(nullptr, externalDeviceGpuAddressForCmdList1, 0x8);

    PatchPreambleDeviceGpuAddress externalDeviceGpuAddressForCmdList2 = 0xDEF000;
    MockGraphicsAllocation externalAllocForCmdList2(nullptr, externalDeviceGpuAddressForCmdList2, 0x8);
    PatchPreambleCounter externalCounterForCmdList2 = 0x20;

    CountersCrossSyncContainer crossSyncContainer;
    crossSyncContainer.patchPreambleCrossSyncList.push_back({externalCounterForCmdList1,
                                                             externalDeviceGpuAddressForCmdList1,
                                                             &externalAllocForCmdList1,
                                                             commandList1});
    crossSyncContainer.patchPreambleCrossSyncList.push_back({externalCounterForCmdList2,
                                                             externalDeviceGpuAddressForCmdList2,
                                                             &externalAllocForCmdList2,
                                                             commandList2});

    commandQueue->setPatchingPreamble(true);

    // initialize internal patch preamble counter and get counter data
    uint64_t internalCounterValue = 0;
    uint64_t *internalHostAddress = nullptr;
    uint64_t internalHostGpuAddress = 0;
    NEO::GraphicsAllocation *internalHostGraphicsAllocation = nullptr;
    uint64_t internalDeviceGpuAddress = 0;
    NEO::GraphicsAllocation *internalDeviceNodeGraphicsAllocation = nullptr;

    commandQueue->getPatchPreambleFullData(internalCounterValue,
                                           internalHostAddress,
                                           internalHostGpuAddress,
                                           internalHostGraphicsAllocation,
                                           internalDeviceGpuAddress,
                                           internalDeviceNodeGraphicsAllocation);

    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.countersCrossSyncContainer = &crossSyncContainer;
    internalOptions.patchPreambleRequiredCounter = internalCounterValue;
    internalOptions.patchPreambleRequiredDevicePostSyncGpuAddress = internalDeviceGpuAddress;

    ze_command_list_handle_t cmdLists[] = {commandListHandle1, commandListHandle2};
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    returnValue = commandQueue->executeCommandLists(2, cmdLists, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    // verify external sync allocations are added to the residency
    EXPECT_TRUE(ultCsr->isMadeResident(&externalAllocForCmdList1));
    EXPECT_TRUE(ultCsr->isMadeResident(&externalAllocForCmdList2));

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore),
        usedSpaceAfter - usedSpaceBefore));

    // first in sequence is device patch preamble post-sync
    auto pipeControlCmds = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
    ASSERT_NE(0u, pipeControlCmds.size());
    auto pipeControlDevicePatchPreamblePostSyncIt = cmdList.end();
    for (auto &pipeControlCmdIt : pipeControlCmds) {
        auto pipeControl = reinterpret_cast<PIPE_CONTROL *>(*pipeControlCmdIt);
        auto actualAddress = NEO::UnitTestHelper<FamilyType>::getPipeControlPostSyncAddress(*pipeControl);
        if (pipeControl->getPostSyncOperation() == POST_SYNC_OPERATION::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA &&
            internalDeviceGpuAddress == actualAddress &&
            pipeControl->getImmediateData() == internalCounterValue) {
            pipeControlDevicePatchPreamblePostSyncIt = pipeControlCmdIt;
            break;
        }
    }
    ASSERT_NE(cmdList.end(), pipeControlDevicePatchPreamblePostSyncIt);

    // now use pipe control iterator as a starting point to search for bb start for 1st command list
    auto bbStartCmds = findAll<MI_BATCH_BUFFER_START *>(pipeControlDevicePatchPreamblePostSyncIt, cmdList.end());
    // expect 2 bb start commands, one for each command list, as there must be a return to the command queue after 1st command list execution
    // to insert 2nd command list sem wait for the external sync and jump to 2nd command list using bb start
    ASSERT_EQ(2u, bbStartCmds.size());
    auto bbStartCmdList1It = cmdList.end();
    auto bbStartCmdList2It = cmdList.end();
    for (auto bbStartCmdIt : bbStartCmds) {
        auto bbs = reinterpret_cast<MI_BATCH_BUFFER_START *>(*bbStartCmdIt);
        if (bbs->getBatchBufferStartAddress() == cmdList1StartingGpuAddress) {
            bbStartCmdList1It = bbStartCmdIt;
        }
        if (bbs->getBatchBufferStartAddress() == cmdList2StartingGpuAddress) {
            bbStartCmdList2It = bbStartCmdIt;
        }
    }
    ASSERT_NE(cmdList.end(), bbStartCmdList1It);
    ASSERT_NE(cmdList.end(), bbStartCmdList2It);

    // between these two commands should be sem wait for 1st command list
    auto semWaitCmds = findAll<MI_SEMAPHORE_WAIT *>(pipeControlDevicePatchPreamblePostSyncIt, bbStartCmdList1It);
    // expect 1 sem wait command for 1st command list
    ASSERT_EQ(1u, semWaitCmds.size());
    auto semWaitBeforeCmdList1Cmd = reinterpret_cast<MI_SEMAPHORE_WAIT *>(*semWaitCmds[0]);
    EXPECT_EQ(externalDeviceGpuAddressForCmdList1, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semWaitBeforeCmdList1Cmd));

    // if qword indirect, find also 2 lri cmds
    if (qwordIndirect) {
        auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(pipeControlDevicePatchPreamblePostSyncIt, bbStartCmdList1It);
        // expect 2 lri commands for 1st command list
        ASSERT_EQ(2u, lriCmds.size());
        auto lriLowerDwordBeforeCmdList1Cmd1 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds[0]);
        EXPECT_EQ(externalCounterForCmdList1, lriLowerDwordBeforeCmdList1Cmd1->getDataDword());
        auto lriHigherDwordBeforeCmdList1Cmd2 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds[1]);
        EXPECT_EQ(0u, lriHigherDwordBeforeCmdList1Cmd2->getDataDword());
    } else {
        EXPECT_EQ(externalCounterForCmdList1, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semWaitBeforeCmdList1Cmd));
    }

    // between 1st and 2nd bb start commands should be sem wait for 2nd command list
    auto semWaitCmds2 = findAll<MI_SEMAPHORE_WAIT *>(bbStartCmdList1It, bbStartCmdList2It);
    // expect 1 sem wait command for 2nd command list
    ASSERT_EQ(1u, semWaitCmds2.size());
    auto semWaitBeforeCmdList2Cmd = reinterpret_cast<MI_SEMAPHORE_WAIT *>(*semWaitCmds2[0]);
    EXPECT_EQ(externalDeviceGpuAddressForCmdList2, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semWaitBeforeCmdList2Cmd));

    // if qword indirect, find also 2 lri cmds
    if (qwordIndirect) {
        auto lriCmds2 = findAll<MI_LOAD_REGISTER_IMM *>(bbStartCmdList1It, bbStartCmdList2It);
        // expect 2 lri commands for 2nd command list
        ASSERT_EQ(2u, lriCmds2.size());
        auto lriLowerDwordBeforeCmdList2Cmd1 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds2[0]);
        EXPECT_EQ(externalCounterForCmdList2, lriLowerDwordBeforeCmdList2Cmd1->getDataDword());
        auto lriHigherDwordBeforeCmdList2Cmd2 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds2[1]);
        EXPECT_EQ(0u, lriHigherDwordBeforeCmdList2Cmd2->getDataDword());
    } else {
        EXPECT_EQ(externalCounterForCmdList2, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semWaitBeforeCmdList2Cmd));
    }

    commandList1->destroy();
    commandList2->destroy();
    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteDefaultCommandLists, givenPatchPreambleInOrderCrossSyncWhenTwoCrossSyncsRequiredAtExecutionThenDispatchTwoSynchronizingSemaphoreCommands) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;

    const bool useSemaphore64bCmd = neoDevice->getDeviceInfo().semaphore64bCmdSupport;
    const bool qwordIndirect = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(FamilyType::isQwordInOrderCounter, useSemaphore64bCmd);

    ze_result_t returnValue;
    ze_command_queue_desc_t queueDesc{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    queueDesc.ordinal = 0u;
    queueDesc.index = 0u;
    queueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    WhiteBox<L0::CommandQueue> *commandQueue = whiteboxCast(CommandQueue::create(device,
                                                                                 neoDevice->getDefaultEngine().commandStreamReceiver,
                                                                                 &queueDesc,
                                                                                 false,
                                                                                 false,
                                                                                 false,
                                                                                 returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto csr = commandQueue->getCsr();
    auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(csr);
    ultCsr->storeMakeResidentAllocations = true;

    auto commandList = CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ze_command_list_handle_t commandListHandle = commandList->toHandle();
    commandList->close();

    uint64_t inOrderCounter1 = 0x10;
    uint64_t inOrderDeviceAddress1 = 0xABC000;
    MockGraphicsAllocation inOrderAllocation1(nullptr, inOrderDeviceAddress1, 0x8);

    uint64_t inOrderCounter2 = 0x20;
    uint64_t inOrderDeviceAddress2 = 0xDEF000;
    MockGraphicsAllocation inOrderAllocation2(nullptr, inOrderDeviceAddress2, 0x8);

    CountersCrossSyncContainer crossSyncContainer;
    crossSyncContainer.immediateCompletionCrossSyncList.push_back({inOrderCounter1,
                                                                   inOrderDeviceAddress1,
                                                                   &inOrderAllocation1,
                                                                   1});
    crossSyncContainer.immediateCompletionCrossSyncList.push_back({inOrderCounter2,
                                                                   inOrderDeviceAddress2,
                                                                   &inOrderAllocation2,
                                                                   1});

    commandQueue->setPatchingPreamble(true);

    // initialize internal patch preamble counter and get counter data
    uint64_t internalCounterValue = 0;
    uint64_t *internalHostAddress = nullptr;
    uint64_t internalHostGpuAddress = 0;
    NEO::GraphicsAllocation *internalHostGraphicsAllocation = nullptr;
    uint64_t internalDeviceGpuAddress = 0;
    NEO::GraphicsAllocation *internalDeviceNodeGraphicsAllocation = nullptr;

    commandQueue->getPatchPreambleFullData(internalCounterValue,
                                           internalHostAddress,
                                           internalHostGpuAddress,
                                           internalHostGraphicsAllocation,
                                           internalDeviceGpuAddress,
                                           internalDeviceNodeGraphicsAllocation);

    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.countersCrossSyncContainer = &crossSyncContainer;
    internalOptions.patchPreambleRequiredCounter = internalCounterValue;
    internalOptions.patchPreambleRequiredDevicePostSyncGpuAddress = internalDeviceGpuAddress;

    ze_command_list_handle_t cmdLists[] = {commandListHandle};
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    returnValue = commandQueue->executeCommandLists(1, cmdLists, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    // verify external sync allocations are added to the residency
    EXPECT_TRUE(ultCsr->isMadeResident(&inOrderAllocation1));
    EXPECT_TRUE(ultCsr->isMadeResident(&inOrderAllocation2));

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore),
        usedSpaceAfter - usedSpaceBefore));

    // synchronization is dispatched before ARB_CHECK starting patch preamble
    auto arbCheckCmds = findAll<MI_ARB_CHECK *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(2u, arbCheckCmds.size());
    auto arbCheckIt = arbCheckCmds[0];

    // now use arb check iterator as an ending point to search for in order sem waits
    auto semWaitCmds = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), arbCheckIt);
    // expect 2 sem waits commands, as there were two in order cross syncs required before the patch preamble
    ASSERT_EQ(2u, semWaitCmds.size());
    auto semWaitForFirstInOrderCrossSync = reinterpret_cast<MI_SEMAPHORE_WAIT *>(*semWaitCmds[0]);
    EXPECT_EQ(inOrderDeviceAddress1, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semWaitForFirstInOrderCrossSync));

    // if qword indirect, find also 2 lri cmds between, for first - between cmdlist begin and 1st sem wait
    if (qwordIndirect) {
        auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), semWaitCmds[0]);
        ASSERT_EQ(2u, lriCmds.size());
        auto lriLowerDwordInOrder1Cmd1 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds[0]);
        EXPECT_EQ(inOrderCounter1, lriLowerDwordInOrder1Cmd1->getDataDword());
        auto lriHigherDwordInOrder1Cmd2 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds[1]);
        EXPECT_EQ(0u, lriHigherDwordInOrder1Cmd2->getDataDword());
    } else {
        EXPECT_EQ(inOrderCounter1, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semWaitForFirstInOrderCrossSync));
    }

    auto semWaitForSecondInOrderCrossSync = reinterpret_cast<MI_SEMAPHORE_WAIT *>(*semWaitCmds[1]);
    EXPECT_EQ(inOrderDeviceAddress2, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semWaitForSecondInOrderCrossSync));
    // if qword indirect, find also 2 lri cmds, for second in order - between 1st and 2nd sem wait
    if (qwordIndirect) {
        auto lriCmds2 = findAll<MI_LOAD_REGISTER_IMM *>(semWaitCmds[0], semWaitCmds[1]);
        ASSERT_EQ(2u, lriCmds2.size());
        auto lriLowerDwordInOrder2Cmd1 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds2[0]);
        EXPECT_EQ(inOrderCounter2, lriLowerDwordInOrder2Cmd1->getDataDword());
        auto lriHigherDwordInOrder2Cmd2 = reinterpret_cast<MI_LOAD_REGISTER_IMM *>(*lriCmds2[1]);
        EXPECT_EQ(0u, lriHigherDwordInOrder2Cmd2->getDataDword());
    } else {
        EXPECT_EQ(inOrderCounter2, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semWaitForSecondInOrderCrossSync));
    }

    commandList->destroy();
    commandQueue->destroy();
}

template <typename FamilyType>
uint64_t getSemaphoreWaitValueForTest(GenCmdList::iterator begin, GenCmdList::iterator semaphoreIt, bool qwordIndirect) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    if (qwordIndirect) {
        auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(begin, semaphoreIt);
        if (lriCmds.size() < 2u) {
            ADD_FAILURE();
            return 0;
        }
        auto lriLower = genCmdCast<MI_LOAD_REGISTER_IMM *>(*lriCmds[lriCmds.size() - 2]);
        auto lriHigher = genCmdCast<MI_LOAD_REGISTER_IMM *>(*lriCmds[lriCmds.size() - 1]);
        return (static_cast<uint64_t>(lriHigher->getDataDword()) << 32) | lriLower->getDataDword();
    }
    return NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphoreIt));
}

template <typename FamilyType>
void testPatchPreambleBarrierDispatch(L0::Device *device, NEO::Device *neoDevice, bool copyEngine) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    const bool useSemaphore64bCmd = neoDevice->getDeviceInfo().semaphore64bCmdSupport;
    const bool qwordIndirect = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(FamilyType::isQwordInOrderCounter, useSemaphore64bCmd);

    ze_result_t returnValue;
    ze_command_queue_desc_t queueDesc{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    WhiteBox<L0::CommandQueue> *commandQueue = whiteboxCast(CommandQueue::create(device,
                                                                                 neoDevice->getDefaultEngine().commandStreamReceiver,
                                                                                 &queueDesc,
                                                                                 copyEngine,
                                                                                 false,
                                                                                 false,
                                                                                 returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(commandQueue->getCsr());
    ultCsr->storeMakeResidentAllocations = true;

    auto engineType = copyEngine ? NEO::EngineGroupType::copy : NEO::EngineGroupType::compute;
    auto commandList1 = CommandList::create(device, engineType, 0u, returnValue, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    commandList1->close();
    auto commandList2 = CommandList::create(device, engineType, 0u, returnValue, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    commandList2->close();

    constexpr uint64_t barrierGpuAddress = 0xABC000;
    constexpr uint64_t arriveValue = 0x1'0000'0003;
    constexpr uint64_t releaseValue = 0x1'0000'0006;
    MockGraphicsAllocation barrierAllocation(nullptr, barrierGpuAddress, 0x200);

    CountersCrossSyncContainer crossSyncContainer;
    crossSyncContainer.barrier.counterGpuAddress = barrierGpuAddress;
    crossSyncContainer.barrier.counterAllocation = &barrierAllocation;
    crossSyncContainer.barrier.arriveValue = arriveValue;
    crossSyncContainer.barrier.releaseValue = releaseValue;
    EXPECT_TRUE(crossSyncContainer.isBarrierRequired());

    commandQueue->setPatchingPreamble(true);

    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.countersCrossSyncContainer = &crossSyncContainer;

    ze_command_list_handle_t cmdLists[] = {commandList1->toHandle(), commandList2->toHandle()};
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    returnValue = commandQueue->executeCommandLists(2, cmdLists, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto usedSpaceAfter = commandQueue->commandStream.getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    EXPECT_TRUE(ultCsr->isMadeResident(&barrierAllocation));

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore),
        usedSpaceAfter - usedSpaceBefore));

    auto arbCheckCmds = findAll<MI_ARB_CHECK *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(2u, arbCheckCmds.size());

    // barrier increments counter twice - arrive before and release after the patch preamble
    auto atomicCmds = findAll<MI_ATOMIC *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(2u, atomicCmds.size());
    for (auto &atomicIt : atomicCmds) {
        auto atomic = genCmdCast<MI_ATOMIC *>(*atomicIt);
        EXPECT_EQ(barrierGpuAddress, atomic->getMemoryAddress());
        EXPECT_EQ(MI_ATOMIC::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_INC8B, atomic->getAtomicOpcode());
        EXPECT_EQ(MI_ATOMIC::DATA_SIZE::DATA_SIZE_QWORD, atomic->getDataSize());
    }

    // arrive is dispatched before the patch preamble
    auto arriveIt = atomicCmds[0];
    EXPECT_EQ(arbCheckCmds[0], find<MI_ARB_CHECK *>(arriveIt, cmdList.end()));
    auto arriveSemWaitCmds = findAll<MI_SEMAPHORE_WAIT *>(arriveIt, arbCheckCmds[0]);
    ASSERT_EQ(1u, arriveSemWaitCmds.size());
    EXPECT_EQ(barrierGpuAddress, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(genCmdCast<MI_SEMAPHORE_WAIT *>(*arriveSemWaitCmds[0])));
    EXPECT_EQ(arriveValue, getSemaphoreWaitValueForTest<FamilyType>(arriveIt, arriveSemWaitCmds[0], qwordIndirect));

    // release is dispatched after the patch preamble, before jumping into the first command list only
    auto releaseIt = atomicCmds[1];
    EXPECT_EQ(releaseIt, find<MI_ATOMIC *>(arbCheckCmds[1], cmdList.end()));
    auto bbStartIt = find<MI_BATCH_BUFFER_START *>(releaseIt, cmdList.end());
    ASSERT_NE(cmdList.end(), bbStartIt);
    auto bbStart = genCmdCast<MI_BATCH_BUFFER_START *>(*bbStartIt);
    EXPECT_EQ(commandList1->getCmdContainer().getCmdBufferAllocations()[0]->getGpuAddress(), bbStart->getBatchBufferStartAddress());

    auto releaseSemWaitCmds = findAll<MI_SEMAPHORE_WAIT *>(releaseIt, bbStartIt);
    ASSERT_EQ(1u, releaseSemWaitCmds.size());
    EXPECT_EQ(barrierGpuAddress, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(genCmdCast<MI_SEMAPHORE_WAIT *>(*releaseSemWaitCmds[0])));
    EXPECT_EQ(releaseValue, getSemaphoreWaitValueForTest<FamilyType>(releaseIt, releaseSemWaitCmds[0], qwordIndirect));

    auto semWaitCmdsAfterRelease = findAll<MI_SEMAPHORE_WAIT *>(releaseSemWaitCmds[0], cmdList.end());
    EXPECT_EQ(1u, semWaitCmdsAfterRelease.size());

    commandList1->destroy();
    commandList2->destroy();
    commandQueue->destroy();
}

HWTEST2_F(CommandQueueExecuteDefaultCommandLists, givenPatchPreambleBarrierWhenExecutingOnComputeQueueThenArriveIsDispatchedBeforeAndReleaseAfterPatchPreamble, IsAtLeastXe3pCore) {
    testPatchPreambleBarrierDispatch<FamilyType>(device, neoDevice, false);
}

HWTEST2_F(CommandQueueExecuteDefaultCommandLists, givenPatchPreambleBarrierWhenExecutingOnCopyQueueThenArriveIsDispatchedBeforeAndReleaseAfterPatchPreamble, IsAtLeastXe3pCore) {
    testPatchPreambleBarrierDispatch<FamilyType>(device, neoDevice, true);
}

HWTEST_F(CommandQueueExecuteDefaultCommandLists, givenPatchPreambleBarrierAndCommandListPreviouslySubmittedOnOtherCsrWhenExecutingThenWaitForPreviousSubmissionIsDispatchedBeforeArrive) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_ARB_CHECK = typename FamilyType::MI_ARB_CHECK;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    const bool qwordIndirect = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(FamilyType::isQwordInOrderCounter, neoDevice->getDeviceInfo().semaphore64bCmdSupport);

    ze_result_t returnValue;
    ze_command_queue_desc_t queueDesc{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    WhiteBox<L0::CommandQueue> *commandQueue = whiteboxCast(CommandQueue::create(device,
                                                                                 neoDevice->getDefaultEngine().commandStreamReceiver,
                                                                                 &queueDesc,
                                                                                 false,
                                                                                 false,
                                                                                 false,
                                                                                 returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    commandQueue->saveWaitForPreamble = true;
    commandQueue->setPatchingPreamble(true);

    auto commandList = CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    commandList->close();
    constexpr uint64_t otherCsrTagGpuAddress = 0xDEF000;
    constexpr TaskCountType previousTaskCount = 0x7;
    MockGraphicsAllocation otherCsrTagAllocation(nullptr, otherCsrTagGpuAddress, 0x100);
    commandList->saveLatestTagAndTaskCount(&otherCsrTagAllocation, previousTaskCount);

    constexpr uint64_t barrierGpuAddress = 0xABC000;
    MockGraphicsAllocation barrierAllocation(nullptr, barrierGpuAddress, 0x200);
    CountersCrossSyncContainer crossSyncContainer;
    crossSyncContainer.barrier.counterGpuAddress = barrierGpuAddress;
    crossSyncContainer.barrier.counterAllocation = &barrierAllocation;
    crossSyncContainer.barrier.arriveValue = 1;
    crossSyncContainer.barrier.releaseValue = 2;

    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.countersCrossSyncContainer = &crossSyncContainer;

    ze_command_list_handle_t cmdListHandle = commandList->toHandle();
    auto usedSpaceBefore = commandQueue->commandStream.getUsed();
    returnValue = commandQueue->executeCommandLists(1, &cmdListHandle, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(commandQueue->commandStream.getCpuBase(), usedSpaceBefore),
        commandQueue->commandStream.getUsed() - usedSpaceBefore));
    auto arbCheckCmds = findAll<MI_ARB_CHECK *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(2u, arbCheckCmds.size());
    auto atomicCmds = findAll<MI_ATOMIC *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(2u, atomicCmds.size());

    auto semWaitsBeforeArrive = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), atomicCmds[0]);
    ASSERT_EQ(1u, semWaitsBeforeArrive.size());
    EXPECT_EQ(otherCsrTagGpuAddress, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(genCmdCast<MI_SEMAPHORE_WAIT *>(*semWaitsBeforeArrive[0])));
    EXPECT_EQ(previousTaskCount, getSemaphoreWaitValueForTest<FamilyType>(cmdList.begin(), semWaitsBeforeArrive[0], qwordIndirect));

    auto semWaitsInPatchPreamble = findAll<MI_SEMAPHORE_WAIT *>(arbCheckCmds[0], arbCheckCmds[1]);
    EXPECT_EQ(0u, semWaitsInPatchPreamble.size());

    commandList->destroy();
    commandQueue->destroy();
}

HWTEST_F(CommandQueueExecuteDefaultCommandLists, givenPatchPreambleBarrierWhenPatchPreambleIsDisabledThenUnrecoverableIsCalled) {
    ze_result_t returnValue;
    ze_command_queue_desc_t queueDesc{ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    WhiteBox<L0::CommandQueue> *commandQueue = whiteboxCast(CommandQueue::create(device,
                                                                                 neoDevice->getDefaultEngine().commandStreamReceiver,
                                                                                 &queueDesc,
                                                                                 false,
                                                                                 false,
                                                                                 false,
                                                                                 returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);

    MockGraphicsAllocation barrierAllocation(nullptr, 0xABC000, 0x200);
    CountersCrossSyncContainer crossSyncContainer;
    crossSyncContainer.barrier.counterGpuAddress = 0xABC000;
    crossSyncContainer.barrier.counterAllocation = &barrierAllocation;
    crossSyncContainer.barrier.arriveValue = 1;
    crossSyncContainer.barrier.releaseValue = 2;

    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.countersCrossSyncContainer = &crossSyncContainer;

    EXPECT_THROW(commandQueue->executeCommandLists(numCommandLists, commandLists, nullptr, internalOptions), std::exception);

    commandQueue->destroy();
}

} // namespace ult
} // namespace L0
