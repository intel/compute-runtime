/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/utilities/staging_buffer_manager.h"
#include "shared/test/common/cmd_parse/hw_parse.h"
#include "shared/test/common/helpers/relaxed_ordering_commands_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_direct_submission_hw.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/api/internal/l0_event.h"
#include "level_zero/api/internal/l0_graph.h"
#include "level_zero/core/source/builtin/builtin_functions_lib.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/image/image_hw.h"
#include "level_zero/core/test/unit_tests/fixtures/in_order_cmd_list_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_graph.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"
#include "level_zero/driver_experimental/zex_api.h"

namespace L0 {
namespace ult {
using CopyOffloadInOrderTests = CopyOffloadInOrderFixture;

HWTEST2_F(CopyOffloadInOrderTests, givenImmCmdListWhenGraphIsInstantiatedThenGraphCmdListsInheritCopyOffload, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(0);

    const bool copyOffloadSupported = !device->getGfxCoreHelper().crossEngineCacheFlushRequired();

    for (bool withOffload : {false, true}) {
        const bool expectedOffload = withOffload && copyOffloadSupported;
        ze_command_queue_desc_t queueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
        queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER | (withOffload ? ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT : 0);
        queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
        ze_command_list_handle_t cmdListHandle = nullptr;
        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &cmdListHandle));
        auto immCmdList = CommandList::fromHandle(cmdListHandle);
        ASSERT_EQ(expectedOffload, immCmdList->isCopyOffloadEnabled());
        EXPECT_EQ(expectedOffload, NEO::isValueSet(immCmdList->getCmdListFlags(), ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT));

        {
            MockGraph graph(context, true, false);
            ze_graph_handle_t graphHandle = graph.toHandle();
            ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginCaptureIntoGraphExp(cmdListHandle, graphHandle, nullptr));
            ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(cmdListHandle, &copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr));
            ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListEndGraphCaptureExp(cmdListHandle, &graphHandle, nullptr));

            GraphInstatiateSettings settings{nullptr, false};
            MockExecutableGraph execGraph;
            ASSERT_EQ(ZE_RESULT_SUCCESS, execGraph.instantiateFrom(graph, settings));
            ASSERT_NE(0u, execGraph.myCommandLists.size());
            for (auto &graphCmdList : execGraph.myCommandLists) {
                EXPECT_FALSE(graphCmdList->isImmediateType());
                EXPECT_EQ(expectedOffload, graphCmdList->isCopyOffloadEnabled());
            }
        }

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListDestroy(cmdListHandle));
    }
}

template <typename FamilyType>
static void verifyInOrderCounterUpdate(WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>> &list, NEO::GmmHelper &gmmHelper, size_t offset, bool atomicSignalling) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    auto *cmdStream = list.getCmdContainer().getCommandStream();
    auto inOrderInfo = list.getInOrderExecInfo();
    EXPECT_EQ(1u, inOrderInfo->getCounterValue());

    GenCmdList commands;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(commands, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
    const auto counterAddress = inOrderInfo->getBaseDeviceAddress() + inOrderInfo->getAllocationOffset();
    auto atomics = findAll<MI_ATOMIC *>(commands.begin(), commands.end());
    ASSERT_EQ(atomicSignalling ? 1u : 0u, atomics.size());
    if (atomicSignalling) {
        auto *atomic = genCmdCast<MI_ATOMIC *>(*atomics[0]);
        EXPECT_EQ(counterAddress, gmmHelper.canonize(atomic->getMemoryAddress()));
        EXPECT_EQ(MI_ATOMIC::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B, atomic->getAtomicOpcode());
        EXPECT_EQ(MI_ATOMIC::DATA_SIZE::DATA_SIZE_QWORD, atomic->getDataSize());
        EXPECT_EQ(1u, atomic->getOperand1DataDword0());
        EXPECT_EQ(0u, atomic->getOperand1DataDword1());
    } else {
        auto stores = findAll<MI_STORE_DATA_IMM *>(commands.begin(), commands.end());
        ASSERT_EQ(inOrderInfo->isHostStorageDuplicated() ? 2u : 1u, stores.size());
        auto *store = genCmdCast<MI_STORE_DATA_IMM *>(*stores[0]);
        EXPECT_EQ(counterAddress, gmmHelper.canonize(store->getAddress()));
        EXPECT_EQ(list.isQwordInOrderCounter(), store->getStoreQword());
        EXPECT_EQ(1u, store->getDataDword0());
        EXPECT_EQ(0u, store->getDataDword1());
    }
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonZeroSizeNonVmmCopyWithSingleStreamOffloadWhenAppendingThenInOrderCounterIsUpdated, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(2);
    auto source = allocDeviceMem(MemoryConstants::pageSize64k);
    auto destination = allocDeviceMem(MemoryConstants::pageSize64k);
    ASSERT_NE(nullptr, source);
    ASSERT_NE(nullptr, destination);
    for (bool atomicSignalling : {false, true}) {
        debugManager.flags.InOrderAtomicSignallingEnabled.set(atomicSignalling);
        auto list = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
        list->useAdditionalBlitProperties = false;
        ASSERT_TRUE(list->isInOrderExecutionEnabled());
        ASSERT_TRUE(list->isCopyOffloadEnabled());
        ASSERT_NE(CopyOffloadModes::dualStream, list->getCopyOffloadModeForOperation(true));
        CmdListMemoryCopyParams copyParams = {};
        auto *cmdStream = list->getCmdContainer().getCommandStream();
        const auto offset = cmdStream->getUsed();
        EXPECT_EQ(ZE_RESULT_SUCCESS, list->appendMemoryCopy(destination, source, 1, nullptr, 0, nullptr, copyParams));
        EXPECT_TRUE(copyParams.copyOffloadAllowed);
        verifyInOrderCounterUpdate<FamilyType>(*list, *device->getNEODevice()->getGmmHelper(), offset, atomicSignalling);
    }
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(source));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(destination));
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonZeroSizeCopyRegionWithSingleStreamOffloadWhenAppendingThenInOrderCounterIsUpdated, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(2);
    auto source = allocDeviceMem(MemoryConstants::pageSize64k);
    auto destination = allocDeviceMem(MemoryConstants::pageSize64k);
    ASSERT_NE(nullptr, source);
    ASSERT_NE(nullptr, destination);
    ze_copy_region_t region = {0, 0, 0, 16, 2, 1};
    for (bool atomicSignalling : {false, true}) {
        debugManager.flags.InOrderAtomicSignallingEnabled.set(atomicSignalling);
        auto list = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
        list->useAdditionalBlitProperties = false;
        ASSERT_TRUE(list->isInOrderExecutionEnabled());
        ASSERT_TRUE(list->isCopyOffloadEnabled());
        ASSERT_EQ(nonDualStreamMode, list->getCopyOffloadModeForOperation(true));
        CmdListMemoryCopyParams copyParams = {};
        auto *cmdStream = list->getCmdContainer().getCommandStream();
        const auto offset = cmdStream->getUsed();
        ASSERT_EQ(ZE_RESULT_SUCCESS, list->appendMemoryCopyRegion(destination, &region, 16, 32, source, &region, 16, 32, nullptr, 0, nullptr, copyParams));
        ASSERT_TRUE(copyParams.copyOffloadAllowed);
        verifyInOrderCounterUpdate<FamilyType>(*list, *device->getNEODevice()->getGmmHelper(), offset, atomicSignalling);
    }
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(source));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(destination));
}

HWTEST_F(CopyOffloadInOrderTests, givenVariousParametersWhenAskingForCopyOffloadThenReturnCorrectValue) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    MockGraphicsAllocation hostAlloc;
    hostAlloc.overrideMemoryPool(NEO::MemoryPool::system64KBPages);

    MockGraphicsAllocation deviceAlloc;
    deviceAlloc.overrideMemoryPool(NEO::MemoryPool::localMemory);

    std::array<GraphicsAllocation *, 3> allocations = {&hostAlloc, &deviceAlloc, nullptr};

    for (auto srcAlloc : allocations) {
        for (auto dstAlloc : allocations) {
            for (bool remoteCopy : {true, false}) {
                for (bool localToLocalAllowed : {true, false}) {
                    bool expected = false;

                    if (remoteCopy || srcAlloc == nullptr || dstAlloc == nullptr) {
                        expected = true;
                    } else if (srcAlloc->isAllocatedInLocalMemoryPool() && dstAlloc->isAllocatedInLocalMemoryPool()) {
                        expected = localToLocalAllowed;
                    } else {
                        expected = true;
                    }

                    EXPECT_EQ(expected, immCmdList->isCopyOffloadAllowed(srcAlloc, dstAlloc, remoteCopy, localToLocalAllowed, 0));
                }
            }
        }
    }
}

HWTEST_F(CopyOffloadInOrderTests, givenLocalToLocalAllowedWhenCheckingCopyOffloadThenBcsAllowed) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    MockGraphicsAllocation srcAlloc;
    srcAlloc.overrideMemoryPool(NEO::MemoryPool::localMemory);

    MockGraphicsAllocation dstAlloc;
    dstAlloc.overrideMemoryPool(NEO::MemoryPool::localMemory);

    EXPECT_TRUE(immCmdList->isCopyOffloadAllowed(&srcAlloc, &dstAlloc, false, true, 0));
}

HWTEST_F(CopyOffloadInOrderTests, givenLocalToLocalNotAllowedWhenCheckingCopyOffloadThenBcsBlocked) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    MockGraphicsAllocation srcAlloc;
    srcAlloc.overrideMemoryPool(NEO::MemoryPool::localMemory);

    MockGraphicsAllocation dstAlloc;
    dstAlloc.overrideMemoryPool(NEO::MemoryPool::localMemory);

    EXPECT_FALSE(immCmdList->isCopyOffloadAllowed(&srcAlloc, &dstAlloc, false, false, 0));
}

HWTEST_F(CopyOffloadInOrderTests, givenRemoteCopyWhenCheckingCopyOffloadThenLocalToLocalFlagIgnored) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    MockGraphicsAllocation srcAlloc;
    srcAlloc.overrideMemoryPool(NEO::MemoryPool::localMemory);

    MockGraphicsAllocation dstAlloc;
    dstAlloc.overrideMemoryPool(NEO::MemoryPool::localMemory);

    EXPECT_TRUE(immCmdList->isCopyOffloadAllowed(&srcAlloc, &dstAlloc, true, false, 0));
    EXPECT_TRUE(immCmdList->isCopyOffloadAllowed(&srcAlloc, &dstAlloc, true, true, 0));
}

HWCMDTEST_F(IGFX_XE_HP_CORE, CopyOffloadInOrderTests, givenCmdsChainingWhenDispatchingCopyOffloadThenDontSkipImplictDependency) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    if (immCmdList->isHeaplessModeEnabled()) {
        GTEST_SKIP();
    }

    auto eventPool = createEvents<FamilyType>(1, false);
    events[0]->makeCounterBasedImplicitlyDisabled(eventPool->getAllocation());

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto eventHandle = events[0]->toHandle();

    auto offset = cmdStream->getUsed();

    void *alloc = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto result = context->allocDeviceMem(device->toHandle(), &deviceDesc, 16 * MemoryConstants::kiloByte, 4096u, &alloc);
    ASSERT_EQ(result, ZE_RESULT_SUCCESS);

    auto findSemaphores = [&](size_t expectedNumSemaphores) {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));

        auto cmds = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
        if (cmds.size() != expectedNumSemaphores) {
            EXPECT_EQ(expectedNumSemaphores + 1, cmds.size());
        }
    };

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    findSemaphores(1); // chaining
    EXPECT_TRUE(immCmdList->latestOperationRequiredNonWalkerInOrderCmdsChaining || !immCmdList->isHeaplessModeEnabled());

    offset = cmdStream->getUsed();
    uint32_t copyData = 0;

    immCmdList->appendMemoryCopy(&copyData, &copyData, 1, nullptr, 0, nullptr, copyParams);

    findSemaphores(1); // implicit dependency

    context->freeMem(alloc);
}

HWTEST_F(CopyOffloadInOrderTests, givenCopyOffloadWhenAskingForOperationModeThenReturnCorrectValue) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    EXPECT_NE(CopyOffloadModes::disabled, immCmdList->copyOffloadMode);

    EXPECT_TRUE(immCmdList->isCopyOffloadEnabled());
    EXPECT_EQ(immCmdList->copyOffloadMode, immCmdList->getCopyOffloadModeForOperation(true));
    EXPECT_EQ(CopyOffloadModes::disabled, immCmdList->getCopyOffloadModeForOperation(false));

    if (immCmdList->copyOffloadMode == CopyOffloadModes::dualStream) {
        EXPECT_EQ(immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex], immCmdList->getCmdQImmediate(immCmdList->copyOffloadMode));
    } else {
        EXPECT_EQ(immCmdList->cmdQImmediate, immCmdList->getCmdQImmediate(immCmdList->copyOffloadMode));
    }

    immCmdList->copyOffloadMode = CopyOffloadModes::disabled;
    EXPECT_FALSE(immCmdList->isCopyOffloadEnabled());
    EXPECT_EQ(CopyOffloadModes::disabled, immCmdList->getCopyOffloadModeForOperation(true));
    EXPECT_EQ(CopyOffloadModes::disabled, immCmdList->getCopyOffloadModeForOperation(false));

    immCmdList->copyOffloadMode = nonDualStreamMode;
    EXPECT_TRUE(immCmdList->isCopyOffloadEnabled());
    EXPECT_EQ(nonDualStreamMode, immCmdList->getCopyOffloadModeForOperation(true));
    EXPECT_EQ(CopyOffloadModes::disabled, immCmdList->getCopyOffloadModeForOperation(false));
    EXPECT_EQ(immCmdList->cmdQImmediate, immCmdList->getCmdQImmediate(immCmdList->copyOffloadMode));
}

HWTEST_F(CopyOffloadInOrderTests, givenDebugFlagSetWhenCreatingCmdListThenOverrideOffloadMode) {
    debugManager.flags.OverrideCopyOffloadMode.set(1234);
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    EXPECT_NE(0x1234u, immCmdList->copyOffloadMode);
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonDualStreamModeWhenSubmittedThenUseDefaultQueue, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->useAdditionalBlitProperties = true;

    auto eventPool = createEvents<FamilyType>(1, true);
    auto eventHandle = events[0]->toHandle();

    EXPECT_TRUE(immCmdList->isCopyOffloadEnabled());
    EXPECT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

    auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto taskCount = csr->taskCount.load();

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, eventHandle, 0, nullptr, copyParams);
    EXPECT_EQ(taskCount + 1, csr->taskCount.load());

    EXPECT_FALSE(immCmdList->latestFlushIsDualCopyOffload);
}

HWTEST2_F(CopyOffloadInOrderTests, givenStagingCopyEnabledWhenCopyCalledThenOffloadOnlyIfPreferred, IsAtLeastXeCore) {
    using BaseClass = WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>;

    struct MyCmdList : public BaseClass {
        ze_result_t appendStagingMemoryCopy(const CpuMemCopyInfo &cpuMemCopyInfo, ze_event_handle_t hSignalEvent, CmdListMemoryCopyParams &memoryCopyParams) override {
            stagingCopyCalled = true;
            return BaseClass::appendStagingMemoryCopy(cpuMemCopyInfo, hSignalEvent, memoryCopyParams);
        }

        bool stagingCopyCalled = false;
    };

    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.EnableCopyWithStagingBuffers.set(1);
    debugManager.flags.EnableBlitterForEnqueueOperations.set(-1);

    auto immCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, MyCmdList>(true);

    immCmdList->useAdditionalBlitProperties = false;

    EXPECT_TRUE(immCmdList->isCopyOffloadEnabled());
    EXPECT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    auto mainTaskCount = mainCsr->taskCount.load();
    auto copyTaskCount = copyQueueCsr->taskCount.load();

    auto usmDevice = allocDeviceMem(1);
    immCmdList->appendMemoryCopy(usmDevice, &copyData2, 1, nullptr, 0, nullptr, copyParams);

    EXPECT_TRUE(immCmdList->stagingCopyCalled);

    if (device->getProductHelper().blitEnqueuePreferred(false)) {
        EXPECT_EQ(mainTaskCount, mainCsr->taskCount.load());
        EXPECT_EQ(copyTaskCount + 1, copyQueueCsr->taskCount.load());
    } else {
        EXPECT_EQ(mainTaskCount + 1, mainCsr->taskCount.load());
        EXPECT_EQ(copyTaskCount, copyQueueCsr->taskCount.load());
    }

    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenDualStreamCopyOffloadWhenHostSynchronizeThenWaitOnBothMainAndCopyCsrTaskCounts, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->forceDisableInOrderWaits();

    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    mainCsr->callBaseWaitForCompletionWithTimeout = false;
    copyCsr->callBaseWaitForCompletionWithTimeout = false;
    mainCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
    copyCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;

    immCmdList->cmdQImmediate->setTaskCount(10u);
    immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->setTaskCount(20u);
    immCmdList->latestFlushIsDualCopyOffload = true;

    mainCsr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);
    copyCsr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);
    auto initialFlushedTaskCountMainCsr = mainCsr->peekLatestFlushedTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0, false));

    EXPECT_EQ(1u, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(1u, copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load());

    EXPECT_EQ(10u, mainCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
    EXPECT_EQ(20u, copyCsr->latestWaitForCompletionWithTimeoutTaskCount.load());

    EXPECT_EQ(initialFlushedTaskCountMainCsr + 1, mainCsr->peekLatestFlushedTaskCount());
}

HWTEST2_F(CopyOffloadInOrderTests, givenDualStreamCopyOffloadWhenAppendingCopyThenInOrderCounterIsResidentOnCopyCsr, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

    if (!device->getProductHelper().blitEnqueuePreferred(false)) {
        GTEST_SKIP();
    }

    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));
    copyCsr->storeMakeResidentAllocations = true;

    auto copyTaskCountBefore = copyCsr->taskCount.load();

    auto usmDevice = allocDeviceMem(1);
    immCmdList->appendMemoryCopy(usmDevice, &copyData2, 1, nullptr, 0, nullptr, copyParams);

    ASSERT_LT(copyTaskCountBefore, copyCsr->taskCount.load());

    auto deviceCounterAllocation = immCmdList->inOrderExecInfo->getDeviceCounterAllocation();
    ASSERT_NE(nullptr, deviceCounterAllocation);
    EXPECT_NE(0u, copyCsr->makeResidentAllocations[deviceCounterAllocation]);

    if (auto *hostCounterAllocation = immCmdList->inOrderExecInfo->getHostCounterAllocation(0)) {
        EXPECT_NE(0u, copyCsr->makeResidentAllocations[hostCounterAllocation]);
    }

    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenPendingCopyOffloadWhenMainCsrCompletesThenCommandBufferIsNotReused, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.SetAmountOfReusableAllocations.set(0);
    debugManager.flags.DirectSubmissionFlatRingBuffer.set(0);
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));
    const auto mainContextId = mainCsr->getOsContext().getContextId();
    const auto copyContextId = copyCsr->getOsContext().getContextId();
    ASSERT_NE(mainContextId, copyContextId);

    *mainCsr->getTagAddress() = 0;
    *mainCsr->getUcTagAddress() = 0;
    *copyCsr->getTagAddress() = 0;
    *copyCsr->getUcTagAddress() = 0;

    auto &container = immCmdList->commandContainer;
    auto commandStream = container.getCommandStream();
    auto originalAllocation = commandStream->getGraphicsAllocation();
    auto usmDevice = allocDeviceMem(sizeof(copyData2));
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(usmDevice, &copyData2, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    ASSERT_TRUE(originalAllocation->isUsedByOsContext(copyContextId));
    const auto copyTaskCount = originalAllocation->getTaskCount(copyContextId);
    ASSERT_GT(copyTaskCount, *copyCsr->getTagAddress());
    ASSERT_GT(copyTaskCount, *copyCsr->getUcTagAddress());

    commandStream->getSpace(commandStream->getAvailableSpace());
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(usmDevice, &copyData2, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    ASSERT_NE(originalAllocation, container.getCommandStream()->getGraphicsAllocation());
    ASSERT_TRUE(originalAllocation->isUsedByOsContext(mainContextId));
    ASSERT_EQ(copyTaskCount, originalAllocation->getTaskCount(copyContextId));
    EXPECT_EQ(nullptr, container.reuseExistingCmdBuffer());

    const auto mainTaskCount = originalAllocation->getTaskCount(mainContextId);
    ASSERT_GT(mainTaskCount, 0u);
    *mainCsr->getTagAddress() = mainTaskCount;
    *mainCsr->getUcTagAddress() = mainTaskCount;

    commandStream = container.getCommandStream();
    commandStream->getSpace(commandStream->getAvailableSpace());
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(usmDevice, &copyData2, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    EXPECT_NE(originalAllocation, container.getCommandStream()->getGraphicsAllocation());
    EXPECT_GT(copyTaskCount, *copyCsr->getTagAddress());
    EXPECT_GT(copyTaskCount, *copyCsr->getUcTagAddress());

    *mainCsr->getTagAddress() = mainCsr->peekTaskCount();
    *copyCsr->getTagAddress() = copyCsr->peekTaskCount();
    commandStream = container.getCommandStream();
    commandStream->getSpace(commandStream->getAvailableSpace());
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(usmDevice, &copyData2, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(originalAllocation, container.getCommandStream()->getGraphicsAllocation());

    *mainCsr->getTagAddress() = mainCsr->peekTaskCount();
    *mainCsr->getUcTagAddress() = mainCsr->peekTaskCount();
    *copyCsr->getTagAddress() = copyCsr->peekTaskCount();
    *copyCsr->getUcTagAddress() = copyCsr->peekTaskCount();
    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenAsyncCopyInRetiredCommandBufferWhenNextCopyIsFlushedThenCopyTagIsUpdatedAndBufferIsReused, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.SetAmountOfReusableAllocations.set(0);
    debugManager.flags.DirectSubmissionFlatRingBuffer.set(0);
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    auto immediate = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immediate->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immediate->getCsr(true));
    VariableBackup<volatile TagAddressType> mainTag(mainCsr->getTagAddress(), 0);
    VariableBackup<volatile TagAddressType> mainUcTag(mainCsr->getUcTagAddress(), 0);
    VariableBackup<volatile TagAddressType> copyTag(copyCsr->getTagAddress(), 0);
    VariableBackup<volatile TagAddressType> copyUcTag(copyCsr->getUcTagAddress(), 0);

    const auto src = allocHostMem(sizeof(copyData2));
    const auto dst = allocDeviceMem(sizeof(copyData2));
    auto &container = immediate->commandContainer;
    const auto stream = container.getCommandStream();
    const auto flushedTaskCount = copyCsr->peekLatestFlushedTaskCount();
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    ASSERT_TRUE(stream->getGraphicsAllocation()->isUsedByOsContext(copyCsr->getOsContext().getContextId()));
    ASSERT_FALSE(copyParams.taskCountUpdateRequired);
    EXPECT_EQ(flushedTaskCount, copyCsr->peekLatestFlushedTaskCount());

    const auto retired = stream->getGraphicsAllocation();
    stream->getSpace(stream->getAvailableSpace());
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));

    EXPECT_NE(retired, stream->getGraphicsAllocation());
    EXPECT_FALSE(immediate->copyOffloadTagUpdateRequired[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(copyCsr->peekTaskCount(), copyCsr->peekLatestFlushedTaskCount());

    *mainCsr->getTagAddress() = mainCsr->peekTaskCount();
    EXPECT_EQ(nullptr, container.reuseExistingCmdBuffer());
    *copyCsr->getTagAddress() = copyCsr->peekTaskCount();
    EXPECT_EQ(retired, container.reuseExistingCmdBuffer());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadInOrderTests, givenAsyncCopyInRetiredCommandBufferWhenFlushOfNextCopyFailsThenRetriedFlushUpdatesCopyTag, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    auto immediate = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immediate->getCsr(true));

    const auto src = allocHostMem(sizeof(copyData2));
    const auto dst = allocDeviceMem(sizeof(copyData2));
    const auto stream = immediate->commandContainer.getCommandStream();
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    ASSERT_TRUE(stream->getGraphicsAllocation()->isUsedByOsContext(copyCsr->getOsContext().getContextId()));

    stream->getSpace(stream->getAvailableSpace());
    copyCsr->flushReturnValue = SubmissionStatus::outOfMemory;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    copyCsr->flushReturnValue.reset();
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(copyCsr->peekTaskCount(), copyCsr->peekLatestFlushedTaskCount());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadInOrderTests, givenUcResourceTagUpdateRequiredWhenCopyFlushFailsThenRetriedFlushProgramsUcTagUpdate, IsAtLeastXeCore) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    auto immediate = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immediate->getCsr(true));

    const auto src = allocHostMem(sizeof(copyData2));
    const auto dst = allocDeviceMem(sizeof(copyData2));
    const auto stream = immediate->commandContainer.getCommandStream();
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));

    const auto submissionStart = stream->getUsed();
    copyCsr->ucResourceRequiresTagUpdate = true;
    copyCsr->flushReturnValue = SubmissionStatus::outOfMemory;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    copyCsr->flushReturnValue.reset();
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(stream->getCpuBase(), submissionStart), stream->getUsed() - submissionStart));
    auto flushes = findAll<MI_FLUSH_DW *>(cmdList.begin(), cmdList.end());
    const auto ucTagAddress = copyCsr->getUcTagGPUAddress();
    EXPECT_EQ(1, std::count_if(flushes.begin(), flushes.end(), [ucTagAddress](auto it) { return genCmdCast<MI_FLUSH_DW *>(*it)->getDestinationAddress() == ucTagAddress; }));

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadInOrderTests, givenRetiredCommandBufferNotUsedByCopyEngineWhenNextCopyIsFlushedThenCopyTagIsNotUpdated, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    auto immediate = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immediate->getCsr(true));

    const auto src = allocHostMem(sizeof(copyData2));
    const auto dst = allocDeviceMem(sizeof(copyData2));
    const auto stream = immediate->commandContainer.getCommandStream();
    const auto retired = stream->getGraphicsAllocation();
    ASSERT_FALSE(retired->isUsedByOsContext(copyCsr->getOsContext().getContextId()));
    const auto flushedTaskCount = copyCsr->peekLatestFlushedTaskCount();

    stream->getSpace(stream->getAvailableSpace());
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    ASSERT_FALSE(copyParams.taskCountUpdateRequired);

    EXPECT_NE(retired, stream->getGraphicsAllocation());
    EXPECT_FALSE(immediate->copyOffloadTagUpdateRequired[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(flushedTaskCount, copyCsr->peekLatestFlushedTaskCount());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadInOrderTests, givenCopyTagAlreadyFlushedForRetiredCommandBufferWhenNextCopyIsFlushedThenCopyTagIsNotUpdated, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableCopyWithStagingBuffers.set(0);

    auto immediate = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immediate->getCsr(true));

    const auto src = allocHostMem(sizeof(copyData2));
    const auto dst = allocDeviceMem(sizeof(copyData2));
    const auto stream = immediate->commandContainer.getCommandStream();
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));
    ASSERT_FALSE(copyParams.taskCountUpdateRequired);
    const auto retired = stream->getGraphicsAllocation();
    ASSERT_TRUE(retired->isUsedByOsContext(copyCsr->getOsContext().getContextId()));
    copyCsr->setLatestFlushedTaskCount(copyCsr->peekTaskCount());
    const auto flushedTaskCount = copyCsr->peekLatestFlushedTaskCount();

    stream->getSpace(stream->getAvailableSpace());
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediate->appendMemoryCopy(dst, src, sizeof(copyData2), nullptr, 0, nullptr, copyParams));

    EXPECT_NE(retired, stream->getGraphicsAllocation());
    EXPECT_FALSE(immediate->copyOffloadTagUpdateRequired[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(flushedTaskCount, copyCsr->peekLatestFlushedTaskCount());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadInOrderTests, givenDualStreamCopyOffloadWhenCopyEngineNotReadyThenDoNotWaitOnCompute, IsAtLeastXeCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->forceDisableInOrderWaits();

    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    mainCsr->callBaseWaitForCompletionWithTimeout = false;
    copyCsr->callBaseWaitForCompletionWithTimeout = false;
    mainCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
    copyCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::notReady;

    immCmdList->cmdQImmediate->setTaskCount(10u);
    immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->setTaskCount(20u);
    immCmdList->latestFlushIsDualCopyOffload = true;

    mainCsr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);
    copyCsr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);

    EXPECT_EQ(ZE_RESULT_NOT_READY, immCmdList->hostSynchronize(1000, false));

    EXPECT_EQ(0u, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(1u, copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load());

    EXPECT_EQ(0u, mainCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
    EXPECT_EQ(20u, copyCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderImmediateCmdListWithCopyOffloadHintWhenCreatingThenEnableCopyOffload, IsAtLeastXe3pCore) {
    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(-1);

    ASSERT_TRUE(device->getL0GfxCoreHelper().isCopyOffloadForOutOfOrderImmediateCmdListSupported());

    ze_command_list_handle_t cmdListHandle;

    zex_intel_queue_copy_operations_offload_hint_exp_desc_t copyOffloadDesc = {ZEX_INTEL_STRUCTURE_TYPE_QUEUE_COPY_OPERATIONS_OFFLOAD_HINT_EXP_PROPERTIES};
    copyOffloadDesc.copyOffloadEnabled = true;

    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    cmdQueueDesc.flags = 0;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    cmdQueueDesc.pNext = &copyOffloadDesc;

    auto crossEngineCacheFlushRequired = device->getGfxCoreHelper().crossEngineCacheFlushRequired();

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
    auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));

    EXPECT_FALSE(cmdList->isInOrderExecutionEnabled());

    if (crossEngineCacheFlushRequired) {
        EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    } else if (device->getProductHelper().useAdditionalBlitProperties()) {
        EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    } else {
        EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        EXPECT_NE(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

        auto copyQueue = static_cast<WhiteBox<L0::CommandQueue> *>(cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        EXPECT_TRUE(copyQueue->peekIsCopyOnlyCommandQueue());
        EXPECT_TRUE(NEO::EngineHelpers::isBcs(copyQueue->getCsr()->getOsContext().getEngineType()));
    }

    zeCommandListDestroy(cmdListHandle);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenAppendingCopyThenUseCopyQueue, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_FALSE(immCmdList->isInOrderExecutionEnabled());

    if (!device->getProductHelper().blitEnqueuePreferred(false)) {
        GTEST_SKIP();
    }

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    auto mainTaskCount = mainCsr->taskCount.load();
    auto copyTaskCount = copyCsr->taskCount.load();

    auto usmDevice = allocDeviceMem(1);
    immCmdList->appendMemoryCopy(usmDevice, &copyData2, 1, nullptr, 0, nullptr, copyParams);

    EXPECT_EQ(mainTaskCount, mainCsr->taskCount.load());
    EXPECT_EQ(copyTaskCount + 1, copyCsr->taskCount.load());

    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenHostSynchronizeThenWaitOnBothCsrTaskCountsEvenWhenLastFlushWasCompute, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    mainCsr->callBaseWaitForCompletionWithTimeout = false;
    copyCsr->callBaseWaitForCompletionWithTimeout = false;
    mainCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
    copyCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;

    immCmdList->cmdQImmediate->setTaskCount(10u);
    immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->setTaskCount(20u);
    immCmdList->latestFlushIsDualCopyOffload = false;

    mainCsr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);
    copyCsr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0, false));

    EXPECT_EQ(1u, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(1u, copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load());

    EXPECT_EQ(10u, mainCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
    EXPECT_EQ(20u, copyCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenSynchronizingAgainThenOnlyUnchangedTaskCountsAreSkipped, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));
    mainCsr->callBaseWaitForCompletionWithTimeout = false;
    copyCsr->callBaseWaitForCompletionWithTimeout = false;
    mainCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
    copyCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
    immCmdList->cmdQImmediate->setTaskCount(10u);
    immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->setTaskCount(20u);
    immCmdList->latestFlushIsDualCopyOffload = false;

    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0));
    const auto mainWaitsBefore = mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load();
    const auto copyWaitsBefore = copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load();
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0));
    EXPECT_EQ(mainWaitsBefore, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(copyWaitsBefore, copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load());

    immCmdList->cmdQImmediate->setTaskCount(11u);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0));
    EXPECT_EQ(mainWaitsBefore + 1, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(copyWaitsBefore + 1, copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(11u, mainCsr->latestWaitForCompletionWithTimeoutTaskCount.load());

    immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->setTaskCount(21u);
    mainCsr->onWaitForCompletionWithTimeout = [&] {
        immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->setTaskCount(22u);
    };
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0));
    mainCsr->onWaitForCompletionWithTimeout = nullptr;
    EXPECT_EQ(mainWaitsBefore + 2, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(copyWaitsBefore + 2, copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(21u, copyCsr->latestWaitForCompletionWithTimeoutTaskCount.load());

    copyCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::notReady;
    EXPECT_EQ(ZE_RESULT_NOT_READY, immCmdList->hostSynchronize(0));
    EXPECT_EQ(copyWaitsBefore + 3, copyCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(22u, copyCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenRepeatingBarriersThenNewCopyWorkRequiresAnotherBarrier, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());
    if (!device->getProductHelper().blitEnqueuePreferred(false)) {
        GTEST_SKIP();
    }

    immCmdList->cmdQImmediate->setTaskCount(1);

    CmdListWaitEventParameters waitEventsParameters{};
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));
    const auto mainTaskCount = immCmdList->cmdQImmediate->getTaskCount();
    const auto copyTaskCount = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));
    EXPECT_EQ(mainTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    EXPECT_EQ(copyTaskCount, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());

    auto usmDevice = allocDeviceMem(1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(usmDevice, &copyData2, 1, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(mainTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    EXPECT_GT(immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount(), copyTaskCount);
    const auto copyTaskCountAfterCopy = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));
    EXPECT_GT(immCmdList->cmdQImmediate->getTaskCount(), mainTaskCount);
    EXPECT_GT(immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount(), copyTaskCountAfterCopy);
    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenAppendingBarrierWithSignalEventThenOnlySynchronizedWorkAllowsHostSignal, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());
    if (!device->getProductHelper().blitEnqueuePreferred(false)) {
        GTEST_SKIP();
    }

    auto eventPool = createEvents<FamilyType>(2, false);
    for (auto &event : events) {
        event->makeCounterBasedInitiallyDisabled(eventPool->getAllocation());
        ASSERT_FALSE(event->isCounterBased());
    }
    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));
    mainCsr->callBaseWaitForCompletionWithTimeout = false;
    copyCsr->callBaseWaitForCompletionWithTimeout = false;
    mainCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
    copyCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;

    auto usmDevice = allocDeviceMem(1);
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(usmDevice, &copyData2, 1, nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0));
    const auto mainTaskCount = immCmdList->cmdQImmediate->getTaskCount();
    const auto copyTaskCount = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();
    ASSERT_GT(copyTaskCount, 0u);

    CmdListWaitEventParameters waitEventsParameters{};
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(events[0]->toHandle(), 0, nullptr, waitEventsParameters, signalEventParameters));
    EXPECT_EQ(mainTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    EXPECT_EQ(copyTaskCount, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());
    EXPECT_EQ(ZE_RESULT_SUCCESS, events[0]->queryStatus(0));

    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(usmDevice, &copyData2, 1, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(mainTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    const auto copyTaskCountAfterCopy = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();
    ASSERT_GT(copyTaskCountAfterCopy, copyTaskCount);

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(events[1]->toHandle(), 0, nullptr, waitEventsParameters, signalEventParameters));
    EXPECT_GT(immCmdList->cmdQImmediate->getTaskCount(), mainTaskCount);
    EXPECT_GT(immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount(), copyTaskCountAfterCopy);
    EXPECT_EQ(ZE_RESULT_NOT_READY, events[1]->queryStatus(0));
    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenAppendBarrierThenBothEnginesWaitForEachOther, IsAtLeastXe3pCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    if (!device->getProductHelper().blitEnqueuePreferred(false)) {
        GTEST_SKIP();
    }

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    auto usmDevice = allocDeviceMem(1);
    immCmdList->appendMemoryCopy(usmDevice, &copyData2, 1, nullptr, 0, nullptr, copyParams);

    const auto mainTaskCount = mainCsr->taskCount.load();
    const auto copyTaskCount = copyCsr->taskCount.load();
    const auto copyOffloadQueueTaskCount = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();
    ASSERT_GT(copyTaskCount, 0u);
    ASSERT_GT(copyOffloadQueueTaskCount, 0u);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    const auto offset = cmdStream->getUsed();
    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));

    // barrier is dispatched to both engines - compute first, copy offload second
    EXPECT_GT(mainCsr->taskCount.load(), mainTaskCount);
    EXPECT_GT(copyCsr->taskCount.load(), copyTaskCount);

    GenCmdList cmds;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmds, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
    auto semaphores = findAll<MI_SEMAPHORE_WAIT *>(cmds.begin(), cmds.end());

    const auto mainTagAddress = mainCsr->getTagAllocation()->getGpuAddress();
    const auto copyTagAddress = copyCsr->getTagAllocation()->getGpuAddress();

    int32_t waitOnCopyEngineIndex = -1;
    int32_t waitOnComputeEngineIndex = -1;
    uint64_t waitOnCopyEngineData = 0;
    uint64_t waitOnComputeEngineData = 0;
    int32_t semaphoreIndex = 0;

    for (auto &semaphore : semaphores) {
        auto semaphoreCmd = genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphore);
        const auto semaphoreAddress = NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphoreCmd);

        if ((semaphoreAddress == copyTagAddress) && (waitOnCopyEngineIndex == -1)) {
            waitOnCopyEngineIndex = semaphoreIndex;
            waitOnCopyEngineData = NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphoreCmd);
        }
        if ((semaphoreAddress == mainTagAddress) && (waitOnComputeEngineIndex == -1)) {
            waitOnComputeEngineIndex = semaphoreIndex;
            waitOnComputeEngineData = NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphoreCmd);
        }
        semaphoreIndex++;
    }

    ASSERT_NE(-1, waitOnCopyEngineIndex);
    ASSERT_NE(-1, waitOnComputeEngineIndex);
    EXPECT_LT(waitOnCopyEngineIndex, waitOnComputeEngineIndex);

    // compute engine waits for the copy offload work submitted before the barrier
    EXPECT_EQ(static_cast<uint64_t>(copyOffloadQueueTaskCount), waitOnCopyEngineData);
    // copy offload engine waits for the barrier submitted to the compute engine
    EXPECT_EQ(static_cast<uint64_t>(immCmdList->cmdQImmediate->getTaskCount()), waitOnComputeEngineData);

    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWithoutPriorCopyWhenAppendBarrierThenOnlyCopyEngineWaitsForComputeEngine, IsAtLeastXe3pCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    ASSERT_EQ(0u, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());
    immCmdList->cmdQImmediate->setTaskCount(1);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    const auto offset = cmdStream->getUsed();
    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));

    GenCmdList cmds;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmds, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
    auto semaphores = findAll<MI_SEMAPHORE_WAIT *>(cmds.begin(), cmds.end());

    const auto mainTagAddress = mainCsr->getTagAllocation()->getGpuAddress();
    const auto copyTagAddress = copyCsr->getTagAllocation()->getGpuAddress();

    bool waitsOnComputeEngine = false;
    for (auto &semaphore : semaphores) {
        auto semaphoreCmd = genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphore);
        const auto semaphoreAddress = NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphoreCmd);

        // nothing was submitted to the copy offload engine, so there is nothing to wait for
        EXPECT_NE(copyTagAddress, semaphoreAddress);

        if (semaphoreAddress == mainTagAddress) {
            waitsOnComputeEngine = true;
            EXPECT_EQ(static_cast<uint64_t>(immCmdList->cmdQImmediate->getTaskCount()), NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphoreCmd));
        }
    }

    EXPECT_TRUE(waitsOnComputeEngine);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenAppendBarrierThenSubmitToComputeAndCopyOffloadQueues, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    immCmdList->cmdQImmediate->setTaskCount(1);
    const auto mainQueueTaskCount = immCmdList->cmdQImmediate->getTaskCount();
    const auto copyOffloadQueueTaskCount = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();

    immCmdList->latestFlushIsDualCopyOffload = false;

    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));

    EXPECT_GT(immCmdList->cmdQImmediate->getTaskCount(), mainQueueTaskCount);
    EXPECT_GT(immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount(), copyOffloadQueueTaskCount);

    // copy offload queue is flushed as the last one
    EXPECT_TRUE(immCmdList->latestFlushIsDualCopyOffload);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenAppendBarrierWithSignalEventThenEventIsSignaledFromCopyOffloadQueue, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    auto mainCsr = immCmdList->getCsr(false);
    auto copyCsr = immCmdList->getCsr(true);

    immCmdList->cmdQImmediate->setTaskCount(1);

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto eventHandle = event->toHandle();

    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(eventHandle, 0, nullptr, waitEventsParameters, signalEventParameters));

    TaskCountType cleanupTaskCount = 0;
    EXPECT_FALSE(event->getCleanupTaskCount(mainCsr, cleanupTaskCount));
    ASSERT_TRUE(event->getCleanupTaskCount(copyCsr, cleanupTaskCount));
    EXPECT_EQ(immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount(), cleanupTaskCount);

    EXPECT_EQ(mainCsr, event->getCsrForCacheFlush());
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadAndNoWorkSinceLastBarrierWhenAppendBarrierWithTimestampEventThenSubmitOnlyToComputeQueue, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    auto mainCsr = immCmdList->getCsr(false);
    auto copyCsr = immCmdList->getCsr(true);

    immCmdList->cmdQImmediate->setTaskCount(1);

    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));

    const auto mainQueueTaskCount = immCmdList->cmdQImmediate->getTaskCount();
    const auto copyOffloadQueueTaskCount = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE | ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
    eventPoolDesc.count = 1;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_TRUE(event->isEventTimestampFlagSet());

    immCmdList->latestFlushIsDualCopyOffload = true;

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(event->toHandle(), 0, nullptr, waitEventsParameters, signalEventParameters));

    EXPECT_GT(immCmdList->cmdQImmediate->getTaskCount(), mainQueueTaskCount);
    EXPECT_EQ(copyOffloadQueueTaskCount, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());
    EXPECT_FALSE(immCmdList->latestFlushIsDualCopyOffload);

    TaskCountType cleanupTaskCount = 0;
    EXPECT_FALSE(event->getCleanupTaskCount(copyCsr, cleanupTaskCount));
    ASSERT_TRUE(event->getCleanupTaskCount(mainCsr, cleanupTaskCount));
    EXPECT_EQ(immCmdList->cmdQImmediate->getTaskCount(), cleanupTaskCount);
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadAndCompletedMainQueueWorkWhenAppendRedundantBarrierWithSignalEventThenNothingIsSubmittedAndEventIsCompletedOnHost, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    auto mainCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    immCmdList->cmdQImmediate->setTaskCount(1);

    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));

    const auto mainQueueTaskCount = immCmdList->cmdQImmediate->getTaskCount();
    const auto copyOffloadQueueTaskCount = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount();

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_FALSE(event->isEventTimestampFlagSet());

    mainCsr->testTaskCountReadyReturnValue = true;
    copyCsr->testTaskCountReadyReturnValue = false;

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(event->toHandle(), 0, nullptr, waitEventsParameters, signalEventParameters));

    EXPECT_EQ(mainQueueTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    EXPECT_EQ(copyOffloadQueueTaskCount, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());
    EXPECT_EQ(ZE_RESULT_SUCCESS, event->queryStatus(0));
}

