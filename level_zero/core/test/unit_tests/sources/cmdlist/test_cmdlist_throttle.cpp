/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_stream/queue_throttle.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/cmdqueue/internal_queue_throttle_ext.h"
#include "level_zero/core/test/unit_tests/fixtures/cmdlist_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"

namespace L0 {
namespace ult {

using CommandListThrottleTests = Test<CommandListCreateFixture>;

HWTEST_F(CommandListThrottleTests, givenImmediateCommandListWithoutThrottleExtensionWhenCreatedThenThrottleIsMedium) {
    ze_command_queue_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
    desc.pNext = nullptr;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                              &desc,
                                                                              false,
                                                                              NEO::EngineGroupType::renderCompute,
                                                                              returnValue));
    ASSERT_NE(nullptr, commandList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());
    EXPECT_EQ(NEO::QueueThrottle::MEDIUM, whiteBoxCmdList->queueThrottle);
}

HWTEST_F(CommandListThrottleTests, givenImmediateCommandListWithLowThrottleExtensionWhenCreatedThenThrottleIsLow) {
    ze_queue_throttle_ext_desc_t throttleDesc;
    throttleDesc.throttle = NEO::QueueThrottle::LOW;

    ze_command_queue_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
    desc.pNext = &throttleDesc;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                              &desc,
                                                                              false,
                                                                              NEO::EngineGroupType::renderCompute,
                                                                              returnValue));
    ASSERT_NE(nullptr, commandList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());
    EXPECT_EQ(NEO::QueueThrottle::LOW, whiteBoxCmdList->queueThrottle);
}

HWTEST_F(CommandListThrottleTests, givenImmediateCommandListWithHighThrottleExtensionWhenCreatedThenThrottleIsHigh) {
    ze_queue_throttle_ext_desc_t throttleDesc;
    throttleDesc.throttle = NEO::QueueThrottle::HIGH;

    ze_command_queue_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
    desc.pNext = &throttleDesc;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                              &desc,
                                                                              false,
                                                                              NEO::EngineGroupType::renderCompute,
                                                                              returnValue));
    ASSERT_NE(nullptr, commandList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());
    EXPECT_EQ(NEO::QueueThrottle::HIGH, whiteBoxCmdList->queueThrottle);
}

struct CommandListThrottleHostSynchronizeTests : public CommandListThrottleTests {
    std::unique_ptr<L0::CommandList> createImmediateCmdList(NEO::QueueThrottle throttle, ze_command_queue_flags_t flags) {
        ze_queue_throttle_ext_desc_t throttleDesc;
        throttleDesc.throttle = throttle;

        ze_command_queue_desc_t desc = {};
        desc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
        desc.pNext = &throttleDesc;
        desc.flags = flags;

        ze_result_t returnValue;
        std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                                  &desc,
                                                                                  false,
                                                                                  NEO::EngineGroupType::renderCompute,
                                                                                  returnValue));
        EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
        return commandList;
    }

    template <typename FamilyType>
    NEO::UltCommandStreamReceiver<FamilyType> *prepareCsrForWait(L0::CommandList *commandList) {
        auto whiteBoxCmdList = CommandList::whiteboxCast(commandList);
        whiteBoxCmdList->cmdQImmediate->setTaskCount(1);

        auto csr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(commandList->getCsr(false));
        csr->captureWaitForTaskCountWithKmdNotifyInputParams = true;
        csr->waitForTaskCountWithKmdNotifyFallbackReturnValue = NEO::WaitStatus::ready;
        csr->callBaseWaitForCompletionWithTimeout = false;
        csr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
        return csr;
    }
};

HWTEST_F(CommandListThrottleHostSynchronizeTests, givenImmediateCommandListWithLowThrottleWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitWithLowThrottleIsUsed) {
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::LOW, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWait<FamilyType>(commandList.get());

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    ASSERT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    EXPECT_EQ(NEO::QueueThrottle::LOW, csr->waitForTaskCountWithKmdNotifyInputParams[0].throttle);
}

HWTEST_F(CommandListThrottleHostSynchronizeTests, givenImmediateCommandListWithMediumThrottleWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitIsNotUsedAndWaitFunctionIsNotSkipped) {
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWait<FamilyType>(commandList.get());

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_FALSE(csr->latestWaitForCompletionWithTimeoutWaitParams.indefinitelyPoll);
    EXPECT_FALSE(csr->latestWaitForCompletionWithTimeoutWaitParams.enableTimeout);
}

