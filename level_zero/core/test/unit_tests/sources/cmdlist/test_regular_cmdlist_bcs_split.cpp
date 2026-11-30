/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/transfer_direction.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/mutable_cmdlist/mutable_cmdlist.h"
#include "level_zero/core/test/unit_tests/fixtures/in_order_cmd_list_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"

namespace L0 {
namespace ult {

struct RegularCmdListBcsSplitTests : public InOrderCmdListFixture {
    void SetUp() override {
        constexpr int32_t defaultTransferDirection = ~(1 << static_cast<int32_t>(NEO::TransferDirection::localToLocal));

        NEO::debugManager.flags.SplitBcsCopy.set(1);
        NEO::debugManager.flags.SplitBcsAggregatedEventsMode.set(1);
        NEO::debugManager.flags.SplitBcsRequiredTileCount.set(1);
        NEO::debugManager.flags.SplitBcsRequiredEnginesCount.set(numCopyEngines);
        NEO::debugManager.flags.SplitBcsMask.set(0b11110);
        NEO::debugManager.flags.SplitBcsTransferDirectionMask.set(defaultTransferDirection);

        hwInfoBackup = std::make_unique<VariableBackup<HardwareInfo>>(defaultHwInfo.get());
        defaultHwInfo->capabilityTable.blitterOperationsSupported = true;
        defaultHwInfo->featureTable.ftrBcsInfo = 0b111111111;

        InOrderCmdListFixture::SetUp();
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>> createBcsSplitRegularCmdList() {
        return createRegularCmdList<gfxCoreFamily>(true);
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    void enableRecordedBcsSplit(WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>> &cmdList) {
        if (cmdList.isBcsSplitEnabled()) {
            return;
        }

        auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;
        const bool splitSetUp = static_cast<Device *>(device)->bcsSplit->setupDevice(csr, cmdList.isCopyOnly(true), false);
        cmdList.bcsSplitMode = splitSetUp ? BcsSplitParams::BcsSplitMode::recorded : BcsSplitParams::BcsSplitMode::disabled;
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>> createBcsSplitRegularDualStreamCopyOffloadCmdList() {
        NEO::debugManager.flags.OverrideCopyOffloadMode.set(static_cast<int32_t>(CopyOffloadModes::dualStream));

        auto cmdList = createRegularCmdList<gfxCoreFamily>(false);
        cmdList->enableCopyOperationOffload();
        enableRecordedBcsSplit(*cmdList);

        return cmdList;
    }

    std::unique_ptr<VariableBackup<HardwareInfo>> hwInfoBackup;
    const uint32_t numCopyEngines = 4;
};

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenEnableBcsSplitCalledThenRecordedModeIsSet, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_EQ(BcsSplitParams::BcsSplitMode::recorded, cmdList->bcsSplitMode);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWithoutInOrderWhenEnableBcsSplitCalledThenDisabledModeIsSet, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = makeZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();

    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;

    ze_command_queue_desc_t desc = {};

    mockCmdQs.emplace_back(std::make_unique<Mock<CommandQueue>>(device, csr, &desc));

    cmdList->initialize(device, NEO::EngineGroupType::copy, 0);

    cmdList->enableBcsSplit();

    EXPECT_EQ(BcsSplitParams::BcsSplitMode::disabled, cmdList->bcsSplitMode);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenGetRegularCmdListsForSplitCalledThenCorrectCountReturned, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    auto result = cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    EXPECT_EQ(std::min(totalSize / perEngineMaxSize, bcsSplit->cmdLists.size()), result.size());

    EXPECT_GE(cmdList->subCmdListsForRecordedBcsSplit.size(), result.size());

    for (auto subCmdList : cmdList->subCmdListsForRecordedBcsSplit) {
        EXPECT_FALSE(subCmdList->isCopyOffloadEnabled());
        EXPECT_FALSE(subCmdList->isBcsSplitEnabled());
    }
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenEnsureSubCmdListsCalledMultipleTimesThenNoExtraAllocations, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    auto result1 = cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());
    size_t initialCount = cmdList->subCmdListsForRecordedBcsSplit.size();

    auto result2 = cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    EXPECT_EQ(initialCount, cmdList->subCmdListsForRecordedBcsSplit.size());
    EXPECT_EQ(result1.size(), result2.size());
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenSplitBcsForRegularCmdListDisabledWhenEnableBcsSplitCalledThenDisabledModeIsSet, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    NEO::debugManager.flags.SplitBcsForRegularCmdList.set(-1);

    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);