HWTEST2_F(CopyOffloadInOrderTests, givenOutOfOrderDualStreamCopyOffloadWhenAppendBarrierThenWaitEventParametersFromCallerArePassedToBaseImplementation, IsAtLeastXe3pCore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;
    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto eventHandle = event->toHandle();

    CommandToPatchContainer outWaitCmds;
    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = &outWaitCmds,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 1, &eventHandle, waitEventsParameters, signalEventParameters));

    // caller parameters are forwarded instead of being replaced by locally created ones
    EXPECT_EQ(1u, outWaitCmds.size());
}

HWTEST2_F(CopyOffloadInOrderTests, givenLatestFlushIsDualCopyOffloadButCopyOffloadNotInDualStreamModeWhenHostSynchronizeThenWaitOnMainQueueWithoutDereferencingCopyOffloadCsr, IsAtLeastXeCore) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->forceDisableInOrderWaits();

    // Without dual-stream copy offload the copy-offload queue and CSR are never created.
    ASSERT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    ASSERT_FALSE(immCmdList->isDualStreamCopyOffloadOperation(immCmdList->isCopyOffloadEnabled()));

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));

    mainCsr->callBaseWaitForCompletionWithTimeout = false;
    mainCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;

    immCmdList->cmdQImmediate->setTaskCount(10u);

    // latestFlushIsDualCopyOffload without dual-stream copy offload must not select the copy-offload wait path,
    // otherwise the null copy-offload CSR would be dereferenced.
    immCmdList->latestFlushIsDualCopyOffload = true;

    mainCsr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0, false));

    EXPECT_EQ(1u, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(10u, mainCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonDualStreamModeWhenSubmittedThenDontProgramBcsMmioBase, IsAtLeastXeCore) {
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);
    auto immCmdList0 = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList0->useAdditionalBlitProperties = true;
    auto immCmdList1 = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList1->useAdditionalBlitProperties = true;

    auto eventPool = createEvents<FamilyType>(2, true);
    auto eventHandle0 = events[0]->toHandle();
    auto eventHandle1 = events[1]->toHandle();

    immCmdList0->appendMemoryCopy(&copyData1, &copyData2, 1, eventHandle0, 0, nullptr, copyParams);
    immCmdList1->appendMemoryCopy(&copyData1, &copyData2, 1, eventHandle1, 0, nullptr, copyParams);
    immCmdList1->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 1, &eventHandle0, copyParams);
    auto cmdStream = immCmdList1->getCmdContainer().getCommandStream();

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, cmdStream->getCpuBase(), 0));

    auto itor = find<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), cmdList.end());

    while (itor != cmdList.end()) {
        auto cmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*itor);
        EXPECT_TRUE(cmd->getRegisterOffset() < RegisterOffsets::bcs0Base);
        itor = find<MI_LOAD_REGISTER_IMM *>(++itor, cmdList.end());
    }
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonDualStreamModeAndProfilingEventWithRelaxedOrderingWhenAppendingThenDontBcsCommands, IsAtLeastXeCore) {
    using MI_LOAD_REGISTER_REG = typename FamilyType::MI_LOAD_REGISTER_REG;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using MI_STORE_REGISTER_MEM = typename FamilyType::MI_STORE_REGISTER_MEM;
    debugManager.flags.DirectSubmissionRelaxedOrdering.set(1);
    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->useAdditionalBlitProperties = true;

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    auto mainQueueDirectSubmission = new MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>(*mainQueueCsr);
    auto offloadDirectSubmission = new MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>>(*copyQueueCsr);

    mainQueueCsr->directSubmission.reset(mainQueueDirectSubmission);
    copyQueueCsr->blitterDirectSubmission.reset(offloadDirectSubmission);

    int client1, client2;

    mainQueueCsr->registerClient(&client1);
    mainQueueCsr->registerClient(&client2);
    copyQueueCsr->registerClient(&client1);
    copyQueueCsr->registerClient(&client2);

    auto eventPool = createEvents<FamilyType>(1, true);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    auto eventHandle = events[0]->toHandle();

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, eventHandle, 0, nullptr, copyParams);

    ze_copy_region_t region = {0, 0, 0, 1, 1, 1};
    immCmdList->appendMemoryCopyRegion(&copyData1, &region, 1, 1, &copyData2, &region, 1, 1, eventHandle, 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto lrrCmds = findAll<MI_LOAD_REGISTER_REG *>(cmdList.begin(), cmdList.end());
    auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), cmdList.end());
    auto lrmCmds = findAll<MI_STORE_REGISTER_MEM *>(cmdList.begin(), cmdList.end());

    for (auto &lrr : lrrCmds) {
        auto lrrCmd = genCmdCast<MI_LOAD_REGISTER_REG *>(*lrr);
        EXPECT_TRUE(lrrCmd->getSourceRegisterAddress() < RegisterOffsets::bcs0Base);
        EXPECT_TRUE(lrrCmd->getDestinationRegisterAddress() < RegisterOffsets::bcs0Base);
    }

    for (auto &lri : lriCmds) {
        auto lriCmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*lri);
        EXPECT_TRUE(lriCmd->getRegisterOffset() < RegisterOffsets::bcs0Base);
    }

    for (auto &lrm : lrmCmds) {
        auto lrmCmd = genCmdCast<MI_STORE_REGISTER_MEM *>(*lrm);
        EXPECT_TRUE(lrmCmd->getRegisterAddress() < RegisterOffsets::bcs0Base);
    }
}

HWTEST2_F(CopyOffloadInOrderTests, givenDebugFlagSetWhenCreatingRegularCmdListThenEnableCopyOffload, IsAtLeastXeCore) {
    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    EXPECT_EQ(CopyOffloadModes::disabled, regularCmdList->copyOffloadMode);

    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(2);

    regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    EXPECT_NE(CopyOffloadModes::disabled, regularCmdList->copyOffloadMode);
    EXPECT_EQ(nullptr, regularCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

    regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    EXPECT_EQ(CopyOffloadModes::disabled, regularCmdList->copyOffloadMode);
}

HWTEST2_F(CopyOffloadInOrderTests, givenDebugFlagSetWhenCreatingCmdListThenEnableCopyOffload, IsAtLeastXeCore) {
    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    ze_command_list_handle_t cmdListHandle;

    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    auto crossEngineCacheFlushRequired = device->getGfxCoreHelper().crossEngineCacheFlushRequired();

    {
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));

        if (crossEngineCacheFlushRequired) {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_NE(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

            auto copyQueue = static_cast<WhiteBox<L0::CommandQueue> *>(cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
            auto computeQueue = static_cast<WhiteBox<L0::CommandQueue> *>(cmdList->cmdQImmediate);

            EXPECT_EQ(computeQueue->getCsr()->getOsContext().isHighPriority(), copyQueue->getCsr()->getOsContext().isHighPriority());

            EXPECT_EQ(cmdQueueDesc.mode, copyQueue->desc.mode);
            EXPECT_TRUE(copyQueue->peekIsCopyOnlyCommandQueue());
            EXPECT_TRUE(NEO::EngineHelpers::isBcs(copyQueue->getCsr()->getOsContext().getEngineType()));
        }

        zeCommandListDestroy(cmdListHandle);
    }

    {
        cmdQueueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH;
        cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_SYNCHRONOUS;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));

        if (crossEngineCacheFlushRequired) {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_NE(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

            auto copyQueue = static_cast<WhiteBox<L0::CommandQueue> *>(cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
            auto computeQueue = static_cast<WhiteBox<L0::CommandQueue> *>(cmdList->cmdQImmediate);
            EXPECT_EQ(computeQueue->getCsr()->getOsContext().isHighPriority(), copyQueue->getCsr()->getOsContext().isHighPriority());

            EXPECT_EQ(cmdQueueDesc.mode, copyQueue->desc.mode);
            EXPECT_TRUE(copyQueue->peekIsCopyOnlyCommandQueue());
            EXPECT_TRUE(NEO::EngineHelpers::isBcs(copyQueue->getCsr()->getOsContext().getEngineType()));
        }

        zeCommandListDestroy(cmdListHandle);

        cmdQueueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
        cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    }

    {
        cmdQueueDesc.flags = 0;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));

        if (crossEngineCacheFlushRequired || !device->getL0GfxCoreHelper().isCopyOffloadForOutOfOrderImmediateCmdListSupported()) {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_NE(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        }

        zeCommandListDestroy(cmdListHandle);

        cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    }

    {
        cmdQueueDesc.ordinal = static_cast<Device *>(device)->getCopyEngineOrdinal();

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));
        EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

        zeCommandListDestroy(cmdListHandle);

        cmdQueueDesc.ordinal = 0;
    }

    {
        NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(-1);

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));
        if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        } else {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        }
        EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

        zeCommandListDestroy(cmdListHandle);
    }
}

HWTEST2_F(CopyOffloadInOrderTests, givenLowPriorityQueueWhenCopyEngineDoesNotSupportLowPriorityThenCopyOffloadIsDisabled, IsAtLeastXeCore) {
    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);

    ze_command_list_handle_t cmdListHandle;

    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW;
    cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
    auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));

    auto computeCsr = cmdList->getCsr(false);
    bool computeIsLowPriority = computeCsr->getOsContext().isLowPriority();

    if (!computeIsLowPriority) {
        zeCommandListDestroy(cmdListHandle);
        GTEST_SKIP();
    }

    if (cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] != nullptr) {
        auto copyQueue = static_cast<WhiteBox<L0::CommandQueue> *>(cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        EXPECT_TRUE(copyQueue->getCsr()->getOsContext().isLowPriority());
    } else if (cmdList->copyOffloadMode == CopyOffloadModes::disabled) {
        EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    }

    zeCommandListDestroy(cmdListHandle);
}

HWTEST2_F(CopyOffloadInOrderTests, givenMaxPowerHintWhenCreatingDualStreamCopyOffloadCmdListThenCopyQueueHasPowerHintOrOffloadIsDisabled, IsAtLeastXeCore) {
    auto defaultCopyOffloadMode = device->getL0GfxCoreHelper().getDefaultCopyOffloadMode(device->getProductHelper().useAdditionalBlitProperties());
    if (defaultCopyOffloadMode != CopyOffloadModes::dualStream) {
        GTEST_SKIP();
    }

    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    context->setPowerHint(NEO::OsContext::getUmdPowerHintMax());

    ze_command_list_handle_t cmdListHandle;
    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
    auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));

    if (cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] != nullptr) {
        auto copyQueue = static_cast<WhiteBox<L0::CommandQueue> *>(cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        EXPECT_TRUE(copyQueue->getCsr()->getOsContext().isPowerHint());
    } else {
        EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
    }

    zeCommandListDestroy(cmdListHandle);
}

HWTEST2_F(CopyOffloadInOrderTests, givenQueueDescriptorWhenCreatingCmdListThenEnableCopyOffload, IsAtLeastXeCore) {
    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(-1);

    ze_command_list_handle_t cmdListHandle;

    zex_intel_queue_copy_operations_offload_hint_exp_desc_t copyOffloadDesc = {ZEX_INTEL_STRUCTURE_TYPE_QUEUE_COPY_OPERATIONS_OFFLOAD_HINT_EXP_PROPERTIES};
    copyOffloadDesc.copyOffloadEnabled = true;

    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    cmdQueueDesc.pNext = &copyOffloadDesc;

    auto crossEngineCacheFlushRequired = device->getGfxCoreHelper().crossEngineCacheFlushRequired();

    {
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));
        if (crossEngineCacheFlushRequired) {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_NE(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        }

        zeCommandListDestroy(cmdListHandle);
    }

    {
        copyOffloadDesc.copyOffloadEnabled = false;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));
        if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        } else {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        }
        EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

        zeCommandListDestroy(cmdListHandle);
    }
}

HWTEST2_F(CopyOffloadInOrderTests, givenQueueDescriptorWithCopyOffloadFlagWhenCreatingCmdListThenEnableCopyOffload, IsAtLeastXeCore) {
    NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(-1);

    ze_command_list_handle_t cmdListHandle;

    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.priority = ZE_COMMAND_QUEUE_PRIORITY_NORMAL;
    cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER | ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    auto crossEngineCacheFlushRequired = device->getGfxCoreHelper().crossEngineCacheFlushRequired();

    {
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));

        if (crossEngineCacheFlushRequired) {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        } else {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
            EXPECT_NE(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
        }

        zeCommandListDestroy(cmdListHandle);
    }

    {
        cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
        auto cmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));
        if (device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        } else {
            EXPECT_EQ(CopyOffloadModes::disabled, cmdList->copyOffloadMode);
        }
        EXPECT_EQ(nullptr, cmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);

        zeCommandListDestroy(cmdListHandle);
    }
}

HWTEST_F(CopyOffloadInOrderTests, givenNonDualStreamOffloadWhenCreatingCmdListThenAcceptOffloadHintExtStruct) {
    zex_intel_queue_copy_operations_offload_hint_exp_desc_t copyOffloadDesc = {ZEX_INTEL_STRUCTURE_TYPE_QUEUE_COPY_OPERATIONS_OFFLOAD_HINT_EXP_PROPERTIES};
    copyOffloadDesc.copyOffloadEnabled = true;

    ze_command_list_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
    cmdListDesc.pNext = &copyOffloadDesc;
    ze_command_list_handle_t hCmdList{};

    {
        NEO::debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);

        cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;

        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList));

        if (device->getGfxCoreHelper().crossEngineCacheFlushRequired()) {
            EXPECT_EQ(CopyOffloadModes::disabled, CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));
        } else {
            EXPECT_EQ(nonDualStreamMode, CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));
        }

        zeCommandListDestroy(hCmdList);
    }

    {
        cmdListDesc.flags = 0;

        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList));
        bool supported = device->getL0GfxCoreHelper().isDefaultCmdListWithCopyOffloadSupported(device->getProductHelper().useAdditionalBlitProperties());

        EXPECT_EQ(!supported, CopyOffloadModes::disabled == CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));

        zeCommandListDestroy(hCmdList);
    }

    {
        NEO::debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

        cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;

        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList));

        const bool regularCmdListDualStreamSupported = device->getProductHelper().isDualStreamCopyOffloadForRegularCmdListSupported() &&
                                                       !device->getGfxCoreHelper().crossEngineCacheFlushRequired();
        const auto expectedMode = regularCmdListDualStreamSupported ? CopyOffloadModes::dualStream : CopyOffloadModes::disabled;
        EXPECT_EQ(expectedMode, CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));

        zeCommandListDestroy(hCmdList);
    }
}

HWTEST_F(CopyOffloadInOrderTests, givenNonDualStreamOffloadWhenCreatingCmdListThenAcceptOffloadHintFlag) {
    ze_command_list_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
    ze_command_list_handle_t hCmdList{};

    {
        NEO::debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);

        cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER | ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT;

        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList));

        if (device->getGfxCoreHelper().crossEngineCacheFlushRequired()) {
            EXPECT_EQ(CopyOffloadModes::disabled, CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));
        } else {
            EXPECT_EQ(nonDualStreamMode, CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));
        }

        zeCommandListDestroy(hCmdList);
    }

    {
        cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT;

        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList));
        bool supported = device->getL0GfxCoreHelper().isDefaultCmdListWithCopyOffloadSupported(device->getProductHelper().useAdditionalBlitProperties());

        EXPECT_EQ(!supported, CopyOffloadModes::disabled == CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));

        zeCommandListDestroy(hCmdList);
    }

    {
        NEO::debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

        cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER | ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT;

        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList));

        const bool regularCmdListDualStreamSupported = device->getProductHelper().isDualStreamCopyOffloadForRegularCmdListSupported() &&
                                                       !device->getGfxCoreHelper().crossEngineCacheFlushRequired();
        const auto expectedMode = regularCmdListDualStreamSupported ? CopyOffloadModes::dualStream : CopyOffloadModes::disabled;
        EXPECT_EQ(expectedMode, CommandList::fromHandle(hCmdList)->getCopyOffloadModeForOperation(true));

        zeCommandListDestroy(hCmdList);
    }
}