HWTEST_F(CommandListThrottleHostSynchronizeTests, givenImmediateCommandListWithHighThrottleWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitIsNotUsedAndWaitFunctionIsSkipped) {
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::HIGH, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWait<FamilyType>(commandList.get());

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_TRUE(csr->latestWaitForCompletionWithTimeoutWaitParams.indefinitelyPoll);
}

HWTEST_F(CommandListThrottleHostSynchronizeTests, givenInOrderImmediateCommandListWithLowThrottleWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitWithLowThrottleIsUsedInsteadOfInOrderWait) {
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::LOW, ZE_COMMAND_QUEUE_FLAG_IN_ORDER);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWait<FamilyType>(commandList.get());
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->latestFlushIsHostVisible = true;
    commandList->getInOrderExecInfo()->addCounterValue(1);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    ASSERT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    EXPECT_EQ(NEO::QueueThrottle::LOW, csr->waitForTaskCountWithKmdNotifyInputParams[0].throttle);
}

struct CommandListThrottleSubmissionTests : public CommandListThrottleTests {
    template <typename FamilyType>
    void expectSubmissionWithQueueThrottle(NEO::EngineGroupType engineGroupType) {
        for (const auto throttle : {NEO::QueueThrottle::LOW, NEO::QueueThrottle::HIGH}) {
            ze_queue_throttle_ext_desc_t throttleDesc;
            throttleDesc.throttle = throttle;

            ze_command_queue_desc_t desc = {};
            desc.stype = ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC;
            desc.pNext = &throttleDesc;

            ze_result_t returnValue;
            std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &desc, false, engineGroupType, returnValue));
            ASSERT_NE(nullptr, commandList);

            auto csr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(commandList->getCsr(false));
            csr->recordFlushedBatchBuffer = true;
            csr->latestFlushedBatchBuffer.throttle = NEO::QueueThrottle::MEDIUM;

            auto &commandListImmediate = static_cast<MockCommandListImmediate<FamilyType::gfxCoreFamily> &>(*commandList);
            NEO::EncodeNoop<FamilyType>::emitNoop(*commandListImmediate.getCmdContainer().getCommandStream(), sizeof(uint32_t));
            ASSERT_EQ(ZE_RESULT_SUCCESS, commandListImmediate.executeCommandListImmediateWithFlushTask(false, false, false, NEO::AppendOperations::nonKernel, false, false, nullptr, nullptr));

            EXPECT_EQ(throttle, csr->latestFlushedBatchBuffer.throttle);
        }
    }
};

HWTEST_F(CommandListThrottleSubmissionTests, givenComputeImmediateCommandListWithThrottleWhenAppendingThenSubmissionUsesQueueThrottle) {
    expectSubmissionWithQueueThrottle<FamilyType>(NEO::EngineGroupType::renderCompute);
}

HWTEST2_F(CommandListThrottleSubmissionTests, givenComputeImmediateCommandListWithThrottleAndImmediateFlushTaskDisabledWhenAppendingThenSubmissionUsesQueueThrottle, IsAtMostXe3Core) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.UseImmediateFlushTask.set(0);

    expectSubmissionWithQueueThrottle<FamilyType>(NEO::EngineGroupType::renderCompute);
}

HWTEST_F(CommandListThrottleSubmissionTests, givenCopyImmediateCommandListWithThrottleWhenAppendingThenSubmissionUsesQueueThrottle) {
    expectSubmissionWithQueueThrottle<FamilyType>(NEO::EngineGroupType::copy);
}

struct CommandListBatteryAwareHostSynchronizeTests : public CommandListThrottleHostSynchronizeTests {
    template <typename FamilyType>
    NEO::UltCommandStreamReceiver<FamilyType> *prepareCsrForWaitWithAcLine(L0::CommandList *commandList, bool acLineConnected) {
        auto csr = prepareCsrForWait<FamilyType>(commandList);
        csr->getAcLineConnectedCallBase = false;
        csr->getAcLineConnectedReturnValue = acLineConnected;
        csr->getAcLineConnectedCalled = 0u;
        csr->isTagReachedReturnValue = false;
        return csr;
    }

