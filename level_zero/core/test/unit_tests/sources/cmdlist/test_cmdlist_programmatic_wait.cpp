/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/test/unit_tests/fixtures/in_order_cmd_list_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"

#include "implicit_args.h"

namespace L0 {
namespace ult {

template <typename BaseCmdListT>
struct ProgrammaticWaitCmdList : public BaseCmdListT {
    bool canSkipImplicitInOrderDependency(CmdListKernelLaunchParams &launchParams, const Kernel &kernel) override {
        launchParams.useProgrammaticWait = dependentLaunchRequested && this->programmaticDependentLaunchEnabled && this->isProgrammaticWaitCounterReady(launchParams);
        return launchParams.useProgrammaticWait;
    }
    bool dependentLaunchRequested = true;
};

template <GFXCORE_FAMILY gfxCoreFamily>
using ProgrammaticWaitImmCmdList = ProgrammaticWaitCmdList<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>>;

template <GFXCORE_FAMILY gfxCoreFamily>
using ProgrammaticWaitRegularCmdList = ProgrammaticWaitCmdList<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>>;

struct ProgrammaticWaitCmdListTests : public ProgrammaticWaitFixture {
    void SetUp() override {
        ProgrammaticWaitFixture::SetUp();
        auto &descriptor = const_cast<NEO::KernelDescriptor &>(kernel->getKernelDescriptor());
        counterOffset = static_cast<uint16_t>(alignUp(kernel->privateState.crossThreadData.size(), sizeof(uint64_t)));
        descriptor.payloadMappings.implicitArgs.programmaticCounterAddress.stateless = counterOffset;
        descriptor.payloadMappings.implicitArgs.programmaticCounterAddress.pointerSize = sizeof(uint64_t);
        descriptor.payloadMappings.implicitArgs.programmaticCounterValue = counterOffset + sizeof(uint64_t);
        kernel->privateState.crossThreadData.resize(counterOffset + 2 * sizeof(uint64_t));
        setPatchedCounter(invalidPattern, invalidPattern);
        if (!device->getHwInfo().caps.programmaticDependentLaunchSupported) {
            GTEST_SKIP();
        }
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<ProgrammaticWaitImmCmdList<gfxCoreFamily>> createProgrammaticWaitImmCmdList() {
        auto cmdList = createImmCmdListImpl<gfxCoreFamily, ProgrammaticWaitImmCmdList<gfxCoreFamily>>(false);
        cmdList->programmaticDependentLaunchEnabled = true;
        return cmdList;
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<ProgrammaticWaitRegularCmdList<gfxCoreFamily>> createProgrammaticWaitRegularCmdList() {
        auto cmdList = makeZeUniquePtr<ProgrammaticWaitRegularCmdList<gfxCoreFamily>>();
        cmdList->initialize(device, NEO::EngineGroupType::renderCompute, ZE_COMMAND_LIST_FLAG_IN_ORDER);
        cmdList->programmaticDependentLaunchEnabled = true;
        return cmdList;
    }

    void setPatchedCounter(uint64_t address, uint64_t value) {
        memcpy_s(kernel->privateState.crossThreadData.data() + counterOffset, sizeof(uint64_t), &address, sizeof(uint64_t));
        memcpy_s(kernel->privateState.crossThreadData.data() + counterOffset + sizeof(uint64_t), sizeof(uint64_t), &value, sizeof(uint64_t));
    }

    uint64_t patchedCounterAddress() const {
        uint64_t address = 0;
        memcpy_s(&address, sizeof(address), kernel->privateState.crossThreadData.data() + counterOffset, sizeof(address));
        return address;
    }

    uint64_t patchedCounterValue() const {
        uint64_t value = 0;
        memcpy_s(&value, sizeof(value), kernel->privateState.crossThreadData.data() + counterOffset + sizeof(uint64_t), sizeof(value));
        return value;
    }

    template <typename FamilyType, typename CmdListT>
    std::vector<GenCmdList::iterator> appendConsumerAndFindCounterWaits(CmdListT &cmdList, uint64_t counterAddress, GenCmdList &commands) {
        using DefaultWalkerType = typename FamilyType::DefaultWalkerType;
        using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;

        auto cmdStream = cmdList.getCmdContainer().getCommandStream();
        auto offset = cmdStream->getUsed();
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));

        EXPECT_TRUE(CmdParse<FamilyType>::parseCommandBuffer(commands, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
        auto walkerItor = find<DefaultWalkerType *>(commands.begin(), commands.end());
        EXPECT_NE(commands.end(), walkerItor);

        std::vector<GenCmdList::iterator> counterWaits;
        for (auto &semaphore : findAll<MI_SEMAPHORE_WAIT *>(commands.begin(), walkerItor)) {
            if (NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(genCmdCast<MI_SEMAPHORE_WAIT *>(*semaphore)) == counterAddress) {
                counterWaits.push_back(semaphore);
            }
        }
        return counterWaits;
    }

    template <typename FamilyType, typename CmdListT>
    size_t appendConsumerAndCountCounterWaits(CmdListT &cmdList, uint64_t counterAddress) {
        GenCmdList commands;
        return appendConsumerAndFindCounterWaits<FamilyType>(cmdList, counterAddress, commands).size();
    }

    template <typename FamilyType, typename CmdListT>
    void appendConsumerAndVerifyCounterWait(CmdListT &cmdList, uint64_t waitValue) {
        GenCmdList commands;
        auto counterWaits = appendConsumerAndFindCounterWaits<FamilyType>(cmdList, counterAddress(cmdList), commands);
        ASSERT_EQ(1u, counterWaits.size());
        auto itor = counterWaits[0];
        if (NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(cmdList.isQwordInOrderCounter(), device->getNEODevice()->getDeviceInfo().semaphore64bCmdSupport)) {
            std::advance(itor, -2);
        }
        EXPECT_TRUE(verifyInOrderDependency<FamilyType>(itor, waitValue, counterAddress(cmdList), cmdList.isQwordInOrderCounter(), false));
    }

    template <typename CmdListT>
    bool appendProducer(CmdListT &cmdList) {
        CmdListKernelLaunchParams producerLaunchParams = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, producerLaunchParams));
        return producerLaunchParams.useProgrammaticWait;
    }