HWTEST2_F(CopyOffloadInOrderTests, givenCopyOffloadEnabledWhenProgrammingHwCmdsThenUseCopyCommands, IsAtLeastXeCore) {
    using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    EXPECT_FALSE(immCmdList->isCopyOnly(false));
    EXPECT_TRUE(immCmdList->isCopyOnly(true));

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        ASSERT_EQ(mainQueueCsr, copyQueueCsr);
    } else {
        ASSERT_NE(mainQueueCsr, copyQueueCsr);
    }

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto mainTaskCount = mainQueueCsr->taskCount.load();
    auto initialCopyTaskCount = copyQueueCsr->taskCount.load();

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto copyItor = find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), copyItor);

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(mainTaskCount, mainQueueCsr->taskCount);
        }
        EXPECT_EQ(initialCopyTaskCount + 1, copyQueueCsr->taskCount);
    }

    {
        auto offset = cmdStream->getUsed();

        ze_copy_region_t region = {0, 0, 0, 1, 1, 1};
        immCmdList->appendMemoryCopyRegion(&copyData1, &region, 1, 1, &copyData2, &region, 1, 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto copyItor = find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
        ASSERT_NE(cmdList.end(), copyItor);

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(mainTaskCount, mainQueueCsr->taskCount);
        }
        EXPECT_EQ(initialCopyTaskCount + 2, copyQueueCsr->taskCount);
    }

    auto data = allocHostMem(immCmdList->maxFillPatternSizeForCopyEngine * 2);
    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendMemoryFill(data, data, 1, 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto fillItor = findBltFillCmd<FamilyType>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), fillItor);

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(mainTaskCount, mainQueueCsr->taskCount);
        }
        EXPECT_EQ(initialCopyTaskCount + 3, copyQueueCsr->taskCount);
    }
    mainTaskCount++;
    {
        auto offset = cmdStream->getUsed();

        auto patternSize = immCmdList->maxFillPatternSizeForCopyEngine + 1;
        immCmdList->appendMemoryFill(data, data, patternSize, 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto fillItor = findBltFillCmd<FamilyType>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(cmdList.end(), fillItor);

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(mainTaskCount, mainQueueCsr->taskCount);
            EXPECT_EQ(initialCopyTaskCount + 3, copyQueueCsr->taskCount);
        }
    }

    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.width = 10;
    zeDesc.height = 10;
    zeDesc.depth = 1;
    image->initialize(device, &zeDesc);
    static_cast<MemoryAllocation *>(image->getAllocation())->overrideMemoryPool(NEO::MemoryPool::system64KBPages);

    ze_image_region_t imgRegion = {0, 0, 0, 1, 1, 1};

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendImageCopyFromMemoryExt(image->toHandle(), data, &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto itor = find<XY_BLOCK_COPY_BLT *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), itor);

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(mainTaskCount, mainQueueCsr->taskCount);
            EXPECT_EQ(initialCopyTaskCount + 4, copyQueueCsr->taskCount);
        }
    }

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendImageCopyToMemoryExt(data, image->toHandle(), &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto itor = find<XY_BLOCK_COPY_BLT *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), itor);

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(mainTaskCount, mainQueueCsr->taskCount);
            EXPECT_EQ(initialCopyTaskCount + 5, copyQueueCsr->taskCount);
        }
    }

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendImageCopy(image->toHandle(), image->toHandle(), nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto itor = find<XY_BLOCK_COPY_BLT *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), itor);

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(initialCopyTaskCount + 6, copyQueueCsr->taskCount);
            EXPECT_EQ(mainTaskCount, mainQueueCsr->taskCount);
        }
    }
    context->freeMem(data);
}

HWTEST2_F(CopyOffloadInOrderTests, givenImageCopyOffloadDisallowedWhenAppendingImageCopyToAndFromMemoryThenComputeWalkerIsUsedInsteadOfCopyEngine, IsAtLeastXeCore) {
    using XY_BLOCK_COPY_BLT = typename FamilyType::XY_BLOCK_COPY_BLT;
    using WalkerType = typename FamilyType::DefaultWalkerType;

    if (!device->getDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    for (const auto imageBuiltIn : {ImageBuiltIn::copyBufferToImage3dBytes, ImageBuiltIn::copyImage3dToBufferBytes}) {
        auto builtinKernel = device->getBuiltinFunctionsLib()->getImageFunction(imageBuiltIn, getDefaultBuiltInMode());
        static_cast<Mock<::L0::KernelImp> *>(builtinKernel)->setArgRedescribedImageCallBase = false;
    }

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->setImageCopyOffloadAllowed(false);

    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));
    const auto initialCopyTaskCount = copyQueueCsr->taskCount.load();
    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto data = allocHostMem(MemoryConstants::kiloByte);

    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.width = 10;
    zeDesc.height = 10;
    zeDesc.depth = 1;
    image->initialize(device, &zeDesc);
    static_cast<MemoryAllocation *>(image->getAllocation())->overrideMemoryPool(NEO::MemoryPool::system64KBPages);

    ze_image_region_t imgRegion = {0, 0, 0, 1, 1, 1};

    for (const bool imageToMemory : {false, true}) {
        const auto offset = cmdStream->getUsed();

        if (imageToMemory) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendImageCopyToMemoryExt(data, image->toHandle(), &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams));
        } else {
            EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendImageCopyFromMemoryExt(image->toHandle(), data, &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams));
        }

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        EXPECT_EQ(cmdList.end(), find<XY_BLOCK_COPY_BLT *>(cmdList.begin(), cmdList.end()));
        EXPECT_NE(cmdList.end(), find<WalkerType *>(cmdList.begin(), cmdList.end()));
    }

    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        EXPECT_EQ(initialCopyTaskCount, copyQueueCsr->taskCount);
    }

    context->freeMem(data);
}

HWTEST2_F(CopyOffloadInOrderTests, givenImageCopyOffloadDisallowedAndBlitPreferredWhenAppendingImage1dBufferCopyToAndFromMemoryThenComputeWalkerIsUsedInsteadOfCopyEngine, IsAtLeastXeCore) {
    using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;
    using WalkerType = typename FamilyType::DefaultWalkerType;

    if (!device->getDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    debugManager.flags.EnableBlitterForEnqueueOperations.set(1);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->setImageCopyOffloadAllowed(false);

    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));
    const auto initialCopyTaskCount = copyQueueCsr->taskCount.load();
    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    constexpr size_t width = 64u;
    auto data = allocHostMem(width * sizeof(uint32_t));
    void *imageStorage = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, width * sizeof(uint32_t), 0, &imageStorage));

    ze_image_pitched_exp_desc_t pitchedDesc = {};
    pitchedDesc.stype = ZE_STRUCTURE_TYPE_PITCHED_IMAGE_EXP_DESC;
    pitchedDesc.ptr = imageStorage;

    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    zeDesc.pNext = &pitchedDesc;
    zeDesc.type = ZE_IMAGE_TYPE_BUFFER;
    zeDesc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_32;
    zeDesc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    zeDesc.width = width;
    zeDesc.height = 1;
    zeDesc.depth = 1;
    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, image->initialize(device, &zeDesc));

    ze_image_region_t imgRegion = {0, 0, 0, static_cast<uint32_t>(width), 1, 1};

    for (const bool imageToMemory : {false, true}) {
        const auto offset = cmdStream->getUsed();

        if (imageToMemory) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendImageCopyToMemoryExt(data, image->toHandle(), &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams));
        } else {
            EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendImageCopyFromMemoryExt(image->toHandle(), data, &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams));
        }

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        EXPECT_EQ(cmdList.end(), find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end()));
        EXPECT_NE(cmdList.end(), find<WalkerType *>(cmdList.begin(), cmdList.end()));
    }

    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        EXPECT_EQ(initialCopyTaskCount, copyQueueCsr->taskCount);
    }

    image.reset();
    context->freeMem(imageStorage);
    context->freeMem(data);
}

HWTEST2_F(CopyOffloadInOrderTests, givenBlitEnqueuePreferenceWhenAppendFillCalledThenCopyOffloadUsed, IsAtLeastXeCore) {
    debugManager.flags.EnableBlitterForEnqueueOperations.set(-1);
    bool blitOffloadPreferred = device->getProductHelper().blitEnqueuePreferred(false);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    EXPECT_FALSE(immCmdList->isCopyOnly(false));
    EXPECT_TRUE(immCmdList->isCopyOnly(true));

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto data = allocHostMem(MemoryConstants::kiloByte * 10);

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendMemoryFill(data, data, 1, MemoryConstants::kiloByte * 8, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto fillItor = findBltFillCmd<FamilyType>(cmdList.begin(), cmdList.end());

        if (blitOffloadPreferred) {
            EXPECT_NE(cmdList.end(), fillItor);
        } else {
            EXPECT_EQ(cmdList.end(), fillItor);
        }
    }

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendMemoryFill(data, data, 1, (MemoryConstants::kiloByte * 8) + 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto fillItor = findBltFillCmd<FamilyType>(cmdList.begin(), cmdList.end());

        EXPECT_EQ(cmdList.end(), fillItor);
    }

    {
        auto offset = cmdStream->getUsed();

        debugManager.flags.OverrideFillCopyOffloadThresholdKb.set(9);

        immCmdList->appendMemoryFill(data, data, 1, MemoryConstants::kiloByte * 9, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto fillItor = findBltFillCmd<FamilyType>(cmdList.begin(), cmdList.end());

        if (blitOffloadPreferred) {
            EXPECT_NE(cmdList.end(), fillItor);
        } else {
            EXPECT_EQ(cmdList.end(), fillItor);
        }
    }

    context->freeMem(data);
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonDualStreamOffloadWhenImageCopyCalledThenSkipSycCommands, IsAtLeastXeHpcCore) {
    using MI_LOAD_REGISTER_REG = typename FamilyType::MI_LOAD_REGISTER_REG;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using MI_STORE_REGISTER_MEM = typename FamilyType::MI_STORE_REGISTER_MEM;

    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->useAdditionalBlitProperties = true;

    auto eventPool = createEvents<FamilyType>(1, true);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto data = allocHostMem(1);
    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.width = 10;
    zeDesc.height = 10;
    zeDesc.depth = 1;
    image->initialize(device, &zeDesc);
    static_cast<MemoryAllocation *>(image->getAllocation())->overrideMemoryPool(NEO::MemoryPool::system64KBPages);
    ze_image_region_t imgRegion = {0, 0, 0, 1, 1, 1};

    immCmdList->appendImageCopyToMemoryExt(data, image->toHandle(), &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, cmdStream->getCpuBase(), cmdStream->getUsed()));

    auto lrrCmds = findAll<MI_LOAD_REGISTER_REG *>(cmdList.begin(), cmdList.end());
    auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), cmdList.end());
    auto lrmCmds = findAll<MI_STORE_REGISTER_MEM *>(cmdList.begin(), cmdList.end());

    for (auto &lrr : lrrCmds) {
        auto lrrCmd = genCmdCast<MI_LOAD_REGISTER_REG *>(*lrr);
        EXPECT_TRUE(lrrCmd->getSourceRegisterAddress() < RegisterOffsets::bcs0Base);
        EXPECT_TRUE(lrrCmd->getDestinationRegisterAddress() < RegisterOffsets::bcs0Base);
    }

    for (auto &lri : lriCmds) {
        auto lriCmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*lri);
        EXPECT_TRUE(lriCmd->getRegisterOffset() < RegisterOffsets::bcs0Base);
    }

    for (auto &lrm : lrmCmds) {
        auto lrmCmd = genCmdCast<MI_STORE_REGISTER_MEM *>(*lrm);
        EXPECT_TRUE(lrmCmd->getRegisterAddress() < RegisterOffsets::bcs0Base);
    }

    context->freeMem(data);
}

HWTEST2_F(CopyOffloadInOrderTests, givenDualStreamCopyOffloadWhenImageCopyWithSignalEventCalledThenEventIsMarkedAsDualCopyOffloadAndCounterIsSignaledAfterMiFlush, IsAtLeastXeCore) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->useAdditionalBlitProperties = false;
    immCmdList->inOrderAtomicSignalingEnabled = false;

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto eventPool = createEvents<FamilyType>(1, false);
    auto eventHandle = events[0]->toHandle();

    auto data = allocHostMem(1);
    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.width = 10;
    zeDesc.height = 10;
    zeDesc.depth = 1;
    image->initialize(device, &zeDesc);
    static_cast<MemoryAllocation *>(image->getAllocation())->overrideMemoryPool(NEO::MemoryPool::system64KBPages);
    ze_image_region_t imgRegion = {0, 0, 0, 1, 1, 1};

    EXPECT_FALSE(events[0]->isDualCopyOffloadEvent);

    auto offset = cmdStream->getUsed();

    immCmdList->appendImageCopyToMemoryExt(data, image->toHandle(), &imgRegion, 0, 0, eventHandle, 0, nullptr, copyParams);

    EXPECT_TRUE(events[0]->isDualCopyOffloadEvent);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto gmmHelper = device->getNEODevice()->getGmmHelper();
    auto counterGpuVa = gmmHelper->decanonize(immCmdList->inOrderExecInfo->getBaseDeviceAddress());
    auto sdiCmds = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
    auto sdiItor = std::find_if(sdiCmds.begin(), sdiCmds.end(), [&](auto &itor) {
        return gmmHelper->decanonize(genCmdCast<MI_STORE_DATA_IMM *>(*itor)->getAddress()) == counterGpuVa;
    });
    ASSERT_NE(sdiCmds.end(), sdiItor);
    ASSERT_NE(cmdList.begin(), *sdiItor);

    auto prevItor = *sdiItor;
    --prevItor;
    EXPECT_NE(nullptr, genCmdCast<MI_FLUSH_DW *>(*prevItor));

    context->freeMem(data);
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonDualStreamOffloadWhenFillCalledThenSkipSycCommands, IsAtLeastXeCore) {
    using MI_LOAD_REGISTER_REG = typename FamilyType::MI_LOAD_REGISTER_REG;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using MI_STORE_REGISTER_MEM = typename FamilyType::MI_STORE_REGISTER_MEM;

    debugManager.flags.OverrideCopyOffloadMode.set(nonDualStreamMode);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->useAdditionalBlitProperties = true;

    auto eventPool = createEvents<FamilyType>(1, true);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto data = allocHostMem(1);

    immCmdList->appendMemoryFill(data, data, 1, 1, events[0]->toHandle(), 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, cmdStream->getCpuBase(), cmdStream->getUsed()));

    auto miFlushCmds = findAll<typename FamilyType::MI_FLUSH_DW *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(0u, miFlushCmds.size());

    auto lrrCmds = findAll<MI_LOAD_REGISTER_REG *>(cmdList.begin(), cmdList.end());
    auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), cmdList.end());
    auto lrmCmds = findAll<MI_STORE_REGISTER_MEM *>(cmdList.begin(), cmdList.end());

    for (auto &lrr : lrrCmds) {
        auto lrrCmd = genCmdCast<MI_LOAD_REGISTER_REG *>(*lrr);
        EXPECT_TRUE(lrrCmd->getSourceRegisterAddress() < RegisterOffsets::bcs0Base);
        EXPECT_TRUE(lrrCmd->getDestinationRegisterAddress() < RegisterOffsets::bcs0Base);
    }

    for (auto &lri : lriCmds) {
        auto lriCmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*lri);
        EXPECT_TRUE(lriCmd->getRegisterOffset() < RegisterOffsets::bcs0Base);
    }

    for (auto &lrm : lrmCmds) {
        auto lrmCmd = genCmdCast<MI_STORE_REGISTER_MEM *>(*lrm);
        EXPECT_TRUE(lrmCmd->getRegisterAddress() < RegisterOffsets::bcs0Base);
    }

    context->freeMem(data);
}

HWTEST2_F(CopyOffloadInOrderTests, givenCopyOffloadAllowedWhenAppendBlitFillCalledThenProgramMiFlush, IsAtLeastXeCore) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->useAdditionalBlitProperties = false;
    ASSERT_TRUE(immCmdList->isCopyOffloadEnabled());

    auto alloc = allocDeviceMem(64);
    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    copyParams.copyOffloadAllowed = true;
    immCmdList->appendBlitFill(alloc, &copyData1, 1, 16, nullptr, 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto it = find<MI_FLUSH_DW *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), it);

    context->freeMem(alloc);
}

HWTEST2_F(CopyOffloadInOrderTests, givenCopyOffloadEnabledAndSmallD2DAllocWhenProgrammingHwCmdsThenUseCopyCommands, IsAtLeastXeCore) {
    using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    EXPECT_FALSE(immCmdList->isCopyOnly(false));
    EXPECT_TRUE(immCmdList->isCopyOnly(true));

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    const size_t smallSize = BlitterConstants::maxD2DBcsCopySize;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    void *deviceMem = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, smallSize, 1, &deviceMem));

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        ASSERT_EQ(mainQueueCsr, copyQueueCsr);
    } else {
        ASSERT_NE(mainQueueCsr, copyQueueCsr);
    }

    auto initialMainTaskCount = mainQueueCsr->taskCount.load();
    auto initialCopyTaskCount = copyQueueCsr->taskCount.load();

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendMemoryCopy(deviceMem, deviceMem, smallSize, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto copyItor = find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(cmdList.end(), copyItor);
            EXPECT_EQ(initialMainTaskCount, mainQueueCsr->taskCount);
            EXPECT_EQ(initialCopyTaskCount + 1, copyQueueCsr->taskCount);
        }
    }

    {
        auto offset = cmdStream->getUsed();

        const uint32_t regionWidth = static_cast<uint32_t>(smallSize);
        ze_copy_region_t region = {0, 0, 0, regionWidth, 1, 1};
        immCmdList->appendMemoryCopyRegion(deviceMem, &region, regionWidth, 0, deviceMem, &region, regionWidth, 0, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto copyItor = find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_NE(cmdList.end(), copyItor);
            EXPECT_EQ(initialMainTaskCount, mainQueueCsr->taskCount);
            EXPECT_EQ(initialCopyTaskCount + 2, copyQueueCsr->taskCount);
        }
    }

    context->freeMem(deviceMem);
}

HWTEST2_F(CopyOffloadInOrderTests, givenCopyOffloadEnabledAndLargeD2DAllocWhenProgrammingHwCmdsThenDontUseCopyCommands, IsAtLeastXeCore) {
    using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    const size_t largeSize = BlitterConstants::maxD2DBcsCopySize + 1;

    ze_device_mem_alloc_desc_t deviceDesc = {};
    void *deviceMem = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, largeSize, 1, &deviceMem));

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        ASSERT_EQ(mainQueueCsr, copyQueueCsr);
    } else {
        ASSERT_NE(mainQueueCsr, copyQueueCsr);
    }

    auto initialMainTaskCount = mainQueueCsr->taskCount.load();
    auto initialCopyTaskCount = copyQueueCsr->taskCount.load();

    {
        auto offset = cmdStream->getUsed();

        immCmdList->appendMemoryCopy(deviceMem, deviceMem, largeSize, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto copyItor = find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(cmdList.end(), copyItor);

        EXPECT_EQ(initialMainTaskCount + 1, mainQueueCsr->taskCount);
        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(initialCopyTaskCount, copyQueueCsr->taskCount);
        }
    }

    {
        auto offset = cmdStream->getUsed();

        const uint32_t regionWidth = static_cast<uint32_t>(largeSize);
        ze_copy_region_t region = {0, 0, 0, regionWidth, 1, 1};
        immCmdList->appendMemoryCopyRegion(deviceMem, &region, regionWidth, 0, deviceMem, &region, regionWidth, 0, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto copyItor = find<XY_COPY_BLT *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(cmdList.end(), copyItor);

        EXPECT_EQ(initialMainTaskCount + 2, mainQueueCsr->taskCount);
        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            EXPECT_EQ(initialCopyTaskCount, copyQueueCsr->taskCount);
        }
    }

    context->freeMem(deviceMem);
}

HWTEST2_F(CopyOffloadInOrderTests, givenProfilingEventWhenAppendingThenUseBcsCommands, IsAtLeastXeCore) {
    using MI_LOAD_REGISTER_REG = typename FamilyType::MI_LOAD_REGISTER_REG;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using MI_STORE_REGISTER_MEM = typename FamilyType::MI_STORE_REGISTER_MEM;

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    auto eventPool = createEvents<FamilyType>(1, true);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    auto eventHandle = events[0]->toHandle();

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, eventHandle, 0, nullptr, copyParams);

    ze_copy_region_t region = {0, 0, 0, 1, 1, 1};
    immCmdList->appendMemoryCopyRegion(&copyData1, &region, 1, 1, &copyData2, &region, 1, 1, eventHandle, 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto pipeControls = findAll<typename FamilyType::PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(0u, pipeControls.size());

    auto miFlushCmds = findAll<typename FamilyType::MI_FLUSH_DW *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(0u, miFlushCmds.size());

    auto lrrCmds = findAll<MI_LOAD_REGISTER_REG *>(cmdList.begin(), cmdList.end());
    auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), cmdList.end());
    auto lrmCmds = findAll<MI_STORE_REGISTER_MEM *>(cmdList.begin(), cmdList.end());

    for (auto &lrr : lrrCmds) {
        auto lrrCmd = genCmdCast<MI_LOAD_REGISTER_REG *>(*lrr);
        EXPECT_TRUE(lrrCmd->getSourceRegisterAddress() > RegisterOffsets::bcs0Base);
        EXPECT_TRUE(lrrCmd->getDestinationRegisterAddress() > RegisterOffsets::bcs0Base);
    }

    for (auto &lri : lriCmds) {
        auto lriCmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*lri);
        EXPECT_TRUE(lriCmd->getRegisterOffset() > RegisterOffsets::bcs0Base);
    }

    for (auto &lrm : lrmCmds) {
        auto lrmCmd = genCmdCast<MI_STORE_REGISTER_MEM *>(*lrm);
        EXPECT_TRUE(lrmCmd->getRegisterAddress() > RegisterOffsets::bcs0Base);
    }
}

HWTEST2_F(CopyOffloadInOrderTests, givenProfilingEventWithRelaxedOrderingWhenAppendingThenUseBcsCommands, IsAtLeastXeCore) {
    using MI_LOAD_REGISTER_REG = typename FamilyType::MI_LOAD_REGISTER_REG;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;
    using MI_STORE_REGISTER_MEM = typename FamilyType::MI_STORE_REGISTER_MEM;
    debugManager.flags.DirectSubmissionRelaxedOrdering.set(1);

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    EXPECT_NE(mainQueueCsr, copyQueueCsr);

    auto mainQueueDirectSubmission = new MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>(*mainQueueCsr);
    auto offloadDirectSubmission = new MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>>(*copyQueueCsr);

    mainQueueCsr->directSubmission.reset(mainQueueDirectSubmission);
    copyQueueCsr->blitterDirectSubmission.reset(offloadDirectSubmission);

    int client1, client2;

    mainQueueCsr->registerClient(&client1);
    mainQueueCsr->registerClient(&client2);
    copyQueueCsr->registerClient(&client1);
    copyQueueCsr->registerClient(&client2);

    auto eventPool = createEvents<FamilyType>(1, true);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    auto eventHandle = events[0]->toHandle();

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, eventHandle, 0, nullptr, copyParams);

    ze_copy_region_t region = {0, 0, 0, 1, 1, 1};
    immCmdList->appendMemoryCopyRegion(&copyData1, &region, 1, 1, &copyData2, &region, 1, 1, eventHandle, 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto lrrCmds = findAll<MI_LOAD_REGISTER_REG *>(cmdList.begin(), cmdList.end());
    auto lriCmds = findAll<MI_LOAD_REGISTER_IMM *>(cmdList.begin(), cmdList.end());
    auto lrmCmds = findAll<MI_STORE_REGISTER_MEM *>(cmdList.begin(), cmdList.end());

    for (auto &lrr : lrrCmds) {
        auto lrrCmd = genCmdCast<MI_LOAD_REGISTER_REG *>(*lrr);
        EXPECT_TRUE(lrrCmd->getSourceRegisterAddress() > RegisterOffsets::bcs0Base);
        EXPECT_TRUE(lrrCmd->getDestinationRegisterAddress() > RegisterOffsets::bcs0Base);
    }

    for (auto &lri : lriCmds) {
        auto lriCmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*lri);
        EXPECT_TRUE(lriCmd->getRegisterOffset() > RegisterOffsets::bcs0Base);
    }

    for (auto &lrm : lrmCmds) {
        auto lrmCmd = genCmdCast<MI_STORE_REGISTER_MEM *>(*lrm);
        EXPECT_TRUE(lrmCmd->getRegisterAddress() > RegisterOffsets::bcs0Base);
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE, CopyOffloadInOrderTests, givenCrossEngineDependencyWhenComputeWorkSubmittedThenUseSemaphore) {
    debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);

    uint32_t counterOffset = 64;

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->inOrderExecInfo->setAllocationOffset(counterOffset);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);
    EXPECT_TRUE(immCmdList->latestFlushIsDualCopyOffload);

    auto offset = cmdStream->getUsed();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);

    auto hwCmds = HardwareParse::parseCommandBuffer<FamilyType>(*cmdStream, offset);

    auto itor = find<typename FamilyType::MI_SEMAPHORE_WAIT *>(hwCmds.begin(), hwCmds.end());
    EXPECT_NE(hwCmds.end(), itor);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, CopyOffloadInOrderTests, givenWalkerPostSyncSkipEnabledWhenAppendKernelsWithoutEventsThenFlushL1Cache) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ResolveDependenciesViaPipeControls.set(1);
    NEO::debugManager.flags.EnableWalkerPostSyncSkip.set(1);

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);

    NEO::HardwareParse hwParser;
    hwParser.parseCommands<FamilyType>(*cmdStream, 0);

    hwParser.verifyL1FlushOnStallingBarrier<FamilyType>(false, true);
}

HWCMDTEST_F(IGFX_XE_HP_CORE, CopyOffloadInOrderTests, givenWalkerPostSyncSkipEnabledWhenAppendKernelsWithEventsThenDontFlushL1Cache) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ResolveDependenciesViaPipeControls.set(1);
    NEO::debugManager.flags.EnableWalkerPostSyncSkip.set(1);

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto eventPool = createEvents<FamilyType>(1, true);
    auto eventHandle = events[0]->toHandle();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);

    NEO::HardwareParse hwParser;
    hwParser.parseCommands<FamilyType>(*cmdStream, 0);

    hwParser.verifyL1FlushOnStallingBarrier<FamilyType>(false, false);
}

HWTEST2_F(CopyOffloadInOrderTests, givenAtomicSignalingModeWhenUpdatingCounterThenUseCorrectHwCommands, IsAtLeastXe2HpgCore) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using ATOMIC_OPCODE = typename FamilyType::MI_ATOMIC::ATOMIC_OPCODE;
    using DATA_SIZE = typename FamilyType::MI_ATOMIC::DATA_SIZE;
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    constexpr uint32_t partitionCount = 4;

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(0);

    auto gmmHelper = device->getNEODevice()->getGmmHelper();

    {
        debugManager.flags.InOrderAtomicSignallingEnabled.set(1);

        auto immCmdList = createMultiTileImmCmdListWithOffload<FamilyType::gfxCoreFamily>(partitionCount);

        auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

        size_t offset = cmdStream->getUsed();

        immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto miAtomics = findAll<MI_ATOMIC *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(1u, miAtomics.size());

        auto atomicCmd = genCmdCast<MI_ATOMIC *>(*miAtomics[0]);
        ASSERT_NE(nullptr, atomicCmd);

        auto gpuAddress = immCmdList->inOrderExecInfo->getBaseDeviceAddress();

        EXPECT_EQ(gpuAddress, gmmHelper->canonize(atomicCmd->getMemoryAddress()));
        EXPECT_EQ(ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B, atomicCmd->getAtomicOpcode());
        EXPECT_EQ(DATA_SIZE::DATA_SIZE_QWORD, atomicCmd->getDataSize());
        EXPECT_EQ(getLowPart(partitionCount), atomicCmd->getOperand1DataDword0());
        EXPECT_EQ(getHighPart(partitionCount), atomicCmd->getOperand1DataDword1());
    }

    {
        debugManager.flags.InOrderAtomicSignallingEnabled.set(0);

        auto immCmdList = createMultiTileImmCmdListWithOffload<FamilyType::gfxCoreFamily>(partitionCount);

        auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

        size_t offset = cmdStream->getUsed();

        immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto miStoreDws = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(partitionCount, miStoreDws.size());

        for (uint32_t i = 0; i < partitionCount; i++) {

            auto storeDw = genCmdCast<MI_STORE_DATA_IMM *>(*miStoreDws[i]);
            ASSERT_NE(nullptr, storeDw);

            auto gpuAddress = immCmdList->inOrderExecInfo->getBaseDeviceAddress() + (i * device->getL0GfxCoreHelper().getImmediateWritePostSyncOffset());
            EXPECT_EQ(gpuAddress, gmmHelper->canonize(storeDw->getAddress()));
            EXPECT_EQ(1u, storeDw->getDataDword0());
        }
    }

    {
        debugManager.flags.InOrderAtomicSignallingEnabled.set(0);
        debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);

        auto immCmdList = createMultiTileImmCmdListWithOffload<FamilyType::gfxCoreFamily>(partitionCount);

        auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

        size_t offset = cmdStream->getUsed();

        immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto miStoreDws = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(partitionCount * 2, miStoreDws.size());

        for (uint32_t i = 0; i < partitionCount; i++) {

            auto storeDw = genCmdCast<MI_STORE_DATA_IMM *>(*miStoreDws[i + partitionCount]);
            ASSERT_NE(nullptr, storeDw);

            auto gpuAddress = immCmdList->inOrderExecInfo->getBaseHostGpuAddress(DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadReadIndex)) + (i * device->getL0GfxCoreHelper().getImmediateWritePostSyncOffset());
            EXPECT_EQ(gpuAddress, storeDw->getAddress());
            EXPECT_EQ(1u, storeDw->getDataDword0());
        }
    }
}
HWTEST2_F(CopyOffloadInOrderTests, givenDeviceToHostCopyWhenProgrammingThenAddFence, IsAtLeastXeHpcCore) {
    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;
    using MI_MEM_FENCE = typename FamilyType::MI_MEM_FENCE;

    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;

    ze_event_desc_t eventDescHostVisible = {};
    eventDescHostVisible.signal = ZE_EVENT_SCOPE_FLAG_HOST;

    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));

    auto hostVisibleEvent = DestroyableZeUniquePtr<L0::Event>(Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDescHostVisible, device, result));

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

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

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    size_t offset = cmdStream->getUsed();
    immCmdList->appendMemoryCopyRegion(hostBuffer, &dstRegion, 1, 1, deviceBuffer, &srcRegion, 1, 1, hostVisibleEvent->toHandle(), 0, nullptr, copyParams);

    bool expected = device->getProductHelper().isDeviceToHostCopySignalingFenceRequired();

    GenCmdList genCmdList;
    EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(genCmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));

    auto itor = find<XY_COPY_BLT *>(genCmdList.begin(), genCmdList.end());
    itor = find<MI_MEM_FENCE *>(itor, genCmdList.end());
    EXPECT_EQ(expected, genCmdList.end() != itor);

    context->freeMem(hostBuffer);
    context->freeMem(deviceBuffer);
}