    cmdList->enableBcsSplit();

    EXPECT_EQ(BcsSplitParams::BcsSplitMode::recorded, cmdList->bcsSplitMode);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenGetRegularCmdListsForSplitWithSmallSizeThenSingleEngineReturned, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    constexpr size_t totalSize = 1 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    auto result = cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    EXPECT_EQ(1u, result.size());
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenPlatformWithoutAdditionalBlitPropertiesWhenEnableBcsSplitCalledThenDisabledModeIsSet, IsAtLeastXeHpcCore) {
    if (device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(true);

    cmdList->enableBcsSplit();

    EXPECT_EQ(BcsSplitParams::BcsSplitMode::disabled, cmdList->bcsSplitMode);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWithSubCmdListsWhenCloseCalledThenSubCmdListsAreClosed, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    EXPECT_FALSE(cmdList->subCmdListsForRecordedBcsSplit.empty());

    for (auto &subCmdList : cmdList->subCmdListsForRecordedBcsSplit) {
        EXPECT_FALSE(WhiteBox<L0::CommandList>::whiteboxCast(subCmdList)->closedCmdList);
    }

    cmdList->close();

    for (auto &subCmdList : cmdList->subCmdListsForRecordedBcsSplit) {
        EXPECT_TRUE(WhiteBox<L0::CommandList>::whiteboxCast(subCmdList)->closedCmdList);
    }
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenExecuteCommandListsCalledThenDispatchRecordedBcsSplitIsCalled, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    cmdList->close();

    ze_command_queue_desc_t desc = {};
    desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;

    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;

    auto mockCmdQ = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, csr, &desc);
    mockCmdQ->initialize(false, false, false);

    auto handle = cmdList->toHandle();

    for (auto i = 0u; i < cmdList->subCmdListsForRecordedBcsSplit.size(); i++) {
        EXPECT_EQ(0u, static_cast<WhiteBox<CommandList> *>(bcsSplit->cmdLists[i])->cmdQImmediate->getTaskCount());
    }
    CommandListExecutionInternalOptions internalOptions = {};
    mockCmdQ->executeCommandLists(1, &handle, nullptr, internalOptions);

    for (auto i = 0u; i < cmdList->subCmdListsForRecordedBcsSplit.size(); i++) {
        EXPECT_NE(0u, static_cast<WhiteBox<CommandList> *>(bcsSplit->cmdLists[i])->cmdQImmediate->getTaskCount());
    }
}

template <GFXCORE_FAMILY gfxCoreFamily>
struct MockCmdQueueForBcsSplitOrdering : public MockCommandQueueHw<gfxCoreFamily> {
    using MockCommandQueueHw<gfxCoreFamily>::MockCommandQueueHw;

    bool bcsSplitAlreadyDispatchedAtMigrationTime = false;
    uint32_t makeResidentAndMigrateCallCount = 0;
    BcsSplit *bcsSplitPtr = nullptr;

    void makeResidentAndMigrate(bool performMigration, const NEO::ResidencyContainer &residencyContainer) override {
        if (bcsSplitPtr) {
            for (auto &cmdList : bcsSplitPtr->cmdLists) {
                if (static_cast<WhiteBox<CommandList> *>(cmdList)->cmdQImmediate->getTaskCount() != 0) {
                    bcsSplitAlreadyDispatchedAtMigrationTime = true;
                    break;
                }
            }
        }
        makeResidentAndMigrateCallCount++;
        MockCommandQueueHw<gfxCoreFamily>::makeResidentAndMigrate(performMigration, residencyContainer);
    }
};

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenExecuteCalledThenMigrationIsPerformedBeforeDispatchingBcsSplit, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    cmdList->close();

    ze_command_queue_desc_t desc = {};
    desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;

    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;