    template <typename CmdListT>
    uint64_t counterAddress(CmdListT &cmdList) {
        return cmdList.inOrderExecInfo->getBaseDeviceAddress() + cmdList.inOrderExecInfo->getAllocationOffset();
    }

    static constexpr uint64_t invalidPattern = 0xDEADBEEFDEADBEEFull;
    uint16_t counterOffset = 0;
};

HWTEST2_F(ProgrammaticWaitCmdListTests, givenAllConditionsMetWhenAppendingConsumerKernelThenCounterIsPassedToKernelAndImplicitDependencyIsSkipped, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    auto expectedAddress = counterAddress(*immCmdList);
    auto expectedValue = immCmdList->inOrderExecInfo->getCounterValue();
    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    ultCsr->storeMakeResidentAllocations = true;

    auto counterWaits = appendConsumerAndCountCounterWaits<FamilyType>(*immCmdList, expectedAddress);

    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, counterWaits);
    EXPECT_EQ(expectedAddress, patchedCounterAddress());
    EXPECT_EQ(expectedValue, patchedCounterValue());
    EXPECT_NE(0u, ultCsr->makeResidentAllocations[immCmdList->inOrderExecInfo->getDeviceCounterAllocation()]);
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenKernelWithImplicitArgsWhenPatchingProgrammaticWaitThenCounterIsWrittenToCrossThreadDataAndImplicitArgs, IsAtLeastXeHpcCore) {
    kernel->privateState.pImplicitArgs = Clonable(new NEO::ImplicitArgs());
    kernel->privateState.pImplicitArgs->initializeHeader(1);

    kernel->patchProgrammaticWait(0x12345678000, 17);

    EXPECT_EQ(0x12345678000u, patchedCounterAddress());
    EXPECT_EQ(17u, patchedCounterValue());
    EXPECT_EQ(0x12345678000u, kernel->privateState.pImplicitArgs->v1.programmaticCounterAddress);
    EXPECT_EQ(17u, kernel->privateState.pImplicitArgs->v1.programmaticCounterValue);
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenCounterSignalOfPreviousKernelPendingWhenAppendingConsumerKernelThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    debugManager.flags.EnableWalkerPostSyncSkip.set(1);
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    ASSERT_TRUE(immCmdList->isInOrderCounterSignalPending());

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenPreviousKernelSignaledTimestampEventWhenAppendingConsumerKernelThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(0);
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    auto eventPool = createEvents<FamilyType>(1, true);
    CmdListKernelLaunchParams producerLaunchParams = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, producerLaunchParams));
    ASSERT_TRUE(immCmdList->latestOperationSignaledOutsideInOrderCounter);

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenPreviousOperationSignaledOutsideInOrderCounterWithoutPendingSignalWhenAppendingConsumerKernelThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    immCmdList->latestOperationSignaledOutsideInOrderCounter = true;
    ASSERT_TRUE(immCmdList->isImplicitInOrderDependencyReplaceable(consumerLaunchParams));
    ASSERT_FALSE(immCmdList->isInOrderCounterSignalPending());

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenPreviousOperationRequiredNonWalkerInOrderCmdsChainingWhenAppendingConsumerKernelThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    immCmdList->latestOperationRequiredNonWalkerInOrderCmdsChaining = true;
    ASSERT_TRUE(immCmdList->isImplicitInOrderDependencyReplaceable(consumerLaunchParams));
    ASSERT_FALSE(immCmdList->isInOrderCounterSignalPending());

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenFirstKernelInCmdListWhenAppendingConsumerKernelThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenRegularCmdListWhenAppendingConsumerKernelThenCounterIsPassedToKernelAndImplicitDependencyIsSkipped, IsAtLeastXeHpcCore) {
    auto regularCmdList = createProgrammaticWaitRegularCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*regularCmdList);
    auto expectedAddress = counterAddress(*regularCmdList);
    auto expectedValue = regularCmdList->inOrderExecInfo->getCounterValue();

    auto counterWaits = appendConsumerAndCountCounterWaits<FamilyType>(*regularCmdList, expectedAddress);

    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, counterWaits);
    EXPECT_EQ(expectedAddress, patchedCounterAddress());
    EXPECT_EQ(expectedValue, patchedCounterValue());
    auto &residency = regularCmdList->getCmdContainer().getResidencyContainer();
    EXPECT_NE(residency.end(), std::find(residency.begin(), residency.end(), regularCmdList->inOrderExecInfo->getDeviceCounterAllocation()));
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenRegularCmdListWithKernelLaunchedWithProgrammaticWaitWhenResettingThenLatestProgrammaticWaitCounterIsCleared, IsAtLeastXeHpcCore) {
    auto regularCmdList = createProgrammaticWaitRegularCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*regularCmdList);
    EXPECT_TRUE(appendProducer(*regularCmdList));
    ASSERT_TRUE(regularCmdList->latestOperationProgrammaticWaitCounter.has_value());

    EXPECT_EQ(ZE_RESULT_SUCCESS, regularCmdList->reset());

    EXPECT_FALSE(regularCmdList->latestOperationProgrammaticWaitCounter.has_value());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenCounterPassedByDependentLaunchWhenAppendingKernelWithoutDependentLaunchThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));
    ASSERT_NE(0u, patchedCounterAddress());

    immCmdList->dependentLaunchRequested = false;
    consumerLaunchParams = {};
    auto counterWaits = appendConsumerAndCountCounterWaits<FamilyType>(*immCmdList, counterAddress(*immCmdList));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_NE(0u, counterWaits);
    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenCounterPassedByDependentLaunchWhenLaunchingKernelIndirectThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));
    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_NE(0u, patchedCounterAddress());

    auto alloc = allocDeviceMem(16384u);

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernelIndirect(kernel->toHandle(), *static_cast<ze_group_count_t *>(alloc), nullptr, 0, nullptr, false));

    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
    context->freeMem(alloc);
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenCounterPassedByDependentLaunchWhenLaunchingKernelNonUniformThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));
    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_NE(0u, patchedCounterAddress());

    CmdListNonUniformLaunchArgs launchArgs = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernelNonUniform(kernel->toHandle(), launchArgs, nullptr, 0, nullptr, false));

    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenCounterPassedByDependentLaunchWhenLaunchingMultipleKernelsIndirectThenNullCounterIsPassed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));
    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_NE(0u, patchedCounterAddress());

    auto alloc = allocDeviceMem(16384u);
    auto numLaunchArgs = static_cast<uint32_t *>(alloc);
    auto launchArgs = static_cast<ze_group_count_t *>(ptrOffset(alloc, 64));
    ze_kernel_handle_t kernelHandle = kernel->toHandle();

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchMultipleKernelsIndirect(1, &kernelHandle, numLaunchArgs, launchArgs, nullptr, 0, nullptr, false));

    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
    context->freeMem(alloc);
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenProgrammaticDependentLaunchDisabledOnCmdListWhenAppendingConsumerKernelThenCounterIsNotPatched, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    immCmdList->programmaticDependentLaunchEnabled = false;
    appendProducer(*immCmdList);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, consumerLaunchParams));
    EXPECT_EQ(invalidPattern, patchedCounterAddress());
    EXPECT_EQ(invalidPattern, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenPreviousKernelLaunchedWithProgrammaticWaitWhenAppendingConsumerKernelThenSemaphoreWaitsForCounterValueOfPreviousKernel, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    auto previousKernelCounterValue = immCmdList->inOrderExecInfo->getCounterValue();
    EXPECT_TRUE(appendProducer(*immCmdList));
    auto expectedValue = immCmdList->inOrderExecInfo->getCounterValue();

    appendConsumerAndVerifyCounterWait<FamilyType>(*immCmdList, previousKernelCounterValue);

    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(counterAddress(*immCmdList), patchedCounterAddress());
    EXPECT_EQ(expectedValue, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenRegularCmdListAndPreviousKernelLaunchedWithProgrammaticWaitWhenAppendingConsumerKernelThenSemaphoreWaitsForCounterValueOfPreviousKernel, IsAtLeastXeHpcCore) {
    auto regularCmdList = createProgrammaticWaitRegularCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*regularCmdList);
    auto previousKernelCounterValue = regularCmdList->inOrderExecInfo->getCounterValue();
    EXPECT_TRUE(appendProducer(*regularCmdList));
    auto expectedValue = regularCmdList->inOrderExecInfo->getCounterValue();

    appendConsumerAndVerifyCounterWait<FamilyType>(*regularCmdList, previousKernelCounterValue);

    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(expectedValue, patchedCounterValue());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenPreviousKernelLaunchedWithRegularWaitWhenAppendingConsumerKernelThenNoSemaphoreIsProgrammed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    immCmdList->dependentLaunchRequested = false;
    appendProducer(*immCmdList);
    immCmdList->dependentLaunchRequested = true;

    auto counterWaits = appendConsumerAndCountCounterWaits<FamilyType>(*immCmdList, counterAddress(*immCmdList));

    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, counterWaits);
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenCounterValueOfPreviousKernelAlreadyReachedWhenAppendingConsumerKernelThenNoSemaphoreIsProgrammed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    auto previousKernelCounterValue = immCmdList->inOrderExecInfo->getCounterValue();
    EXPECT_TRUE(appendProducer(*immCmdList));
    immCmdList->inOrderExecInfo->setLastWaitedCounterValue(previousKernelCounterValue, immCmdList->inOrderExecInfo->getAllocationOffset());

    auto counterWaits = appendConsumerAndCountCounterWaits<FamilyType>(*immCmdList, counterAddress(*immCmdList));

    EXPECT_TRUE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_EQ(0u, counterWaits);
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenCounterOverflowOnPreviousKernelLaunchedWithProgrammaticWaitWhenAppendingConsumerKernelThenRegularWaitIsUsed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    if (immCmdList->isQwordInOrderCounter()) {
        GTEST_SKIP();
    }
    appendProducer(*immCmdList);
    immCmdList->inOrderExecInfo->addCounterValue(std::numeric_limits<uint32_t>::max() - 2);
    immCmdList->inOrderExecInfo->setProgrammedCounterValue(immCmdList->inOrderExecInfo->getCounterValue());
    auto offsetBeforeOverflow = immCmdList->inOrderExecInfo->getAllocationOffset();
    EXPECT_TRUE(appendProducer(*immCmdList));
    ASSERT_NE(offsetBeforeOverflow, immCmdList->inOrderExecInfo->getAllocationOffset());

    auto counterWaits = appendConsumerAndCountCounterWaits<FamilyType>(*immCmdList, counterAddress(*immCmdList));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_NE(0u, counterWaits);
    EXPECT_EQ(0u, patchedCounterAddress());
    EXPECT_EQ(0u, patchedCounterValue());
    completeHostAddress<FamilyType::gfxCoreFamily, ProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>>(immCmdList.get());
}

HWTEST2_F(ProgrammaticWaitCmdListTests, givenMemoryCopyRegionOnComputeEngineBeforeConsumerKernelWhenAppendingConsumerKernelThenRegularWaitIsUsed, IsAtLeastXeHpcCore) {
    auto immCmdList = createProgrammaticWaitImmCmdList<FamilyType::gfxCoreFamily>();
    appendProducer(*immCmdList);
    auto alloc = allocDeviceMem(4096u);
    ze_copy_region_t region = {0, 0, 0, 16, 1, 1};
    CmdListMemoryCopyParams copyParams = {};
    immCmdList->dependentLaunchRequested = false;
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopyRegion(alloc, &region, 16, 0, ptrOffset(alloc, 2048), &region, 16, 0, nullptr, 0, nullptr, copyParams));
    ASSERT_FALSE(immCmdList->latestOperationIsUserKernel);
    immCmdList->dependentLaunchRequested = true;

    auto counterWaits = appendConsumerAndCountCounterWaits<FamilyType>(*immCmdList, counterAddress(*immCmdList));

    EXPECT_FALSE(consumerLaunchParams.useProgrammaticWait);
    EXPECT_NE(0u, counterWaits);
    context->freeMem(alloc);
}

} // namespace ult
} // namespace L0