HWTEST2_F(CopyOffloadInOrderTests, whenDispatchingSelectCorrectQueueAndCsr, IsAtLeastXeHpcCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto regularEventsPool = createEvents<FamilyType>(1, false);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto heaplessEnabled = immCmdList->isHeaplessModeEnabled();
    auto regularCsr = immCmdList->cmdQImmediate->getCsr();
    auto copyCsr = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getCsr();

    auto expectedRegularCsrTaskCount = heaplessEnabled ? 1u : 0u;
    auto expectedCopyCsrTaskCount = heaplessEnabled ? 1u : 0u;
    auto expectedImmediateCmdTaskCount = 0u;
    auto expectedCopyOffloadTaskCount = 0u;

    EXPECT_EQ(expectedRegularCsrTaskCount, regularCsr->peekTaskCount());
    EXPECT_EQ(expectedImmediateCmdTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    EXPECT_EQ(expectedCopyCsrTaskCount, copyCsr->peekTaskCount());
    EXPECT_EQ(expectedCopyOffloadTaskCount, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0].get(), 0, nullptr, launchParams);
    expectedRegularCsrTaskCount++;
    expectedImmediateCmdTaskCount = expectedRegularCsrTaskCount;

    EXPECT_EQ(expectedRegularCsrTaskCount, regularCsr->peekTaskCount());
    EXPECT_EQ(expectedImmediateCmdTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    EXPECT_EQ(expectedCopyCsrTaskCount, copyCsr->peekTaskCount());
    EXPECT_EQ(expectedCopyOffloadTaskCount, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());

    EXPECT_EQ(regularCsr, events[0]->csrs[0]);
    EXPECT_EQ(immCmdList->cmdQImmediate, events[0]->latestUsedCmdQueue);

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, events[0].get(), 0, nullptr, copyParams);
    expectedCopyCsrTaskCount++;
    expectedCopyOffloadTaskCount = expectedCopyCsrTaskCount;

    EXPECT_EQ(expectedRegularCsrTaskCount, regularCsr->peekTaskCount());
    EXPECT_EQ(expectedImmediateCmdTaskCount, immCmdList->cmdQImmediate->getTaskCount());
    EXPECT_EQ(expectedCopyCsrTaskCount, copyCsr->peekTaskCount());
    EXPECT_EQ(expectedCopyOffloadTaskCount, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]->getTaskCount());

    EXPECT_EQ(copyCsr, events[0]->csrs[0]);
    EXPECT_EQ(immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex], events[0]->latestUsedCmdQueue);
}

HWTEST2_F(CopyOffloadInOrderTests, givenCopyOperationWithHostVisibleEventThenMarkAsNotHostVisibleSubmission, IsAtLeastXeHpcCore) {
    ze_result_t result = ZE_RESULT_SUCCESS;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
    eventPoolDesc.count = 1;

    ze_event_desc_t eventDescHostVisible = {};
    eventDescHostVisible.signal = ZE_EVENT_SCOPE_FLAG_HOST;

    auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));

    auto hostVisibleEvent = DestroyableZeUniquePtr<L0::Event>(Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDescHostVisible, device, result));

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, hostVisibleEvent.get(), 0, nullptr, launchParams);

    EXPECT_TRUE(immCmdList->latestFlushIsHostVisible);
    auto usmHost = allocHostMem(1);
    auto usmDevice = allocDeviceMem(1);
    immCmdList->appendMemoryCopy(usmDevice, usmHost, 1, hostVisibleEvent.get(), 0, nullptr, copyParams);

    EXPECT_EQ(!immCmdList->dcFlushSupport, immCmdList->latestFlushIsHostVisible);
    context->freeMem(usmHost);
    context->freeMem(usmDevice);
}

HWTEST2_F(CopyOffloadInOrderTests, givenRelaxedOrderingEnabledWhenDispatchingThenUseCorrectCsr, IsXeHpcCore) {
    class MyMockCmdList : public WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> {
      public:
        ze_result_t flushImmediate(ze_result_t inputRet, bool performMigration, bool hasStallingCmds, bool hasRelaxedOrderingDependencies,
                                   NEO::AppendOperations appendOperation, bool copyOffloadSubmission, ze_event_handle_t hSignalEvent, bool requireTaskCountUpdate,
                                   MutexLock *outerLock,
                                   std::unique_lock<std::mutex> *outerLockForIndirect) override {
            latestRelaxedOrderingMode = hasRelaxedOrderingDependencies;

            return ZE_RESULT_SUCCESS;
        }

        bool latestRelaxedOrderingMode = false;
    };

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    debugManager.flags.DirectSubmissionRelaxedOrdering.set(1);
    debugManager.flags.DirectSubmissionRelaxedOrderingCounterHeuristic.set(0);

    auto immCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, MyMockCmdList>(true);

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto copyQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    EXPECT_NE(mainQueueCsr, copyQueueCsr);

    auto mainQueueDirectSubmission = new MockDirectSubmissionHw<FamilyType, RenderDispatcher<FamilyType>>(*mainQueueCsr);
    auto offloadDirectSubmission = new MockDirectSubmissionHw<FamilyType, BlitterDispatcher<FamilyType>>(*copyQueueCsr);

    mainQueueCsr->directSubmission.reset(mainQueueDirectSubmission);
    copyQueueCsr->blitterDirectSubmission.reset(offloadDirectSubmission);

    int client1, client2;

    // first dependency
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);

    // compute CSR
    mainQueueCsr->registerClient(&client1);
    mainQueueCsr->registerClient(&client2);

    EXPECT_TRUE(immCmdList->isRelaxedOrderingDispatchAllowed(0, false));
    EXPECT_FALSE(immCmdList->isRelaxedOrderingDispatchAllowed(0, true));

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(immCmdList->latestRelaxedOrderingMode);

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);
    EXPECT_FALSE(immCmdList->latestRelaxedOrderingMode);

    // offload CSR
    mainQueueCsr->unregisterClient(&client1);
    mainQueueCsr->unregisterClient(&client2);
    copyQueueCsr->registerClient(&client1);
    copyQueueCsr->registerClient(&client2);

    EXPECT_FALSE(immCmdList->isRelaxedOrderingDispatchAllowed(0, false));
    EXPECT_TRUE(immCmdList->isRelaxedOrderingDispatchAllowed(0, true));

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_FALSE(immCmdList->latestRelaxedOrderingMode);

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);
    EXPECT_TRUE(immCmdList->latestRelaxedOrderingMode);
}

HWTEST2_F(CopyOffloadInOrderTests, givenInOrderModeWhenCallingSyncThenHandleCompletionOnCorrectCsr, IsAtLeastXeCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    if (!immCmdList->isHeaplessModeEnabled()) {
        GTEST_SKIP();
    }

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto offloadCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    EXPECT_NE(mainQueueCsr, offloadCsr);

    auto eventPool = createEvents<FamilyType>(1, false);

    auto inOrderExecInfo = immCmdList->inOrderExecInfo;
    GraphicsAllocation *expectedAlloc = nullptr;
    uint64_t *hostAddress = nullptr;

    if (inOrderExecInfo->isHostStorageDuplicated()) {
        hostAddress = inOrderExecInfo->getBaseHostAddress(0);
        expectedAlloc = inOrderExecInfo->getHostCounterAllocation(0);
    } else {

        expectedAlloc = inOrderExecInfo->getDeviceCounterAllocation();
        hostAddress = static_cast<uint64_t *>(expectedAlloc->getUnderlyingBuffer());
    }
    *hostAddress = 0;

    GraphicsAllocation *mainCsrDownloadedAlloc = nullptr;
    uint32_t mainCsrCallCounter = 0;

    GraphicsAllocation *offloadCsrDownloadedAlloc = nullptr;
    uint32_t offloadCsrCallCounter = 0;

    mainQueueCsr->downloadAllocationImpl = [&](GraphicsAllocation &graphicsAllocation, uint64_t, size_t) {
        mainCsrCallCounter++;

        mainCsrDownloadedAlloc = &graphicsAllocation;
    };

    offloadCsr->downloadAllocationImpl = [&](GraphicsAllocation &graphicsAllocation, uint64_t, size_t) {
        offloadCsrCallCounter++;

        offloadCsrDownloadedAlloc = &graphicsAllocation;
    };

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    immCmdList->hostSynchronize(0, false);
    EXPECT_EQ(mainCsrDownloadedAlloc, expectedAlloc);
    EXPECT_EQ(offloadCsrDownloadedAlloc, nullptr);
    EXPECT_EQ(1u, mainCsrCallCounter);
    EXPECT_EQ(0u, offloadCsrCallCounter);
    EXPECT_EQ(1u, mainQueueCsr->checkGpuHangDetectedCalled);
    EXPECT_EQ(0u, offloadCsr->checkGpuHangDetectedCalled);

    uint64_t *copyHostAddress = hostAddress;
    GraphicsAllocation *expectedCopyAlloc = expectedAlloc;
    constexpr auto copyHostCounterSlot = DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadReadIndex);
    if (inOrderExecInfo->hasHostCounterSlot(copyHostCounterSlot)) {
        copyHostAddress = inOrderExecInfo->getBaseHostAddress(copyHostCounterSlot);
        expectedCopyAlloc = inOrderExecInfo->getHostCounterAllocation(copyHostCounterSlot);
    }
    *copyHostAddress = 0;

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, events[0].get(), 0, nullptr, copyParams);

    EXPECT_EQ(0u, mainQueueCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(0u, offloadCsr->waitForCompletionWithTimeoutTaskCountCalled.load());

    immCmdList->hostSynchronize(0, false);

    if (immCmdList->dcFlushSupport) {
        EXPECT_EQ(1u, mainQueueCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
        EXPECT_EQ(1u, offloadCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    } else {
        EXPECT_EQ(mainCsrDownloadedAlloc, expectedAlloc);
        EXPECT_EQ(offloadCsrDownloadedAlloc, expectedCopyAlloc);
        EXPECT_EQ(1u, mainCsrCallCounter);
        EXPECT_EQ(1u, offloadCsrCallCounter);
        EXPECT_EQ(1u, mainQueueCsr->checkGpuHangDetectedCalled);
        EXPECT_EQ(1u, offloadCsr->checkGpuHangDetectedCalled);

        EXPECT_EQ(0u, mainQueueCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
        EXPECT_EQ(0u, offloadCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    }
    *hostAddress = std::numeric_limits<uint64_t>::max();
    *copyHostAddress = std::numeric_limits<uint64_t>::max();
}

HWTEST2_F(CopyOffloadInOrderTests, givenTbxModeWhenSyncCalledAlwaysDownloadAllocationsFromBothCsrs, IsAtLeastXeCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->isTbxMode = true;

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto offloadCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    EXPECT_NE(mainQueueCsr, offloadCsr);

    auto eventPool = createEvents<FamilyType>(1, false);

    if (immCmdList->inOrderExecInfo->isHostStorageDuplicated()) {
        uint64_t *hostAddress = immCmdList->inOrderExecInfo->getBaseHostAddress(0);
        *hostAddress = 3;
    } else {
        auto deviceAlloc = immCmdList->inOrderExecInfo->getDeviceCounterAllocation();
        auto hostAddress = static_cast<uint64_t *>(deviceAlloc->getUnderlyingBuffer());
        *hostAddress = 3;
    }

    *mainQueueCsr->getTagAddress() = 3;
    *offloadCsr->getTagAddress() = 3;

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    EXPECT_EQ(0u, mainQueueCsr->downloadAllocationsCalledCount);
    EXPECT_EQ(0u, offloadCsr->downloadAllocationsCalledCount);

    immCmdList->hostSynchronize(0, false);

    EXPECT_EQ(1u, mainQueueCsr->downloadAllocationsCalledCount);
    EXPECT_EQ(1u, offloadCsr->downloadAllocationsCalledCount);

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, events[0].get(), 0, nullptr, copyParams);

    immCmdList->hostSynchronize(0, false);

    EXPECT_EQ(2u, mainQueueCsr->downloadAllocationsCalledCount);
    EXPECT_EQ(2u, offloadCsr->downloadAllocationsCalledCount);
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonInOrderModeWaitWhenCallingSyncThenHandleCompletionOnCorrectCsr, IsAtLeastXeCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto offloadCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    *mainQueueCsr->getTagAddress() = 3;
    *offloadCsr->getTagAddress() = 3;

    auto mockAlloc = new MockGraphicsAllocation();

    auto internalAllocStorage = mainQueueCsr->getInternalAllocationStorage();
    internalAllocStorage->storeAllocationWithTaskCount(std::move(std::unique_ptr<MockGraphicsAllocation>(mockAlloc)), NEO::AllocationUsage::TEMPORARY_ALLOCATION, 123);

    EXPECT_NE(mainQueueCsr, offloadCsr);

    auto eventPool = createEvents<FamilyType>(1, false);

    auto inOrderExecInfo = immCmdList->inOrderExecInfo;
    uint64_t *hostAddress = nullptr;
    if (inOrderExecInfo->isHostStorageDuplicated()) {
        hostAddress = inOrderExecInfo->getBaseHostAddress(0);
    } else {
        hostAddress = static_cast<uint64_t *>(inOrderExecInfo->getDeviceCounterAllocation()->getUnderlyingBuffer());
    }
    *hostAddress = 0;

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    immCmdList->hostSynchronize(0, true);
    EXPECT_EQ(1u, mainQueueCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(0u, offloadCsr->waitForCompletionWithTimeoutTaskCountCalled.load());

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, events[0].get(), 0, nullptr, copyParams);

    immCmdList->hostSynchronize(0, true);
    EXPECT_EQ(2u, mainQueueCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(1u, offloadCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    *hostAddress = std::numeric_limits<uint64_t>::max();
}

HWTEST2_F(CopyOffloadInOrderTests, givenNonInOrderModeWaitWhenCallingSyncThenHandleCompletionAndTempAllocations, IsAtLeastXeCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    auto memoryManager = static_cast<MockMemoryManager *>(device->getNEODevice()->getMemoryManager());
    memoryManager->callBaseAllocInUse = true;

    auto memoryManagerTempAllocsList = &memoryManager->getTemporaryAllocationsList();

    auto mainQueueCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto offloadCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(true));

    *mainQueueCsr->getTagAddress() = 10;
    *offloadCsr->getTagAddress() = 10;

    auto mainInternalStorage = mainQueueCsr->getInternalAllocationStorage();

    auto offloadInternalStorage = offloadCsr->getInternalAllocationStorage();

    EXPECT_NE(mainQueueCsr, offloadCsr);

    auto inOrderExecInfo = immCmdList->inOrderExecInfo;
    uint64_t *hostAddress = nullptr;
    if (inOrderExecInfo->isHostStorageDuplicated()) {
        hostAddress = inOrderExecInfo->getBaseHostAddress(0);
    } else {
        hostAddress = static_cast<uint64_t *>(inOrderExecInfo->getDeviceCounterAllocation()->getUnderlyingBuffer());
    }
    *hostAddress = 0;

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);

    EXPECT_TRUE(mainInternalStorage->getTemporaryAllocations().peekIsEmpty());
    EXPECT_TRUE(offloadInternalStorage->getTemporaryAllocations().peekIsEmpty());

    mainInternalStorage->storeAllocationWithTaskCount(std::move(std::make_unique<MockGraphicsAllocation>()), NEO::AllocationUsage::TEMPORARY_ALLOCATION, 1);
    offloadInternalStorage->storeAllocationWithTaskCount(std::move(std::make_unique<MockGraphicsAllocation>()), NEO::AllocationUsage::TEMPORARY_ALLOCATION, 1);

    // only main is completed
    immCmdList->hostSynchronize(0, true);
    EXPECT_TRUE(memoryManagerTempAllocsList->peekIsEmpty());

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);
    EXPECT_FALSE(memoryManagerTempAllocsList->peekIsEmpty());

    mainInternalStorage->storeAllocationWithTaskCount(std::move(std::make_unique<MockGraphicsAllocation>()), NEO::AllocationUsage::TEMPORARY_ALLOCATION, 1);

    // both completed
    immCmdList->hostSynchronize(0, true);
    EXPECT_TRUE(memoryManagerTempAllocsList->peekIsEmpty());

    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, nullptr, 0, nullptr, copyParams);
    EXPECT_FALSE(memoryManagerTempAllocsList->peekIsEmpty());

    auto mockAlloc = new MockGraphicsAllocation();
    mainInternalStorage->storeAllocationWithTaskCount(std::move(std::unique_ptr<MockGraphicsAllocation>(mockAlloc)), NEO::AllocationUsage::TEMPORARY_ALLOCATION, 123);

    // only copy completed
    immCmdList->hostSynchronize(0, true);
    EXPECT_FALSE(memoryManagerTempAllocsList->peekIsEmpty());

    mockAlloc->updateTaskCount(1, mainQueueCsr->getOsContext().getContextId());
    immCmdList->hostSynchronize(0, true);

    EXPECT_TRUE(memoryManagerTempAllocsList->peekIsEmpty());

    // stored only in copy storage
    offloadInternalStorage->storeAllocationWithTaskCount(std::move(std::make_unique<MockGraphicsAllocation>()), NEO::AllocationUsage::TEMPORARY_ALLOCATION, 1);
    immCmdList->hostSynchronize(0, true);
    EXPECT_TRUE(memoryManagerTempAllocsList->peekIsEmpty());
    *hostAddress = std::numeric_limits<uint64_t>::max();
}

HWTEST2_F(CopyOffloadInOrderTests, givenInterruptEventWhenDispatchingTheProgramUserInterrupt, IsAtLeastXeHpcCore) {
    using MI_USER_INTERRUPT = typename FamilyType::MI_USER_INTERRUPT;

    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto eventPool = createEvents<FamilyType>(1, false);
    events[0]->enableInterruptMode();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();
    immCmdList->appendMemoryCopy(&copyData1, &copyData2, 1, events[0]->toHandle(), 0, nullptr, copyParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto itor = find<MI_USER_INTERRUPT *>(cmdList.begin(), cmdList.end());
    EXPECT_NE(cmdList.end(), itor);
}

using InOrderRegularCmdListTests = InOrderCmdListFixture;

HWTEST_F(InOrderRegularCmdListTests, givenInOrderFlagWhenCreatingCmdListThenEnableInOrderMode) {
    ze_command_list_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
    cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;

    ze_command_list_handle_t cmdList;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context, device, &cmdListDesc, &cmdList));

    EXPECT_TRUE(static_cast<CommandListCoreFamily<FamilyType::gfxCoreFamily> *>(cmdList)->isInOrderExecutionEnabled());

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListDestroy(cmdList));
}

HWTEST_F(InOrderRegularCmdListTests, givenCbEventWhenApiRequiredExternalFlagIsSetAndEventIsUnsetThenApiRequiredExternalFlagIsUnset) {
    auto eventPool = createEvents<FamilyType>(1, false);
    auto event = events[0].get();

    event->setApiRequiredGraphExternalEvent(true);
    EXPECT_TRUE(event->getApiRequiredGraphExternalEvent());

    event->unsetInOrderExecInfo();
    EXPECT_FALSE(event->getApiRequiredGraphExternalEvent());
}

HWTEST2_F(InOrderRegularCmdListTests, givenInOrderModeWhenDispatchingRegularCmdListThenProgramPipeControlsToHandleDependencies, IsAtLeastXeCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using WalkerType = typename FamilyType::DefaultWalkerType;
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);

    if (regularCmdList->isHeaplessModeEnabled()) {
        GTEST_SKIP();
    }

    auto cmdStream = regularCmdList->getCmdContainer().getCommandStream();

    size_t offset = cmdStream->getUsed();

    EXPECT_EQ(0u, regularCmdList->inOrderExecInfo->getCounterValue());
    regularCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(1u, regularCmdList->inOrderExecInfo->getCounterValue());
    const bool counterSignalPending = regularCmdList->isInOrderCounterSignalPending();

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto walkerItor = NEO::UnitTestHelper<FamilyType>::findWalkerTypeCmd(cmdList.begin(), cmdList.end());
        ASSERT_NE(cmdList.end(), walkerItor);

        auto walker = genCmdCast<WalkerType *>(*walkerItor);
        auto &postSync = walker->getPostSync();
        using PostSyncType = std::decay_t<decltype(postSync)>;
        if (regularCmdList->isWalkerPostSyncSkipEnabled) {
            EXPECT_EQ(PostSyncType::OPERATION::OPERATION_NO_WRITE, postSync.getOperation());
        } else {
            EXPECT_EQ(PostSyncType::OPERATION::OPERATION_WRITE_IMMEDIATE_DATA, postSync.getOperation());
            EXPECT_EQ(1u, postSync.getImmediateData());
            EXPECT_EQ(regularCmdList->inOrderExecInfo->getBaseDeviceAddress(), postSync.getDestinationAddress());
        }
        auto sdiItor = find<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(cmdList.end(), sdiItor);
    }

    offset = cmdStream->getUsed();

    regularCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(2u, regularCmdList->inOrderExecInfo->getCounterValue());

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));
        auto dependencyItor = cmdList.begin();
        if (counterSignalPending) {
            dependencyItor = find<typename FamilyType::StallingBarrierType *>(cmdList.begin(), cmdList.end());
        } else {
            dependencyItor = find<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
        }
        ASSERT_NE(cmdList.end(), dependencyItor);

        auto walkerItor = NEO::UnitTestHelper<FamilyType>::findWalkerTypeCmd(dependencyItor, cmdList.end());
        ASSERT_NE(cmdList.end(), walkerItor);

        auto walker = genCmdCast<WalkerType *>(*walkerItor);
        auto &postSync = walker->getPostSync();
        using PostSyncType = std::decay_t<decltype(postSync)>;
        if (regularCmdList->isWalkerPostSyncSkipEnabled) {
            EXPECT_EQ(PostSyncType::OPERATION::OPERATION_NO_WRITE, postSync.getOperation());
        } else {
            EXPECT_EQ(PostSyncType::OPERATION::OPERATION_WRITE_IMMEDIATE_DATA, postSync.getOperation());
            EXPECT_EQ(2u, postSync.getImmediateData());
            EXPECT_EQ(regularCmdList->inOrderExecInfo->getBaseDeviceAddress(), postSync.getDestinationAddress());
        }
        auto sdiItor = find<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(cmdList.end(), sdiItor);
    }

    regularCmdList->inOrderExecInfo->setAllocationOffset(123);
    auto hostAddr = static_cast<uint64_t *>(regularCmdList->inOrderExecInfo->getBaseHostAddress(0));
    *hostAddr = 0x1234;
    regularCmdList->latestOperationRequiredNonWalkerInOrderCmdsChaining = true;

    auto originalInOrderExecInfo = regularCmdList->inOrderExecInfo;

    regularCmdList->reset();
    EXPECT_NE(originalInOrderExecInfo.get(), regularCmdList->inOrderExecInfo.get());
    EXPECT_EQ(0u, regularCmdList->inOrderExecInfo->getCounterValue());
    EXPECT_EQ(0u, regularCmdList->inOrderExecInfo->getAllocationOffset());
    hostAddr = static_cast<uint64_t *>(regularCmdList->inOrderExecInfo->getBaseHostAddress(0));
    EXPECT_EQ(0u, *hostAddr);
    EXPECT_FALSE(regularCmdList->latestOperationRequiredNonWalkerInOrderCmdsChaining);
}

HWTEST2_F(InOrderRegularCmdListTests, givenAppendMemoryFillWhenHostSynchronizeThenStoreFillAllocationsInReusableContainer, IsAtLeastXeCore) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    EXPECT_EQ(immCmdList->patternAllocations.size(), 0u);
    EXPECT_TRUE(static_cast<Device *>(immCmdList->device)->allocationsForReuse->peekIsEmpty());

    constexpr size_t size = 128 * sizeof(uint32_t);
    auto data = allocDeviceMem(size);
    char pattern[65] = {};

    immCmdList->appendMemoryFill(data, &pattern, sizeof(pattern), size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(immCmdList->patternAllocations.size(), 1u);
    EXPECT_TRUE(static_cast<Device *>(immCmdList->device)->allocationsForReuse->peekIsEmpty());

    immCmdList->hostSynchronize(std::numeric_limits<uint64_t>::max());
    EXPECT_EQ(immCmdList->patternAllocations.size(), 0u);
    EXPECT_FALSE(static_cast<Device *>(immCmdList->device)->allocationsForReuse->peekIsEmpty());

    context->freeMem(data);
}

HWTEST2_F(InOrderRegularCmdListTests, givenAppendMemoryFillWhenResetThenStoreFillAllocationsInReusableContainer, IsAtLeastXeCore) {
    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    EXPECT_EQ(regularCmdList->patternAllocations.size(), 0u);
    EXPECT_TRUE(static_cast<Device *>(regularCmdList->device)->allocationsForReuse->peekIsEmpty());

    constexpr size_t size = 128 * sizeof(uint32_t);
    auto data = allocDeviceMem(size);
    char pattern[65] = {};

    regularCmdList->appendMemoryFill(data, &pattern, sizeof(pattern), size, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(regularCmdList->patternAllocations.size(), 1u);
    EXPECT_TRUE(static_cast<Device *>(regularCmdList->device)->allocationsForReuse->peekIsEmpty());

    regularCmdList->reset();
    EXPECT_EQ(regularCmdList->patternAllocations.size(), 0u);
    EXPECT_FALSE(static_cast<Device *>(regularCmdList->device)->allocationsForReuse->peekIsEmpty());

    context->freeMem(data);
}

HWTEST2_F(InOrderRegularCmdListTests, givenAppendQueryKernelTimestampsWhenHostSynchronizeThenStoreEventDataAllocationInReusableContainer, IsAtLeastXeCore) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableTimestampPoolAllocator.set(0);
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto eventPool = createEvents<FamilyType>(1, true);
    events[0]->makeCounterBasedImplicitlyDisabled(eventPool->getAllocation());
    ze_event_handle_t eventHandle = events[0]->toHandle();
    auto data = allocDeviceMem(sizeof(ze_kernel_timestamp_result_t));

    CmdListWaitEventParameters waitEventsParameters{};
    immCmdList->appendQueryKernelTimestamps(1, &eventHandle, data, nullptr, nullptr, 0, nullptr, waitEventsParameters);
    EXPECT_EQ(1u, immCmdList->queryKernelTimestampsDataAllocations.size());
    EXPECT_TRUE(static_cast<Device *>(immCmdList->device)->allocationsForReuse->peekIsEmpty());

    immCmdList->hostSynchronize(std::numeric_limits<uint64_t>::max());
    EXPECT_TRUE(immCmdList->queryKernelTimestampsDataAllocations.empty());
    EXPECT_FALSE(static_cast<Device *>(immCmdList->device)->allocationsForReuse->peekIsEmpty());

    context->freeMem(data);
}

HWTEST2_F(InOrderRegularCmdListTests, givenInOrderModeWhenDispatchingRegularCmdListThenUpdateCounterAllocation, IsAtLeastXeCore) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    auto eventPool = createEvents<FamilyType>(1, true);
    auto eventHandle = events[0]->toHandle();
    events[0]->makeCounterBasedInitiallyDisabled(eventPool->getAllocation());

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    auto regularCopyOnlyCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    regularCmdList->useAdditionalBlitProperties = false;
    regularCopyOnlyCmdList->useAdditionalBlitProperties = false;

    auto cmdStream = regularCmdList->getCmdContainer().getCommandStream();
    auto copyOnlyCmdStream = regularCopyOnlyCmdList->getCmdContainer().getCommandStream();

    size_t offset = cmdStream->getUsed();

    EXPECT_EQ(0u, regularCmdList->inOrderExecInfo->getCounterValue());
    EXPECT_NE(nullptr, regularCmdList->inOrderExecInfo.get());

    constexpr size_t size = 128 * sizeof(uint32_t);
    auto data = allocDeviceMem(size);

    ze_copy_region_t region = {0, 0, 0, 1, 1, 1};

    regularCmdList->appendMemoryCopyRegion(data, &region, 1, 1, data, &region, 1, 1, nullptr, 0, nullptr, copyParams);

    regularCmdList->appendMemoryFill(data, data, 1, size, nullptr, 0, nullptr, copyParams);
    CmdListSignalEventParameters signalEventParameters = {
        .relaxedOrderingDispatch = false,
    };
    regularCmdList->appendSignalEvent(eventHandle, signalEventParameters);
    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    regularCmdList->appendBarrier(nullptr, 1, &eventHandle, waitEventsParameters, signalEventParameters);

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto sdiCmds = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
        EXPECT_EQ(2u, sdiCmds.size());
    }

    offset = copyOnlyCmdStream->getUsed();
    regularCopyOnlyCmdList->appendMemoryFill(data, data, 1, size, nullptr, 0, nullptr, copyParams);

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(copyOnlyCmdStream->getCpuBase(), offset),
                                                          (copyOnlyCmdStream->getUsed() - offset)));

        auto sdiItor = find<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), sdiItor);
    }

    context->freeMem(data);
}

using InOrderRegularCopyOnlyCmdListTests = InOrderCmdListFixture;

HWTEST2_F(InOrderRegularCopyOnlyCmdListTests, givenInOrderModeWhenDispatchingRegularCmdListThenDontProgramBarriers, IsAtLeastXeCore) {
    using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);
    regularCmdList->useAdditionalBlitProperties = false;

    auto cmdStream = regularCmdList->getCmdContainer().getCommandStream();

    size_t offset = cmdStream->getUsed();

    auto alignedPtr = reinterpret_cast<void *>(0x100000);

    regularCmdList->appendMemoryCopy(alignedPtr, alignedPtr, MemoryConstants::cacheLineSize, nullptr, 0, nullptr, copyParams);

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto sdiItor = find<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), sdiItor);

        auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*sdiItor);

        ASSERT_NE(nullptr, sdiCmd);

        auto gpuAddress = regularCmdList->inOrderExecInfo->isHostStorageDuplicated() ? reinterpret_cast<uint64_t>(regularCmdList->inOrderExecInfo->getBaseHostAddress(0)) : regularCmdList->inOrderExecInfo->getBaseDeviceAddress();

        EXPECT_EQ(gpuAddress, sdiCmd->getAddress());
        EXPECT_EQ(regularCmdList->isQwordInOrderCounter(), sdiCmd->getStoreQword());
        EXPECT_EQ(1u, sdiCmd->getDataDword0());
        EXPECT_EQ(0u, sdiCmd->getDataDword1());
    }

    offset = cmdStream->getUsed();

    regularCmdList->appendMemoryCopy(alignedPtr, alignedPtr, MemoryConstants::cacheLineSize, nullptr, 0, nullptr, copyParams);

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto itor = cmdList.begin();

        const bool lriRequired = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(regularCmdList->isQwordInOrderCounter(), device->getNEODevice()->getDeviceInfo().semaphore64bCmdSupport);
        if (lriRequired) {
            std::advance(itor, 2); // 2x LRI before semaphore
        }
        EXPECT_NE(nullptr, genCmdCast<MI_SEMAPHORE_WAIT *>(*itor));

        itor++;
        auto copyCmd = genCmdCast<XY_COPY_BLT *>(*itor);

        EXPECT_NE(nullptr, copyCmd);

        auto sdiItor = find<MI_STORE_DATA_IMM *>(itor, cmdList.end());
        EXPECT_NE(cmdList.end(), sdiItor);

        auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*sdiItor);

        ASSERT_NE(nullptr, sdiCmd);

        auto gpuAddress = regularCmdList->inOrderExecInfo->isHostStorageDuplicated() ? reinterpret_cast<uint64_t>(regularCmdList->inOrderExecInfo->getBaseHostAddress(0)) : regularCmdList->inOrderExecInfo->getBaseDeviceAddress();

        EXPECT_EQ(gpuAddress, sdiCmd->getAddress());
        EXPECT_EQ(regularCmdList->isQwordInOrderCounter(), sdiCmd->getStoreQword());
        EXPECT_EQ(2u, sdiCmd->getDataDword0());
        EXPECT_EQ(0u, sdiCmd->getDataDword1());
    }
}