    auto mockCmdQ = makeZeUniquePtr<MockCmdQueueForBcsSplitOrdering<FamilyType::gfxCoreFamily>>(device, csr, &desc);
    mockCmdQ->initialize(false, false, false);
    mockCmdQ->bcsSplitPtr = bcsSplit;

    auto handle = cmdList->toHandle();

    for (auto i = 0u; i < cmdList->subCmdListsForRecordedBcsSplit.size(); i++) {
        EXPECT_EQ(0u, static_cast<WhiteBox<CommandList> *>(bcsSplit->cmdLists[i])->cmdQImmediate->getTaskCount());
    }
    CommandListExecutionInternalOptions internalOptions = {};
    mockCmdQ->executeCommandLists(1, &handle, nullptr, internalOptions);

    EXPECT_GT(mockCmdQ->makeResidentAndMigrateCallCount, 0u);

    for (auto i = 0u; i < cmdList->subCmdListsForRecordedBcsSplit.size(); i++) {
        EXPECT_NE(0u, static_cast<WhiteBox<CommandList> *>(bcsSplit->cmdLists[i])->cmdQImmediate->getTaskCount());
    }

    EXPECT_FALSE(mockCmdQ->bcsSplitAlreadyDispatchedAtMigrationTime);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenResetCalledThenDestroyRecordedBcsSplitResourcesIsCalled, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    EXPECT_FALSE(cmdList->subCmdListsForRecordedBcsSplit.empty());

    cmdList->reset();

    EXPECT_TRUE(cmdList->subCmdListsForRecordedBcsSplit.empty());
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenStoreEventsForBcsSplitCalledThenEventsAreStoredCorrectly, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    auto context = Context::fromHandle(cmdList->getCmdListContext());
    auto markerEvent = bcsSplit->events.obtainForRecordedSplit(context);

    EXPECT_TRUE(markerEvent->reservedForRecordedCmdList);

    cmdList->storeEventsForBcsSplit(markerEvent);

    EXPECT_EQ(1u, cmdList->eventsForRecordedBcsSplit.size());
    EXPECT_EQ(markerEvent, cmdList->eventsForRecordedBcsSplit[0]);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWithMultipleEventsWhenDestroyCalledThenAllEventsAreReleased, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    auto context = Context::fromHandle(cmdList->getCmdListContext());

    auto markerEvent1 = bcsSplit->events.obtainForRecordedSplit(context);
    cmdList->storeEventsForBcsSplit(markerEvent1);

    auto markerEvent2 = bcsSplit->events.obtainForRecordedSplit(context);
    cmdList->storeEventsForBcsSplit(markerEvent2);

    EXPECT_EQ(2u, cmdList->eventsForRecordedBcsSplit.size());

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    EXPECT_FALSE(cmdList->subCmdListsForRecordedBcsSplit.empty());
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenBcsSplitEventsWhenObtainForRecordedSplitCalledMultipleTimesThenDifferentPackagesReturned, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    auto context = Context::fromHandle(cmdList->getCmdListContext());

    auto markerEvent1 = bcsSplit->events.obtainForRecordedSplit(context);

    auto markerEvent2 = bcsSplit->events.obtainForRecordedSplit(context);

    EXPECT_NE(markerEvent1, markerEvent2);

    cmdList->storeEventsForBcsSplit(markerEvent1);
    EXPECT_EQ(1u, cmdList->eventsForRecordedBcsSplit.size());

    EXPECT_TRUE(markerEvent1->reservedForRecordedCmdList);
    EXPECT_TRUE(markerEvent2->reservedForRecordedCmdList);

    cmdList->reset();

    EXPECT_TRUE(cmdList->eventsForRecordedBcsSplit.empty());
    EXPECT_FALSE(markerEvent1->reservedForRecordedCmdList);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenAppendMemoryCopyCalledThenSubCmdListsContainCopyOperations, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    constexpr size_t copySize = 32 * MemoryConstants::megaByte;

    void *srcPtr = nullptr;
    void *dstPtr = nullptr;

    ze_host_mem_alloc_desc_t hostDesc = {};
    context->allocHostMem(&hostDesc, copySize, 1, &srcPtr);
    context->allocHostMem(&hostDesc, copySize, 1, &dstPtr);