    template <typename FamilyType>
    NEO::UltCommandStreamReceiver<FamilyType> *prepareSecondCsrForWaitOnBattery(NEO::CommandStreamReceiver *mainCsr) {
        for (auto &engine : device->getNEODevice()->getAllEngines()) {
            if (engine.commandStreamReceiver != mainCsr) {
                auto secondCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(engine.commandStreamReceiver);
                secondCsr->captureWaitForTaskCountWithKmdNotifyInputParams = true;
                secondCsr->waitForTaskCountWithKmdNotifyFallbackReturnValue = NEO::WaitStatus::ready;
                secondCsr->getAcLineConnectedCallBase = false;
                secondCsr->getAcLineConnectedReturnValue = false;
                secondCsr->getAcLineConnectedCalled = 0u;
                secondCsr->isTagReachedReturnValue = false;
                return secondCsr;
            }
        }
        return nullptr;
    }

    DebugManagerStateRestore restorer;
};

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeDisabledAndAcLineDisconnectedWhenHostSynchronizeWithInfiniteTimeoutThenAcLineIsNotQueriedAndKmdWaitIsNotUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(0);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(0u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_FALSE(csr->latestWaitForCompletionWithTimeoutWaitParams.indefinitelyPoll);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenDefaultBatteryAwareHostSynchronizeAndAcLineDisconnectedWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitWithMediumThrottleIsUsed) {
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    ASSERT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    EXPECT_EQ(NEO::QueueThrottle::MEDIUM, csr->waitForTaskCountWithKmdNotifyInputParams[0].throttle);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineConnectedWhenHostSynchronizeWithInfiniteTimeoutThenCachedAcLineStatusIsCheckedAndKmdWaitIsNotUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), true);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_FALSE(csr->getAcLineConnectedLastUpdateStatus);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_FALSE(csr->latestWaitForCompletionWithTimeoutWaitParams.indefinitelyPoll);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndTaskCountLagAtAcLineCheckThresholdWhenHostSynchronizeWithInfiniteTimeoutThenCachedAcLineStatusIsUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), true);
    CommandList::whiteboxCast(commandList.get())->cmdQImmediate->setTaskCount(*csr->getTagAddress() + NEO::KmdNotifyConstants::minimumTaskCountDiffToCheckAcLine);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_FALSE(csr->getAcLineConnectedLastUpdateStatus);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndTaskCountLagAboveAcLineCheckThresholdWhenHostSynchronizeWithInfiniteTimeoutThenAcLineStatusIsRefreshed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), true);
    CommandList::whiteboxCast(commandList.get())->cmdQImmediate->setTaskCount(*csr->getTagAddress() + NEO::KmdNotifyConstants::minimumTaskCountDiffToCheckAcLine + 1);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_TRUE(csr->getAcLineConnectedLastUpdateStatus);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitWithMediumThrottleIsUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    ASSERT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    EXPECT_EQ(NEO::QueueThrottle::MEDIUM, csr->waitForTaskCountWithKmdNotifyInputParams[0].throttle);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedAndTaskCountAlreadyReachedWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitIsNotUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);
    csr->isTagReachedReturnValue = true;
    csr->isTagReachedCalled = 0u;

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(1u, csr->isTagReachedCalled.load());
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineConnectedWhenHostSynchronizeWithInfiniteTimeoutThenTaskCountIsNotPolledBeforeWait) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), true);
    csr->isTagReachedCalled = 0u;

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(0u, csr->isTagReachedCalled.load());
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForCompletionWithTimeoutTaskCountCalled.load());
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedAndCsrBeforeReassignmentWhenHostSynchronizeWithInfiniteTimeoutThenAcLineStatusIsCheckedAndKmdWaitIsUsedOnBothCsrs) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);

    auto previousCsr = prepareSecondCsrForWaitOnBattery<FamilyType>(csr);
    ASSERT_NE(nullptr, previousCsr);

    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->csrBeforeReassignment = previousCsr;
    whiteBoxCmdList->taskCountBeforeReassignment = 2u;

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));
    whiteBoxCmdList->csrBeforeReassignment = nullptr;

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(1u, previousCsr->getAcLineConnectedCalled);
    EXPECT_FALSE(previousCsr->getAcLineConnectedLastUpdateStatus);
    ASSERT_EQ(1u, previousCsr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(2u, previousCsr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    EXPECT_EQ(NEO::QueueThrottle::MEDIUM, previousCsr->waitForTaskCountWithKmdNotifyInputParams[0].throttle);
    ASSERT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedAndDualStreamCopyOffloadWithOnlyCopyOffloadCsrPendingWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitIsUsedOnlyOnCopyOffloadCsr) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);
    csr->isTagReachedReturnValue = true;
    csr->latestFlushedTaskCount = 1u;

    auto copyOffloadCsr = prepareSecondCsrForWaitOnBattery<FamilyType>(csr);
    ASSERT_NE(nullptr, copyOffloadCsr);

    ze_command_queue_desc_t queueDesc = {};
    ze_command_queue_handle_t copyOffloadQueueHandle = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, device->createCommandQueue(&queueDesc, &copyOffloadQueueHandle));
    auto copyOffloadQueue = static_cast<WhiteBox<::L0::CommandQueue> *>(L0::CommandQueue::fromHandle(copyOffloadQueueHandle));
    auto originalCopyOffloadQueueCsr = copyOffloadQueue->csr;
    copyOffloadQueue->csr = copyOffloadCsr;
    copyOffloadQueue->setTaskCount(3u);

    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = copyOffloadQueue;
    whiteBoxCmdList->copyOffloadMode = CopyOffloadModes::dualStream;

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    whiteBoxCmdList->copyOffloadMode = CopyOffloadModes::disabled;
    whiteBoxCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = nullptr;
    copyOffloadQueue->csr = originalCopyOffloadQueueCsr;
    copyOffloadQueue->destroy();

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, copyOffloadCsr->getAcLineConnectedCalled);
    ASSERT_EQ(1u, copyOffloadCsr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(3u, copyOffloadCsr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    EXPECT_EQ(NEO::QueueThrottle::MEDIUM, copyOffloadCsr->waitForTaskCountWithKmdNotifyInputParams[0].throttle);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedWhenHostSynchronizeWithFiniteTimeoutThenAcLineIsNotQueriedAndKmdWaitIsNotUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(1000000u));

    EXPECT_EQ(0u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_FALSE(csr->latestWaitForCompletionWithTimeoutWaitParams.indefinitelyPoll);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedAndHighThrottleWhenHostSynchronizeWithInfiniteTimeoutThenAcLineIsNotQueriedAndKmdWaitIsNotUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::HIGH, 0);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(0u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_TRUE(csr->latestWaitForCompletionWithTimeoutWaitParams.indefinitelyPoll);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedAndPendingInOrderCounterWhenHostSynchronizeWithInfiniteTimeoutThenKmdWaitIsUsedInsteadOfInOrderWait) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, ZE_COMMAND_QUEUE_FLAG_IN_ORDER);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->latestFlushIsHostVisible = true;
    auto inOrderExecInfo = commandList->getInOrderExecInfo();
    inOrderExecInfo->addCounterValue(1);
    inOrderExecInfo->setProgrammedCounterValue(inOrderExecInfo->getCounterValue());

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(2u, csr->getAcLineConnectedCalled);
    ASSERT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    EXPECT_EQ(NEO::QueueThrottle::MEDIUM, csr->waitForTaskCountWithKmdNotifyInputParams[0].throttle);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedAndPendingInOrderCounterAndCsrBeforeReassignmentWhenHostSynchronizeWithInfiniteTimeoutThenAcLineStatusIsCheckedOnBothCsrsAndKmdWaitIsUsedOnBothCsrs) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, ZE_COMMAND_QUEUE_FLAG_IN_ORDER);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);
    auto previousCsr = prepareSecondCsrForWaitOnBattery<FamilyType>(csr);
    ASSERT_NE(nullptr, previousCsr);
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->latestFlushIsHostVisible = true;
    whiteBoxCmdList->csrBeforeReassignment = previousCsr;
    whiteBoxCmdList->taskCountBeforeReassignment = 2u;
    auto inOrderExecInfo = commandList->getInOrderExecInfo();
    inOrderExecInfo->addCounterValue(1);
    inOrderExecInfo->setProgrammedCounterValue(inOrderExecInfo->getCounterValue());

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));
    whiteBoxCmdList->csrBeforeReassignment = nullptr;

    EXPECT_EQ(2u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(1u, previousCsr->getAcLineConnectedCalled);
    ASSERT_EQ(1u, previousCsr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(2u, previousCsr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
    ASSERT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(1u, csr->waitForTaskCountWithKmdNotifyInputParams[0].taskCountToWait);
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineConnectedAndPendingInOrderCounterWhenHostSynchronizeWithInfiniteTimeoutThenInOrderWaitIsUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, ZE_COMMAND_QUEUE_FLAG_IN_ORDER);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), true);
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->latestFlushIsHostVisible = true;
    auto inOrderExecInfo = commandList->getInOrderExecInfo();
    inOrderExecInfo->addCounterValue(1);
    inOrderExecInfo->setProgrammedCounterValue(inOrderExecInfo->getCounterValue());
    *ptrOffset(inOrderExecInfo->getBaseHostAddress(0), inOrderExecInfo->getAllocationOffset()) = inOrderExecInfo->getCounterValue();
    const auto waitForCompletionCallsBefore = csr->waitForCompletionWithTimeoutTaskCountCalled.load();

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(waitForCompletionCallsBefore, csr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_TRUE(inOrderExecInfo->isCounterAlreadyDone(inOrderExecInfo->getCounterValue(), inOrderExecInfo->getAllocationOffset()));
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndPendingInOrderCounterWithLagAtAcLineCheckThresholdAndCsrTaskCountLagAboveThresholdWhenHostSynchronizeWithInfiniteTimeoutThenCachedAcLineStatusIsUsed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, ZE_COMMAND_QUEUE_FLAG_IN_ORDER);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), true);
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->latestFlushIsHostVisible = true;
    whiteBoxCmdList->cmdQImmediate->setTaskCount(*csr->getTagAddress() + NEO::KmdNotifyConstants::minimumTaskCountDiffToCheckAcLine + 1);
    auto inOrderExecInfo = commandList->getInOrderExecInfo();
    inOrderExecInfo->addCounterValue(NEO::KmdNotifyConstants::minimumTaskCountDiffToCheckAcLine);
    inOrderExecInfo->setProgrammedCounterValue(inOrderExecInfo->getCounterValue());
    *ptrOffset(inOrderExecInfo->getBaseHostAddress(0), inOrderExecInfo->getAllocationOffset()) = inOrderExecInfo->getCounterValue();

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_FALSE(csr->getAcLineConnectedLastUpdateStatus);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndPendingInOrderCounterWithLagAboveAcLineCheckThresholdWhenHostSynchronizeWithInfiniteTimeoutThenAcLineStatusIsRefreshed) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, ZE_COMMAND_QUEUE_FLAG_IN_ORDER);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), true);
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->latestFlushIsHostVisible = true;
    auto inOrderExecInfo = commandList->getInOrderExecInfo();
    inOrderExecInfo->addCounterValue(NEO::KmdNotifyConstants::minimumTaskCountDiffToCheckAcLine + 1);
    inOrderExecInfo->setProgrammedCounterValue(inOrderExecInfo->getCounterValue());
    *ptrOffset(inOrderExecInfo->getBaseHostAddress(0), inOrderExecInfo->getAllocationOffset()) = inOrderExecInfo->getCounterValue();

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(1u, csr->getAcLineConnectedCalled);
    EXPECT_TRUE(csr->getAcLineConnectedLastUpdateStatus);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
}