struct StandaloneInOrderTimestampAllocationTests : public InOrderCmdListFixture {
    void SetUp() override {
        InOrderCmdListFixture::SetUp();
    }
};

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenSignalScopeEventWhenSignalEventIsCalledThenProgramPipeControl) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    auto eventPool = createEvents<FamilyType>(2, true);

    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    events[0]->signalScope = ZE_EVENT_SCOPE_FLAG_HOST;
    events[1]->signalScope = false;

    auto cmdStream = cmdList->getCmdContainer().getCommandStream();
    size_t offset = cmdStream->getUsed();

    {
        CmdListSignalEventParameters signalEventParameters = {
            .relaxedOrderingDispatch = false,
        };
        cmdList->appendSignalEvent(events[1]->toHandle(), signalEventParameters);

        GenCmdList hwCmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(hwCmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto itor = find<PIPE_CONTROL *>(hwCmdList.begin(), hwCmdList.end());
        EXPECT_EQ(hwCmdList.end(), itor);
    }

    offset = cmdStream->getUsed();

    {
        CmdListSignalEventParameters signalEventParameters = {
            .relaxedOrderingDispatch = false,
        };
        cmdList->appendSignalEvent(events[0]->toHandle(), signalEventParameters);

        GenCmdList hwCmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(hwCmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        auto pipeControl = findInOrderCounterSignalPipeControl<FamilyType>(hwCmdList, cmdList->inOrderExecInfo->getBaseDeviceAddress());
        ASSERT_NE(nullptr, pipeControl);
        EXPECT_EQ(cmdList->getDcFlushRequired(events[0]->isSignalScope()), pipeControl->getDcFlushEnable());
    }
}

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenTimestampEventWhenAskingForAllocationOrGpuAddressThenReturnNodeAllocation) {
    auto eventPool = createEvents<FamilyType>(2, true);

    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_FALSE(events[0]->hasInOrderTimestampNode());
    EXPECT_FALSE(events[1]->hasInOrderTimestampNode());

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);

    EXPECT_TRUE(events[0]->hasInOrderTimestampNode());
    EXPECT_TRUE(events[1]->hasInOrderTimestampNode());

    EXPECT_NE(events[0]->inOrderExecHelper.getTimestampNode(0)->getBaseGraphicsAllocation(), events[0]->eventPoolAllocation);
    EXPECT_NE(nullptr, events[0]->inOrderExecHelper.getTimestampNode(0)->getBaseGraphicsAllocation());
    EXPECT_EQ(nullptr, events[0]->eventPoolAllocation);

    EXPECT_EQ(events[0]->inOrderExecHelper.getTimestampNode(0)->getBaseGraphicsAllocation()->getGraphicsAllocation(0), events[0]->getAllocation(device));
    EXPECT_EQ(events[0]->inOrderExecHelper.getTimestampNode(0)->getBaseGraphicsAllocation()->getGraphicsAllocation(0)->getGpuAddress(), events[0]->getGpuAddress(device));
    EXPECT_EQ(events[0]->getGpuAddress(device) + events[0]->getCompletionFieldOffset(), events[0]->getCompletionFieldGpuAddress(device));

    EXPECT_EQ(events[0]->getGpuAddress(device), events[0]->inOrderExecHelper.getTimestampNode(0)->getGpuAddress());
    EXPECT_EQ(events[1]->getGpuAddress(device), events[1]->inOrderExecHelper.getTimestampNode(0)->getGpuAddress());
    EXPECT_NE(events[0]->getGpuAddress(device), events[1]->getGpuAddress(device));
}

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenHostTimestampCounterBasedEventWhenAppendingKernelThenTimestampNodeIsAssigned) {
    ze_event_handle_t handle = nullptr;
    ze_event_counter_based_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    desc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_HOST_TIMESTAMP;

    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &desc, &handle));

    auto eventObj = Event::fromHandle(handle);
    EXPECT_TRUE(eventObj->isEventTimestampFlagSet());
    EXPECT_FALSE(eventObj->hasInOrderTimestampNode());

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, handle, 0, nullptr, launchParams);

    EXPECT_TRUE(eventObj->hasInOrderTimestampNode());

    zeEventDestroy(handle);
}

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenDebugFlagSetToZeroWhenAssigningTimestampNodeThenDoNotClear) {
    auto eventPool = createEvents<FamilyType>(2, true);

    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto tag0 = device->getInOrderTimestampAllocator()->getTag();
    auto tag1 = device->getInOrderTimestampAllocator()->getTag();

    auto tag0Data = const_cast<uint32_t *>(reinterpret_cast<const uint32_t *>(tag0->getContextEndAddress(0)));
    auto tag1Data = const_cast<uint32_t *>(reinterpret_cast<const uint32_t *>(tag1->getContextEndAddress(0)));

    *tag0Data = 123;
    *tag1Data = 456;

    tag1->returnTag();
    tag0->returnTag();

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    debugManager.flags.ClearStandaloneInOrderTimestampAllocation.set(0);
    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);

    EXPECT_EQ(static_cast<uint32_t>(Event::STATE_INITIAL), *tag1Data);
    EXPECT_EQ(static_cast<uint32_t>(Event::STATE_INITIAL), *tag0Data);
}

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenDebugFlagSetToZeroWhenAssigningAdditionalTimestampNodeThenDoNotClear) {
    DebugManagerStateRestore restorer;
    auto eventPool = createEvents<FamilyType>(2, true);

    auto cmdList = createCopyOnlyImmCmdList<FamilyType::gfxCoreFamily>();

    auto tag0 = device->getInOrderTimestampAllocator()->getTag();

    auto tag0Data = const_cast<uint32_t *>(reinterpret_cast<const uint32_t *>(tag0->getContextEndAddress(0)));

    *tag0Data = 123;

    tag0->returnTag();

    void *deviceAlloc = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto result = context->allocDeviceMem(device->toHandle(), &deviceDesc, 128, 128, &deviceAlloc);
    ASSERT_EQ(result, ZE_RESULT_SUCCESS);

    uint32_t hostCopyData = 0;
    size_t copySize = sizeof(hostCopyData);
    debugManager.flags.ClearStandaloneInOrderTimestampAllocation.set(0);
    auto ret = cmdList->appendMemoryCopy(deviceAlloc, &hostCopyData, copySize, events[0]->toHandle(), 0, nullptr, copyParams);
    EXPECT_EQ(ret, ZE_RESULT_SUCCESS);

    EXPECT_EQ(static_cast<uint32_t>(Event::STATE_INITIAL), *tag0Data);
    context->freeMem(deviceAlloc);
}
HWTEST2_F(StandaloneInOrderTimestampAllocationTests, givenNonWalkerCounterSignalingWhenPassedNonProfilingEventThenNotAssignAllocation, IsAtLeastXeCore) {

    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.EnableL3FlushAfterPostSync.set(0);

    auto eventPool = createEvents<FamilyType>(1, false);
    auto eventHandle = events[0]->toHandle();

    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_FALSE(events[0]->inOrderExecHelper.hasTimestampNodes());

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);

    bool isCompactEvent = cmdList->compactL3FlushEvent(cmdList->getDcFlushRequired(events[0]->isFlushRequiredForSignal()));

    if (cmdList->getDcFlushRequired(events[0]->isFlushRequiredForSignal())) {
        EXPECT_EQ(isCompactEvent, events[0]->getAllocation(device) == nullptr);
    } else {
        EXPECT_EQ(isCompactEvent, events[0]->getAllocation(device) != nullptr);
    }
    EXPECT_EQ(isCompactEvent, cmdList->isInOrderNonWalkerSignalingRequired(events[0].get()));
}

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenTempNodeWhenCallingSyncPointsThenReleaseNotUsedNodes) {
    auto eventPool = createEvents<FamilyType>(1, true);
    auto eventHandle = events[0]->toHandle();

    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto inOrderExecInfo = static_cast<WhiteboxInOrderExecInfo *>(cmdList->inOrderExecInfo.get());
    auto hostAddress = inOrderExecInfo->getBaseHostAddress(0);
    *hostAddress = 3;

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);

    EXPECT_EQ(1u, inOrderExecInfo->tempTimestampNodes.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->hostSynchronize(1, false));
    EXPECT_EQ(1u, inOrderExecInfo->tempTimestampNodes.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->hostSynchronize(1, true));
    EXPECT_EQ(0u, inOrderExecInfo->tempTimestampNodes.size());

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    EXPECT_EQ(1u, inOrderExecInfo->tempTimestampNodes.size());

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->hostSynchronize(1, false));
    EXPECT_EQ(1u, inOrderExecInfo->tempTimestampNodes.size());

    events[0].reset();
    EXPECT_EQ(0u, inOrderExecInfo->tempTimestampNodes.size());
}

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenTempNodeWhenCallingHostSynchronizeThenReleaseNotUsedNodesInSameCall) {
    auto eventPool = createEvents<FamilyType>(1, true);
    auto eventHandle = events[0]->toHandle();

    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto inOrderExecInfo = static_cast<WhiteboxInOrderExecInfo *>(cmdList->inOrderExecInfo.get());
    auto hostAddress = inOrderExecInfo->getBaseHostAddress(0);
    *hostAddress = 3;

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);

    EXPECT_EQ(1u, inOrderExecInfo->tempTimestampNodes.size());
    EXPECT_FALSE(inOrderExecInfo->isCounterAlreadyDone(inOrderExecInfo->getCounterValue(), inOrderExecInfo->getAllocationOffset()));

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->hostSynchronize(1, true));

    EXPECT_EQ(0u, inOrderExecInfo->tempTimestampNodes.size());
}

HWTEST_F(StandaloneInOrderTimestampAllocationTests, givenTimestampEventWhenDispatchingThenAssignNewNode) {
    auto eventPool = createEvents<FamilyType>(1, true);
    auto eventHandle = events[0]->toHandle();

    auto cmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_FALSE(events[0]->inOrderExecHelper.hasTimestampNodes());

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);

    EXPECT_TRUE(events[0]->inOrderExecHelper.hasTimestampNodes());

    // keep node0 ownership for testing
    auto node0 = events[0]->inOrderExecHelper.getTimestampNode(0);
    events[0]->resetInOrderTimestampNode(nullptr, 0);

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    EXPECT_TRUE(events[0]->inOrderExecHelper.hasTimestampNodes());
    EXPECT_NE(node0, events[0]->inOrderExecHelper.getTimestampNode(0));

    auto node1 = events[0]->inOrderExecHelper.getTimestampNode(0);

    // node1 moved to reusable list
    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    EXPECT_NE(nullptr, events[0]->inOrderExecHelper.getTimestampNode(0));
    EXPECT_NE(node1->getGpuAddress(), events[0]->inOrderExecHelper.getTimestampNode(0)->getGpuAddress());

    auto node2 = events[0]->inOrderExecHelper.getTimestampNode(0);

    *static_cast<Event::State *>(ptrOffset(events[0]->inOrderExecHelper.getTimestampNode(0)->getCpuBase(), events[0]->getContextEndOffset())) = Event::State::STATE_SIGNALED;
    auto hostAddress = cmdList->inOrderExecInfo->getBaseHostAddress(0);
    *hostAddress = 3;

    // return node1 to pool
    EXPECT_EQ(ZE_RESULT_SUCCESS, events[0]->hostSynchronize(1));

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);
    // node1 reused
    EXPECT_EQ(node1->getGpuAddress(), events[0]->inOrderExecHelper.getTimestampNode(0)->getGpuAddress());

    // reuse node2 - counter already waited
    *hostAddress = 2;

    cmdList->inOrderExecInfo->releaseNotUsedTempTimestampNodes(false);
    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);

    EXPECT_EQ(node2->getGpuAddress(), events[0]->inOrderExecHelper.getTimestampNode(0)->getGpuAddress());

    events[0]->unsetInOrderExecInfo();
    EXPECT_FALSE(events[0]->inOrderExecHelper.hasTimestampNodes());

    cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);

    *hostAddress = std::numeric_limits<uint64_t>::max();
}

using SynchronizedDispatchTests = InOrderCmdListFixture;

using MultiTileSynchronizedDispatchTests = MultiTileSynchronizedDispatchFixture;

HWTEST_F(MultiTileSynchronizedDispatchTests, givenSyncDispatchExtensionWhenCreatingRegularCmdListThenEnableSyncDispatchMode) {
    NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(-1);

    ze_base_desc_t unknownDesc = {ZE_STRUCTURE_TYPE_FORCE_UINT32};

    ze_synchronized_dispatch_exp_desc_t syncDispatchDesc = {};
    syncDispatchDesc.stype = ZE_STRUCTURE_TYPE_SYNCHRONIZED_DISPATCH_EXP_DESC;

    ze_command_list_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
    zex_command_list_handle_t hCmdList;

    // pNext == nullptr
    cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;
    auto result = zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // pNext == unknown type
    cmdListDesc.pNext = &unknownDesc;
    cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;

    result = zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // limited dispatch mode
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_DISABLED_EXP_FLAG;
    cmdListDesc.pNext = &syncDispatchDesc;
    cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;
    result = zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::limited, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // full dispatch mode
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_ENABLED_EXP_FLAG;
    cmdListDesc.pNext = &syncDispatchDesc;
    cmdListDesc.flags = ZE_COMMAND_LIST_FLAG_IN_ORDER;
    result = zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // No ZE_COMMAND_LIST_FLAG_IN_ORDER flag
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_DISABLED_EXP_FLAG;
    cmdListDesc.pNext = &syncDispatchDesc;
    cmdListDesc.flags = 0;
    result = zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    EXPECT_EQ(nullptr, hCmdList);

    // No ZE_COMMAND_LIST_FLAG_IN_ORDER flag
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_ENABLED_EXP_FLAG;
    cmdListDesc.pNext = &syncDispatchDesc;
    cmdListDesc.flags = 0;
    result = zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    EXPECT_EQ(nullptr, hCmdList);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenSyncDispatchExtensionWhenCreatingImmediateCmdListThenEnableSyncDispatchMode) {
    NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(-1);

    ze_base_desc_t unknownDesc = {ZE_STRUCTURE_TYPE_FORCE_UINT32};

    ze_synchronized_dispatch_exp_desc_t syncDispatchDesc = {};
    syncDispatchDesc.stype = ZE_STRUCTURE_TYPE_SYNCHRONIZED_DISPATCH_EXP_DESC;

    ze_command_queue_desc_t queueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    zex_command_list_handle_t hCmdList;

    // pNext == nullptr
    queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    auto result = zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // pNext == unknown type
    queueDesc.pNext = &unknownDesc;
    queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    result = zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // limited dispatch mode
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_DISABLED_EXP_FLAG;
    queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    queueDesc.pNext = &syncDispatchDesc;
    result = zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::limited, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // full dispatch mode
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_ENABLED_EXP_FLAG;
    queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    queueDesc.pNext = &syncDispatchDesc;
    result = zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, CommandList::fromHandle(hCmdList)->getSynchronizedDispatchMode());
    zeCommandListDestroy(hCmdList);

    // No ZE_SYNCHRONIZED_DISPATCH_ENABLED_EXP_FLAG flag
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_DISABLED_EXP_FLAG;
    queueDesc.flags = 0;
    queueDesc.pNext = &syncDispatchDesc;
    result = zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    EXPECT_EQ(nullptr, hCmdList);

    // No ZE_SYNCHRONIZED_DISPATCH_ENABLED_EXP_FLAG flag
    syncDispatchDesc.flags = ZE_SYNCHRONIZED_DISPATCH_ENABLED_EXP_FLAG;
    queueDesc.flags = 0;
    queueDesc.pNext = &syncDispatchDesc;
    result = zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &hCmdList);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    EXPECT_EQ(nullptr, hCmdList);
}

HWTEST_F(SynchronizedDispatchTests, givenSingleTileSyncDispatchQueueWhenCreatingThenDontAssignQueueId) {
    NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(1);

    auto regularCmdList0 = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    auto regularCmdList1 = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    auto immCmdList0 = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), regularCmdList0->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, regularCmdList0->synchronizedDispatchMode);

    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), regularCmdList1->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, regularCmdList1->synchronizedDispatchMode);

    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), immCmdList0->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, immCmdList0->synchronizedDispatchMode);

    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), immCmdList1->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, immCmdList1->synchronizedDispatchMode);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenDebugFlagSetWhenCreatingCmdListThenEnableSynchronizedDispatch) {
    NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(-1);

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    auto regularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, immCmdList->synchronizedDispatchMode);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, regularCmdList->synchronizedDispatchMode);

    NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(0);

    immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    regularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, immCmdList->synchronizedDispatchMode);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::disabled, regularCmdList->synchronizedDispatchMode);

    NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(1);

    immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    regularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);

    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, immCmdList->synchronizedDispatchMode);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, regularCmdList->synchronizedDispatchMode);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenMultiTileSyncDispatchQueueWhenCreatingThenAssignQueueId) {
    auto regularCmdList0 = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);
    auto regularCmdList1 = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);
    auto immCmdList0 = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    auto immCmdList1 = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto limitedRegularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);
    limitedRegularCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::limited;

    auto limitedImmCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    limitedImmCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::limited;

    EXPECT_EQ(0u, regularCmdList0->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, regularCmdList0->synchronizedDispatchMode);

    EXPECT_EQ(1u, regularCmdList1->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, regularCmdList1->synchronizedDispatchMode);

    EXPECT_EQ(2u, immCmdList0->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, immCmdList0->synchronizedDispatchMode);

    EXPECT_EQ(3u, immCmdList1->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, immCmdList1->synchronizedDispatchMode);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenMultiTileSyncDispatchQueueWhenCreatingThenDontAssignQueueIdForLimitedMode) {
    NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(0);

    auto mockDevice = static_cast<MockDeviceImp *>(device);

    constexpr uint32_t limitedQueueId = std::numeric_limits<uint32_t>::max();

    EXPECT_EQ(nullptr, mockDevice->syncDispatchTokenAllocation);

    auto limitedRegularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);
    limitedRegularCmdList->enableSynchronizedDispatch(NEO::SynchronizedDispatchMode::limited);

    EXPECT_NE(nullptr, mockDevice->syncDispatchTokenAllocation);

    auto limitedImmCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    limitedImmCmdList->enableSynchronizedDispatch(NEO::SynchronizedDispatchMode::limited);

    EXPECT_EQ(limitedQueueId, limitedRegularCmdList->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::limited, limitedRegularCmdList->synchronizedDispatchMode);

    EXPECT_EQ(limitedQueueId, limitedImmCmdList->syncDispatchQueueId);
    EXPECT_EQ(NEO::SynchronizedDispatchMode::limited, limitedImmCmdList->synchronizedDispatchMode);

    auto regularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->enableSynchronizedDispatch(NEO::SynchronizedDispatchMode::full);
    EXPECT_EQ(0u, regularCmdList->syncDispatchQueueId);

    regularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->enableSynchronizedDispatch(NEO::SynchronizedDispatchMode::full);
    EXPECT_EQ(1u, regularCmdList->syncDispatchQueueId);

    limitedImmCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    limitedImmCmdList->enableSynchronizedDispatch(NEO::SynchronizedDispatchMode::limited);

    EXPECT_EQ(limitedQueueId, limitedRegularCmdList->syncDispatchQueueId);

    regularCmdList = createMultiTileRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->enableSynchronizedDispatch(NEO::SynchronizedDispatchMode::full);
    EXPECT_EQ(2u, regularCmdList->syncDispatchQueueId);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenSyncDispatchEnabledWhenAllocatingQueueIdThenEnsureTokenAllocation) {
    auto mockDevice = static_cast<MockDeviceImp *>(device);

    EXPECT_EQ(nullptr, mockDevice->syncDispatchTokenAllocation);

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, immCmdList->synchronizedDispatchMode);

    auto syncAllocation = mockDevice->syncDispatchTokenAllocation;
    EXPECT_NE(nullptr, syncAllocation);

    EXPECT_EQ(syncAllocation->getAllocationType(), NEO::AllocationType::syncDispatchToken);

    immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    EXPECT_EQ(NEO::SynchronizedDispatchMode::full, immCmdList->synchronizedDispatchMode);

    EXPECT_EQ(mockDevice->syncDispatchTokenAllocation, syncAllocation);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenSyncDispatchWhenAppendingThenHandleResidency) {
    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(device->getNEODevice()->getDefaultEngine().commandStreamReceiver);
    ultCsr->storeMakeResidentAllocations = true;

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(1u, ultCsr->makeResidentAllocations[device->getSyncDispatchTokenAllocation()]);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(2u, ultCsr->makeResidentAllocations[device->getSyncDispatchTokenAllocation()]);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenDefaultCmdListWhenCooperativeDispatchEnableThenEnableSyncDispatchMode) {
    debugManager.flags.ForceSynchronizedDispatchMode.set(-1);
    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(immCmdList->synchronizedDispatchMode, NEO::SynchronizedDispatchMode::disabled);

    CmdListKernelLaunchParams cooperativeParams = {};
    cooperativeParams.isCooperative = true;

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, cooperativeParams);

    if (device->getL0GfxCoreHelper().implicitSynchronizedDispatchForCooperativeKernelsAllowed()) {
        EXPECT_EQ(immCmdList->synchronizedDispatchMode, NEO::SynchronizedDispatchMode::full);
    } else {
        EXPECT_EQ(immCmdList->synchronizedDispatchMode, NEO::SynchronizedDispatchMode::disabled);
    }

    immCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::limited;
    device->ensureSyncDispatchTokenAllocation();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, cooperativeParams);
    EXPECT_EQ(immCmdList->synchronizedDispatchMode, NEO::SynchronizedDispatchMode::limited);
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenOutOfOrderSynchronizedDispatchAfterHostSynchronizationWhenAppendingConsecutiveBarriersThenSynchronizationSectionsAreNotSkipped) {
    using BaseClass = WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>;
    class MyCmdList : public BaseClass {
      public:
        void appendSynchronizedDispatchInitializationSection() override {
            this->initCalled++;
            BaseClass::appendSynchronizedDispatchInitializationSection();
        }

        void appendSynchronizedDispatchCleanupSection() override {
            this->cleanupCalled++;
            BaseClass::appendSynchronizedDispatchCleanupSection();
        }

        uint32_t initCalled = 0;
        uint32_t cleanupCalled = 0;
    };

    for (auto mode : {NEO::SynchronizedDispatchMode::limited, NEO::SynchronizedDispatchMode::full}) {
        auto immCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, MyCmdList>(false, false);
        immCmdList->partitionCount = partitionCount;
        immCmdList->synchronizedDispatchMode = mode;
        ASSERT_FALSE(immCmdList->isInOrderExecutionEnabled());
        ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0));

        CmdListWaitEventParameters waitEventsParameters{};
        for (uint32_t barrier = 1; barrier <= 2; barrier++) {
            const auto taskCountBefore = immCmdList->cmdQImmediate->getTaskCount();
            CmdListSignalEventParameters signalEventParameters{
                .relaxedOrderingDispatch = false,
            };
            EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters));
            EXPECT_GT(immCmdList->cmdQImmediate->getTaskCount(), taskCountBefore);
            EXPECT_EQ(barrier, immCmdList->initCalled);
            EXPECT_EQ(barrier, immCmdList->cleanupCalled);
        }
    }
}

HWTEST2_F(MultiTileSynchronizedDispatchTests, givenLimitedSyncDispatchWhenAppendingThenProgramTokenCheck, IsAtMostXe3Core) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using COMPARE_OPERATION = typename MI_SEMAPHORE_WAIT::COMPARE_OPERATION;

    using BaseClass = WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>;
    class MyCmdList : public BaseClass {
      public:
        void appendSynchronizedDispatchInitializationSection() override {
            initCalled++;
            BaseClass::appendSynchronizedDispatchInitializationSection();
        }

        void appendSynchronizedDispatchCleanupSection() override {
            cleanupCalled++;
            BaseClass::appendSynchronizedDispatchCleanupSection();
        }

        uint32_t initCalled = 0;
        uint32_t cleanupCalled = 0;
    };

    void *alloc = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    auto result = context->allocDeviceMem(device->toHandle(), &deviceDesc, 16 * MemoryConstants::kiloByte, 4096u, &alloc);
    ASSERT_EQ(result, ZE_RESULT_SUCCESS);

    auto immCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, MyCmdList>(false);
    immCmdList->partitionCount = partitionCount;
    immCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::limited;

    auto eventPool = createEvents<FamilyType>(1, false);
    events[0]->makeCounterBasedInitiallyDisabled(eventPool->getAllocation());

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    size_t offset = cmdStream->getUsed();

    uint32_t expectedInitCalls = 1;
    uint32_t expectedCleanupCalls = 1;

    auto verifyTokenCheck = [&](uint32_t numDependencies) {
        GenCmdList cmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto semaphore = find<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
        EXPECT_NE(cmdList.end(), semaphore);
        if (::testing::Test::HasFailure()) {
            return false;
        }

        for (uint32_t i = 0; i < numDependencies; i++) {
            for (uint32_t j = 1; j < partitionCount; j++) {
                semaphore++;
                semaphore = find<MI_SEMAPHORE_WAIT *>(semaphore, cmdList.end());
                EXPECT_NE(cmdList.end(), semaphore);
            }
            semaphore++;
        }

        auto semaphoreCmd = genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphore);
        EXPECT_NE(nullptr, semaphoreCmd);
        if (::testing::Test::HasFailure()) {
            return false;
        }

        EXPECT_EQ(0u, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphoreCmd));
        EXPECT_EQ(device->getSyncDispatchTokenAllocation()->getGpuAddress() + sizeof(uint32_t), NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphoreCmd));
        EXPECT_EQ(COMPARE_OPERATION::COMPARE_OPERATION_SAD_EQUAL_SDD, semaphoreCmd->getCompareOperation());

        EXPECT_EQ(expectedInitCalls++, immCmdList->initCalled);
        EXPECT_EQ(expectedCleanupCalls++, immCmdList->cleanupCalled);

        return !::testing::Test::HasFailure();
    };

    // first run without dependency
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCheck(0));

    offset = cmdStream->getUsed();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCheck(1));

    CmdListKernelLaunchParams cooperativeParams = {};
    cooperativeParams.isCooperative = true;

    offset = cmdStream->getUsed();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, cooperativeParams);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    immCmdList->appendLaunchKernelIndirect(kernel->toHandle(), *static_cast<ze_group_count_t *>(alloc), nullptr, 0, nullptr, false);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    const ze_kernel_handle_t launchKernels = kernel->toHandle();
    immCmdList->appendLaunchMultipleKernelsIndirect(1, &launchKernels, reinterpret_cast<const uint32_t *>(alloc), &groupCount, nullptr, 0, nullptr, false);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    immCmdList->appendEventReset(events[0]->toHandle());
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    size_t rangeSizes = 1;
    const void **ranges = const_cast<const void **>(&alloc);
    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    immCmdList->appendMemoryRangesBarrier(1, &rangeSizes, ranges, nullptr, 0, nullptr, waitEventsParameters);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    CmdListMemoryCopyParams copyParams = {};

    immCmdList->appendMemoryCopy(alloc, alloc, 1, nullptr, 0, nullptr, copyParams);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    ze_copy_region_t region = {0, 0, 0, 1, 1, 1};
    immCmdList->appendMemoryCopyRegion(alloc, &region, 1, 1, alloc, &region, 1, 1, nullptr, 0, nullptr, copyParams);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    immCmdList->appendMemoryFill(alloc, alloc, 8, 8, nullptr, 0, nullptr, copyParams);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    CmdListWaitEventParameters waitEventsParametersForGlobalTs = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    immCmdList->appendWriteGlobalTimestamp(reinterpret_cast<uint64_t *>(alloc), nullptr, 0, nullptr, waitEventsParametersForGlobalTs);
    EXPECT_TRUE(verifyTokenCheck(1));

    offset = cmdStream->getUsed();
    auto handle = events[0]->toHandle();
    events[0]->unsetCmdQueue();
    CmdListWaitEventParameters waitEventsParametersForBarrier = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters{
        .relaxedOrderingDispatch = false,
    };
    immCmdList->appendBarrier(nullptr, 1, &handle, waitEventsParametersForBarrier, signalEventParameters);
    EXPECT_TRUE(verifyTokenCheck(2));

    context->freeMem(alloc);
}