    CmdListMemoryCopyParams memoryCopyParams = {};
    cmdList->appendMemoryCopy(dstPtr, srcPtr, copySize, nullptr, 0, nullptr, memoryCopyParams);

    EXPECT_FALSE(cmdList->subCmdListsForRecordedBcsSplit.empty());

    for (auto &subCmdList : cmdList->subCmdListsForRecordedBcsSplit) {
        auto subCmdListImp = static_cast<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>> *>(subCmdList);
        auto commandStream = subCmdListImp->commandContainer.getCommandStream();

        GenCmdList cmdListParsed;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdListParsed, commandStream->getCpuBase(), commandStream->getUsed()));

        auto copyCommands = findAll<XY_COPY_BLT *>(cmdListParsed.begin(), cmdListParsed.end());
        EXPECT_FALSE(copyCommands.empty());
    }

    context->freeMem(srcPtr);
    context->freeMem(dstPtr);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenDispatchRecordedBcsSplitCalledThenEventsAreResetButReservedFlagIsNotCleared, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    auto ctx = Context::fromHandle(cmdList->getCmdListContext());
    auto markerEvent = bcsSplit->events.obtainForRecordedSplit(ctx);

    cmdList->storeEventsForBcsSplit(markerEvent);

    EXPECT_TRUE(markerEvent->reservedForRecordedCmdList);

    constexpr size_t copySize = 32 * MemoryConstants::megaByte;

    void *srcPtr = nullptr;
    void *dstPtr = nullptr;

    ze_host_mem_alloc_desc_t hostDesc = {};
    context->allocHostMem(&hostDesc, copySize, 1, &srcPtr);
    context->allocHostMem(&hostDesc, copySize, 1, &dstPtr);

    CmdListMemoryCopyParams memoryCopyParams = {};
    cmdList->appendMemoryCopy(dstPtr, srcPtr, copySize, nullptr, 0, nullptr, memoryCopyParams);
    cmdList->close();

    ze_command_queue_desc_t desc = {};
    desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;

    auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;

    auto mockCmdQ = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, csr, &desc);
    mockCmdQ->initialize(false, false, false);

    auto handle = cmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, mockCmdQ->executeCommandLists(1, &handle, nullptr, internalOptions));

    EXPECT_TRUE(markerEvent->reservedForRecordedCmdList);
    EXPECT_FALSE(cmdList->eventsForRecordedBcsSplit.empty());

    context->freeMem(srcPtr);
    context->freeMem(dstPtr);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWithStoredEventsWhenDestroyCalledThenReservedFlagIsCleared, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();
    [[maybe_unused]] auto packageOwnerCmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();

    auto ctx = Context::fromHandle(cmdList->getCmdListContext());
    auto markerEvent = bcsSplit->events.obtainForRecordedSplit(ctx);

    cmdList->storeEventsForBcsSplit(markerEvent);

    EXPECT_TRUE(markerEvent->reservedForRecordedCmdList);

    constexpr size_t totalSize = 32 * MemoryConstants::megaByte;
    constexpr size_t perEngineMaxSize = 8 * MemoryConstants::megaByte;

    cmdList->getRegularCmdListsForSplit(totalSize, perEngineMaxSize, bcsSplit->cmdLists.size());

    cmdList.reset();

    EXPECT_FALSE(markerEvent->reservedForRecordedCmdList);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWhenAppendMemoryCopyCalledThenMainCmdListDoesNotContainCopyCommands, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties()) {
        GTEST_SKIP();
    }

    using XY_COPY_BLT = typename FamilyType::XY_COPY_BLT;

    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();

    constexpr size_t copySize = 32 * MemoryConstants::megaByte;

    void *srcPtr = nullptr;
    void *dstPtr = nullptr;

    ze_host_mem_alloc_desc_t hostDesc = {};
    context->allocHostMem(&hostDesc, copySize, 1, &srcPtr);
    context->allocHostMem(&hostDesc, copySize, 1, &dstPtr);

    CmdListMemoryCopyParams memoryCopyParams = {};
    cmdList->appendMemoryCopy(dstPtr, srcPtr, copySize, nullptr, 0, nullptr, memoryCopyParams);

    EXPECT_FALSE(cmdList->subCmdListsForRecordedBcsSplit.empty());

    auto mainCommandStream = cmdList->commandContainer.getCommandStream();

    GenCmdList cmdListParsed;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdListParsed, mainCommandStream->getCpuBase(), mainCommandStream->getUsed()));

    auto copyCommands = findAll<XY_COPY_BLT *>(cmdListParsed.begin(), cmdListParsed.end());
    EXPECT_TRUE(copyCommands.empty());

    context->freeMem(srcPtr);
    context->freeMem(dstPtr);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenMutableCmdListWhenCreatedThenBcsSplitIsDisabled, IsAtLeastXeHpcCore) {
    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    auto mutableCmdList = L0::MCL::MutableCommandList::create(device, NEO::EngineGroupType::copy, ZE_COMMAND_LIST_FLAG_IN_ORDER, returnValue, false);
    ASSERT_NE(nullptr, mutableCmdList);

    mutableCmdList->enableBcsSplit();

    EXPECT_FALSE(mutableCmdList->isBcsSplitEnabled());

    mutableCmdList->destroy();
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularComputeCmdListWhenCreatingWithCopyOffloadHintThenRecordedSplitIsEnabled, IsAtLeastXeHpcCore) {
    if (!device->getProductHelper().useAdditionalBlitProperties() || device->getGfxCoreHelper().crossEngineCacheFlushRequired()) {
        GTEST_SKIP();
    }

    NEO::debugManager.flags.OverrideCopyOffloadMode.set(static_cast<int32_t>(CopyOffloadModes::dualStream));
    NEO::debugManager.flags.OverrideDualStreamCopyOffloadForRegularSupport.set(1);
    NEO::debugManager.flags.EnableBlitterForEnqueueOperations.set(1);

    auto isRecordedSplitEnabled = [&](ze_command_list_flags_t flags) {
        ze_command_list_desc_t cmdListDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
        cmdListDesc.flags = flags;

        ze_command_list_handle_t hCmdList = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &cmdListDesc, &hCmdList));
        auto splitMode = static_cast<WhiteBox<L0::CommandList> *>(CommandList::fromHandle(hCmdList))->bcsSplitMode;
        zeCommandListDestroy(hCmdList);

        return splitMode == BcsSplitParams::BcsSplitMode::recorded;
    };

    EXPECT_FALSE(isRecordedSplitEnabled(ZE_COMMAND_LIST_FLAG_IN_ORDER));
    EXPECT_TRUE(isRecordedSplitEnabled(ZE_COMMAND_LIST_FLAG_IN_ORDER | ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT));
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWithDualStreamCopyOffloadWhenAppendingSplitCopyThenSplitIsSynchronizedInComputeStream, IsAtLeastXeHpcCore) {
    using MI_FLUSH_DW = typename FamilyType::MI_FLUSH_DW;

    auto cmdList = createBcsSplitRegularDualStreamCopyOffloadCmdList<FamilyType::gfxCoreFamily>();
    ASSERT_EQ(BcsSplitParams::BcsSplitMode::recorded, cmdList->bcsSplitMode);

    constexpr size_t copySize = 32 * MemoryConstants::megaByte;

    void *srcPtr = nullptr;
    void *dstPtr = nullptr;

    ze_host_mem_alloc_desc_t hostDesc = {};
    context->allocHostMem(&hostDesc, copySize, 1, &srcPtr);
    context->allocHostMem(&hostDesc, copySize, 1, &dstPtr);

    CmdListMemoryCopyParams memoryCopyParams = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(dstPtr, srcPtr, copySize, nullptr, 0, nullptr, memoryCopyParams));

    EXPECT_FALSE(cmdList->subCmdListsForRecordedBcsSplit.empty());
    EXPECT_FALSE(cmdList->isCopyOffloadStreamUsed());

    auto mainCommandStream = cmdList->commandContainer.getCommandStream();

    GenCmdList cmdListParsed;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdListParsed, mainCommandStream->getCpuBase(), mainCommandStream->getUsed()));

    EXPECT_TRUE(findAll<MI_FLUSH_DW *>(cmdListParsed.begin(), cmdListParsed.end()).empty());

    context->freeMem(srcPtr);
    context->freeMem(dstPtr);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenRegularCmdListWithoutInOrderDependenciesWhenAppendingSplitCopyThenSubCopiesWaitForCounterSignaledByMainCmdList, IsAtLeastXeHpcCore) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

    auto cmdList = createBcsSplitRegularDualStreamCopyOffloadCmdList<FamilyType::gfxCoreFamily>();
    ASSERT_EQ(BcsSplitParams::BcsSplitMode::recorded, cmdList->bcsSplitMode);
    ASSERT_FALSE(cmdList->hasInOrderDependencies());

    constexpr size_t copySize = 32 * MemoryConstants::megaByte;

    void *srcPtr = nullptr;
    void *dstPtr = nullptr;

    ze_host_mem_alloc_desc_t hostDesc = {};
    context->allocHostMem(&hostDesc, copySize, 1, &srcPtr);
    context->allocHostMem(&hostDesc, copySize, 1, &dstPtr);

    CmdListMemoryCopyParams memoryCopyParams = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(dstPtr, srcPtr, copySize, nullptr, 0, nullptr, memoryCopyParams));

    ASSERT_FALSE(cmdList->subCmdListsForRecordedBcsSplit.empty());

    const bool lriRequired = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(cmdList->isQwordInOrderCounter(), device->getNEODevice()->getDeviceInfo().semaphore64bCmdSupport);
    const auto counterGpuAddress = cmdList->inOrderExecInfo->getBaseDeviceAddress() + cmdList->inOrderExecInfo->getAllocationOffset();

    for (auto &subCmdList : cmdList->subCmdListsForRecordedBcsSplit) {
        auto subCommandStream = static_cast<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>> *>(subCmdList)->commandContainer.getCommandStream();

        GenCmdList cmdListParsed;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdListParsed, subCommandStream->getCpuBase(), subCommandStream->getUsed()));

        auto itor = find<MI_SEMAPHORE_WAIT *>(cmdListParsed.begin(), cmdListParsed.end());
        ASSERT_NE(cmdListParsed.end(), itor);
        if (lriRequired) {
            std::advance(itor, -2);
        }

        EXPECT_TRUE(verifyInOrderDependency<FamilyType>(itor, cmdList->getInOrderIncrementValue(), counterGpuAddress, cmdList->isQwordInOrderCounter(), true));
    }

    context->freeMem(srcPtr);
    context->freeMem(dstPtr);
}