HWTEST_F(CommandListBatteryAwareHostSynchronizeTests, givenBatteryAwareHostSynchronizeEnabledAndAcLineDisconnectedAndCompletedInOrderCounterWhenHostSynchronizeWithInfiniteTimeoutThenAcLineIsNotQueriedAndNoWaitIsDone) {
    NEO::debugManager.flags.ExperimentalBatteryAwareHostSynchronize.set(1);
    auto commandList = createImmediateCmdList(NEO::QueueThrottle::MEDIUM, ZE_COMMAND_QUEUE_FLAG_IN_ORDER);
    ASSERT_NE(nullptr, commandList);
    auto csr = prepareCsrForWaitWithAcLine<FamilyType>(commandList.get(), false);
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(commandList.get());
    whiteBoxCmdList->latestFlushIsHostVisible = true;
    const auto waitForCompletionCallsBefore = csr->waitForCompletionWithTimeoutTaskCountCalled.load();

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->hostSynchronize(std::numeric_limits<uint64_t>::max()));

    EXPECT_EQ(0u, csr->getAcLineConnectedCalled);
    EXPECT_EQ(0u, csr->waitForTaskCountWithKmdNotifyInputParams.size());
    EXPECT_EQ(waitForCompletionCallsBefore, csr->waitForCompletionWithTimeoutTaskCountCalled.load());
}

} // namespace ult
} // namespace L0