HWTEST2_F(MultiTileSynchronizedDispatchTests, givenFullSyncDispatchWhenAppendingThenProgramTokenAcquire, IsAtLeastXeHpcCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_SET_PREDICATE = typename FamilyType::MI_SET_PREDICATE;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::full;
    immCmdList->syncDispatchQueueId = 0x1234;

    const uint32_t queueId = immCmdList->syncDispatchQueueId + 1;
    const uint64_t queueIdToken = static_cast<uint64_t>(queueId) << 32;
    const uint64_t tokenInitialValue = queueIdToken + partitionCount;

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    size_t offset = cmdStream->getUsed();

    uint64_t syncAllocGpuVa = device->getSyncDispatchTokenAllocation()->getGpuAddress();

    auto verifyTokenAcquisition = [&](bool hasDependencySemaphore) {
        GenCmdList cmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto itor = cmdList.begin();

        UnitTestHelper<FamilyType>::skipStatePrefetch(itor);

        if (hasDependencySemaphore) {
            auto nPartition = std::min(immCmdList->inOrderExecInfo->getNumDevicePartitionsToWait(), partitionCount);
            for (uint32_t i = 0; i < nPartition; i++) {
                itor = find<MI_SEMAPHORE_WAIT *>(itor, cmdList.end());
                EXPECT_NE(cmdList.end(), itor);
                itor++;
            }
        }

        // Primary-secondaty path selection
        void *primaryTileSectionSkipVa = *itor;

        // Primary Tile section
        auto miPredicate = reinterpret_cast<MI_SET_PREDICATE *>(
            ptrOffset(primaryTileSectionSkipVa, NEO::EncodeBatchBufferStartOrEnd<FamilyType>::getCmdSizeConditionalDataMemBatchBufferStart(false)));
        void *loopBackToAcquireVa = miPredicate;

        if (!RelaxedOrderingCommandsHelper::verifyMiPredicate<FamilyType>(miPredicate, MiPredicateType::disable)) {
            return false;
        }

        auto itAtomic = find<MI_ATOMIC *>(itor, cmdList.end());

        auto miAtomic = reinterpret_cast<MI_ATOMIC *>(*itAtomic);
        EXPECT_EQ(MI_ATOMIC::DWORD_LENGTH::DWORD_LENGTH_INLINE_DATA_1, miAtomic->getDwordLength());
        EXPECT_EQ(1u, miAtomic->getInlineData());

        EXPECT_EQ(0u, miAtomic->getOperand1DataDword0());
        EXPECT_EQ(0u, miAtomic->getOperand1DataDword1());

        EXPECT_EQ(getLowPart(tokenInitialValue), miAtomic->getOperand2DataDword0());
        EXPECT_EQ(getHighPart(tokenInitialValue), miAtomic->getOperand2DataDword1());

        EXPECT_EQ(MI_ATOMIC::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_CMPWR8B, miAtomic->getAtomicOpcode());
        EXPECT_EQ(MI_ATOMIC::DATA_SIZE::DATA_SIZE_QWORD, miAtomic->getDataSize());

        EXPECT_EQ(syncAllocGpuVa, miAtomic->getMemoryAddress());

        if (::testing::Test::HasFailure()) {
            return false;
        }

        void *jumpToEndSectionFromPrimaryTile = ++miAtomic;

        auto semaphore = reinterpret_cast<MI_SEMAPHORE_WAIT *>(
            ptrOffset(jumpToEndSectionFromPrimaryTile, NEO::EncodeBatchBufferStartOrEnd<FamilyType>::getCmdSizeConditionalDataMemBatchBufferStart(false)));

        EXPECT_EQ(0u, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore));
        EXPECT_EQ(syncAllocGpuVa + sizeof(uint32_t), NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphore));
        EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION::COMPARE_OPERATION_SAD_EQUAL_SDD, semaphore->getCompareOperation());

        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto bbStart = reinterpret_cast<MI_BATCH_BUFFER_START *>(++semaphore);
        EXPECT_EQ(castToUint64(loopBackToAcquireVa), bbStart->getBatchBufferStartAddress());

        if (::testing::Test::HasFailure()) {
            return false;
        }

        uint64_t workPartitionGpuVa = device->getNEODevice()->getDefaultEngine().commandStreamReceiver->getWorkPartitionAllocation()->getGpuAddress();

        // Secondary Tile section
        miPredicate = reinterpret_cast<MI_SET_PREDICATE *>(++bbStart);
        if (!RelaxedOrderingCommandsHelper::verifyMiPredicate<FamilyType>(miPredicate, MiPredicateType::disable)) {
            return false;
        }

        // Primary Tile section skip - patching
        if (!RelaxedOrderingCommandsHelper::verifyConditionalDataMemBbStart<FamilyType>(primaryTileSectionSkipVa, castToUint64(miPredicate), workPartitionGpuVa, 0, NEO::CompareOperation::notEqual, false, false, false)) {
            return false;
        }

        semaphore = reinterpret_cast<MI_SEMAPHORE_WAIT *>(++miPredicate);
        EXPECT_EQ(queueId, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore));
        EXPECT_EQ(syncAllocGpuVa + sizeof(uint32_t), NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphore));
        EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION::COMPARE_OPERATION_SAD_EQUAL_SDD, semaphore->getCompareOperation());

        // End section
        miPredicate = reinterpret_cast<MI_SET_PREDICATE *>(++semaphore);
        if (!RelaxedOrderingCommandsHelper::verifyMiPredicate<FamilyType>(miPredicate, MiPredicateType::disable)) {
            return false;
        }

        // Jump to end from Primary Tile section - patching
        if (!RelaxedOrderingCommandsHelper::verifyConditionalDataMemBbStart<FamilyType>(jumpToEndSectionFromPrimaryTile, castToUint64(miPredicate), syncAllocGpuVa + sizeof(uint32_t), queueId, NEO::CompareOperation::equal, false, false, false)) {
            return false;
        }

        return true;
    };

    // first run without dependency
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenAcquisition(false));

    offset = cmdStream->getUsed();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenAcquisition(true));
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenFullSyncDispatchWhenAppendingThenProgramTokenCleanup) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::full;
    immCmdList->syncDispatchQueueId = 0x1234;

    const uint32_t queueId = immCmdList->syncDispatchQueueId + 1;
    const uint64_t queueIdToken = static_cast<uint64_t>(queueId) << 32;

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    size_t offset = cmdStream->getUsed();

    uint64_t syncAllocGpuVa = device->getSyncDispatchTokenAllocation()->getGpuAddress();

    auto verifyTokenCleanup = [&]() {
        GenCmdList cmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto itor = NEO::UnitTestHelper<FamilyType>::findWalkerTypeCmd(cmdList.begin(), cmdList.end());

        EXPECT_NE(cmdList.end(), itor);
        if (::testing::Test::HasFailure()) {
            return false;
        }

        MI_ATOMIC *miAtomic = nullptr;
        bool atomicFound = false;

        while (itor != cmdList.end()) {
            itor = find<MI_ATOMIC *>(itor, cmdList.end());
            EXPECT_NE(cmdList.end(), itor);
            if (::testing::Test::HasFailure()) {
                return false;
            }

            miAtomic = genCmdCast<MI_ATOMIC *>(*itor);

            if (syncAllocGpuVa == miAtomic->getMemoryAddress()) {
                atomicFound = true;
                break;
            }
            itor++;
        }

        EXPECT_TRUE(atomicFound);
        if (::testing::Test::HasFailure()) {
            return false;
        }

        EXPECT_EQ(MI_ATOMIC::DWORD_LENGTH::DWORD_LENGTH_INLINE_DATA_0, miAtomic->getDwordLength());
        EXPECT_EQ(0u, miAtomic->getInlineData());

        EXPECT_EQ(0u, miAtomic->getOperand1DataDword0());
        EXPECT_EQ(0u, miAtomic->getOperand1DataDword1());
        EXPECT_EQ(0u, miAtomic->getOperand2DataDword0());
        EXPECT_EQ(0u, miAtomic->getOperand2DataDword1());

        EXPECT_EQ(MI_ATOMIC::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_DEC8B, miAtomic->getAtomicOpcode());
        EXPECT_EQ(MI_ATOMIC::DATA_SIZE::DATA_SIZE_QWORD, miAtomic->getDataSize());

        if (::testing::Test::HasFailure()) {
            return false;
        }

        miAtomic++;

        EXPECT_EQ(MI_ATOMIC::DWORD_LENGTH::DWORD_LENGTH_INLINE_DATA_1, miAtomic->getDwordLength());
        EXPECT_EQ(1u, miAtomic->getInlineData());

        EXPECT_EQ(getLowPart(queueIdToken), miAtomic->getOperand1DataDword0());
        EXPECT_EQ(getHighPart(queueIdToken), miAtomic->getOperand1DataDword1());
        EXPECT_EQ(0u, miAtomic->getOperand2DataDword0());
        EXPECT_EQ(0u, miAtomic->getOperand2DataDword1());

        EXPECT_EQ(MI_ATOMIC::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_CMPWR8B, miAtomic->getAtomicOpcode());
        EXPECT_EQ(MI_ATOMIC::DATA_SIZE::DATA_SIZE_QWORD, miAtomic->getDataSize());

        EXPECT_EQ(syncAllocGpuVa, miAtomic->getMemoryAddress());

        return !::testing::Test::HasFailure();
    };

    // first run without dependency
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCleanup());

    offset = cmdStream->getUsed();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCleanup());
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenFullSyncDispatchAndOutOfOrderWhenAppendingThenProgramSemaphoreInCleanup) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::full;
    immCmdList->syncDispatchQueueId = 0x1234;
    immCmdList->inOrderExecInfo.reset();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    size_t offset = cmdStream->getUsed();

    uint64_t syncAllocGpuVa = device->getSyncDispatchTokenAllocation()->getGpuAddress();

    auto verifyTokenCleanup = [&]() {
        GenCmdList cmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto itor = NEO::UnitTestHelper<FamilyType>::findWalkerTypeCmd(cmdList.begin(), cmdList.end());

        EXPECT_NE(cmdList.end(), itor);
        if (::testing::Test::HasFailure()) {
            return false;
        }

        MI_ATOMIC *miAtomic = nullptr;
        bool atomicFound = false;

        while (itor != cmdList.end()) {
            itor = find<MI_ATOMIC *>(itor, cmdList.end());
            EXPECT_NE(cmdList.end(), itor);
            if (::testing::Test::HasFailure()) {
                return false;
            }

            miAtomic = genCmdCast<MI_ATOMIC *>(*itor);

            if (syncAllocGpuVa == miAtomic->getMemoryAddress()) {
                atomicFound = true;
                break;
            }
            itor++;
        }

        EXPECT_TRUE(atomicFound);
        if (::testing::Test::HasFailure()) {
            return false;
        }

        EXPECT_EQ(MI_ATOMIC::DWORD_LENGTH::DWORD_LENGTH_INLINE_DATA_0, miAtomic->getDwordLength());
        EXPECT_EQ(0u, miAtomic->getInlineData());

        EXPECT_EQ(0u, miAtomic->getOperand1DataDword0());
        EXPECT_EQ(0u, miAtomic->getOperand1DataDword1());
        EXPECT_EQ(0u, miAtomic->getOperand2DataDword0());
        EXPECT_EQ(0u, miAtomic->getOperand2DataDword1());

        EXPECT_EQ(MI_ATOMIC::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_DEC8B, miAtomic->getAtomicOpcode());
        EXPECT_EQ(MI_ATOMIC::DATA_SIZE::DATA_SIZE_QWORD, miAtomic->getDataSize());

        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto semaphore = reinterpret_cast<MI_SEMAPHORE_WAIT *>(++miAtomic);
        EXPECT_EQ(0u, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphore));
        EXPECT_EQ(syncAllocGpuVa, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphore));
        EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION::COMPARE_OPERATION_SAD_EQUAL_SDD, semaphore->getCompareOperation());

        return !::testing::Test::HasFailure();
    };

    // first run without dependency
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCleanup());

    offset = cmdStream->getUsed();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCleanup());
}

HWTEST_F(MultiTileSynchronizedDispatchTests, givenLimitedSyncDispatchWhenAppendingThenDontProgramTokenCleanup) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->synchronizedDispatchMode = NEO::SynchronizedDispatchMode::limited;

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    size_t offset = cmdStream->getUsed();

    uint64_t syncAllocGpuVa = device->getSyncDispatchTokenAllocation()->getGpuAddress();

    auto verifyTokenCleanup = [&]() {
        GenCmdList cmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto itor = NEO::UnitTestHelper<FamilyType>::findWalkerTypeCmd(cmdList.begin(), cmdList.end());

        EXPECT_NE(cmdList.end(), itor);
        if (::testing::Test::HasFailure()) {
            return false;
        }

        auto atomics = findAll<MI_ATOMIC *>(itor, cmdList.end());
        for (auto &atomic : atomics) {
            auto miAtomic = genCmdCast<MI_ATOMIC *>(*atomic);
            EXPECT_NE(nullptr, miAtomic);
            EXPECT_NE(syncAllocGpuVa, miAtomic->getMemoryAddress());
        }

        return !::testing::Test::HasFailure();
    };

    // first run without dependency
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCleanup());

    offset = cmdStream->getUsed();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_TRUE(verifyTokenCleanup());
}

using MultiTileInOrderCmdListTests = MultiTileInOrderCmdListFixture;

HWTEST2_F(MultiTileInOrderCmdListTests, givenAggregatedEventWhenCallingAppendThenClearAllTsPackets, IsAtLeastXeHpcCore) {
    using TagSizeT = typename FamilyType::TimestampPacketType;

    uint64_t counterValue = 4;
    uint64_t incValue = 2;

    auto devAddress = reinterpret_cast<uint64_t *>(allocDeviceMem(sizeof(uint64_t)));
    auto eventObj = createAggregatedEvent(counterValue, incValue, devAddress);
    eventObj->isTimestampEvent = true;
    eventObj->setSinglePacketSize(NEO::TimestampPackets<TagSizeT, 1>::getSinglePacketSize());

    auto handle = eventObj->toHandle();

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto tag = device->getInOrderTimestampAllocator()->getTag();
    auto node = static_cast<NEO::TimestampPackets<TagSizeT, 1> *>(tag->getCpuBase());

    constexpr TagSizeT packet00[4] = {12, 13, 14, 15};
    constexpr TagSizeT packet01[4] = {16, 17, 18, 19};

    node->assignDataToAllTimestamps(0, packet00);
    node->assignDataToAllTimestamps(1, packet01);

    tag->returnTag();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, handle, 0, nullptr, launchParams);
    ASSERT_EQ(1u, eventObj->inOrderExecHelper.getTimestampNodesCount());

    auto node2 = static_cast<NEO::TimestampPackets<TagSizeT, 1> *>(eventObj->inOrderExecHelper.getTimestampNode(0)->getCpuBase());

    EXPECT_EQ(node, node2);

    auto expectedValue = static_cast<uint64_t>(Event::STATE_INITIAL);
    EXPECT_EQ(expectedValue, node2->getContextStartValue(0));
    EXPECT_EQ(expectedValue, node2->getGlobalStartValue(0));
    EXPECT_EQ(expectedValue, node2->getContextEndValue(0));
    EXPECT_EQ(expectedValue, node2->getGlobalEndValue(0));
    EXPECT_EQ(expectedValue, node2->getContextStartValue(1));
    EXPECT_EQ(expectedValue, node2->getGlobalStartValue(1));
    EXPECT_EQ(expectedValue, node2->getContextEndValue(1));
    EXPECT_EQ(expectedValue, node2->getGlobalEndValue(1));

    context->freeMem(devAddress);
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenAggregatedEventWithMultiplePacketsPerNodeWhenQueryKernelTimestampThenPacketsUsedCountIsNotCollapsed, IsAtLeastXeHpcCore) {
    using TagSizeT = typename FamilyType::TimestampPacketType;

    constexpr uint64_t counterValue = 100;
    constexpr uint64_t incValue = 2;

    auto devAddress = reinterpret_cast<uint64_t *>(allocDeviceMem(sizeof(uint64_t)));
    auto eventObj = createAggregatedEvent(counterValue, incValue, devAddress);
    eventObj->isTimestampEvent = true;
    eventObj->setSinglePacketSize(NEO::TimestampPackets<TagSizeT, 1>::getSinglePacketSize());

    auto handle = eventObj->toHandle();

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, handle, 0, nullptr, launchParams);
    ASSERT_EQ(1u, eventObj->inOrderExecHelper.getTimestampNodesCount());

    eventObj->setPacketsInUse(partitionCount);

    auto nodeBase = eventObj->inOrderExecHelper.getTimestampNode(0)->getCpuBase();
    auto packet0 = static_cast<NEO::TimestampPackets<TagSizeT, 1> *>(nodeBase);
    auto packet1 = static_cast<NEO::TimestampPackets<TagSizeT, 1> *>(ptrOffset(nodeBase, eventObj->getSinglePacketSize()));

    const TagSizeT packet0Data[4] = {5, 6, 7, 8};
    const TagSizeT packet1Data[4] = {1, 2, 30, 40};
    packet0->assignDataToAllTimestamps(0, packet0Data);
    packet1->assignDataToAllTimestamps(0, packet1Data);

    ze_kernel_timestamp_result_t result = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, eventObj->queryKernelTimestamp(&result));

    EXPECT_EQ(2u, result.global.kernelStart);
    EXPECT_EQ(40u, result.global.kernelEnd);

    EXPECT_EQ(partitionCount, eventObj->getPacketsInUse());

    context->freeMem(devAddress);
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenStandaloneEventWhenCallingAppendThenSuccess, IsAtLeastXeCore) {
    uint64_t counterValue = 2;
    auto hostAddress = reinterpret_cast<uint64_t *>(allocHostMem(sizeof(uint64_t)));

    *hostAddress = counterValue;
    uint64_t *gpuAddress = ptrOffset(&counterValue, 64);

    ze_event_handle_t eHandle1 = nullptr;
    ze_event_handle_t eHandle2 = nullptr;
    ze_event_handle_t eHandle3 = nullptr;

    auto createCbEvent = [&](ze_event_handle_t &outHandle) {
        ze_event_counter_based_external_sync_allocation_desc_t externalSync = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_SYNC_ALLOCATION_DESC};
        externalSync.deviceAddress = gpuAddress;
        externalSync.hostAddress = hostAddress;
        externalSync.completionValue = counterValue + 1;

        ze_event_counter_based_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
        desc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE;
        desc.pNext = &externalSync;

        return zeEventCounterBasedCreate(context, device, &desc, &outHandle);
    };

    EXPECT_EQ(ZE_RESULT_SUCCESS, createCbEvent(eHandle1));
    EXPECT_EQ(ZE_RESULT_SUCCESS, createCbEvent(eHandle2));
    EXPECT_EQ(ZE_RESULT_SUCCESS, createCbEvent(eHandle3));

    constexpr size_t size = 128 * sizeof(uint32_t);
    auto data = allocHostMem(size);

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    immCmdList->appendMemoryFill(data, data, 1, size, eHandle1, 0, nullptr, copyParams);
    immCmdList->appendMemoryFill(data, data, 1, size, nullptr, 1, &eHandle2, copyParams);
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eHandle3, 0, nullptr, launchParams);

    context->freeMem(data);
    zeEventDestroy(eHandle1);
    zeEventDestroy(eHandle2);
    zeEventDestroy(eHandle3);
    context->freeMem(hostAddress);
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenStandaloneEventAndKernelSplitWhenCallingAppendThenSuccess, IsAtLeastXeCore) {
    uint64_t counterValue = 2;
    auto hostAddress = reinterpret_cast<uint64_t *>(allocHostMem(sizeof(uint64_t)));

    *hostAddress = counterValue;
    uint64_t *gpuAddress = ptrOffset(&counterValue, 64);

    ze_event_handle_t eHandle1 = nullptr;
    ze_event_handle_t eHandle2 = nullptr;

    auto createCbEvent = [&](ze_event_handle_t &outHandle) {
        ze_event_counter_based_external_sync_allocation_desc_t externalSync = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_SYNC_ALLOCATION_DESC};
        externalSync.deviceAddress = gpuAddress;
        externalSync.hostAddress = hostAddress;
        externalSync.completionValue = counterValue + 1;

        ze_event_counter_based_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
        desc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE;
        desc.pNext = &externalSync;

        return zeEventCounterBasedCreate(context, device, &desc, &outHandle);
    };

    EXPECT_EQ(ZE_RESULT_SUCCESS, createCbEvent(eHandle1));
    EXPECT_EQ(ZE_RESULT_SUCCESS, createCbEvent(eHandle2));

    const size_t ptrBaseSize = 128;
    const size_t offset = 1;
    auto alignedPtr = alignedMalloc(ptrBaseSize, MemoryConstants::cacheLineSize);
    auto unalignedPtr = ptrOffset(alignedPtr, offset);

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    immCmdList->appendMemoryCopy(unalignedPtr, unalignedPtr, ptrBaseSize - offset, eHandle1, 0, nullptr, copyParams);
    immCmdList->appendMemoryCopy(unalignedPtr, unalignedPtr, ptrBaseSize - offset, nullptr, 1, &eHandle2, copyParams);

    alignedFree(alignedPtr);
    zeEventDestroy(eHandle1);
    zeEventDestroy(eHandle2);
    context->freeMem(hostAddress);
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenImplicitScalingEnabledWhenAskingForExtensionsThenReturnSyncDispatchExtension, IsAtLeastXeCore) {
    uint32_t count = 0;
    ze_result_t res = driverHandle->getExtensionProperties(&count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    std::vector<ze_driver_extension_properties_t> extensionProperties(count);

    res = driverHandle->getExtensionProperties(&count, extensionProperties.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto it = std::find_if(extensionProperties.begin(), extensionProperties.end(), [](const auto &param) {
        return (strcmp(param.name, ZE_SYNCHRONIZED_DISPATCH_EXP_NAME) == 0);
    });

    if (device->getL0GfxCoreHelper().synchronizedDispatchSupported()) {
        EXPECT_NE(extensionProperties.end(), it);
    } else {
        EXPECT_EQ(extensionProperties.end(), it);
    }
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenStandaloneEventAndCopyOnlyCmdListWhenCallingAppendThenSuccess, IsAtLeastXeCore) {
    uint64_t counterValue = 2;
    auto hostAddress = reinterpret_cast<uint64_t *>(allocHostMem(sizeof(uint64_t)));

    *hostAddress = counterValue;
    uint64_t *gpuAddress = ptrOffset(&counterValue, 64);

    ze_event_handle_t eHandle1 = nullptr;
    ze_event_handle_t eHandle2 = nullptr;

    auto createCbEvent = [&](ze_event_handle_t &outHandle) {
        ze_event_counter_based_external_sync_allocation_desc_t externalSync = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_SYNC_ALLOCATION_DESC};
        externalSync.deviceAddress = gpuAddress;
        externalSync.hostAddress = hostAddress;
        externalSync.completionValue = counterValue + 1;

        ze_event_counter_based_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
        desc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE;
        desc.pNext = &externalSync;

        return zeEventCounterBasedCreate(context, device, &desc, &outHandle);
    };

    EXPECT_EQ(ZE_RESULT_SUCCESS, createCbEvent(eHandle1));
    EXPECT_EQ(ZE_RESULT_SUCCESS, createCbEvent(eHandle2));

    constexpr size_t size = 128 * sizeof(uint32_t);
    auto data = allocHostMem(size);

    auto immCmdList = createCopyOnlyImmCmdList<FamilyType::gfxCoreFamily>();

    immCmdList->appendMemoryFill(data, data, 1, size, eHandle1, 0, nullptr, copyParams);
    immCmdList->appendMemoryFill(data, data, 1, size, nullptr, 1, &eHandle2, copyParams);

    context->freeMem(data);
    zeEventDestroy(eHandle1);
    zeEventDestroy(eHandle2);
    context->freeMem(hostAddress);
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenAggregatedEventWhenCallingAppendSignalInOrderDependencyCounterThenProgramAtomicOperation, IsAtLeastXeHpcCore) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using ATOMIC_OPCODE = typename FamilyType::MI_ATOMIC::ATOMIC_OPCODE;
    using DATA_SIZE = typename FamilyType::MI_ATOMIC::DATA_SIZE;

    const uint64_t incValue = (static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) + 1234) * partitionCount;
    const uint64_t counterValue = device->getL0GfxCoreHelper().getCounterBasedEventMaxValue();
    const uint64_t programmedIncValue = incValue / partitionCount;

    auto devAddress = reinterpret_cast<uint64_t *>(allocDeviceMem(sizeof(uint64_t)));

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventObj = createAggregatedEvent(counterValue, incValue, devAddress);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    immCmdList->inOrderAtomicSignalingEnabled = false;
    immCmdList->appendSignalInOrderDependencyCounter(eventObj.get(), false, false, false, false);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, cmdStream->getCpuBase(), cmdStream->getUsed()));

    auto it = find<MI_ATOMIC *>(cmdList.begin(), cmdList.end());
    ASSERT_NE(cmdList.end(), it);

    auto miAtomic = genCmdCast<MI_ATOMIC *>(*it);
    EXPECT_EQ(ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B, miAtomic->getAtomicOpcode());
    EXPECT_EQ(DATA_SIZE::DATA_SIZE_QWORD, miAtomic->getDataSize());
    EXPECT_EQ(getLowPart(programmedIncValue), miAtomic->getOperand1DataDword0());
    EXPECT_EQ(getHighPart(programmedIncValue), miAtomic->getOperand1DataDword1());

    EXPECT_EQ(castToUint64(devAddress), miAtomic->getMemoryAddress());

    context->freeMem(devAddress);
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenAggregatedEventAndCopyOnlyCmdListWhenCallingAppendMemoryCopyWithDisabledInOrderSignalingThenSignalAtomicStorage, IsAtLeastXeHpcCore) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using ATOMIC_OPCODE = typename FamilyType::MI_ATOMIC::ATOMIC_OPCODE;
    using DATA_SIZE = typename FamilyType::MI_ATOMIC::DATA_SIZE;

    const uint64_t incValue = (static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) + 1234) * partitionCount;
    const uint64_t counterValue = device->getL0GfxCoreHelper().getCounterBasedEventMaxValue();

    auto devAddress = reinterpret_cast<uint64_t *>(allocDeviceMem(sizeof(uint64_t)));

    auto immCmdList = createCopyOnlyImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventObj = createAggregatedEvent(counterValue, incValue, devAddress);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto offset = cmdStream->getUsed();
    uint32_t copyData = 0;
    copyParams.forceDisableCopyOnlyInOrderSignaling = true;

    {
        immCmdList->appendMemoryCopy(&copyData, &copyData, 1, eventObj->toHandle(), 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));

        auto it = find<MI_ATOMIC *>(cmdList.begin(), cmdList.end());

        if (immCmdList->useAdditionalBlitProperties) {
            EXPECT_EQ(cmdList.end(), it);
        } else {
            ASSERT_NE(cmdList.end(), it);

            auto miAtomic = genCmdCast<MI_ATOMIC *>(*it);
            EXPECT_EQ(ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B, miAtomic->getAtomicOpcode());
            EXPECT_EQ(DATA_SIZE::DATA_SIZE_QWORD, miAtomic->getDataSize());
            EXPECT_EQ(getLowPart(incValue), miAtomic->getOperand1DataDword0());
            EXPECT_EQ(getHighPart(incValue), miAtomic->getOperand1DataDword1());

            EXPECT_EQ(castToUint64(devAddress), miAtomic->getMemoryAddress());
        }
    }

    offset = cmdStream->getUsed();

    {
        ze_copy_region_t region = {0, 0, 0, 1, 1, 1};

        immCmdList->appendMemoryCopyRegion(&copyData, &region, 1, 1, &copyData, &region, 1, 1, eventObj->toHandle(), 0, nullptr, copyParams);

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));

        auto it = find<MI_ATOMIC *>(cmdList.begin(), cmdList.end());
        if (immCmdList->useAdditionalBlitProperties) {
            EXPECT_EQ(cmdList.end(), it);
        } else {
            ASSERT_NE(cmdList.end(), it);

            auto miAtomic = genCmdCast<MI_ATOMIC *>(*it);
            EXPECT_EQ(ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B, miAtomic->getAtomicOpcode());
            EXPECT_EQ(DATA_SIZE::DATA_SIZE_QWORD, miAtomic->getDataSize());
            EXPECT_EQ(getLowPart(incValue), miAtomic->getOperand1DataDword0());
            EXPECT_EQ(getHighPart(incValue), miAtomic->getOperand1DataDword1());

            EXPECT_EQ(castToUint64(devAddress), miAtomic->getMemoryAddress());
        }
    }

    context->freeMem(devAddress);
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenDebugFlagSetWhenAskingForAtomicSignallingThenReturnTrue, IsAtLeastXeCore) {
    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    auto heaplessEnabled = immCmdList->isHeaplessModeEnabled();
    if (heaplessEnabled) {
        EXPECT_TRUE(immCmdList->inOrderAtomicSignalingEnabled);
        EXPECT_EQ(partitionCount, immCmdList->getInOrderIncrementValue());

    } else {
        EXPECT_FALSE(immCmdList->inOrderAtomicSignalingEnabled);
        EXPECT_EQ(1u, immCmdList->getInOrderIncrementValue());
    }

    debugManager.flags.InOrderAtomicSignallingEnabled.set(1);

    auto immCmdList2 = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_TRUE(immCmdList2->inOrderAtomicSignalingEnabled);
    EXPECT_EQ(partitionCount, immCmdList2->getInOrderIncrementValue());
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenAtomicSignallingEnabledWhenSignallingCounterThenUseMiAtomicCmd, IsAtLeastXeCore) {
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using ATOMIC_OPCODE = typename FamilyType::MI_ATOMIC::ATOMIC_OPCODE;
    using DATA_SIZE = typename FamilyType::MI_ATOMIC::DATA_SIZE;

    debugManager.flags.InOrderAtomicSignallingEnabled.set(1);

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventPool = createEvents<FamilyType>(1, false);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    EXPECT_EQ(0u, immCmdList->inOrderExecInfo->getCounterValue());

    auto handle = events[0]->toHandle();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, handle, 0, nullptr, launchParams);

    EXPECT_EQ(partitionCount, immCmdList->inOrderExecInfo->getCounterValue());

    size_t offset = cmdStream->getUsed();
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = false,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = true};
    immCmdList->appendWaitOnEvents(1, &handle, waitEventsParameters);

    EXPECT_EQ(partitionCount * 2, immCmdList->inOrderExecInfo->getCounterValue());

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto miAtomics = findAll<MI_ATOMIC *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(1u, miAtomics.size());

    auto atomicCmd = genCmdCast<MI_ATOMIC *>(*miAtomics[0]);
    ASSERT_NE(nullptr, atomicCmd);

    auto gpuAddress = immCmdList->inOrderExecInfo->getBaseDeviceAddress();

    EXPECT_EQ(gpuAddress, atomicCmd->getMemoryAddress());
    EXPECT_EQ(ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B, atomicCmd->getAtomicOpcode());
    EXPECT_EQ(1u, atomicCmd->getOperand1DataDword0());
    EXPECT_EQ(DATA_SIZE::DATA_SIZE_QWORD, atomicCmd->getDataSize());
    EXPECT_EQ(0u, atomicCmd->getReturnDataControl());
    EXPECT_EQ(0u, atomicCmd->getCsStall());
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenDuplicatedCounterStorageAndAtomicSignallingEnabledWhenSignallingCounterThenUseMiAtomicAndSdiCmd, IsAtLeastXeCore) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;
    using ATOMIC_OPCODE = typename FamilyType::MI_ATOMIC::ATOMIC_OPCODE;
    using DATA_SIZE = typename FamilyType::MI_ATOMIC::DATA_SIZE;

    debugManager.flags.InOrderAtomicSignallingEnabled.set(1);
    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventPool = createEvents<FamilyType>(1, false);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    EXPECT_EQ(0u, immCmdList->inOrderExecInfo->getCounterValue());

    auto handle = events[0]->toHandle();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, handle, 0, nullptr, launchParams);

    EXPECT_EQ(partitionCount, immCmdList->inOrderExecInfo->getCounterValue());

    size_t offset = cmdStream->getUsed();
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = false,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = true};
    immCmdList->appendWaitOnEvents(1, &handle, waitEventsParameters);

    EXPECT_EQ(partitionCount * 2, immCmdList->inOrderExecInfo->getCounterValue());

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto miAtomics = findAll<MI_ATOMIC *>(cmdList.begin(), cmdList.end());
    EXPECT_EQ(1u, miAtomics.size());

    auto atomicCmd = genCmdCast<MI_ATOMIC *>(*miAtomics[0]);
    ASSERT_NE(nullptr, atomicCmd);

    auto gpuAddress = immCmdList->inOrderExecInfo->getBaseDeviceAddress();

    EXPECT_EQ(gpuAddress, atomicCmd->getMemoryAddress());
    EXPECT_EQ(ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B, atomicCmd->getAtomicOpcode());
    EXPECT_EQ(1u, atomicCmd->getOperand1DataDword0());
    EXPECT_EQ(DATA_SIZE::DATA_SIZE_QWORD, atomicCmd->getDataSize());
    EXPECT_EQ(0u, atomicCmd->getReturnDataControl());
    EXPECT_EQ(0u, atomicCmd->getCsStall());

    auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*(++miAtomics[0]));
    ASSERT_NE(nullptr, sdiCmd);

    EXPECT_EQ(immCmdList->inOrderExecInfo->getHostCounterAllocation(0)->getGpuAddress(), sdiCmd->getAddress());
    EXPECT_EQ(immCmdList->isQwordInOrderCounter(), sdiCmd->getStoreQword());
    EXPECT_EQ(partitionCount * 2, sdiCmd->getDataDword0());
    EXPECT_TRUE(sdiCmd->getWorkloadPartitionIdOffsetEnable());
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenDuplicatedCounterStorageAndWithoutAtomicSignallingEnabledWhenSignallingCounterThenUseTwoSdiCmds, IsAtLeastXeCore) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventPool = createEvents<FamilyType>(1, false);

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    uint64_t counterIncrement = immCmdList->getInOrderIncrementValue();
    uint64_t expectedCounter = 0u;

    EXPECT_EQ(expectedCounter, immCmdList->inOrderExecInfo->getCounterValue());

    auto handle = events[0]->toHandle();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, handle, 0, nullptr, launchParams);

    expectedCounter += counterIncrement;
    EXPECT_EQ(expectedCounter, immCmdList->inOrderExecInfo->getCounterValue());

    size_t offset = cmdStream->getUsed();
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = false,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = true};
    immCmdList->appendWaitOnEvents(1, &handle, waitEventsParameters);

    expectedCounter += counterIncrement;
    EXPECT_EQ(expectedCounter, immCmdList->inOrderExecInfo->getCounterValue());

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto sdiCmds = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());

    auto expectedSdiCmds = 0u;
    if (!immCmdList->inOrderAtomicSignalingEnabled) {
        expectedSdiCmds++;
    }
    if (immCmdList->inOrderExecInfo->isHostStorageDuplicated()) {
        expectedSdiCmds++;
    }

    EXPECT_EQ(expectedSdiCmds, sdiCmds.size());

    auto expectedSignalValue = expectedCounter;

    auto nextSdi = 0u;
    if (!immCmdList->inOrderAtomicSignalingEnabled) {
        auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*(sdiCmds[nextSdi]));
        ASSERT_NE(nullptr, sdiCmd);
        EXPECT_EQ(immCmdList->inOrderExecInfo->getBaseDeviceAddress(), sdiCmd->getAddress());
        EXPECT_EQ(immCmdList->isQwordInOrderCounter(), sdiCmd->getStoreQword());
        EXPECT_EQ(expectedSignalValue, sdiCmd->getDataDword0());
        EXPECT_TRUE(sdiCmd->getWorkloadPartitionIdOffsetEnable());
        nextSdi++;
    }

    auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*(sdiCmds[nextSdi]));
    ASSERT_NE(nullptr, sdiCmd);

    EXPECT_EQ(immCmdList->inOrderExecInfo->getHostCounterAllocation(0)->getGpuAddress(), sdiCmd->getAddress());
    EXPECT_EQ(immCmdList->isQwordInOrderCounter(), sdiCmd->getStoreQword());
    EXPECT_EQ(expectedSignalValue, sdiCmd->getDataDword0());
    EXPECT_TRUE(sdiCmd->getWorkloadPartitionIdOffsetEnable());
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenAtomicSignallingEnabledWhenWaitingForDependencyThenUseOnlyOneSemaphore, IsAtLeastXeCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    debugManager.flags.InOrderAtomicSignallingEnabled.set(1);

    auto immCmdList1 = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();
    auto immCmdList2 = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventPool = createEvents<FamilyType>(1, false);

    auto handle = events[0]->toHandle();

    immCmdList1->appendLaunchKernel(kernel->toHandle(), groupCount, handle, 0, nullptr, launchParams);

    EXPECT_EQ(partitionCount, immCmdList1->inOrderExecInfo->getCounterValue());

    auto cmdStream = immCmdList2->getCmdContainer().getCommandStream();

    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);

    size_t offset = cmdStream->getUsed();

    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 1, &handle, launchParams);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

    auto semaphores = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
    ASSERT_EQ(2u + (ImplicitScalingDispatch<FamilyType>::getPipeControlStallRequired() ? 1 : 0), semaphores.size());

    auto itor = cmdList.begin();
    UnitTestHelper<FamilyType>::skipStatePrefetch(itor);

    // implicit dependency
    auto gpuAddress = immCmdList2->inOrderExecInfo->getBaseDeviceAddress();
    ASSERT_TRUE(verifyInOrderDependency<FamilyType>(itor, partitionCount, gpuAddress, immCmdList2->isQwordInOrderCounter(), false));

    // event
    ASSERT_TRUE(verifyInOrderDependency<FamilyType>(itor, partitionCount, events[0]->getInOrderExecEventHelper().getBaseDeviceAddress(), immCmdList2->isQwordInOrderCounter(), false));
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenMultiTileInOrderModeWhenProgrammingWaitOnEventsThenHandleAllEventPackets, IsAtLeastXeCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto eventPool = createEvents<FamilyType>(1, false);
    auto eventHandle = events[0]->toHandle();

    size_t offset = cmdStream->getUsed();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams);

    auto isCompactEvent = immCmdList->compactL3FlushEvent(immCmdList->getDcFlushRequired(events[0]->isFlushRequiredForSignal()));

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));

        if (isCompactEvent) {
            auto pcItors = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
            ASSERT_NE(pcItors.size(), 0u);
            auto pcCmd = genCmdCast<PIPE_CONTROL *>(*pcItors.back());
            const auto &releaseHelper = device->getNEODevice()->getReleaseHelper();
            if (releaseHelper.isStateCacheInvalidationWaRequired(immCmdList->isImmediateType(),
                                                                 kernel->getKernelDescriptor().kernelAttributes.usesImageOrSamplerState())) {
                pcCmd = genCmdCast<PIPE_CONTROL *>(*pcItors.front());
            }

            uint64_t address = pcCmd->getAddressHigh();
            address <<= 32;
            address |= pcCmd->getAddress();
            EXPECT_EQ(immCmdList->inOrderExecInfo->getBaseDeviceAddress(), address);
            EXPECT_EQ(immCmdList->inOrderExecInfo->getCounterValue(), pcCmd->getImmediateData());
        }
    }

    offset = cmdStream->getUsed();

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 1, &eventHandle, launchParams);

    {
        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList,
                                                          ptrOffset(cmdStream->getCpuBase(), offset),
                                                          (cmdStream->getUsed() - offset)));

        auto itor = cmdList.begin();
        UnitTestHelper<FamilyType>::skipStatePrefetch(itor);

        const bool lriRequired = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(immCmdList->isQwordInOrderCounter(), immCmdList->getDevice()->getDeviceInfo().semaphore64bCmdSupport);
        if (lriRequired) {
            std::advance(itor, 2);
        }

        auto semaphoreCmd = genCmdCast<MI_SEMAPHORE_WAIT *>(*itor);

        if (isCompactEvent) {
            ASSERT_EQ(nullptr, semaphoreCmd); // already waited on previous call
        } else {
            ASSERT_NE(nullptr, semaphoreCmd);

            if (lriRequired) {
                std::advance(itor, -2);
            }

            auto gpuAddress = immCmdList->inOrderExecInfo->getBaseDeviceAddress();

            if (immCmdList->inOrderExecInfo->isHostStorageDuplicated()) {
                ASSERT_TRUE(verifyInOrderDependency<FamilyType>(itor, 2, gpuAddress, immCmdList->isQwordInOrderCounter(), false));
            } else {
                ASSERT_TRUE(verifyInOrderDependency<FamilyType>(itor, 1, gpuAddress, immCmdList->isQwordInOrderCounter(), false));
                ASSERT_TRUE(verifyInOrderDependency<FamilyType>(itor, 1, gpuAddress + device->getL0GfxCoreHelper().getImmediateWritePostSyncOffset(), immCmdList->isQwordInOrderCounter(), false));
            }
        }
    }
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenMultiTileInOrderModeWhenSignalingSyncAllocationThenEnablePartitionOffset, IsAtLeastXeCore) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
    immCmdList->inOrderAtomicSignalingEnabled = false;
    immCmdList->appendSignalInOrderDependencyCounter(nullptr, false, false, false, false);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, cmdStream->getCpuBase(), cmdStream->getUsed()));

    auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*cmdList.begin());
    ASSERT_NE(nullptr, sdiCmd);

    auto gpuAddress = immCmdList->inOrderExecInfo->getBaseDeviceAddress();

    EXPECT_EQ(gpuAddress, sdiCmd->getAddress());
    EXPECT_TRUE(sdiCmd->getWorkloadPartitionIdOffsetEnable());
}