HWTEST2_F(RegularCmdListBcsSplitTests, givenAggregatedSignalEventWhenAppendingSplitCopyThenSignalEventIsUsedForSubCopiesOnlyWithAdditionalBlitProperties, IsAtLeastXeHpcCore) {
    auto cmdList = createBcsSplitRegularCmdList<FamilyType::gfxCoreFamily>();
    enableRecordedBcsSplit(*cmdList);
    ASSERT_EQ(BcsSplitParams::BcsSplitMode::recorded, cmdList->bcsSplitMode);

    constexpr size_t copySize = 32 * MemoryConstants::megaByte;

    void *srcPtr = nullptr;
    void *dstPtr = nullptr;

    ze_host_mem_alloc_desc_t hostDesc = {};
    context->allocHostMem(&hostDesc, copySize, 1, &srcPtr);
    context->allocHostMem(&hostDesc, copySize, 1, &dstPtr);

    const auto engineCount = static_cast<Device *>(device)->bcsSplit->cmdLists.size();
    uint64_t *eventStorage = reinterpret_cast<uint64_t *>(allocDeviceMem(sizeof(uint64_t)));
    auto signalEvent = createAggregatedEvent(engineCount, engineCount, eventStorage);

    CmdListMemoryCopyParams memoryCopyParams = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(dstPtr, srcPtr, copySize, signalEvent->toHandle(), 0, nullptr, memoryCopyParams));

    EXPECT_EQ(!cmdList->isUsingAdditionalBlitProperties(), !cmdList->eventsForRecordedBcsSplit.empty());

    context->freeMem(srcPtr);
    context->freeMem(dstPtr);
    context->freeMem(eventStorage);
}

} // namespace ult
} // namespace L0