HWTEST2_F(MultiTileInOrderCmdListTests, givenMultiTileInOrderModeWhenCallingSyncThenHandleCompletion, IsAtLeastXeCore) {
    auto immCmdList = createMultiTileImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventPool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(device->getNEODevice()->getDefaultEngine().commandStreamReceiver);

    auto hostAddress0 = immCmdList->inOrderExecInfo->isHostStorageDuplicated() ? immCmdList->inOrderExecInfo->getBaseHostAddress(0) : static_cast<uint64_t *>(immCmdList->inOrderExecInfo->getDeviceCounterAllocation()->getUnderlyingBuffer());
    auto hostAddress1 = ptrOffset(hostAddress0, device->getL0GfxCoreHelper().getImmediateWritePostSyncOffset());

    *hostAddress0 = 0;
    *hostAddress1 = 0;
    ultCsr->callBaseWaitForCompletionWithTimeout = false;
    ultCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::notReady;
    EXPECT_EQ(ZE_RESULT_NOT_READY, immCmdList->hostSynchronize(0, false));
    EXPECT_EQ(ZE_RESULT_NOT_READY, events[0]->hostSynchronize(0));

    *hostAddress0 = 1;
    EXPECT_EQ(ZE_RESULT_NOT_READY, immCmdList->hostSynchronize(0, false));
    EXPECT_EQ(ZE_RESULT_NOT_READY, events[0]->hostSynchronize(0));

    *hostAddress0 = 0;
    *hostAddress1 = 1;
    EXPECT_EQ(ZE_RESULT_NOT_READY, immCmdList->hostSynchronize(0, false));
    EXPECT_EQ(ZE_RESULT_NOT_READY, events[0]->hostSynchronize(0));

    uint64_t waitvalue = immCmdList->inOrderExecInfo->getCounterValue();

    *hostAddress0 = waitvalue;
    *hostAddress1 = waitvalue;
    ultCsr->callBaseWaitForCompletionWithTimeout = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0, false));
    EXPECT_EQ(ZE_RESULT_SUCCESS, events[0]->hostSynchronize(0));

    *hostAddress0 = 3;
    *hostAddress1 = 3;
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0, false));
    EXPECT_EQ(ZE_RESULT_SUCCESS, events[0]->hostSynchronize(0));

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

struct BcsSplitInOrderCmdListTests : public InOrderCmdListFixture {
    void SetUp() override {
        constexpr int32_t defaultTransferDirection = ~(1 << static_cast<int32_t>(TransferDirection::localToLocal));

        NEO::debugManager.flags.SplitBcsCopy.set(1);
        NEO::debugManager.flags.SplitBcsRequiredTileCount.set(1);
        NEO::debugManager.flags.SplitBcsRequiredEnginesCount.set(numLinkCopyEngines);
        NEO::debugManager.flags.SplitBcsMask.set(0b11110);
        NEO::debugManager.flags.SplitBcsTransferDirectionMask.set(defaultTransferDirection);

        hwInfoBackup = std::make_unique<VariableBackup<HardwareInfo>>(defaultHwInfo.get());
        defaultHwInfo->capabilityTable.blitterOperationsSupported = true;
        defaultHwInfo->featureTable.ftrBcsInfo = 0b111111111;

        InOrderCmdListFixture::SetUp();
    }

    bool verifySplit(uint64_t expectedTaskCount) {
        auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

        for (uint32_t i = 0; i < numLinkCopyEngines; i++) {
            if (static_cast<WhiteBox<CommandList> *>(bcsSplit->cmdLists[0])->cmdQImmediate->getTaskCount() != expectedTaskCount) {
                return false;
            }
        }

        return true;
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createBcsSplitImmCmdList() {
        auto cmdList = createCopyOnlyImmCmdList<gfxCoreFamily>();

        auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

        cmdList->bcsSplitMode = bcsSplit->setupDevice(cmdList->getCsr(false), false) ? BcsSplitParams::BcsSplitMode::immediate : BcsSplitParams::BcsSplitMode::disabled;

        return cmdList;
    }

    template <typename FamilyType, GFXCORE_FAMILY gfxCoreFamily>
    void verifySplitCmds(LinearStream &cmdStream, size_t streamOffset, size_t subCopyOffset, L0::Device *device, uint64_t submissionId, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> &immCmdList,
                         uint64_t externalDependencyGpuVa);

    std::unique_ptr<VariableBackup<HardwareInfo>> hwInfoBackup;
    const uint32_t numLinkCopyEngines = 4;
};

template <typename FamilyType, GFXCORE_FAMILY gfxCoreFamily>
void BcsSplitInOrderCmdListTests::verifySplitCmds(LinearStream &cmdStream, size_t streamOffset, size_t subCopyOffset, L0::Device *device, uint64_t submissionId,
                                                  WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> &immCmdList, uint64_t externalDependencyGpuVa) {
    using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    auto inOrderExecInfo = immCmdList.inOrderExecInfo;

    auto counterGpuAddress = inOrderExecInfo->getBaseDeviceAddress();

    bool aggregatedEventSplit = bcsSplit->events.isAggregatedEventMode();

    const bool lriRequired = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(immCmdList.isQwordInOrderCounter(), device->getNEODevice()->getDeviceInfo().semaphore64bCmdSupport);

    for (uint32_t i = 0; i < numLinkCopyEngines; i++) {
        auto subCmdStream = bcsSplit->cmdLists[i]->getCmdContainer().getCommandStream();

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(subCmdStream->getCpuBase(), subCopyOffset), (subCmdStream->getUsed() - subCopyOffset)));

        auto itor = cmdList.begin();

        uint64_t signalSubCopyEventGpuVa = 0;

        if (aggregatedEventSplit) {
            signalSubCopyEventGpuVa = bcsSplit->events.getEventResources().packages[submissionId]->subcopyEvents[0]->getInOrderExecEventHelper().getBaseDeviceAddress();
        } else {
            signalSubCopyEventGpuVa = bcsSplit->events.getEventResources().packages[submissionId]->subcopyEvents[i]->getCompletionFieldGpuAddress(device);
        }

        size_t numExpectedSemaphores = 0;

        if (submissionId > 0) {
            numExpectedSemaphores++;
            itor = find<MI_SEMAPHORE_WAIT *>(itor, cmdList.end());
            ASSERT_NE(cmdList.end(), itor);
            if (lriRequired) {
                std::advance(itor, -2); // verify 2x LRI before semaphore
            }

            ASSERT_TRUE(verifyInOrderDependency<FamilyType>(itor, submissionId, counterGpuAddress, immCmdList.isQwordInOrderCounter(), true));
        }

        if (externalDependencyGpuVa > 0) {
            numExpectedSemaphores++;
            itor = find<MI_SEMAPHORE_WAIT *>(itor, cmdList.end());
            ASSERT_NE(cmdList.end(), itor);
            auto semaphoreCmd = genCmdCast<MI_SEMAPHORE_WAIT *>(*itor);
            ASSERT_NE(nullptr, semaphoreCmd);

            EXPECT_EQ(externalDependencyGpuVa, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphoreCmd));
        }

        itor = find<XY_COPY_BLT *>(itor, cmdList.end());
        ASSERT_NE(cmdList.end(), itor);
        ASSERT_NE(nullptr, genCmdCast<XY_COPY_BLT *>(*itor));

        if (!device->getProductHelper().useAdditionalBlitProperties()) {
            GenCmdList::iterator signalItor;

            if (aggregatedEventSplit) {
                signalItor = find<MI_ATOMIC *>(++itor, cmdList.end());

                auto signalSubCopyEvent = genCmdCast<MI_ATOMIC *>(*signalItor);
                ASSERT_NE(nullptr, signalSubCopyEvent);

                while (signalSubCopyEvent->getMemoryAddress() != signalSubCopyEventGpuVa) {
                    signalItor = find<MI_ATOMIC *>(++signalItor, cmdList.end());
                    ASSERT_NE(cmdList.end(), signalItor);

                    signalSubCopyEvent = genCmdCast<MI_ATOMIC *>(*signalItor);
                    ASSERT_NE(nullptr, signalSubCopyEvent);
                }
            } else {
                signalItor = find<MI_FLUSH_DW *>(++itor, cmdList.end());
                ASSERT_NE(cmdList.end(), signalItor);

                auto signalSubCopyEvent = genCmdCast<MI_FLUSH_DW *>(*signalItor);
                ASSERT_NE(nullptr, signalSubCopyEvent);

                while (signalSubCopyEvent->getDestinationAddress() != signalSubCopyEventGpuVa) {
                    signalItor = find<MI_FLUSH_DW *>(++signalItor, cmdList.end());
                    ASSERT_NE(cmdList.end(), signalItor);

                    signalSubCopyEvent = genCmdCast<MI_FLUSH_DW *>(*signalItor);
                    ASSERT_NE(nullptr, signalSubCopyEvent);
                }
            }

            itor = ++signalItor;
        } else {
            ASSERT_TRUE(false);
        }

        auto semaphoreCmds = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), itor);
        EXPECT_EQ(numExpectedSemaphores, semaphoreCmds.size());
    }

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream.getCpuBase(), streamOffset), (cmdStream.getUsed() - streamOffset)));
    auto itor = cmdList.begin();

    auto semaphoreItor = find<MI_SEMAPHORE_WAIT *>(itor, cmdList.end());

    if (submissionId > 0) {
        ASSERT_NE(cmdList.end(), semaphoreItor);
        if (lriRequired) {
            std::advance(semaphoreItor, -2); // verify 2x LRI before semaphore
        }

        ASSERT_TRUE(verifyInOrderDependency<FamilyType>(semaphoreItor, submissionId, counterGpuAddress, immCmdList.isQwordInOrderCounter(), true));
    }

    if (aggregatedEventSplit) {
        semaphoreItor = find<MI_SEMAPHORE_WAIT *>(semaphoreItor, cmdList.end());
        ASSERT_NE(cmdList.end(), semaphoreItor);

        auto subCopyEventSemaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphoreItor);
        ASSERT_NE(nullptr, subCopyEventSemaphore);

        while (bcsSplit->events.getEventResources().packages[submissionId]->subcopyEvents[0]->getInOrderExecEventHelper().getBaseDeviceAddress() != NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(subCopyEventSemaphore)) {
            semaphoreItor = find<MI_SEMAPHORE_WAIT *>(++semaphoreItor, cmdList.end());
            ASSERT_NE(cmdList.end(), semaphoreItor);

            auto subCopyEventSemaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphoreItor);
            ASSERT_NE(nullptr, subCopyEventSemaphore);
        }
        itor = semaphoreItor;
    } else {
        for (uint32_t i = 0; i < numLinkCopyEngines; i++) {
            auto subCopyEventSemaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphoreItor);
            ASSERT_NE(nullptr, subCopyEventSemaphore);

            EXPECT_EQ(bcsSplit->events.getEventResources().packages[submissionId]->subcopyEvents[i]->getCompletionFieldGpuAddress(device), NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(subCopyEventSemaphore));

            itor = ++semaphoreItor;
        }

        ASSERT_NE(nullptr, genCmdCast<MI_FLUSH_DW *>(*itor)); // marker event
    }

    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        ASSERT_NE(nullptr, genCmdCast<MI_FLUSH_DW *>(*(++itor))); // in-order signal sync
    }

    if (immCmdList.inOrderAtomicSignalingEnabled) {
        auto inOrderAtomicSignalling = genCmdCast<MI_ATOMIC *>(*(++itor));
        ASSERT_NE(nullptr, inOrderAtomicSignalling);
    }

    auto implicitCounterSdi = genCmdCast<MI_STORE_DATA_IMM *>(*(++itor));
    ASSERT_NE(nullptr, implicitCounterSdi);

    if (inOrderExecInfo->isHostStorageDuplicated()) {
        counterGpuAddress = reinterpret_cast<uint64_t>(inOrderExecInfo->getBaseHostAddress(0));
    }

    EXPECT_EQ(counterGpuAddress, implicitCounterSdi->getAddress());
    EXPECT_EQ(submissionId + 1, implicitCounterSdi->getDataDword0());

    EXPECT_EQ(submissionId + 1, immCmdList.inOrderExecInfo->getCounterValue());

    auto sdiCmds = findAll<MI_STORE_DATA_IMM *>(++itor, cmdList.end());
    EXPECT_EQ(0u, sdiCmds.size());
}

HWTEST2_F(BcsSplitInOrderCmdListTests, givenBcsSplitEnabledWhenDispatchingCopyThenHandleInOrderSignaling, IsAtLeastXeHpcCore) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    auto immCmdList = createBcsSplitImmCmdList<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    const auto bcsMiFlushCount = device->getCompilerProductHelper().isHeaplessModeEnabled(*defaultHwInfo) ? 1u : 0u;

    uint32_t copyData = 0;
    constexpr size_t copySize = 8 * MemoryConstants::megaByte;

    EXPECT_TRUE(verifySplit(0));

    immCmdList->appendMemoryCopy(&copyData, &copyData, copySize, nullptr, 0, nullptr, copyParams);

    EXPECT_TRUE(verifySplit(bcsMiFlushCount + 1u));

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, cmdStream->getCpuBase(), cmdStream->getUsed()));

    auto semaphoreItor = find<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
    ASSERT_NE(cmdList.end(), semaphoreItor);

    auto inOrderExecInfo = immCmdList->inOrderExecInfo;
    auto gpuAddress = inOrderExecInfo->getBaseDeviceAddress();

    auto miAtomicItor = find<MI_ATOMIC *>(semaphoreItor, cmdList.end());
    if (inOrderExecInfo->isHostStorageDuplicated()) {
        EXPECT_NE(cmdList.end(), miAtomicItor);
        auto miAtomicCmd = genCmdCast<MI_ATOMIC *>(*miAtomicItor);
        EXPECT_EQ(gpuAddress, miAtomicCmd->getMemoryAddress());
    } else {
        EXPECT_EQ(cmdList.end(), miAtomicItor);
    }

    auto sdiItor = find<MI_STORE_DATA_IMM *>(semaphoreItor, cmdList.end());
    ASSERT_NE(cmdList.end(), sdiItor);

    auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*sdiItor);

    ASSERT_NE(nullptr, sdiCmd);

    if (inOrderExecInfo->isHostStorageDuplicated()) {
        gpuAddress = reinterpret_cast<uint64_t>(inOrderExecInfo->getBaseHostAddress(0));
    }

    EXPECT_EQ(gpuAddress, sdiCmd->getAddress());
    EXPECT_EQ(immCmdList->isQwordInOrderCounter(), sdiCmd->getStoreQword());
    EXPECT_EQ(1u, sdiCmd->getDataDword0());
    EXPECT_EQ(0u, sdiCmd->getDataDword1());

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    for (auto &package : bcsSplit->events.getEventResources().packages) {
        if (package->barrier) {
            EXPECT_FALSE(package->barrier->isCounterBased());
        }
        for (auto subcopyEvent : package->subcopyEvents) {
            EXPECT_EQ(bcsSplit->events.isAggregatedEventMode(), subcopyEvent->isCounterBased());
        }
        EXPECT_EQ(bcsSplit->events.isAggregatedEventMode(), package->marker->isCounterBased());
    }
}

HWTEST2_F(BcsSplitInOrderCmdListTests, givenBcsSplitEnabledWhenAppendingMemoryCopyAfterBarrierWithoutImplicitDependenciesThenHandleCorrectInOrderSignaling, IsAtLeastXeHpcCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createBcsSplitImmCmdList<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    uint32_t copyData = 0;
    constexpr size_t copySize = 8 * MemoryConstants::megaByte;

    *immCmdList->getCsr(false)->getBarrierCountTagAddress() = 0u;
    immCmdList->getCsr(false)->getNextBarrierCount();

    size_t offset = cmdStream->getUsed();
    size_t subCopyOffset = static_cast<Device *>(device)->bcsSplit->cmdLists[0]->getCmdContainer().getCommandStream()->getUsed();

    immCmdList->appendMemoryCopy(&copyData, &copyData, copySize, nullptr, 0, nullptr, copyParams);

    // no implicit dependencies
    verifySplitCmds<FamilyType, FamilyType::gfxCoreFamily>(*cmdStream, offset, subCopyOffset, device, 0, *immCmdList, 0);
}

HWTEST2_F(BcsSplitInOrderCmdListTests, givenBcsSplitEnabledWhenAppendingMemoryCopyAfterBarrierWithImplicitDependenciesThenHandleCorrectInOrderSignaling, IsAtLeastXeHpcCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createBcsSplitImmCmdList<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    uint32_t copyData = 0;
    constexpr size_t copySize = 8 * MemoryConstants::megaByte;

    *immCmdList->getCsr(false)->getBarrierCountTagAddress() = 0u;
    immCmdList->getCsr(false)->getNextBarrierCount();

    immCmdList->appendMemoryCopy(&copyData, &copyData, copySize, nullptr, 0, nullptr, copyParams);

    size_t offset = cmdStream->getUsed();
    size_t subCopyOffset = static_cast<Device *>(device)->bcsSplit->cmdLists[0]->getCmdContainer().getCommandStream()->getUsed();

    *immCmdList->getCsr(false)->getBarrierCountTagAddress() = 0u;
    immCmdList->getCsr(false)->getNextBarrierCount();
    *immCmdList->inOrderExecInfo->getBaseHostAddress(0) = 0;
    immCmdList->appendMemoryCopy(&copyData, &copyData, copySize, nullptr, 0, nullptr, copyParams);

    // implicit dependencies
    verifySplitCmds<FamilyType, FamilyType::gfxCoreFamily>(*cmdStream, offset, subCopyOffset, device, 1, *immCmdList, 0);
}

HWTEST2_F(BcsSplitInOrderCmdListTests, givenBcsSplitEnabledWhenAppendingMemoryCopyWithEventDependencyThenRequiredSemaphores, IsAtLeastXeHpcCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }
    auto immCmdList = createBcsSplitImmCmdList<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    uint32_t copyData = 0;
    constexpr size_t copySize = 8 * MemoryConstants::megaByte;

    auto eventPool = createEvents<FamilyType>(1, false);
    events[0]->makeCounterBasedInitiallyDisabled(eventPool->getAllocation());
    auto eventHandle = events[0]->toHandle();

    immCmdList->appendMemoryCopy(&copyData, &copyData, copySize, nullptr, 0, nullptr, copyParams);

    size_t offset = cmdStream->getUsed();
    size_t subCopyOffset = static_cast<Device *>(device)->bcsSplit->cmdLists[0]->getCmdContainer().getCommandStream()->getUsed();

    *immCmdList->inOrderExecInfo->getBaseHostAddress(0) = 0;

    immCmdList->appendMemoryCopy(&copyData, &copyData, copySize, nullptr, 1, &eventHandle, copyParams);

    verifySplitCmds<FamilyType, FamilyType::gfxCoreFamily>(*cmdStream, offset, subCopyOffset, device, 1, *immCmdList, events[0]->getCompletionFieldGpuAddress(device));
}

HWTEST2_F(BcsSplitInOrderCmdListTests, givenBcsSplitEnabledWhenDispatchingCopyRegionThenHandleInOrderSignaling, IsAtLeastXeHpcCore) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_ATOMIC = typename FamilyType::MI_ATOMIC;

    auto immCmdList = createBcsSplitImmCmdList<FamilyType::gfxCoreFamily>();

    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    const auto bcsMiFlushCount = device->getCompilerProductHelper().isHeaplessModeEnabled(*defaultHwInfo) ? 1u : 0u;

    uint32_t copyData = 0;
    constexpr size_t copySize = 8 * MemoryConstants::megaByte;

    EXPECT_TRUE(verifySplit(0));

    ze_copy_region_t region = {0, 0, 0, copySize, 1, 1};

    immCmdList->appendMemoryCopyRegion(&copyData, &region, 1, 1, &copyData, &region, 1, 1, nullptr, 0, nullptr, copyParams);

    EXPECT_TRUE(verifySplit(bcsMiFlushCount + 1u));

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, cmdStream->getCpuBase(), cmdStream->getUsed()));

    auto semaphoreItor = find<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
    ASSERT_NE(cmdList.end(), semaphoreItor);

    auto inOrderExecInfo = immCmdList->inOrderExecInfo;
    auto gpuAddress = inOrderExecInfo->getBaseDeviceAddress();

    auto miAtomicItor = find<MI_ATOMIC *>(semaphoreItor, cmdList.end());
    if (inOrderExecInfo->isHostStorageDuplicated()) {
        EXPECT_NE(cmdList.end(), miAtomicItor);
        auto miAtomicCmd = genCmdCast<MI_ATOMIC *>(*miAtomicItor);
        EXPECT_EQ(gpuAddress, miAtomicCmd->getMemoryAddress());
    } else {
        EXPECT_EQ(cmdList.end(), miAtomicItor);
    }

    auto sdiItor = find<MI_STORE_DATA_IMM *>(semaphoreItor, cmdList.end());
    ASSERT_NE(cmdList.end(), sdiItor);

    auto sdiCmd = genCmdCast<MI_STORE_DATA_IMM *>(*sdiItor);

    ASSERT_NE(nullptr, sdiCmd);

    if (inOrderExecInfo->isHostStorageDuplicated()) {
        gpuAddress = reinterpret_cast<uint64_t>(inOrderExecInfo->getBaseHostAddress(0));
    }

    EXPECT_EQ(gpuAddress, sdiCmd->getAddress());
    EXPECT_EQ(immCmdList->isQwordInOrderCounter(), sdiCmd->getStoreQword());
    EXPECT_EQ(1u, sdiCmd->getDataDword0());
    EXPECT_EQ(0u, sdiCmd->getDataDword1());
}

HWTEST2_F(BcsSplitInOrderCmdListTests, givenImmediateCmdListWhenDispatchingWithRegularEventThenSwitchToCounterBased, IsAtLeastXeHpcCore) {
    auto immCmdList = createBcsSplitImmCmdList<FamilyType::gfxCoreFamily>();

    auto eventPool = createEvents<FamilyType>(1, true);

    const auto bcsMiFlushCount = device->getCompilerProductHelper().isHeaplessModeEnabled(*defaultHwInfo) ? 1u : 0u;

    auto eventHandle = events[0]->toHandle();
    constexpr size_t copySize = 8 * MemoryConstants::megaByte;

    uint32_t copyData[64] = {};

    events[0]->makeCounterBasedInitiallyDisabled(eventPool->getAllocation());
    immCmdList->appendMemoryCopy(&copyData, &copyData, copySize, eventHandle, 0, nullptr, copyParams);

    if (immCmdList->implicitCounterBasedEventPromotionAllowed) {
        EXPECT_EQ(Event::CounterBasedMode::implicitlyEnabled, events[0]->counterBasedMode);
    } else {
        EXPECT_EQ(Event::CounterBasedMode::initiallyDisabled, events[0]->counterBasedMode);
    }

    EXPECT_TRUE(verifySplit(bcsMiFlushCount + 1u));
}

HWTEST2_F(CopyOffloadInOrderTests, givenCopyOffloadAndBcsDispatchAndCounterBasedTimestampHostVisibleSignalWhenCallingSynchronizeOnCbEventThenFlushDcIfSupported, IsAtLeastXeCore) {
    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(device->getNEODevice()->getDefaultEngine().commandStreamReceiver);

    ze_event_counter_based_desc_t counterBasedDesc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_HOST_VISIBLE;
    counterBasedDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;

    ze_event_handle_t handle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &handle));

    auto srcAddress = reinterpret_cast<uint64_t *>(allocHostMem(sizeof(uint64_t)));
    auto dstAddress = reinterpret_cast<uint64_t *>(allocHostMem(sizeof(uint64_t)));

    auto immCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(true);
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    immCmdList->appendMemoryCopy(dstAddress, dstAddress, sizeof(uint64_t), handle, 0, nullptr, copyParams);

    EXPECT_FALSE(ultCsr->waitForTaskCountCalled);
    EXPECT_FALSE(ultCsr->flushTagUpdateCalled);

    auto eventObj = Event::fromHandle(handle);
    *static_cast<uint64_t *>(immCmdList->inOrderExecInfo->getBaseHostAddress(0)) = 3u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, eventObj->hostSynchronize(-1));

    if (device->getProductHelper().isDcFlushAllowed()) {
        EXPECT_TRUE(ultCsr->waitForTaskCountCalled);
        EXPECT_TRUE(ultCsr->flushTagUpdateCalled);
    } else {
        EXPECT_FALSE(ultCsr->waitForTaskCountCalled);
        EXPECT_FALSE(ultCsr->flushTagUpdateCalled);
    }

    context->freeMem(srcAddress);
    context->freeMem(dstAddress);
    zeEventDestroy(handle);
}

using CopyOffloadWriteEngineInOrderTests = CopyOffloadWriteEngineInOrderFixture;

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenInOrderImmCmdListWithCopyOffloadWhenCreatedThenWriteQueueUsesSecondCopyEngine, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, readQueue);
    ASSERT_NE(nullptr, writeQueue);

    const auto &copyEngines = device->getNEODevice()->getRegularEngineGroups()[device->getCopyEngineOrdinal()].engines;
    ASSERT_LE(2u, copyEngines.size());
    EXPECT_EQ(copyEngines[0].getEngineType(), readQueue->getCsr()->getOsContext().getEngineType());
    EXPECT_EQ(copyEngines[1].getEngineType(), writeQueue->getCsr()->getOsContext().getEngineType());
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenCopyOffloadWriteEngineDebugKeyNotSetWhenInOrderImmCmdListCreatedThenWriteQueueIsCreated, IsCRI) {
    debugManager.flags.CopyOffloadWriteEngine.set(-1);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    EXPECT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenCopyOffloadWriteEngineDisabledByDebugKeyWhenInOrderImmCmdListCreatedThenWriteQueueIsNotCreated, IsCRI) {
    debugManager.flags.CopyOffloadWriteEngine.set(0);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    EXPECT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenOutOfOrderImmCmdListWithCopyOffloadWhenCreatedThenWriteQueueIsNotCreated, IsCRI) {
    auto immCmdList = createOutOfOrderImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    EXPECT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenSecondCopyEngineIndexForcedToFirstEngineWhenInOrderImmCmdListCreatedThenWriteQueueIsNotCreated, IsCRI) {
    debugManager.flags.ForceBcsEngineIndex.set(0);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    EXPECT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
}

using CopyOffloadWriteEngineSingleCopyEngineInOrderTests = CopyOffloadWriteEngineSingleCopyEngineInOrderFixture;

HWTEST2_F(CopyOffloadWriteEngineSingleCopyEngineInOrderTests, givenSingleCopyEngineInCopyEngineGroupWhenInOrderImmCmdListCreatedThenWriteQueueIsNotCreated, IsCRI) {
    const auto &copyEngines = device->getNEODevice()->getRegularEngineGroups()[device->getCopyEngineOrdinal()].engines;
    ASSERT_EQ(1u, copyEngines.size());

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();

    EXPECT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenImmCmdListPriorityWhenGraphIsInstantiatedThenWriteStreamIsAllowedOnlyForNormalPriority, IsCRI) {
    for (const auto priority : {ZE_COMMAND_QUEUE_PRIORITY_NORMAL, ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH}) {
        ze_command_queue_desc_t queueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
        queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER | ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT;
        queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
        queueDesc.priority = priority;
        ze_command_list_handle_t cmdListHandle = nullptr;
        ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &cmdListHandle));

        {
            MockGraph graph(context, true, false);
            ze_graph_handle_t graphHandle = graph.toHandle();
            ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListBeginCaptureIntoGraphExp(cmdListHandle, graphHandle, nullptr));
            ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendMemoryCopy(cmdListHandle, &copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr));
            ASSERT_EQ(ZE_RESULT_SUCCESS, L0::zeCommandListEndGraphCaptureExp(cmdListHandle, &graphHandle, nullptr));
            EXPECT_EQ(priority, graph.captureTargetDesc.priority);

            GraphInstatiateSettings settings{nullptr, false};
            MockExecutableGraph execGraph;
            ASSERT_EQ(ZE_RESULT_SUCCESS, execGraph.instantiateFrom(graph, settings));
            ASSERT_NE(0u, execGraph.myCommandLists.size());
            for (auto &graphCmdList : execGraph.myCommandLists) {
                auto regularCmdList = static_cast<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>> *>(graphCmdList.get());
                EXPECT_EQ(CopyOffloadModes::dualStream, regularCmdList->copyOffloadMode);
                EXPECT_EQ(priority == ZE_COMMAND_QUEUE_PRIORITY_NORMAL, regularCmdList->copyOffloadWriteStreamAllowed);
            }
        }

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListDestroy(cmdListHandle));
    }
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingFromHostToDeviceThenReadQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocHostMem(sizeof(copyData1));
    const auto dst = allocDeviceMem(sizeof(copyData1));
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_GT(readQueue->getTaskCount(), readTaskCount);
    EXPECT_EQ(writeTaskCount, writeQueue->getTaskCount());
    EXPECT_EQ(DualStreamCopyOffload::copyOffloadReadIndex, immCmdList->latestCopyOffloadQueueIndex);

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingFromDeviceToDeviceThenReadQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocDeviceMem(sizeof(copyData1));
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_GT(readQueue->getTaskCount(), readTaskCount);
    EXPECT_EQ(writeTaskCount, writeQueue->getTaskCount());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingFromDeviceToHostUsmThenWriteQueueIsUsedAndReadQueueIsSelectedAfterCopy, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocHostMem(sizeof(copyData1));
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(readTaskCount, readQueue->getTaskCount());
    EXPECT_GT(writeQueue->getTaskCount(), writeTaskCount);
    EXPECT_EQ(DualStreamCopyOffload::copyOffloadWriteIndex, immCmdList->latestCopyOffloadQueueIndex);
    EXPECT_EQ(DualStreamCopyOffload::copyOffloadReadIndex, immCmdList->activeCopyOffloadQueueIndex);
    EXPECT_EQ(readQueue->getCsr(), immCmdList->getCsr(true));

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenDeviceToHostCopyThroughLockedPtrWhenOffloadedFillToDeviceIsAppendedThenReadQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocHostMem(sizeof(copyData1));

    debugManager.flags.ExperimentalForceCopyThroughLock.set(1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    debugManager.flags.ExperimentalForceCopyThroughLock.set(-1);

    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    const uint8_t pattern = 1u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryFill(src, &pattern, sizeof(pattern), 1, nullptr, 0, nullptr, copyParams));

    EXPECT_GT(readQueue->getTaskCount(), readTaskCount);
    EXPECT_EQ(writeTaskCount, writeQueue->getTaskCount());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingFromDeviceToNonUsmHostPtrThenWriteQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(&copyData1, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(readTaskCount, readQueue->getTaskCount());
    EXPECT_GT(writeQueue->getTaskCount(), writeTaskCount);

    context->freeMem(src);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingRegionFromDeviceToHostUsmThenWriteQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocHostMem(sizeof(copyData1));
    ze_copy_region_t region = {0, 0, 0, sizeof(copyData1), 1, 1};
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopyRegion(dst, &region, sizeof(copyData1), 0, src, &region, sizeof(copyData1), 0, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(readTaskCount, readQueue->getTaskCount());
    EXPECT_GT(writeQueue->getTaskCount(), writeTaskCount);

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenDeferredInitImmCmdListWhenFirstAppendIsCopyFromDeviceToHostUsmThenWriteQueueIsUsed, IsCRI) {
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    debugManager.flags.DeferCmdQGpgpuInitialization.set(1);
    device->setFirstImmCmdlistCreated();

    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    ze_command_list_handle_t cmdListHandle;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
    auto immCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));
    ASSERT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocHostMem(sizeof(copyData1));

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, readQueue);
    ASSERT_NE(nullptr, writeQueue);
    EXPECT_EQ(0u, readQueue->getTaskCount());
    EXPECT_GT(writeQueue->getTaskCount(), 0u);
    EXPECT_EQ(DualStreamCopyOffload::copyOffloadWriteIndex, immCmdList->latestCopyOffloadQueueIndex);

    context->freeMem(src);
    context->freeMem(dst);
    completeHostAddress<FamilyType::gfxCoreFamily>(immCmdList);
    zeCommandListDestroy(cmdListHandle);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenDeferredInitImmCmdListWhenFirstAppendIsCopyRegionFromDeviceToHostUsmThenWriteQueueIsUsed, IsCRI) {
    debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.set(1);
    debugManager.flags.DeferCmdQGpgpuInitialization.set(1);
    device->setFirstImmCmdlistCreated();

    ze_command_queue_desc_t cmdQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    cmdQueueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    cmdQueueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;

    ze_command_list_handle_t cmdListHandle;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context, device, &cmdQueueDesc, &cmdListHandle));
    auto immCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle));
    ASSERT_EQ(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocHostMem(sizeof(copyData1));
    ze_copy_region_t region = {0, 0, 0, sizeof(copyData1), 1, 1};

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopyRegion(dst, &region, sizeof(copyData1), 0, src, &region, sizeof(copyData1), 0, nullptr, 0, nullptr, copyParams));

    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, readQueue);
    ASSERT_NE(nullptr, writeQueue);
    EXPECT_EQ(0u, readQueue->getTaskCount());
    EXPECT_GT(writeQueue->getTaskCount(), 0u);

    context->freeMem(src);
    context->freeMem(dst);
    completeHostAddress<FamilyType::gfxCoreFamily>(immCmdList);
    zeCommandListDestroy(cmdListHandle);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingWithExplicitAllocationsToHostThenWriteQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocHostMem(sizeof(copyData1));
    auto svmManager = driverHandle->getSvmAllocsManager();
    const auto rootDeviceIndex = device->getRootDeviceIndex();
    copyParams.srcAllocInfo.explicitAlloc = svmManager->getSVMAlloc(src)->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
    copyParams.dstAllocInfo.explicitAlloc = svmManager->getSVMAlloc(dst)->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(readTaskCount, readQueue->getTaskCount());
    EXPECT_GT(writeQueue->getTaskCount(), writeTaskCount);

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingWithExplicitAllocationsToDeviceThenReadQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocHostMem(sizeof(copyData1));
    const auto dst = allocDeviceMem(sizeof(copyData1));
    auto svmManager = driverHandle->getSvmAllocsManager();
    const auto rootDeviceIndex = device->getRootDeviceIndex();
    copyParams.srcAllocInfo.explicitAlloc = svmManager->getSVMAlloc(src)->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
    copyParams.dstAllocInfo.explicitAlloc = svmManager->getSVMAlloc(dst)->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_GT(readQueue->getTaskCount(), readTaskCount);
    EXPECT_EQ(writeTaskCount, writeQueue->getTaskCount());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenRetiredCommandBufferUsedByWriteQueueWhenNextCopyIsFlushedToReadQueueThenWriteQueueTagUpdateStaysPending, IsCRI) {
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
    auto writeCsr = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]->getCsr();

    const auto hostAlloc = allocHostMem(sizeof(copyData1));
    const auto deviceAlloc = allocDeviceMem(sizeof(copyData1));
    const auto stream = immCmdList->commandContainer.getCommandStream();

    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(hostAlloc, deviceAlloc, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_FALSE(copyParams.taskCountUpdateRequired);
    ASSERT_TRUE(stream->getGraphicsAllocation()->isUsedByOsContext(writeCsr->getOsContext().getContextId()));
    const auto writeFlushedTaskCount = writeCsr->peekLatestFlushedTaskCount();

    stream->getSpace(stream->getAvailableSpace());
    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(deviceAlloc, hostAlloc, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_TRUE(immCmdList->copyOffloadTagUpdateRequired[DualStreamCopyOffload::copyOffloadWriteIndex]);
    EXPECT_FALSE(immCmdList->copyOffloadTagUpdateRequired[DualStreamCopyOffload::copyOffloadReadIndex]);
    EXPECT_EQ(writeFlushedTaskCount, writeCsr->peekLatestFlushedTaskCount());

    ASSERT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(hostAlloc, deviceAlloc, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_FALSE(immCmdList->copyOffloadTagUpdateRequired[DualStreamCopyOffload::copyOffloadWriteIndex]);
    EXPECT_EQ(writeCsr->peekTaskCount(), writeCsr->peekLatestFlushedTaskCount());

    context->freeMem(hostAlloc);
    context->freeMem(deviceAlloc);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenLatestCopyFlushedToWriteQueueWhenHostSynchronizingWithoutInOrderWaitsThenAllQueuesAreWaited, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->forceDisableInOrderWaits();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto readCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(readQueue->getCsr());
    auto writeCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(writeQueue->getCsr());

    for (auto csr : {mainCsr, readCsr, writeCsr}) {
        csr->callBaseWaitForCompletionWithTimeout = false;
        csr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
        csr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);
    }

    immCmdList->cmdQImmediate->setTaskCount(10u);
    readQueue->setTaskCount(20u);
    writeQueue->setTaskCount(30u);
    immCmdList->latestFlushIsDualCopyOffload = true;
    immCmdList->latestCopyOffloadQueueIndex = DualStreamCopyOffload::copyOffloadWriteIndex;

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0, false));

    EXPECT_EQ(1u, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(1u, readCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(1u, writeCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(10u, mainCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
    EXPECT_EQ(20u, readCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
    EXPECT_EQ(30u, writeCsr->latestWaitForCompletionWithTimeoutTaskCount.load());
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenReadQueueNotReadyWhenHostSynchronizingWithoutInOrderWaitsThenWriteAndMainQueuesAreNotWaited, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    immCmdList->forceDisableInOrderWaits();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto readCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(readQueue->getCsr());
    auto writeCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(writeQueue->getCsr());

    for (auto csr : {mainCsr, readCsr, writeCsr}) {
        csr->callBaseWaitForCompletionWithTimeout = false;
        csr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::ready;
        csr->waitForCompletionWithTimeoutTaskCountCalled.store(0u);
    }
    readCsr->returnWaitForCompletionWithTimeout = NEO::WaitStatus::notReady;

    immCmdList->cmdQImmediate->setTaskCount(10u);
    readQueue->setTaskCount(20u);
    writeQueue->setTaskCount(30u);
    immCmdList->latestFlushIsDualCopyOffload = true;
    immCmdList->latestCopyOffloadQueueIndex = DualStreamCopyOffload::copyOffloadWriteIndex;

    EXPECT_EQ(ZE_RESULT_NOT_READY, immCmdList->hostSynchronize(1000, false));

    EXPECT_EQ(0u, mainCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(1u, readCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
    EXPECT_EQ(0u, writeCsr->waitForCompletionWithTimeoutTaskCountCalled.load());
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenLatestCopyFlushedToWriteQueueWhenSynchronizingInOrderExecutionThenWriteQueueCsrIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    auto readCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(readQueue->getCsr());
    auto writeCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(writeQueue->getCsr());
    readCsr->downloadAllocationCalled = false;
    writeCsr->downloadAllocationCalled = false;

    immCmdList->latestCopyOffloadQueueIndex = DualStreamCopyOffload::copyOffloadWriteIndex;

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->synchronizeInOrderExecution(0, true));

    EXPECT_FALSE(readCsr->downloadAllocationCalled);
    EXPECT_TRUE(writeCsr->downloadAllocationCalled);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenDuplicatedCounterStorageWhenAppendingToMainReadAndWriteQueuesThenEachQueueSignalsItsOwnHostCounterSlot, IsCRI) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    preallocateCopyOffloadHostCounterSlots = false;
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
    auto &inOrderExecInfo = immCmdList->inOrderExecInfo;
    ASSERT_TRUE(inOrderExecInfo->isHostStorageDuplicated());

    constexpr auto mainSlot = DualStreamCopyOffload::mainStreamHostCounterSlot;
    constexpr auto readSlot = DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadReadIndex);
    constexpr auto writeSlot = DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadWriteIndex);

    EXPECT_TRUE(inOrderExecInfo->hasHostCounterSlot(mainSlot));
    EXPECT_FALSE(inOrderExecInfo->hasHostCounterSlot(readSlot));
    EXPECT_FALSE(inOrderExecInfo->hasHostCounterSlot(writeSlot));

    const auto deviceMem = allocDeviceMem(sizeof(copyData1));
    const auto hostMem = allocHostMem(sizeof(copyData1));
    auto cmdStream = immCmdList->getCmdContainer().getCommandStream();

    auto getHostCounterSdiSlots = [&](size_t offset) {
        std::vector<uint32_t> slots;
        GenCmdList cmdList;
        EXPECT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), (cmdStream->getUsed() - offset)));
        for (auto &it : findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end())) {
            auto storeDw = genCmdCast<MI_STORE_DATA_IMM *>(*it);
            for (uint32_t hostCounterSlot = 0; hostCounterSlot < NEO::InOrderExecInfo::maxHostCounterSlots; hostCounterSlot++) {
                if (inOrderExecInfo->hasHostCounterSlot(hostCounterSlot) && (storeDw->getAddress() == inOrderExecInfo->getBaseHostGpuAddress(hostCounterSlot))) {
                    EXPECT_EQ(getLowPart(inOrderExecInfo->getCounterValue()), storeDw->getDataDword0());
                    slots.push_back(hostCounterSlot);
                }
            }
        }
        return slots;
    };

    auto offset = cmdStream->getUsed();
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(deviceMem, hostMem, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_TRUE(inOrderExecInfo->hasHostCounterSlot(readSlot));
    EXPECT_FALSE(inOrderExecInfo->hasHostCounterSlot(writeSlot));
    EXPECT_EQ(readSlot, inOrderExecInfo->getLastSignalHostSlot());
    EXPECT_EQ(std::vector<uint32_t>{readSlot}, getHostCounterSdiSlots(offset));

    offset = cmdStream->getUsed();
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(hostMem, deviceMem, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_TRUE(inOrderExecInfo->hasHostCounterSlot(writeSlot));
    EXPECT_EQ(writeSlot, inOrderExecInfo->getLastSignalHostSlot());
    EXPECT_EQ(std::vector<uint32_t>{writeSlot}, getHostCounterSdiSlots(offset));

    EXPECT_NE(inOrderExecInfo->getBaseHostGpuAddress(mainSlot), inOrderExecInfo->getBaseHostGpuAddress(readSlot));
    EXPECT_NE(inOrderExecInfo->getBaseHostGpuAddress(mainSlot), inOrderExecInfo->getBaseHostGpuAddress(writeSlot));
    EXPECT_NE(inOrderExecInfo->getBaseHostGpuAddress(readSlot), inOrderExecInfo->getBaseHostGpuAddress(writeSlot));

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    EXPECT_EQ(mainSlot, inOrderExecInfo->getLastSignalHostSlot());

    completeHostAddress<FamilyType::gfxCoreFamily>(immCmdList.get());
    context->freeMem(deviceMem);
    context->freeMem(hostMem);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenDuplicatedCounterStorageWhenCounterBasedEventIsSignalledOnDifferentQueuesThenEventStoresHostCounterSlotOfLatestSignal, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
    auto &inOrderExecInfo = immCmdList->inOrderExecInfo;
    ASSERT_TRUE(inOrderExecInfo->isHostStorageDuplicated());

    constexpr auto writeSlot = DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadWriteIndex);

    auto eventPool = createEvents<FamilyType>(1, false);
    auto &eventHelper = events[0]->getInOrderExecEventHelper();

    const auto deviceMem = allocDeviceMem(sizeof(copyData1));
    const auto hostMem = allocHostMem(sizeof(copyData1));

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(hostMem, deviceMem, sizeof(copyData1), events[0]->toHandle(), 0, nullptr, copyParams));

    EXPECT_EQ(writeSlot, eventHelper.getHostCounterSlot());
    EXPECT_EQ(inOrderExecInfo->getBaseHostGpuAddress(writeSlot), eventHelper.getBaseHostGpuAddress());
    EXPECT_EQ(inOrderExecInfo->getBaseHostAddress(writeSlot), eventHelper.getBaseHostCpuAddress());
    EXPECT_EQ(inOrderExecInfo->getHostCounterAllocation(writeSlot), eventHelper.getHostCounterAllocation());
    EXPECT_EQ(inOrderExecInfo->getBaseDeviceAddress(), eventHelper.getBaseDeviceAddress());

    CmdListWaitEventParameters waitEventsParameters{};
    CmdListSignalEventParameters signalEventParameters{};
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendBarrier(events[0]->toHandle(), 0, nullptr, waitEventsParameters, signalEventParameters));
    EXPECT_EQ(inOrderExecInfo->getLastSignalHostSlot(), eventHelper.getHostCounterSlot());
    EXPECT_EQ(inOrderExecInfo->getBaseHostGpuAddress(inOrderExecInfo->getLastSignalHostSlot()), eventHelper.getBaseHostGpuAddress());

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams));

    EXPECT_EQ(DualStreamCopyOffload::mainStreamHostCounterSlot, eventHelper.getHostCounterSlot());
    EXPECT_EQ(inOrderExecInfo->getBaseHostGpuAddress(DualStreamCopyOffload::mainStreamHostCounterSlot), eventHelper.getBaseHostGpuAddress());

    context->freeMem(deviceMem);
    context->freeMem(hostMem);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenLatestSignalOnWriteQueueWhenCheckingInOrderCompletionThenWriteQueueHostCounterSlotIsPolled, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    ASSERT_NE(nullptr, immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex]);
    auto &inOrderExecInfo = immCmdList->inOrderExecInfo;
    ASSERT_TRUE(inOrderExecInfo->isHostStorageDuplicated());

    constexpr auto mainSlot = DualStreamCopyOffload::mainStreamHostCounterSlot;
    constexpr auto writeSlot = DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadWriteIndex);

    const auto deviceMem = allocDeviceMem(sizeof(copyData1));
    const auto hostMem = allocHostMem(sizeof(copyData1));

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(hostMem, deviceMem, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    ASSERT_EQ(writeSlot, inOrderExecInfo->getLastSignalHostSlot());

    const auto counterValue = inOrderExecInfo->getCounterValue();
    *inOrderExecInfo->getBaseHostAddress(mainSlot) = counterValue;
    *inOrderExecInfo->getBaseHostAddress(writeSlot) = counterValue - 1;

    EXPECT_TRUE(immCmdList->hasPendingInOrderWork());
    EXPECT_EQ(ZE_RESULT_NOT_READY, immCmdList->synchronizeInOrderExecution(0, true));

    immCmdList->recordStagingDependency();
    EXPECT_TRUE(immCmdList->hasPendingStagingDependency());

    *inOrderExecInfo->getBaseHostAddress(writeSlot) = counterValue;

    EXPECT_FALSE(immCmdList->hasPendingStagingDependency());
    EXPECT_FALSE(immCmdList->hasPendingInOrderWork());
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->synchronizeInOrderExecution(0, true));

    context->freeMem(deviceMem);
    context->freeMem(hostMem);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenDuplicatedCounterStorageDisabledWhenAppendingCopiesThenOnlyMainHostCounterSlotIsUsed, IsCRI) {
    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(0);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto &inOrderExecInfo = immCmdList->inOrderExecInfo;
    ASSERT_FALSE(inOrderExecInfo->isHostStorageDuplicated());

    const auto deviceMem = allocDeviceMem(sizeof(copyData1));
    const auto hostMem = allocHostMem(sizeof(copyData1));

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(deviceMem, hostMem, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(hostMem, deviceMem, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(DualStreamCopyOffload::mainStreamHostCounterSlot, inOrderExecInfo->getLastSignalHostSlot());
    for (uint32_t hostCounterSlot = 0; hostCounterSlot < NEO::InOrderExecInfo::maxHostCounterSlots; hostCounterSlot++) {
        EXPECT_FALSE(inOrderExecInfo->hasHostCounterSlot(hostCounterSlot));
    }
    EXPECT_EQ(inOrderExecInfo->getDeviceCounterAllocation()->getUnderlyingBuffer(), inOrderExecInfo->getBaseHostAddress(DualStreamCopyOffload::mainStreamHostCounterSlot));

    context->freeMem(deviceMem);
    context->freeMem(hostMem);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenImmCmdListWithoutCopyOffloadWhenAppendingCopiesThenNoAdditionalHostCounterSlotIsAllocated, IsCRI) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto &inOrderExecInfo = immCmdList->inOrderExecInfo;
    ASSERT_TRUE(inOrderExecInfo->isHostStorageDuplicated());

    const auto deviceMem = allocDeviceMem(sizeof(copyData1));
    const auto hostMem = allocHostMem(sizeof(copyData1));

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(hostMem, deviceMem, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));

    EXPECT_EQ(DualStreamCopyOffload::mainStreamHostCounterSlot, inOrderExecInfo->getLastSignalHostSlot());
    EXPECT_TRUE(inOrderExecInfo->hasHostCounterSlot(DualStreamCopyOffload::mainStreamHostCounterSlot));
    EXPECT_FALSE(inOrderExecInfo->hasHostCounterSlot(DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadReadIndex)));
    EXPECT_FALSE(inOrderExecInfo->hasHostCounterSlot(DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::copyOffloadWriteIndex)));

    context->freeMem(deviceMem);
    context->freeMem(hostMem);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenWriteQueueWhenCopyingImageToHostUsmThenReadQueueIsUsed, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ze_image_desc_t zeDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    zeDesc.type = ZE_IMAGE_TYPE_2D;
    zeDesc.width = 10;
    zeDesc.height = 10;
    zeDesc.depth = 1;
    image->initialize(device, &zeDesc);
    static_cast<MemoryAllocation *>(image->getAllocation())->overrideMemoryPool(NEO::MemoryPool::system64KBPages);
    ze_image_region_t imgRegion = {0, 0, 0, 1, 1, 1};

    const auto dst = allocHostMem(MemoryConstants::pageSize);
    const auto readTaskCount = readQueue->getTaskCount();
    const auto writeTaskCount = writeQueue->getTaskCount();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendImageCopyToMemoryExt(dst, image->toHandle(), &imgRegion, 0, 0, nullptr, 0, nullptr, copyParams));

    EXPECT_GT(readQueue->getTaskCount(), readTaskCount);
    EXPECT_EQ(writeTaskCount, writeQueue->getTaskCount());

    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenPendingInOrderCounterSignalWhenCopyingFromDeviceToHostThenCounterIsSignaledOnMainQueueAndCopyIsSubmittedToWriteQueue, IsCRI) {
    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    const auto src = allocDeviceMem(sizeof(copyData1));
    const auto dst = allocHostMem(sizeof(copyData1));
    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto readCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(readQueue->getCsr());
    auto writeCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(writeQueue->getCsr());
    immCmdList->latestOperationHasCbEventWithProfiling = true;
    const auto mainTaskCount = mainCsr->taskCount.load();
    const auto readTaskCount = readCsr->taskCount.load();
    const auto writeTaskCount = writeCsr->taskCount.load();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(mainTaskCount + 1, mainCsr->taskCount.load());
    EXPECT_EQ(readTaskCount, readCsr->taskCount.load());
    EXPECT_EQ(writeTaskCount + 1, writeCsr->taskCount.load());

    context->freeMem(src);
    context->freeMem(dst);
}

HWTEST2_F(CopyOffloadWriteEngineInOrderTests, givenStagingCopyFromDeviceToNonUsmHostPtrInMultipleChunksWhenCopyingThenAllChunksAreSubmittedToWriteQueue, IsCRI) {
    debugManager.flags.EnableCopyWithStagingBuffers.set(1);

    auto immCmdList = createImmCmdListWithOffload<FamilyType::gfxCoreFamily>();
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, writeQueue);

    constexpr size_t numChunks = 3;
    const size_t copySize = numChunks * NEO::getDefaultStagingBufferSize();
    const auto src = allocDeviceMem(copySize);
    std::vector<uint8_t> dst(copySize);
    auto readCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(readQueue->getCsr());
    auto writeCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(writeQueue->getCsr());
    const auto readTaskCount = readCsr->taskCount.load();
    const auto writeTaskCount = writeCsr->taskCount.load();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst.data(), src, copySize, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(readTaskCount, readCsr->taskCount.load());
    EXPECT_EQ(writeTaskCount + numChunks, writeCsr->taskCount.load());
    EXPECT_EQ(DualStreamCopyOffload::copyOffloadReadIndex, immCmdList->activeCopyOffloadQueueIndex);

    context->freeMem(src);
}

} // namespace ult
} // namespace L0
