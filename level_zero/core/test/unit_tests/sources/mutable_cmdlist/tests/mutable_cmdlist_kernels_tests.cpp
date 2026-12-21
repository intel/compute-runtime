/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/append_operations.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/kernel_helpers.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/software_tags.h"
#include "shared/source/utilities/stackvec.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_modules_zebin.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/api/core/ze_mutable_cmdlist_api_entrypoints.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdlist/cmdlist_launch_params.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/core/source/kernel/kernel_imp.h"
#include "level_zero/core/source/kernel/kernel_mutable_state.h"
#include "level_zero/core/source/mutable_cmdlist/mutable_kernel_group.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/sources/mutable_cmdlist/fixtures/mutable_cmdlist_fixture.h"
#include "level_zero/core/test/unit_tests/sources/mutable_cmdlist/mocks/mock_variable.h"
#include "level_zero/experimental/source/graph/graph.h"

namespace L0 {
namespace ult {

using MutableCommandListKernelTest = Test<MutableCommandListFixture<false, -1>>;
using MutableCommandListKernelInOrderTest = Test<MutableCommandListFixture<true, -1>>;
using MutableCommandListKernelSWTagsTest = Test<MutableCommandListSWTagsFixture>;

namespace {
template <typename FamilyType>
size_t getAdditionalPrefetchSize(const NEO::GraphicsAllocation &allocation, size_t size, size_t offset, L0::Device &device) {
    return NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForAdditionalMemoryPrefetch(allocation, size, offset, device.getNEODevice()->getRootDeviceEnvironment());
}

template <typename FamilyType>
size_t getIsaAdditionalPrefetchSize(const L0::Kernel &kernel, L0::Device &device) {
    auto isaPrefetchSize = device.getProductHelper().getIsaPrefetchSize(kernel.getImmutableData()->getIsaSizeWithoutPadding());
    return getAdditionalPrefetchSize<FamilyType>(*kernel.getIsaAllocation(), isaPrefetchSize, kernel.getIsaOffsetInParentAllocation(), device);
}

template <typename FamilyType>
size_t getGroupAdditionalPrefetchReserve(const MCL::MutableKernelGroup &kernelGroup, size_t iohOffset, const L0::Kernel &kernelA, const L0::Kernel &kernelB, L0::Device &device) {
    return getAdditionalPrefetchSize<FamilyType>(*kernelGroup.getIohForPrefetch(), kernelGroup.getMaxAppendIndirectHeapSize(), iohOffset, device) +
           std::max(getIsaAdditionalPrefetchSize<FamilyType>(kernelA, device), getIsaAdditionalPrefetchSize<FamilyType>(kernelB, device));
}

template <typename FamilyType>
void expectAdditionalPrefetchCommands(GenCmdList::iterator &itor, const NEO::GraphicsAllocation &allocation, size_t size, size_t offset, L0::Device &device) {
    using STATE_PREFETCH = typename FamilyType::STATE_PREFETCH;

    const auto expectedCount = getAdditionalPrefetchSize<FamilyType>(allocation, size, offset, device) / sizeof(STATE_PREFETCH);
    const auto expectedAddress = alignDown(device.getNEODevice()->getGmmHelper()->decanonize(allocation.getGpuAddress()) + offset, MemoryConstants::pageSize);

    for (size_t i = 0; i < expectedCount; i++, itor++) {
        auto additionalPrefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
        ASSERT_NE(nullptr, additionalPrefetchCmd);
        EXPECT_FALSE(additionalPrefetchCmd->getKernelInstructionPrefetch());
        if (i == 0) {
            EXPECT_EQ(expectedAddress, additionalPrefetchCmd->getAddress());
        }
    }
}

template <typename FamilyType>
void expectIohAdditionalPrefetchCommands(GenCmdList::iterator &itor, const MCL::MutableKernelGroup &kernelGroup, const L0::Kernel &kernel, size_t iohOffset, L0::Device &device) {
    expectAdditionalPrefetchCommands<FamilyType>(itor, *kernelGroup.getIohForPrefetch(), kernel.getIndirectSize(), iohOffset, device);
}

template <typename FamilyType>
void expectIsaAdditionalPrefetchCommands(GenCmdList::iterator &itor, const L0::Kernel &kernel, L0::Device &device) {
    auto isaPrefetchSize = device.getProductHelper().getIsaPrefetchSize(kernel.getImmutableData()->getIsaSizeWithoutPadding());
    expectAdditionalPrefetchCommands<FamilyType>(itor, *kernel.getIsaAllocation(), isaPrefetchSize, kernel.getIsaOffsetInParentAllocation(), device);
}
} // namespace

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenNoKernelsWhenKernelIsaMutationFlagSelectedThenErrorReturned) {
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 0, nullptr, &commandId);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelIsaMutationFlagWithoutGroupCountFlagWhenGettingNextCommandIdThenErrorReturnedAndNextAppendIsNotMutable) {
    ze_mutable_command_id_exp_desc_t mutableCommandIdExpDesc = {ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_ID_EXP_DESC};
    mutableCommandIdExpDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                                    ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE |
                                    ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION;
    auto result = L0::zeCommandListGetNextCommandIdWithKernelsExp(mutableCommandList->toHandle(), &mutableCommandIdExpDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    EXPECT_EQ(0u, mutableCommandList->kernelMutations.size());
    EXPECT_EQ(0u, mutableCommandList->mutableKernelGroups.size());
    EXPECT_FALSE(mutableCommandList->nextAppendKernelMutable);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsWhenFirstAppendedAndSecondMutatedThenDataIsChangedAndCommandIsPatched) {
    using WalkerType = typename FamilyType::PorWalkerType;

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(nullptr, mutation.kernelGroup->getCurrentMutableKernel());
    EXPECT_EQ(kernel.get(), mutation.kernelGroup->getCurrentMutableKernel()->getKernel());

    auto walkerCmdBuffer = mutation.kernelGroup->getCurrentMutableKernel()->getMutableComputeWalker()->getWalkerCmdPointer();
    auto walkerCmd = reinterpret_cast<WalkerType *>(walkerCmdBuffer);

    auto kernelIsaAlloc = kernel->getIsaAllocation();
    EXPECT_EQ(kernelIsaAlloc->getGpuAddressToPatch(), walkerCmd->getInterfaceDescriptor().getKernelStartPointer());

    auto &whiteBoxAllocations = static_cast<L0::ult::WhiteBoxMutableResidencyAllocations &>(mutableCommandList->mutableAllocations);
    auto kernelIsaAllocIt = std::find_if(whiteBoxAllocations.addedAllocations.begin(),
                                         whiteBoxAllocations.addedAllocations.end(),
                                         [&kernelIsaAlloc](const L0::MCL::AllocationReference &ref) {
                                             return ref.allocation == kernelIsaAlloc;
                                         });
    EXPECT_NE(whiteBoxAllocations.addedAllocations.end(), kernelIsaAllocIt);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &this->testGroupCount;
    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(kernel2.get(), mutation.kernelGroup->getCurrentMutableKernel()->getKernel());

    kernelIsaAlloc = kernel2->getIsaAllocation();
    EXPECT_EQ(kernelIsaAlloc->getGpuAddressToPatch(), walkerCmd->getInterfaceDescriptor().getKernelStartPointer());

    kernelIsaAllocIt = std::find_if(whiteBoxAllocations.addedAllocations.begin(),
                                    whiteBoxAllocations.addedAllocations.end(),
                                    [&kernelIsaAlloc](const L0::MCL::AllocationReference &ref) {
                                        return ref.allocation == kernelIsaAlloc;
                                    });
    EXPECT_NE(whiteBoxAllocations.addedAllocations.end(), kernelIsaAllocIt);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelGroupCommandWhenGettingCurrentGroupKernelThenAppendedKernelAndThenMutatedKernelIsReturned) {
    this->mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = this->mutableCommandList->getNextCommandId(&this->mutableCommandIdDesc, 2, this->kernelMutationGroup, &this->commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = this->mutableCommandList->appendLaunchKernel(this->kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = this->mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(this->kernel.get(), this->mutableCommandList->getCurrentGroupKernel(this->commandId));

    result = this->mutableCommandList->updateMutableCommandKernels(1, &this->commandId, &this->kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(this->kernel2.get(), this->mutableCommandList->getCurrentGroupKernel(this->commandId));
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsWithSignalEventWhenFirstAppendedAndSecondMutatedThenPostSyncIsPreserved) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto kernelIsaAddress = kernel->getIsaAllocation()->getGpuAddress();

    auto kernel2IsaAddress = kernelIsaAddress + 0x20000;
    static_cast<NEO::MockGraphicsAllocation *>(kernel2->getIsaAllocation())->gpuAddress = kernel2IsaAddress;

    auto event = createTestEvent(false, false, false, false, false);
    auto eventAddress = event->getGpuAddress(this->device);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags | ZE_MUTABLE_COMMAND_EXT_FLAG_SIGNAL_EVENT | ZE_MUTABLE_COMMAND_EXT_FLAG_GLOBAL_OFFSET;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, event->toHandle(), 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(nullptr, mutation.kernelGroup->getCurrentMutableKernel());

    auto walkerCmdBuffer = mutation.kernelGroup->getCurrentMutableKernel()->getMutableComputeWalker()->getWalkerCmdPointer();
    auto walkerCmd = reinterpret_cast<WalkerType *>(walkerCmdBuffer);

    auto walkerPostSyncAddress = NEO::UnitTestHelper<FamilyType>::getWalkerActivePostSyncAddress(walkerCmd);
    EXPECT_EQ(eventAddress, walkerPostSyncAddress);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    walkerCmdBuffer = mutation.kernelGroup->getCurrentMutableKernel()->getMutableComputeWalker()->getWalkerCmdPointer();
    walkerCmd = reinterpret_cast<WalkerType *>(walkerCmdBuffer);

    walkerPostSyncAddress = NEO::UnitTestHelper<FamilyType>::getWalkerActivePostSyncAddress(walkerCmd);
    EXPECT_EQ(eventAddress, walkerPostSyncAddress);

    // kernel ISA will be updated after mandatory group count mutation
    EXPECT_EQ(kernelIsaAddress, walkerCmd->getInterfaceDescriptor().getKernelStartPointer());

    ze_group_count_t mutatedGroupCount = {8, 2, 1};
    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    // kernel 2 isa set
    EXPECT_EQ(kernel2IsaAddress, walkerCmd->getInterfaceDescriptor().getKernelStartPointer());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelInOrderTest,
            givenTwoKernelsWithSignalCbEventWhenFirstAppendedAndSecondMutatedThenMutableWalkerPostSyncPreserved) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto event = createTestEvent(true, false, false, false, false);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags | ZE_MUTABLE_COMMAND_EXT_FLAG_SIGNAL_EVENT | ZE_MUTABLE_COMMAND_EXT_FLAG_GLOBAL_OFFSET;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, event->toHandle(), 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    uint64_t eventAddress = event->getInOrderExecEventHelper().getBaseDeviceAddress() + event->getInOrderExecEventHelper().getEventData()->counterOffset;
    if (event->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        auto offset = ptrDiff(event->getInOrderExecEventHelper().getBaseHostCpuAddress(), event->getInOrderExecEventHelper().getHostCounterAllocation()->getUnderlyingBuffer());
        eventAddress = event->getInOrderExecEventHelper().getHostCounterAllocation()->getGpuAddress() + offset;
    }

    ASSERT_NE(nullptr, mutation.kernelGroup->getCurrentMutableKernel());

    auto walkerCmdBuffer = mutation.kernelGroup->getCurrentMutableKernel()->getMutableComputeWalker()->getWalkerCmdPointer();
    auto walkerCmd = reinterpret_cast<WalkerType *>(walkerCmdBuffer);

    auto walkerPostSyncAddress = NEO::UnitTestHelper<FamilyType>::getWalkerActivePostSyncAddress(walkerCmd);
    EXPECT_EQ(eventAddress, walkerPostSyncAddress);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    walkerCmdBuffer = mutation.kernelGroup->getCurrentMutableKernel()->getMutableComputeWalker()->getWalkerCmdPointer();
    walkerCmd = reinterpret_cast<WalkerType *>(walkerCmdBuffer);

    walkerPostSyncAddress = NEO::UnitTestHelper<FamilyType>::getWalkerActivePostSyncAddress(walkerCmd);
    EXPECT_EQ(eventAddress, walkerPostSyncAddress);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenGraphInstantiationTargetWithMutableBufferArgumentWhenClosedThenBufferAllocationIsBoundInDefaultContext) {
    void *usm = allocateUsm(4096);
    ASSERT_NE(nullptr, usm);
    auto usmAllocation = getUsmAllocation(usm);

    resizeKernelArg(1);
    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernelAllMask);
    EXPECT_EQ(ZE_RESULT_SUCCESS, kernel->setArgBuffer(0, sizeof(void *), &usm));

    mutableCommandList->base->setIsGraphInstantiationTarget(true);
    ze_mutable_command_id_exp_desc_t mutableCommandIdExpDesc = {ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_ID_EXP_DESC};
    mutableCommandIdExpDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS;
    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->getNextCommandId(&mutableCommandIdExpDesc, 2, kernelMutationGroup, &commandId));
    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams));

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->close());

    EXPECT_TRUE(memoryManager->isBoundInDefaultContext(usmAllocation));
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsWithBufferArgumentsWhenFirstAppendedAndSecondMutatedThenBufferResidencyIsChanged) {

    void *usm1 = allocateUsm(4096);
    ASSERT_NE(nullptr, usm1);
    auto usm1Allocation = getUsmAllocation(usm1);
    void *usm2 = allocateUsm(4096);
    ASSERT_NE(nullptr, usm2);
    auto usm2Allocation = getUsmAllocation(usm2);

    // set kernel arg 0 => buffer
    resizeKernelArg(1);
    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernelAllMask);

    auto result = kernel->setArgBuffer(0, sizeof(void *), &usm1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_command_id_exp_desc_t mutableCommandIdExpDesc = {ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_ID_EXP_DESC};
    mutableCommandIdExpDesc.flags = ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_ARGUMENTS |
                                    ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_COUNT |
                                    ZE_MUTABLE_COMMAND_EXP_FLAG_GROUP_SIZE |
                                    ZE_MUTABLE_COMMAND_EXP_FLAG_KERNEL_INSTRUCTION;
    result = L0::zeCommandListGetNextCommandIdWithKernelsExp(mutableCommandList->toHandle(), &mutableCommandIdExpDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    auto &whiteBoxAllocations = static_cast<L0::ult::WhiteBoxMutableResidencyAllocations &>(mutableCommandList->mutableAllocations);
    auto usmAllocIt = std::find_if(whiteBoxAllocations.addedAllocations.begin(),
                                   whiteBoxAllocations.addedAllocations.end(),
                                   [&usm1Allocation](const L0::MCL::AllocationReference &ref) {
                                       return ref.allocation == usm1Allocation;
                                   });
    EXPECT_NE(whiteBoxAllocations.addedAllocations.end(), usmAllocIt);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_commands_exp_desc_t mutableCommandsExpDesc = {ZE_STRUCTURE_TYPE_MUTABLE_COMMANDS_EXP_DESC};
    ze_mutable_kernel_argument_exp_desc_t kernelBufferArg = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXP_DESC};
    mutableCommandsExpDesc.pNext = &kernelBufferArg;

    kernelBufferArg.argIndex = 0;
    kernelBufferArg.argSize = sizeof(void *);
    kernelBufferArg.commandId = commandId;
    kernelBufferArg.pArgValue = &usm2;

    result = L0::zeCommandListUpdateMutableCommandsExp(mutableCommandList->toHandle(), &mutableCommandsExpDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    usmAllocIt = std::find_if(whiteBoxAllocations.addedAllocations.begin(),
                              whiteBoxAllocations.addedAllocations.end(),
                              [&usm2Allocation](const L0::MCL::AllocationReference &ref) {
                                  return ref.allocation == usm2Allocation;
                              });
    EXPECT_NE(whiteBoxAllocations.addedAllocations.end(), usmAllocIt);

    bool poolAllocations = (usm1Allocation == usm2Allocation);
    if (poolAllocations == false) {
        usmAllocIt = std::find_if(whiteBoxAllocations.addedAllocations.begin(),
                                  whiteBoxAllocations.addedAllocations.end(),
                                  [&usm1Allocation](const L0::MCL::AllocationReference &ref) {
                                      return ref.allocation == usm1Allocation;
                                  });
        EXPECT_EQ(whiteBoxAllocations.addedAllocations.end(), usmAllocIt);
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsWithBufferAndSlmArgumentsWhenFirstAppendedAsNullSurfaceAndSecondMutatedThenFirstKernelBufferVariableIsNulled) {

    void *usm2 = allocateUsm(4096);
    ASSERT_NE(nullptr, usm2);
    auto usm2Allocation = getUsmAllocation(usm2);
    size_t slm2Size = 1024;

    // set kernel arg 0, 1 => buffer, slm
    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernelAllMask);
    prepareKernelArg(1, L0::MCL::VariableType::slmBuffer, kernelAllMask);

    auto result = kernel->setArgBuffer(0, sizeof(void *), nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel->setArgSlm(1, 0, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto kernel1BufferVariables = getVariableList(commandId, L0::MCL::VariableType::buffer, kernel.get());
    ASSERT_EQ(1u, kernel1BufferVariables.size());
    auto kernel1BufferVariable = kernel1BufferVariables[0];

    void *expectedArgValue = reinterpret_cast<void *>(undefined<size_t>);
    EXPECT_EQ(expectedArgValue, kernel1BufferVariable->getDesc().argValue);
    EXPECT_EQ(nullptr, kernel1BufferVariable->getDesc().bufferAlloc);
    EXPECT_EQ(undefined<uint64_t>, kernel1BufferVariable->getDesc().bufferGpuAddress);

    auto kernel1SlmVariables = getVariableList(commandId, L0::MCL::VariableType::slmBuffer, kernel.get());
    ASSERT_EQ(1u, kernel1SlmVariables.size());
    auto kernel1SlmVariable = kernel1SlmVariables[0];

    EXPECT_EQ(expectedArgValue, kernel1SlmVariable->getDesc().argValue);
    EXPECT_EQ(nullptr, kernel1SlmVariable->getDesc().bufferAlloc);
    EXPECT_EQ(undefined<uint64_t>, kernel1SlmVariable->getDesc().bufferGpuAddress);

    ze_mutable_kernel_argument_ext_desc_t kernelBufferArg = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    mutableCommandsDesc.pNext = &kernelBufferArg;

    kernelBufferArg.argIndex = 0;
    kernelBufferArg.argSize = sizeof(void *);
    kernelBufferArg.commandId = commandId;
    kernelBufferArg.pArgValue = &usm2;

    ze_mutable_kernel_argument_ext_desc_t kernelSlmArg = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    kernelBufferArg.pNext = &kernelSlmArg;

    kernelSlmArg.argIndex = 1;
    kernelSlmArg.argSize = slm2Size;
    kernelSlmArg.commandId = commandId;
    kernelSlmArg.pArgValue = nullptr;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &whiteBoxAllocations = static_cast<L0::ult::WhiteBoxMutableResidencyAllocations &>(mutableCommandList->mutableAllocations);
    auto usmAllocIt = std::find_if(whiteBoxAllocations.addedAllocations.begin(),
                                   whiteBoxAllocations.addedAllocations.end(),
                                   [&usm2Allocation](const L0::MCL::AllocationReference &ref) {
                                       return ref.allocation == usm2Allocation;
                                   });
    EXPECT_NE(whiteBoxAllocations.addedAllocations.end(), usmAllocIt);

    auto kernel2BufferVariables = getVariableList(commandId, L0::MCL::VariableType::buffer, kernel2.get());
    ASSERT_EQ(1u, kernel2BufferVariables.size());
    auto kernel2BufferVariable = kernel2BufferVariables[0];

    EXPECT_EQ(usm2Allocation, kernel2BufferVariable->getDesc().bufferAlloc);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsWithBufferAndImageArgumentsWhenMutatingKernelsThenImageArgumentIsNotReset) {

    // set kernel arg 0, 1 => buffer, image
    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernelAllMask);

    NEO::ArgDescriptor kernelArgImage = {NEO::ArgDescriptor::argTImage};
    mockKernelImmData->kernelDescriptor->payloadMappings.explicitArgs[1] = kernelArgImage;
    mockKernelImmData2->kernelDescriptor->payloadMappings.explicitArgs[1] = kernelArgImage;

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);
    for (auto &mutableKernel : mutation.kernelGroup->getKernelsInGroup()) {
        ASSERT_EQ(2u, mutableKernel->getKernelVariables().kernelArguments.size());
        // image at index 1
        EXPECT_EQ(nullptr, mutableKernel->getKernelVariables().kernelArguments[1].kernelArgumentVariable);
    }

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsOneWithBiggerPayloadSizeWhenFirstAppendedWithSmallerAndSecondMutatedThenBiggerPayloadSizeConsumedAsReserveAtAppendTime) {
    constexpr uint32_t kernel2CrossThreadInitSize = 2 * crossThreadInitSize;

    mockKernelImmData2->kernelDescriptor->kernelAttributes.crossThreadDataSize = kernel2CrossThreadInitSize;
    mockKernelImmData2->crossThreadDataSize = kernel2CrossThreadInitSize;
    mockKernelImmData2->crossThreadDataTemplate.reset(new uint8_t[kernel2CrossThreadInitSize]);
    kernel2->privateState.crossThreadData.resize(kernel2CrossThreadInitSize, 0x0);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    size_t totalPayloadConsumedSize = kernel2CrossThreadInitSize + mutableCommandList->maxPerThreadDataSize;
    totalPayloadConsumedSize += kernel2->getPerThreadDataSizeForWholeThreadGroup();
    totalPayloadConsumedSize = alignUp(totalPayloadConsumedSize, mutableCommandList->iohAlignment);

    void *usm1 = allocateUsm(4096);
    ASSERT_NE(nullptr, usm1);
    void *usm2 = allocateUsm(4096);
    ASSERT_NE(nullptr, usm2);

    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernel1Bit);
    prepareKernelArg(1, L0::MCL::VariableType::buffer, kernel1Bit);

    // make sure kernel 2 offsets are bigger than cross thread data size of kernel 1
    this->crossThreadOffset = crossThreadInitSize + 8;

    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernel2Bit);
    prepareKernelArg(1, L0::MCL::VariableType::buffer, kernel2Bit);

    auto result = kernel->setArgBuffer(0, sizeof(void *), nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel->setArgBuffer(1, sizeof(void *), nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_EQ(kernel2CrossThreadInitSize + kernel2->getPerThreadDataSizeForWholeThreadGroup(), mutation.kernelGroup->getMaxAppendIndirectHeapSize());

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedPayloadSize = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::HeapType::indirectObject)->getUsed();
    EXPECT_EQ(totalPayloadConsumedSize, usedPayloadSize);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_kernel_argument_ext_desc_t kernelBufferArg1 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    mutableCommandsDesc.pNext = &kernelBufferArg1;

    kernelBufferArg1.argIndex = 0;
    kernelBufferArg1.argSize = sizeof(void *);
    kernelBufferArg1.commandId = commandId;
    kernelBufferArg1.pArgValue = &usm1;

    ze_mutable_kernel_argument_ext_desc_t kernelBufferArg2 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    kernelBufferArg1.pNext = &kernelBufferArg2;

    kernelBufferArg2.argIndex = 1;
    kernelBufferArg2.argSize = sizeof(void *);
    kernelBufferArg2.commandId = commandId;
    kernelBufferArg2.pArgValue = &usm2;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto kernel2BufferVariables = getVariableList(commandId, L0::MCL::VariableType::buffer, kernel2.get());
    ASSERT_EQ(2u, kernel2BufferVariables.size());

    auto bufferVarArg1 = kernel2BufferVariables[0];
    auto gpuVa1PatchFullAddress = reinterpret_cast<void *>(bufferVarArg1->getBufferUsages().statelessWithoutOffset[0]);

    auto bufferVarArg2 = kernel2BufferVariables[1];
    auto gpuVa2PatchFullAddress = reinterpret_cast<void *>(bufferVarArg2->getBufferUsages().statelessWithoutOffset[0]);

    uint64_t usmPatchAddressValue = 0;
    memcpy(&usmPatchAddressValue, gpuVa1PatchFullAddress, sizeof(uint64_t));
    EXPECT_EQ(reinterpret_cast<uint64_t>(usm1), usmPatchAddressValue);

    memcpy(&usmPatchAddressValue, gpuVa2PatchFullAddress, sizeof(uint64_t));
    EXPECT_EQ(reinterpret_cast<uint64_t>(usm2), usmPatchAddressValue);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelGroupWhenNextCommandIdCalledThenSetMaxIsaSize) {
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    ze_kernel_handle_t kernels[2] = {kernel->toHandle(), kernel2->toHandle()};

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernels, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    auto maxIsaSize = std::max(kernel->getImmutableData()->getIsaSizeWithoutPadding(), kernel2->getImmutableData()->getIsaSizeWithoutPadding());

    EXPECT_EQ(maxIsaSize, mutation.kernelGroup->getMaxIsaSize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelGroupWithInvalidViewKernelWhenAppendingPrimaryKernelThenErrorIsReturned) {
    this->mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = this->mutableCommandList->getNextCommandId(&this->mutableCommandIdDesc, 2, this->kernelMutationGroup, &this->commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->mockKernelImmData2->kernelDescriptor->kernelAttributes.flags.isInvalid = true;
    result = this->mutableCommandList->appendLaunchKernel(this->kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsWithCompatibleKernelFlagsWhenProvidingKernelsToGroupThenErrorReturned) {
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.requiresImplicitArgs = true;
    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_KERNEL_ATTRIBUTE_VALUE, result);

    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.requiresImplicitArgs = false;
    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.usesPrintf = true;
    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_KERNEL_ATTRIBUTE_VALUE, result);

    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.usesPrintf = false;
    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.useStackCalls = true;
    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_KERNEL_ATTRIBUTE_VALUE, result);

    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.useStackCalls = false;
    this->module->allocatePrivateMemoryPerDispatch = true;
    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_KERNEL_ATTRIBUTE_VALUE, result);
}

HWTEST2_F(MutableCommandListKernelTest,
          givenPrefetchEnabledWhenAppendCalledThenSetAllRequiredParams,
          IsAtLeastXeHpcCore) {
    using STATE_PREFETCH = typename FamilyType::STATE_PREFETCH;
    using MI_NOOP = typename FamilyType::MI_NOOP;
    debugManager.flags.EnableMemoryPrefetch.set(1);
    mutableCommandIdDesc.flags = ZE_MUTABLE_COMMAND_EXT_FLAG_KERNEL_INSTRUCTION | ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_COUNT;

    auto ioh = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::IndirectHeapType::indirectObject);
    ioh->getSpace(MemoryConstants::cacheLineSize);

    ze_kernel_handle_t kernels[2] = {kernel->toHandle(), kernel2->toHandle()};

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernels, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_EQ(ZE_RESULT_SUCCESS,
              mutableCommandList->appendLaunchKernel(kernel->toHandle(), this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams));
    mutableCommandList->close();

    auto &prefetchPatch = mutation.kernelGroup->getPrefetchCmd();
    ASSERT_NE(nullptr, mutation.kernelGroup->getIohForPrefetch());

    uint32_t expectedIohPrefetchSize = alignUp(kernel->getIndirectSize(), MemoryConstants::cacheLineSize);
    size_t expectedIohPrefetchPadding =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(mutation.kernelGroup->getMaxAppendIndirectHeapSize() - expectedIohPrefetchSize,
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());

    auto &productHelper = this->device->getProductHelper();
    auto maxIsaSize = productHelper.getIsaPrefetchSize(mutation.kernelGroup->getMaxIsaSize());

    uint32_t expectedIsaPrefetchSize = productHelper.getIsaPrefetchSize(kernel->getImmutableData()->getIsaSizeWithoutPadding());
    size_t expectedIsaPrefetchPadding =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(maxIsaSize - expectedIsaPrefetchSize,
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, prefetchPatch.pDestination, prefetchPatch.patchSize));

    auto gmmHelper = device->getNEODevice()->getGmmHelper();

    auto itor = cmdList.begin();

    expectIohAdditionalPrefetchCommands<FamilyType>(itor, *mutation.kernelGroup, *kernel, prefetchPatch.offset, *device);

    auto prefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, prefetchCmd);
    EXPECT_EQ(expectedIohPrefetchSize / MemoryConstants::cacheLineSize, prefetchCmd->getPrefetchSize());
    EXPECT_EQ(gmmHelper->decanonize(mutation.kernelGroup->getIohForPrefetch()->getGpuAddress()) + prefetchPatch.offset,
              prefetchCmd->getAddress());
    itor++;

    for (size_t i = 0; i < expectedIohPrefetchPadding; i += sizeof(MI_NOOP)) {
        auto noopCmd = genCmdCast<MI_NOOP *>(*itor);
        ASSERT_NE(nullptr, noopCmd);
        itor++;
    }

    expectIsaAdditionalPrefetchCommands<FamilyType>(itor, *kernel, *device);

    auto isaPrefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, isaPrefetchCmd);
    EXPECT_EQ(expectedIsaPrefetchSize / MemoryConstants::cacheLineSize, isaPrefetchCmd->getPrefetchSize());
    EXPECT_EQ(gmmHelper->decanonize(kernel->getIsaAllocation()->getGpuAddress()), isaPrefetchCmd->getAddress());
    itor++;

    for (size_t i = 0; i < expectedIsaPrefetchPadding; i += sizeof(MI_NOOP)) {
        auto noopCmd = genCmdCast<MI_NOOP *>(*itor);
        ASSERT_NE(nullptr, noopCmd);
        itor++;
    }
}

HWTEST2_F(MutableCommandListKernelTest,
          givenPrefetchEnabledWhenAppendingKernelThenEnsureEnoughSpace,
          IsAtLeastXeHpcCore) {
    debugManager.flags.EnableMemoryPrefetch.set(1);
    mutableCommandIdDesc.flags = ZE_MUTABLE_COMMAND_EXT_FLAG_KERNEL_INSTRUCTION | ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_COUNT;

    ze_kernel_handle_t kernels[2] = {kernel->toHandle(), kernel2->toHandle()};

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernels, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    auto requiredSize = NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(mutation.kernelGroup->getMaxAppendIndirectHeapSize(), device->getNEODevice()->getRootDeviceEnvironment()) +
                        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(mutation.kernelGroup->getMaxIsaSize(), device->getNEODevice()->getRootDeviceEnvironment());

    auto cmdStream = mutableCommandList->getBase()->getCmdContainer().getCommandStream();
    cmdStream->getSpace(cmdStream->getAvailableSpace() - (requiredSize - 1));

    auto oldCmdBuffer = cmdStream->getGraphicsAllocation();

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->appendLaunchKernel(kernel->toHandle(), this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams));
    mutableCommandList->close();

    EXPECT_NE(oldCmdBuffer, cmdStream->getGraphicsAllocation());

    auto &prefetchCmdToPatch = mutation.kernelGroup->getPrefetchCmd();
    EXPECT_EQ(cmdStream->getCpuBase(), prefetchCmdToPatch.pDestination);
}

HWTEST2_F(MutableCommandListKernelTest,
          givenPrefetchEnabledWhenMutatingThenSetAllRequiredParams,
          IsAtLeastXeHpcCore) {
    using STATE_PREFETCH = typename FamilyType::STATE_PREFETCH;
    using MI_NOOP = typename FamilyType::MI_NOOP;
    debugManager.flags.EnableMemoryPrefetch.set(1);
    mutableCommandIdDesc.flags = ZE_MUTABLE_COMMAND_EXT_FLAG_KERNEL_INSTRUCTION | ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_COUNT;

    auto ioh = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::IndirectHeapType::indirectObject);
    ioh->getSpace(MemoryConstants::cacheLineSize);

    ze_kernel_handle_t kernels[2] = {kernel->toHandle(), kernel2->toHandle()};

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernels, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_EQ(ZE_RESULT_SUCCESS,
              mutableCommandList->appendLaunchKernel(kernel->toHandle(), this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams));
    mutableCommandList->close();

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernels[1]));
    mutableCommandList->close();

    auto &prefetchPatch = mutation.kernelGroup->getPrefetchCmd();

    ASSERT_NE(nullptr, mutation.kernelGroup->getIohForPrefetch());

    auto groupMaxIsaSizeToPrefetch = this->device->getProductHelper().getIsaPrefetchSize(mutation.kernelGroup->getMaxIsaSize());

    auto expectedMaxSize =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(mutation.kernelGroup->getMaxAppendIndirectHeapSize(),
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment()) +
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(groupMaxIsaSizeToPrefetch,
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());

    auto expectedIohPrefetchSize =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(kernel2->getIndirectSize(),
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());
    auto expectedIsaPrefetchSize =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(kernel2->getImmutableData()->getIsaSizeWithoutPadding(),
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());
    expectedMaxSize += getGroupAdditionalPrefetchReserve<FamilyType>(*mutation.kernelGroup, prefetchPatch.offset, *kernel, *kernel2, *device);
    auto expectedPrefetchSize = expectedIohPrefetchSize + expectedIsaPrefetchSize +
                                getAdditionalPrefetchSize<FamilyType>(*mutation.kernelGroup->getIohForPrefetch(), kernel2->getIndirectSize(), prefetchPatch.offset, *device) +
                                getIsaAdditionalPrefetchSize<FamilyType>(*kernel2, *device);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, prefetchPatch.pDestination, prefetchPatch.patchSize));

    auto itor = cmdList.begin();

    auto gmmHelper = device->getNEODevice()->getGmmHelper();

    expectIohAdditionalPrefetchCommands<FamilyType>(itor, *mutation.kernelGroup, *kernel2, prefetchPatch.offset, *device);

    auto prefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, prefetchCmd);

    uint32_t prefetchSize =
        static_cast<uint32_t>(alignUp(kernel2->getIndirectSize(), MemoryConstants::cacheLineSize) / MemoryConstants::cacheLineSize);

    EXPECT_EQ(prefetchSize, prefetchCmd->getPrefetchSize());
    EXPECT_EQ(gmmHelper->decanonize(mutation.kernelGroup->getIohForPrefetch()->getGpuAddress()) + prefetchPatch.offset,
              prefetchCmd->getAddress());
    itor++;

    prefetchSize =
        static_cast<uint32_t>(alignUp(kernel2->getImmutableData()->getIsaSizeWithoutPadding(), MemoryConstants::cacheLineSize) / MemoryConstants::cacheLineSize);

    expectIsaAdditionalPrefetchCommands<FamilyType>(itor, *kernel2, *device);

    auto isaPrefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, isaPrefetchCmd);
    EXPECT_EQ(prefetchSize, isaPrefetchCmd->getPrefetchSize());
    EXPECT_EQ(gmmHelper->decanonize(kernel2->getIsaAllocation()->getGpuAddress()), isaPrefetchCmd->getAddress());
    itor++;

    size_t paddingSize = 0;
    if (expectedMaxSize > expectedPrefetchSize) {
        paddingSize = expectedMaxSize - expectedPrefetchSize;
    }

    for (size_t i = 0; i < paddingSize; i += sizeof(MI_NOOP)) {
        auto noopCmd = genCmdCast<MI_NOOP *>(*itor);
        ASSERT_NE(nullptr, noopCmd);
        itor++;
    }
}

HWTEST2_F(MutableCommandListKernelTest,
          givenPrefetchEnabledWithBigIsaPrefetchLimitWhenAppendingBigIsaKernelAndMutatingIntoSmallThenSetPrefetchCorrectlyAndNoopPadding,
          IsAtLeastXeHpcCore) {
    using STATE_PREFETCH = typename FamilyType::STATE_PREFETCH;
    using MI_NOOP = typename FamilyType::MI_NOOP;
    debugManager.flags.EnableMemoryPrefetch.set(1);
    debugManager.flags.LimitIsaPrefetchSize.set(static_cast<uint32_t>(256 * MemoryConstants::kiloByte));
    mutableCommandIdDesc.flags = ZE_MUTABLE_COMMAND_EXT_FLAG_KERNEL_INSTRUCTION | ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_COUNT;

    prepareBigIsaKernel();

    auto ioh = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::IndirectHeapType::indirectObject);
    ioh->getSpace(MemoryConstants::cacheLineSize);

    ze_kernel_handle_t kernels[2] = {kernelBigIsaHandle, kernel2Handle};

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernels, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->appendLaunchKernel(kernelBigIsaHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams));
    mutableCommandList->close();

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle));
    mutableCommandList->close();

    auto &prefetchPatch = mutation.kernelGroup->getPrefetchCmd();

    ASSERT_NE(nullptr, mutation.kernelGroup->getIohForPrefetch());

    auto groupMaxIsaSizeToPrefetch = this->device->getProductHelper().getIsaPrefetchSize(mutation.kernelGroup->getMaxIsaSize());

    auto expectedMaxSize =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(mutation.kernelGroup->getMaxAppendIndirectHeapSize(),
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment()) +
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(groupMaxIsaSizeToPrefetch,
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());

    auto expectedIohPrefetchSize =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(kernel2->getIndirectSize(),
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());
    auto expectedIsaPrefetchSize =
        NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(kernel2->getImmutableData()->getIsaSizeWithoutPadding(),
                                                                        this->device->getNEODevice()->getRootDeviceEnvironment());
    expectedMaxSize += getGroupAdditionalPrefetchReserve<FamilyType>(*mutation.kernelGroup, prefetchPatch.offset, *kernelBigIsa, *kernel2, *device);
    auto expectedPrefetchSize = expectedIohPrefetchSize + expectedIsaPrefetchSize +
                                getAdditionalPrefetchSize<FamilyType>(*mutation.kernelGroup->getIohForPrefetch(), kernel2->getIndirectSize(), prefetchPatch.offset, *device) +
                                getIsaAdditionalPrefetchSize<FamilyType>(*kernel2, *device);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, prefetchPatch.pDestination, prefetchPatch.patchSize));

    auto itor = cmdList.begin();

    auto gmmHelper = device->getNEODevice()->getGmmHelper();

    expectIohAdditionalPrefetchCommands<FamilyType>(itor, *mutation.kernelGroup, *kernel2, prefetchPatch.offset, *device);

    auto prefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, prefetchCmd);

    uint32_t prefetchSize = static_cast<uint32_t>(alignUp(kernel2->getIndirectSize(), MemoryConstants::cacheLineSize) / MemoryConstants::cacheLineSize);

    EXPECT_EQ(prefetchSize, prefetchCmd->getPrefetchSize());
    EXPECT_EQ(gmmHelper->decanonize(mutation.kernelGroup->getIohForPrefetch()->getGpuAddress()) + prefetchPatch.offset, prefetchCmd->getAddress());
    itor++;

    prefetchSize = static_cast<uint32_t>(alignUp(kernel2->getImmutableData()->getIsaSizeWithoutPadding(), MemoryConstants::cacheLineSize) / MemoryConstants::cacheLineSize);

    expectIsaAdditionalPrefetchCommands<FamilyType>(itor, *kernel2, *device);

    auto isaPrefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, isaPrefetchCmd);
    EXPECT_EQ(prefetchSize, isaPrefetchCmd->getPrefetchSize());
    EXPECT_EQ(gmmHelper->decanonize(kernel2->getIsaAllocation()->getGpuAddress()), isaPrefetchCmd->getAddress());
    itor++;

    ASSERT_GT(expectedMaxSize, expectedPrefetchSize);

    size_t paddingSize = expectedMaxSize - expectedPrefetchSize;

    for (size_t i = 0; i < paddingSize; i += sizeof(MI_NOOP)) {
        auto noopCmd = genCmdCast<MI_NOOP *>(*itor);
        ASSERT_NE(nullptr, noopCmd);
        itor++;
    }
}

HWTEST2_F(MutableCommandListKernelTest,
          givenPrefetchEnabledWithBigIsaPrefetchLimitWhenAppendingSmallIsaKernelAndMutatingIntoBigThenSetPrefetchCorrectlyAndNoNoopPadding,
          IsAtLeastXeHpcCore) {
    using STATE_PREFETCH = typename FamilyType::STATE_PREFETCH;
    debugManager.flags.EnableMemoryPrefetch.set(1);
    debugManager.flags.LimitIsaPrefetchSize.set(static_cast<uint32_t>(256 * MemoryConstants::kiloByte));
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto event = createTestEvent(false, false, false, false, false);
    auto eventHandle = event->toHandle();

    prepareBigIsaKernel();

    auto ioh = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::IndirectHeapType::indirectObject);
    ioh->getSpace(MemoryConstants::cacheLineSize);

    ze_kernel_handle_t kernels[2] = {kernelBigIsaHandle, kernel2Handle};

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernels, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->appendLaunchKernel(kernel2Handle, this->testGroupCount, nullptr, 1, &eventHandle, this->testLaunchParams));
    mutableCommandList->close();

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelBigIsaHandle));
    mutableCommandList->close();

    auto &prefetchCmdToPatch = mutation.kernelGroup->getPrefetchCmd();
    ASSERT_NE(nullptr, mutation.kernelGroup->getIohForPrefetch());

    auto groupMaxIsaSizeToPrefetch = this->device->getProductHelper().getIsaPrefetchSize(mutation.kernelGroup->getMaxIsaSize());

    auto expectedMaxSize = NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(mutation.kernelGroup->getMaxAppendIndirectHeapSize(), this->device->getNEODevice()->getRootDeviceEnvironment()) +
                           NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(groupMaxIsaSizeToPrefetch, this->device->getNEODevice()->getRootDeviceEnvironment());

    auto expectedIohPrefetchSize = NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(kernelBigIsa->getIndirectSize(), this->device->getNEODevice()->getRootDeviceEnvironment());
    auto expectedIsaPrefetchSize = NEO::EncodeMemoryPrefetch<FamilyType>::getSizeForMemoryPrefetch(kernelBigIsa->getImmutableData()->getIsaSizeWithoutPadding(), this->device->getNEODevice()->getRootDeviceEnvironment());
    expectedMaxSize += getGroupAdditionalPrefetchReserve<FamilyType>(*mutation.kernelGroup, prefetchCmdToPatch.offset, *kernelBigIsa, *kernel2, *device);
    auto expectedPrefetchSize = expectedIohPrefetchSize + expectedIsaPrefetchSize +
                                getAdditionalPrefetchSize<FamilyType>(*mutation.kernelGroup->getIohForPrefetch(), kernelBigIsa->getIndirectSize(), prefetchCmdToPatch.offset, *device) +
                                getIsaAdditionalPrefetchSize<FamilyType>(*kernelBigIsa, *device);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, prefetchCmdToPatch.pDestination, prefetchCmdToPatch.patchSize));

    auto itor = cmdList.begin();

    auto gmmHelper = device->getNEODevice()->getGmmHelper();

    expectIohAdditionalPrefetchCommands<FamilyType>(itor, *mutation.kernelGroup, *kernelBigIsa, prefetchCmdToPatch.offset, *device);

    auto prefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, prefetchCmd);

    uint32_t prefetchSize = static_cast<uint32_t>(alignUp(kernelBigIsa->getIndirectSize(), MemoryConstants::cacheLineSize) / MemoryConstants::cacheLineSize);

    EXPECT_EQ(prefetchSize, prefetchCmd->getPrefetchSize());
    EXPECT_EQ(gmmHelper->decanonize(mutation.kernelGroup->getIohForPrefetch()->getGpuAddress()) + prefetchCmdToPatch.offset, prefetchCmd->getAddress());
    itor++;

    prefetchSize = static_cast<uint32_t>(MemoryConstants::pageSize64k / MemoryConstants::cacheLineSize);
    uint64_t isaGpuAddress = gmmHelper->decanonize(kernelBigIsa->getIsaAllocation()->getGpuAddress());

    expectIsaAdditionalPrefetchCommands<FamilyType>(itor, *kernelBigIsa, *device);

    auto isaPrefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, isaPrefetchCmd);
    EXPECT_EQ(prefetchSize, isaPrefetchCmd->getPrefetchSize());
    EXPECT_EQ(isaGpuAddress, isaPrefetchCmd->getAddress());
    itor++;

    size_t isaReminder = kernelBigIsa->getImmutableData()->getIsaSizeWithoutPadding() - MemoryConstants::pageSize64k;
    prefetchSize = static_cast<uint32_t>(alignUp(isaReminder, MemoryConstants::cacheLineSize) / MemoryConstants::cacheLineSize);
    isaGpuAddress = gmmHelper->decanonize(kernelBigIsa->getIsaAllocation()->getGpuAddress()) + MemoryConstants::pageSize64k;

    isaPrefetchCmd = genCmdCast<STATE_PREFETCH *>(*itor);
    ASSERT_NE(nullptr, isaPrefetchCmd);
    EXPECT_EQ(prefetchSize, isaPrefetchCmd->getPrefetchSize());
    EXPECT_EQ(isaGpuAddress, isaPrefetchCmd->getAddress());

    EXPECT_EQ(expectedMaxSize, expectedPrefetchSize);
}

HWTEST2_F(MutableCommandListKernelTest,
          givenPrefetchDisabledWhenAppendingKernelThenKernelGroupHasNoPrefetchCaptured,
          IsAtLeastXeHpcCore) {
    debugManager.flags.EnableMemoryPrefetch.set(0);
    mutableCommandIdDesc.flags = ZE_MUTABLE_COMMAND_EXT_FLAG_KERNEL_INSTRUCTION | ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_COUNT | ZE_MUTABLE_COMMAND_EXT_FLAG_WAIT_EVENTS;

    auto event = createTestEvent(false, false, false, false, false);
    auto eventHandle = event->toHandle();

    ze_kernel_handle_t kernels[2] = {kernel->toHandle(), kernel2->toHandle()};

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernels, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->appendLaunchKernel(kernel->toHandle(), this->testGroupCount, nullptr, 1, &eventHandle, this->testLaunchParams));
    mutableCommandList->close();

    EXPECT_EQ(nullptr, mutation.kernelGroup->getIohForPrefetch());
}

HWTEST2_F(MutableCommandListKernelTest,
          givenKernelsWithScratchWhenKernelIsAppendedThenScratchPatchIndexIsUndefined,
          IsWithinXeCoreAndXe3Core) {
    mockKernelImmData->kernelDescriptor->kernelAttributes.perThreadScratchSize[0] = 0x100;
    mockKernelImmData2->kernelDescriptor->kernelAttributes.perThreadScratchSize[1] = 0x200;

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);
    EXPECT_TRUE(mutation.kernelGroup->isScratchNeeded());

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto scratchPatchIndex = mutation.kernelGroup->getScratchAddressPatchIndex();
    EXPECT_TRUE(isUndefined(scratchPatchIndex));
}

HWTEST2_F(MutableCommandListKernelTest,
          givenKernelsWithScratchWhenKernelIsAppendedThenScratchMethodsTakeNoAction,
          IsWithinXeCoreAndXe3Core) {
    mockKernelImmData->kernelDescriptor->kernelAttributes.perThreadScratchSize[0] = 0x100;
    mockKernelImmData2->kernelDescriptor->kernelAttributes.perThreadScratchSize[1] = 0x200;

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);
    EXPECT_TRUE(mutation.kernelGroup->isScratchNeeded());

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    constexpr size_t scratchPatchIndex = 0;

    auto &kernelsInGroup = mutation.kernelGroup->getKernelsInGroup();
    ASSERT_EQ(2u, kernelsInGroup.size());
    mutableCommandList->updateCmdListScratchPatchCommand(scratchPatchIndex, *kernelsInGroup[0]->getMutableComputeWalker(), *kernelsInGroup[1]->getMutableComputeWalker(), nullptr);
    mutableCommandList->updateScratchAddress(scratchPatchIndex, *kernelsInGroup[0]->getMutableComputeWalker(), *kernelsInGroup[1]->getMutableComputeWalker(), nullptr);

    auto scratchPatchAddress = mutableCommandList->getCurrentScratchPatchAddress(scratchPatchIndex);
    EXPECT_EQ(0u, scratchPatchAddress);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenMutationFlagsHasNoIsaMutationWhenUpdatingKernelIsaThenReturnError) {
    mutableCommandIdDesc.flags = 0;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationKernelsWhenUpdatingTheSameKernelIsaThenReturnSuccess) {
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelOutsideMutationGroupWhenUpdatingKernelIsaThenErrorIsReturnedAndCurrentKernelStateIsKept) {
    void *usm = allocateUsm(4096);
    ASSERT_NE(nullptr, usm);
    auto usmAllocation = getUsmAllocation(usm);

    resizeKernelArg(1);
    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernelAllMask);

    auto result = kernel->setArgBuffer(0, sizeof(void *), &usm);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    prepareBigIsaKernel();
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), usmAllocation));

    result = L0::zeCommandListUpdateMutableCommandKernelsExp(mutableCommandList->toHandle(), 1, &commandId, &kernelBigIsaHandle);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_KERNEL_HANDLE, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);
    EXPECT_EQ(kernel.get(), mutation.kernelGroup->getCurrentMutableKernel()->getKernel());

    auto kernelBufferVariables = getVariableList(commandId, L0::MCL::VariableType::buffer, kernel.get());
    ASSERT_EQ(1u, kernelBufferVariables.size());
    EXPECT_EQ(usmAllocation, kernelBufferVariables[0]->getDesc().bufferAlloc);
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), usmAllocation));

    auto groupCountVariable = mutation.kernelGroup->getCurrentMutableKernel()->getKernelVariables().groupCount;
    ASSERT_NE(nullptr, groupCountVariable);
    EXPECT_EQ(this->testGroupCount.groupCountX, groupCountVariable->getDesc().kernelDispatch.groupCount[0]);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoCommandsAndSecondKernelOutsideMutationGroupWhenUpdatingKernelIsaThenErrorIsReturnedAndFirstCommandKernelIsNotMutated) {
    prepareBigIsaKernel();
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    uint64_t commandIds[2] = {};
    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandIds[0]);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandIds[1]);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_kernel_handle_t kernels[2] = {kernel2Handle, kernelBigIsaHandle};
    result = L0::zeCommandListUpdateMutableCommandKernelsExp(mutableCommandList->toHandle(), 2, commandIds, kernels);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_KERNEL_HANDLE, result);

    auto &firstMutation = mutableCommandList->kernelMutations[commandIds[0] - 1];
    ASSERT_NE(nullptr, firstMutation.kernelGroup);
    EXPECT_EQ(kernel.get(), firstMutation.kernelGroup->getCurrentMutableKernel()->getKernel());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoCommandsAndSecondCommandWithoutIsaMutationWhenUpdatingKernelIsaThenErrorIsReturnedAndFirstCommandKernelIsNotMutated) {
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    uint64_t commandIds[2] = {};
    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandIds[0]);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandIdDesc.flags = 0;
    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandIds[1]);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_kernel_handle_t kernels[2] = {kernel2Handle, kernel2Handle};
    result = L0::zeCommandListUpdateMutableCommandKernelsExp(mutableCommandList->toHandle(), 2, commandIds, kernels);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);

    auto &firstMutation = mutableCommandList->kernelMutations[commandIds[0] - 1];
    ASSERT_NE(nullptr, firstMutation.kernelGroup);
    EXPECT_EQ(kernel.get(), firstMutation.kernelGroup->getCurrentMutableKernel()->getKernel());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelWithPrivateAndCooperativeKernelWithSlmArgumentWhenAppendingWithPrivateAndMutatingCooperativeSlmThenCorrectVariableIsSet) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(64);

    // prepare separate kernel with private memory
    std::unique_ptr<ZebinTestData::ZebinWithL0TestCommonModule> zebinDataPrivate;
    auto mockKernelImmDataPrivate = std::make_unique<MockImmutableData>(0u);
    std::unique_ptr<MockModule> modulePrivate;
    std::unique_ptr<MockKernel> kernelPrivate;
    {
        mockKernelImmDataPrivate->kernelDescriptor->kernelAttributes.crossThreadDataSize = crossThreadInitSize;
        mockKernelImmDataPrivate->crossThreadDataSize = crossThreadInitSize;
        mockKernelImmDataPrivate->crossThreadDataTemplate.reset(new uint8_t[crossThreadInitSize]);
        mockKernelImmDataPrivate->kernelDescriptor->kernelAttributes.perHwThreadPrivateMemorySize = 1024;
        mockKernelImmDataPrivate->kernelDescriptor->payloadMappings.implicitArgs.privateMemoryAddress.pointerSize = sizeof(void *);
        mockKernelImmDataPrivate->kernelDescriptor->payloadMappings.implicitArgs.privateMemoryAddress.stateless = 64;
        mockKernelImmDataPrivate->kernelDescriptor->payloadMappings.implicitArgs.indirectDataPointerAddress.offset = 0;
        mockKernelImmDataPrivate->kernelDescriptor->payloadMappings.implicitArgs.indirectDataPointerAddress.pointerSize = sizeof(void *);
        mockKernelImmDataPrivate->kernelDescriptor->payloadMappings.implicitArgs.scratchPointerAddress.offset = 8;
        mockKernelImmDataPrivate->kernelDescriptor->payloadMappings.implicitArgs.scratchPointerAddress.pointerSize = sizeof(void *);

        std::initializer_list<ZebinTestData::AppendElfAdditionalSection> additionalSections = {};
        zebinDataPrivate = std::make_unique<ZebinTestData::ZebinWithL0TestCommonModule>(device->getHwInfo(), additionalSections);
        const auto &src = zebinDataPrivate->storage;

        ze_module_desc_t moduleDesc = {};
        moduleDesc.format = ZE_MODULE_FORMAT_NATIVE;
        moduleDesc.pInputModule = reinterpret_cast<const uint8_t *>(src.data());
        moduleDesc.inputSize = src.size();

        ModuleBuildLog *moduleBuildLog = nullptr;

        modulePrivate = std::make_unique<MockModule>(device,
                                                     moduleBuildLog,
                                                     ModuleType::user,
                                                     0,
                                                     mockKernelImmDataPrivate.get());

        modulePrivate->type = ModuleType::user;
        ze_result_t result = ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
        result = modulePrivate->initialize(&moduleDesc, device->getNEODevice());
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    }
    kernelPrivate = std::make_unique<ModuleImmutableDataFixture::MockKernel>(modulePrivate.get());
    createKernel(kernelPrivate.get());
    auto privateAllocation = kernelPrivate->getPrivateMemoryGraphicsAllocation();
    auto kernelPrivateIsaAllocation = kernelPrivate->getIsaAllocation();
    auto kernelHandlePrivate = kernelPrivate->toHandle();

    // prepare kernel with slm argument and slm inline
    resizeKernelArg(1);
    prepareKernelArg(0, L0::MCL::VariableType::slmBuffer, kernel1Bit);
    enableCooperativeSyncBuffer(kernel1Bit);
    setupGroupCountOffsets(kernel1Bit);
    mockKernelImmData->kernelDescriptor->kernelAttributes.slmInlineSize = 1024;
    auto kernelSlmIsaAllocation = kernel->getIsaAllocation();

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;
    ze_kernel_handle_t specialKernelGroup[2] = {kernelHandle, kernelHandlePrivate};
    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, specialKernelGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutationPrivateFirst = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutationPrivateFirst.kernelGroup);
    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    this->testGroupCount.groupCountY = 1;
    this->testGroupCount.groupCountZ = 1;
    result = mutableCommandList->appendLaunchKernel(kernelHandlePrivate, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto whiteBoxCmdList = CommandList::whiteboxCast(mutableCommandList->base);
    whiteBoxCmdList->flatCapture = std::make_unique<RecordedApiCommands>();
    const auto *baseCmdList = mutableCommandList->base;
    ASSERT_NE(nullptr, baseCmdList->getFlatCapture());

    // mutate the kernel with slm argument
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_kernel_argument_ext_desc_t kernelSlmArg = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_mutable_group_size_ext_desc_t groupSizeDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXT_DESC};

    mutableCommandsDesc.pNext = &kernelSlmArg;

    kernelSlmArg.argIndex = 0;
    kernelSlmArg.argSize = 1024;
    kernelSlmArg.commandId = commandId;
    kernelSlmArg.pArgValue = nullptr;
    kernelSlmArg.pNext = &groupCountDesc;

    ze_group_count_t mutatedGroupCount = {1, 4, 1};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    groupCountDesc.pNext = &groupSizeDesc;

    groupSizeDesc.commandId = commandId;
    groupSizeDesc.groupSizeX = 1;
    groupSizeDesc.groupSizeY = 1;
    groupSizeDesc.groupSizeZ = 1;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    size_t noopSpace = NEO::KernelHelper::getSyncBufferSize(4);
    EXPECT_EQ(noopSpace, mutableCommandList->base->getTotalNoopSpace());
    size_t expectedPatchSize = NEO::EncodeDataMemory<FamilyType>::getCommandSizeForEncode(noopSpace);
    EXPECT_EQ(expectedPatchSize, mutableCommandList->base->getTotalNoopSpacePatchSize());

    auto syncBufferAllocation = mutationPrivateFirst.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBuffer;

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), syncBufferAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelSlmIsaAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));

    // mutate back the kernel with private memory
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandlePrivate);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());
    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpacePatchSize());

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), syncBufferAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelSlmIsaAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));

    // mutate back the cooperative kernel with slm argument
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandsDesc.pNext = &kernelSlmArg;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(noopSpace, mutableCommandList->base->getTotalNoopSpace());

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), syncBufferAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelSlmIsaAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));

    // change order of appending and mutating kernels
    result = mutableCommandList->reset();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());
    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpacePatchSize());

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, specialKernelGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutationSlmFirst = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutationSlmFirst.kernelGroup);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(noopSpace, mutableCommandList->base->getTotalNoopSpace());

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(expectedPatchSize, mutableCommandList->base->getTotalNoopSpacePatchSize());

    syncBufferAllocation = mutationSlmFirst.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBuffer;
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), syncBufferAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelSlmIsaAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));

    // mutate the kernel with private memory
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandlePrivate);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());
    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpacePatchSize());

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), syncBufferAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelSlmIsaAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));

    // mutate back the kernel with slm argument
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandsDesc.pNext = &kernelSlmArg;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(noopSpace, mutableCommandList->base->getTotalNoopSpace());
    EXPECT_EQ(expectedPatchSize, mutableCommandList->base->getTotalNoopSpacePatchSize());

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), syncBufferAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelSlmIsaAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));

    // mutate back the kernel with private memory
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandlePrivate);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());
    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpacePatchSize());

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), syncBufferAllocation));
    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelSlmIsaAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), privateAllocation));
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelPrivateIsaAllocation));
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationKernelsOneCooperativeWhenAppendingCooperativeFirstAndMutatingGroupCountThenCorrectVariableIsSet) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(64);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernel1Bit);
    setupGroupCountOffsets(kernel1Bit);

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    this->testGroupCount.groupCountY = 1;
    this->testGroupCount.groupCountZ = 1;
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_TRUE(mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->kernelData->usesSyncBuffer);
    auto noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    EXPECT_NE(undefined<size_t>, noopIndex);

    void *cpuPtr = nullptr;
    size_t patchSize = 0;
    size_t offset = 0;
    uint64_t gpuAddress = 0;
    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);

    auto requiredSize = NEO::KernelHelper::getSyncBufferSize(4);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());
    size_t expectedPatchSize = NEO::EncodeDataMemory<FamilyType>::getCommandSizeForEncode(requiredSize);
    EXPECT_EQ(expectedPatchSize, mutableCommandList->base->getTotalNoopSpacePatchSize());

    size_t oldOffset = offset;
    void *oldCpuPtr = cpuPtr;

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};

    mutableCommandsDesc.pNext = &groupCountDesc;

    ze_group_count_t mutatedGroupCount = {1, 4, 1};

    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_EQ(oldOffset, offset);
    EXPECT_EQ(oldCpuPtr, cpuPtr);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    mutatedGroupCount.groupCountX = 64;
    mutatedGroupCount.groupCountY = 1;
    mutatedGroupCount.groupCountZ = 1;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    oldOffset = patchSize;
    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    requiredSize = NEO::KernelHelper::getSyncBufferSize(64);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_EQ(oldOffset, offset);
    EXPECT_NE(oldCpuPtr, cpuPtr);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    expectedPatchSize = NEO::EncodeDataMemory<FamilyType>::getCommandSizeForEncode(requiredSize);
    EXPECT_EQ(expectedPatchSize, mutableCommandList->base->getTotalNoopSpacePatchSize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenNonCooperativeKernelUsingSyncBufferWhenAppendingThenSyncBufferIsNotProgrammed) {
    enableCooperativeSyncBuffer(kernel1Bit);

    mutableCommandIdDesc.flags = ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_COUNT;
    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 0, nullptr, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testGroupCount.groupCountX = 4;
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_EQ(1u, mutableCommandList->dispatches.size());
    auto kernelDispatch = mutableCommandList->dispatches[0].get();
    EXPECT_EQ(nullptr, kernelDispatch->syncBuffer);
    EXPECT_EQ(undefined<size_t>, kernelDispatch->syncBufferNoopPatchIndex);
    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());
    EXPECT_EQ(nullptr, device->getNEODevice()->syncBufferHandler.get());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenMutationKernelWithStaleSyncBufferAddressWhenAppendingNonCooperativeAndMutatingIntoItWithGroupCountThenSyncBufferAddressInPayloadIsCleared) {
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernel2Bit);
    setupGroupCountOffsets(kernelAllMask);

    constexpr uint64_t staleSyncBufferAddress = 0xffff800300060000;
    NEO::MockGraphicsAllocation staleSyncBufferAllocation;
    staleSyncBufferAllocation.setGpuPtr(staleSyncBufferAddress);
    kernel2->patchSyncBuffer(&staleSyncBufferAllocation, 0u);

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testGroupCount.groupCountX = 4;
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(&staleSyncBufferAllocation, kernel2->getSyncBufferAllocation());

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(kernel2.get(), mutation.kernelGroup->getCurrentMutableKernel()->getKernel());

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_group_count_t mutatedGroupCount = {8, 1, 1};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto kernelDispatch = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch();
    EXPECT_EQ(nullptr, kernelDispatch->syncBuffer);
    EXPECT_EQ(undefined<size_t>, kernelDispatch->syncBufferNoopPatchIndex);
    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());

    auto indirectData = kernelDispatch->varDispatch->getIndirectData();
    ASSERT_EQ(0u, indirectData->getInlineDataSize());

    auto syncBufferAddressOffset = mockKernelImmData2->kernelDescriptor->payloadMappings.implicitArgs.syncBufferAddress.stateless;
    uint64_t patchedSyncBufferAddress = 0;
    memcpy_s(&patchedSyncBufferAddress, sizeof(patchedSyncBufferAddress),
             ptrOffset(indirectData->getCrossThreadDataBaseAddress(), syncBufferAddressOffset), sizeof(patchedSyncBufferAddress));
    EXPECT_EQ(0u, patchedSyncBufferAddress);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationCooperativeKernelsWithResetSyncBufferWhenAppendingCooperativeAndMutatingBetweenThemWithSameGroupCountThenSyncBufferIsProgrammedIntoDefinedIndexAndAppendedKernelKeepsItsSyncBuffer) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(128);
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernelAllMask);
    setupGroupCountOffsets(kernelAllMask);

    NEO::MockGraphicsAllocation previousSyncBufferAllocation;
    kernel->patchSyncBuffer(&previousSyncBufferAllocation, 0u);
    kernel->resetSyncBuffer();
    kernel2->patchSyncBuffer(&previousSyncBufferAllocation, 0u);
    kernel2->resetSyncBuffer();

    const auto kernelSyncBufferIndex = kernel->getSyncBufferIndex();
    const auto kernel2SyncBufferIndex = kernel2->getSyncBufferIndex();
    const auto kernelInternalResidencySize = kernel->getInternalResidencyContainer().size();
    const auto kernel2InternalResidencySize = kernel2->getInternalResidencyContainer().size();
    ASSERT_NE(std::numeric_limits<size_t>::max(), kernelSyncBufferIndex);
    ASSERT_NE(std::numeric_limits<size_t>::max(), kernel2SyncBufferIndex);
    EXPECT_EQ(nullptr, kernel->getSyncBufferAllocation());
    EXPECT_EQ(nullptr, kernel2->getSyncBufferAllocation());

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    auto readSyncBufferAddress = [&](L0::MCL::KernelDispatch *kernelDispatch, uint32_t syncBufferAddressOffset) {
        auto indirectData = kernelDispatch->varDispatch->getIndirectData();
        EXPECT_EQ(0u, indirectData->getInlineDataSize());
        uint64_t address = 0;
        memcpy_s(&address, sizeof(address), ptrOffset(indirectData->getCrossThreadDataBaseAddress(), syncBufferAddressOffset), sizeof(address));
        return address;
    };
    const auto syncBufferAddressOffset = mockKernelImmData->kernelDescriptor->payloadMappings.implicitArgs.syncBufferAddress.stateless;
    const auto syncBufferAddressOffset2 = mockKernelImmData2->kernelDescriptor->payloadMappings.implicitArgs.syncBufferAddress.stateless;

    auto appendDispatch = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch();
    auto appendSyncBuffer = appendDispatch->syncBuffer;
    ASSERT_NE(nullptr, appendSyncBuffer);
    EXPECT_EQ(kernelSyncBufferIndex, kernel->getSyncBufferIndex());
    EXPECT_EQ(kernelInternalResidencySize, kernel->getInternalResidencyContainer().size());
    EXPECT_EQ(appendSyncBuffer, kernel->getSyncBufferAllocation());
    const auto appendSyncBufferAddress = readSyncBufferAddress(appendDispatch, syncBufferAddressOffset);
    EXPECT_NE(0u, appendSyncBufferAddress);
    const auto appendSyncBufferSize = appendDispatch->syncBufferSize;

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_group_count_t mutatedGroupCount = {4, 1, 1};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto mutatedDispatch = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch();
    ASSERT_NE(nullptr, mutatedDispatch->syncBuffer);
    EXPECT_EQ(appendSyncBufferSize, mutatedDispatch->syncBufferSize);
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), mutatedDispatch->syncBuffer));
    EXPECT_EQ(kernel2SyncBufferIndex, kernel2->getSyncBufferIndex());
    EXPECT_EQ(kernel2InternalResidencySize, kernel2->getInternalResidencyContainer().size());
    EXPECT_EQ(nullptr, kernel2->getSyncBufferAllocation());
    const auto mutatedSyncBufferAddress = readSyncBufferAddress(mutatedDispatch, syncBufferAddressOffset2);
    EXPECT_NE(0u, mutatedSyncBufferAddress);
    EXPECT_NE(appendSyncBufferAddress, mutatedSyncBufferAddress);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(appendDispatch, mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch());
    EXPECT_EQ(appendSyncBuffer, appendDispatch->syncBuffer);
    EXPECT_EQ(appendSyncBufferSize, appendDispatch->syncBufferSize);
    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), appendSyncBuffer));
    EXPECT_EQ(kernelSyncBufferIndex, kernel->getSyncBufferIndex());
    EXPECT_EQ(kernelInternalResidencySize, kernel->getInternalResidencyContainer().size());
    EXPECT_EQ(appendSyncBufferAddress, readSyncBufferAddress(appendDispatch, syncBufferAddressOffset));
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationCooperativeKernelsWhenAppendingCooperativeAndMutatingIntoSecondWithSameGroupCountThenSecondKernelGetsNextSyncBufferChunk) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(128);
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernelAllMask);
    setupGroupCountOffsets(kernelAllMask);

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    auto appendDispatch = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch();
    ASSERT_NE(nullptr, appendDispatch->syncBuffer);

    void *cpuPtr = nullptr;
    size_t patchSize = 0;
    size_t appendOffset = 0;
    uint64_t appendGpuAddress = 0;
    mutableCommandList->fillCmdListNoopPatchData(appendDispatch->syncBufferNoopPatchIndex, cpuPtr, patchSize, appendOffset, appendGpuAddress);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_group_count_t mutatedGroupCount = {4, 1, 1};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    mutableCommandsDesc.pNext = &groupCountDesc;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto mutatedDispatch = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch();
    size_t mutatedOffset = 0;
    uint64_t mutatedGpuAddress = 0;
    mutableCommandList->fillCmdListNoopPatchData(mutatedDispatch->syncBufferNoopPatchIndex, cpuPtr, patchSize, mutatedOffset, mutatedGpuAddress);

    EXPECT_EQ(appendDispatch->syncBuffer, mutatedDispatch->syncBuffer);
    EXPECT_EQ(appendDispatch->syncBufferSize, mutatedDispatch->syncBufferSize);
    EXPECT_EQ(appendOffset + appendDispatch->syncBufferSize, mutatedOffset);
    EXPECT_EQ(appendGpuAddress + appendDispatch->syncBufferSize, mutatedGpuAddress);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationKernelsOneCooperativeWhenAppendingCooperativeFirstAndMutatingGroupCountBiggerThanMaxThenErrorIsReturned) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(4);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernel1Bit);
    setupGroupCountOffsets(kernel1Bit);

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    this->testGroupCount.groupCountY = 1;
    this->testGroupCount.groupCountZ = 1;
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};

    mutableCommandsDesc.pNext = &groupCountDesc;

    ze_group_count_t mutatedGroupCount = {8, 4, 1};

    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, result);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationKernelsOneCooperativeWhenAppendingCooperativeFirstAndMutatingSecondaryKernelThenCorrectVariableIsSet) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(64);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernel1Bit);
    setupGroupCountOffsets(kernel1Bit);

    auto kernelIsaAllocation = kernel->getIsaAllocation();
    auto kernel2IsaAllocation = kernel2->getIsaAllocation();

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    this->testGroupCount.groupCountY = 1;
    this->testGroupCount.groupCountZ = 1;
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);
    EXPECT_TRUE(mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->kernelData->usesSyncBuffer);
    auto noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    EXPECT_NE(undefined<size_t>, noopIndex);

    void *cpuPtr = nullptr;
    size_t patchSize = 0;
    size_t offset = 0;
    uint64_t gpuAddress = 0;
    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);

    auto requiredSize = NEO::KernelHelper::getSyncBufferSize(4);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_NE(nullptr, cpuPtr);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_mutable_group_size_ext_desc_t groupSizeDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXT_DESC};

    mutableCommandsDesc.pNext = &groupCountDesc;

    ze_group_count_t mutatedGroupCount = {1, 4, 1};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    groupCountDesc.pNext = &groupSizeDesc;

    groupSizeDesc.commandId = commandId;
    groupSizeDesc.groupSizeX = 1;
    groupSizeDesc.groupSizeY = 1;
    groupSizeDesc.groupSizeZ = 1;

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelIsaAllocation));
    for (auto &kernelAllocation : kernel->getInternalResidencyContainer()) {
        EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelAllocation));
    }

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2IsaAllocation));
    for (auto &kernel2Allocation : kernel2->getInternalResidencyContainer()) {
        EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2Allocation));
    }

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    EXPECT_EQ(nullptr, cpuPtr);

    // mutate back into kernel cooperative
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelIsaAllocation));
    for (auto &kernelAllocation : kernel->getInternalResidencyContainer()) {
        EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelAllocation));
    }

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2IsaAllocation));
    for (auto &kernel2Allocation : kernel2->getInternalResidencyContainer()) {
        EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2Allocation));
    }

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    EXPECT_NE(nullptr, cpuPtr);

    // mutate back into kernel regular
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelIsaAllocation));
    for (auto &kernelAllocation : kernel->getInternalResidencyContainer()) {
        EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelAllocation));
    }

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2IsaAllocation));
    for (auto &kernel2Allocation : kernel2->getInternalResidencyContainer()) {
        EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2Allocation));
    }

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    EXPECT_EQ(nullptr, cpuPtr);

    // mutate final into kernel cooperative
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelIsaAllocation));
    for (auto &kernelAllocation : kernel->getInternalResidencyContainer()) {
        EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelAllocation));
    }

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2IsaAllocation));
    for (auto &kernel2Allocation : kernel2->getInternalResidencyContainer()) {
        EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2Allocation));
    }

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    EXPECT_NE(nullptr, cpuPtr);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationKernelsOneCooperativeWhenAppendingRegularFirstAndMutatingCooperativeKernelThenCorrectVariableIsSet) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(64);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernel1Bit);
    setupGroupCountOffsets(kernel1Bit);
    auto kernelIsaAllocation = kernel->getIsaAllocation();
    auto kernel2IsaAllocation = kernel2->getIsaAllocation();

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    this->testGroupCount.groupCountY = 1;
    this->testGroupCount.groupCountZ = 1;
    result = mutableCommandList->appendLaunchKernel(kernel2Handle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    EXPECT_FALSE(mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->kernelData->usesSyncBuffer);
    auto noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    EXPECT_EQ(undefined<size_t>, noopIndex);

    // mutate into cooperative
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelIsaAllocation));
    for (auto &kernelAllocation : kernel->getInternalResidencyContainer()) {
        EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernelAllocation));
    }

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2IsaAllocation));
    for (auto &kernel2Allocation : kernel2->getInternalResidencyContainer()) {
        EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2Allocation));
    }

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_mutable_group_size_ext_desc_t groupSizeDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXT_DESC};

    mutableCommandsDesc.pNext = &groupCountDesc;

    ze_group_count_t mutatedGroupCount = {1, 4, 1};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    groupCountDesc.pNext = &groupSizeDesc;

    groupSizeDesc.commandId = commandId;
    groupSizeDesc.groupSizeX = 2;
    groupSizeDesc.groupSizeY = 1;
    groupSizeDesc.groupSizeZ = 1;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->kernelData->usesSyncBuffer);
    noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    EXPECT_NE(undefined<size_t>, noopIndex);

    void *cpuPtr = nullptr;
    size_t patchSize = 0;
    size_t offset = 0;
    uint64_t gpuAddress = 0;
    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);

    auto requiredSize = NEO::KernelHelper::getSyncBufferSize(4);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_NE(nullptr, cpuPtr);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    // mutate back into regular kernel
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelIsaAllocation));
    for (auto &kernelAllocation : kernel->getInternalResidencyContainer()) {
        EXPECT_FALSE(isAllocationInMutableResidency(mutableCommandList.get(), kernelAllocation));
    }

    EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2IsaAllocation));
    for (auto &kernel2Allocation : kernel2->getInternalResidencyContainer()) {
        EXPECT_TRUE(isAllocationInMutableResidency(mutableCommandList.get(), kernel2Allocation));
    }

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    EXPECT_EQ(nullptr, cpuPtr);
    EXPECT_EQ(0u, mutableCommandList->base->getTotalNoopSpace());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoMutationCooperativeKernelsWhenAppendingCooperativeFirstAndMutatingCooperativeKernelWithBiggerGroupCountThenCorrectVariableIsSet) {
    debugManager.flags.OverrideMaxWorkGroupCount.set(128);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    enableCooperativeSyncBuffer(kernelAllMask);
    setupGroupCountOffsets(kernelAllMask);

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    this->testLaunchParams.isCooperative = true;
    this->testGroupCount.groupCountX = 4;
    this->testGroupCount.groupCountY = 1;
    this->testGroupCount.groupCountZ = 1;
    // first kernel at 4,1,1
    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);
    EXPECT_TRUE(mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->kernelData->usesSyncBuffer);
    auto noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    EXPECT_NE(undefined<size_t>, noopIndex);

    auto requiredSize = NEO::KernelHelper::getSyncBufferSize(4);

    void *cpuPtr = nullptr;
    size_t patchSize = 0;
    size_t offset = 0;
    uint64_t gpuAddress = 0;
    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    size_t oldPatchSize = patchSize;

    // second kernel mutate at 8,4,1 - with increased group count
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_mutable_group_size_ext_desc_t groupSizeDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXT_DESC};

    mutableCommandsDesc.pNext = &groupCountDesc;

    ze_group_count_t mutatedGroupCount = {8, 4, 1};
    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &mutatedGroupCount;
    groupCountDesc.pNext = &groupSizeDesc;

    groupSizeDesc.commandId = commandId;
    groupSizeDesc.groupSizeX = 2;
    groupSizeDesc.groupSizeY = 1;
    groupSizeDesc.groupSizeZ = 1;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_TRUE(mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->kernelData->usesSyncBuffer);
    noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    EXPECT_NE(undefined<size_t>, noopIndex);

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);

    requiredSize = NEO::KernelHelper::getSyncBufferSize(8 * 4);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_EQ(oldPatchSize, offset);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    size_t oldOffset = offset;
    oldPatchSize = patchSize;

    auto ioh = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::IndirectHeapType::indirectObject);
    auto iohBase = ioh->getCpuBase();
    auto appendOffset = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->offsets.crossThreadOffset;
    // verify sync address in cross-thread data is patched correctly
    auto patchOffset = mockKernelImmData2->kernelDescriptor->payloadMappings.implicitArgs.syncBufferAddress.stateless;
    void *syncBufferAddress = ptrOffset(iohBase, (appendOffset + patchOffset));

    uint64_t syncBufferGpuPatchAddress = 0;
    memcpy(&syncBufferGpuPatchAddress, syncBufferAddress, sizeof(uint64_t));

    uint64_t syncBufferGpuActualAddress = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBuffer->getGpuAddressToPatch();
    syncBufferGpuActualAddress += offset;

    EXPECT_EQ(syncBufferGpuActualAddress, syncBufferGpuPatchAddress);

    // mutate back first kernel mutate at 8,8,1 - with increased group count
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutatedGroupCount = {8, 8, 1};

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    EXPECT_NE(undefined<size_t>, noopIndex);

    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);

    requiredSize = NEO::KernelHelper::getSyncBufferSize(8 * 8);
    EXPECT_EQ(requiredSize, patchSize);
    EXPECT_EQ(requiredSize, mutableCommandList->base->getTotalNoopSpace());

    // new offset and new gpu sync address in cross-thread data
    memcpy(&syncBufferGpuPatchAddress, syncBufferAddress, sizeof(uint64_t));

    syncBufferGpuActualAddress = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBuffer->getGpuAddressToPatch();
    syncBufferGpuActualAddress += offset;

    EXPECT_EQ(syncBufferGpuActualAddress, syncBufferGpuPatchAddress);

    // mutate back second kernel mutate at 8,4,1 - with the same group count at first mutation - update its patch data for 8,4,1
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutatedGroupCount = {8, 4, 1};

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    noopIndex = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBufferNoopPatchIndex;
    mutableCommandList->fillCmdListNoopPatchData(noopIndex, cpuPtr, patchSize, offset, gpuAddress);

    EXPECT_EQ(oldPatchSize, patchSize);
    EXPECT_EQ(oldOffset, offset);
    EXPECT_EQ(oldPatchSize, mutableCommandList->base->getTotalNoopSpace());

    size_t expectedPatchSize = NEO::EncodeDataMemory<FamilyType>::getCommandSizeForEncode(oldPatchSize);
    EXPECT_EQ(expectedPatchSize, mutableCommandList->base->getTotalNoopSpacePatchSize());

    // old offset and old gpu sync address in cross-thread data
    memcpy(&syncBufferGpuPatchAddress, syncBufferAddress, sizeof(uint64_t));

    syncBufferGpuActualAddress = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch()->syncBuffer->getGpuAddressToPatch();
    syncBufferGpuActualAddress += offset;

    EXPECT_EQ(syncBufferGpuActualAddress, syncBufferGpuPatchAddress);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelWithTwoSlmArgumentsWhenProvidedAsInactiveInMutableKernelGroupThenItsSlmVariablesAreUndefined) {

    // set kernel arg 0, 1 => slm, slm
    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::slmBuffer, kernelAllMask);
    prepareKernelArg(1, L0::MCL::VariableType::slmBuffer, kernelAllMask);

    constexpr uint32_t inlineSlmSize = 256;
    mockKernelImmData->kernelDescriptor->kernelAttributes.slmInlineSize = inlineSlmSize;
    mockKernelImmData2->kernelDescriptor->kernelAttributes.slmInlineSize = inlineSlmSize;

    uint32_t slmSize = 512;

    auto result = kernel->setArgSlm(0, slmSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel->setArgSlm(1, slmSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = kernel2->setArgSlm(0, slmSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel2->setArgSlm(1, slmSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto kernelSlmBufferVariables = getVariableList(commandId, L0::MCL::VariableType::slmBuffer, kernel.get());
    ASSERT_EQ(2u, kernelSlmBufferVariables.size());

    auto kernel1SlmBufferVariable1 = static_cast<Variable *>(kernelSlmBufferVariables[0]);
    EXPECT_EQ(slmSize, kernel1SlmBufferVariable1->desc.slmValue.slmSize);
    EXPECT_NE(undefined<L0::MCL::SlmOffset>, kernel1SlmBufferVariable1->desc.slmValue.slmOffsetValue);

    auto kernel1SlmBufferVariable2 = static_cast<Variable *>(kernelSlmBufferVariables[0]);
    EXPECT_EQ(slmSize, kernel1SlmBufferVariable2->desc.slmValue.slmSize);
    EXPECT_NE(undefined<L0::MCL::SlmOffset>, kernel1SlmBufferVariable2->desc.slmValue.slmOffsetValue);

    kernelSlmBufferVariables = getVariableList(commandId, L0::MCL::VariableType::slmBuffer, kernel2.get());
    ASSERT_EQ(2u, kernelSlmBufferVariables.size());

    auto kernel2SlmBufferVariable1 = static_cast<Variable *>(kernelSlmBufferVariables[0]);
    EXPECT_EQ(undefined<L0::MCL::SlmOffset>, kernel2SlmBufferVariable1->desc.slmValue.slmSize);
    EXPECT_EQ(undefined<L0::MCL::SlmOffset>, kernel2SlmBufferVariable1->desc.slmValue.slmOffsetValue);
    EXPECT_EQ(0u, kernel2SlmBufferVariable1->desc.slmValue.slmBaseOffset);

    auto kernel2SlmBufferVariable2 = static_cast<Variable *>(kernelSlmBufferVariables[1]);
    EXPECT_EQ(undefined<L0::MCL::SlmOffset>, kernel2SlmBufferVariable2->desc.slmValue.slmSize);
    EXPECT_EQ(undefined<L0::MCL::SlmOffset>, kernel2SlmBufferVariable2->desc.slmValue.slmOffsetValue);
    EXPECT_EQ(undefined<L0::MCL::SlmOffset>, kernel2SlmBufferVariable2->desc.slmValue.slmBaseOffset);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenKernelWithTwoSlmArgumentsSetInReverseOrderWhenCapturedThenSlmOffsetsAreComputedCorrectly) {

    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::slmBuffer, kernelAllMask);
    prepareKernelArg(1, L0::MCL::VariableType::slmBuffer, kernelAllMask);

    uint32_t slmSize1 = 512;
    uint32_t slmSize2 = 256;

    auto result = kernel->setArgSlm(1, slmSize2, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel->setArgSlm(0, slmSize1, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = kernel2->setArgSlm(0, slmSize1, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel2->setArgSlm(1, slmSize2, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto kernelSlmBufferVariables = getVariableList(commandId, L0::MCL::VariableType::slmBuffer, kernel.get());
    ASSERT_EQ(2u, kernelSlmBufferVariables.size());

    auto kernel1SlmBufferVariable1 = static_cast<Variable *>(kernelSlmBufferVariables[0]);
    EXPECT_EQ(slmSize1, kernel1SlmBufferVariable1->desc.slmValue.slmSize);
    EXPECT_EQ(0u, kernel1SlmBufferVariable1->desc.slmValue.slmOffsetValue);

    auto kernel1SlmBufferVariable2 = static_cast<Variable *>(kernelSlmBufferVariables[1]);
    EXPECT_EQ(slmSize2, kernel1SlmBufferVariable2->desc.slmValue.slmSize);
    EXPECT_EQ(slmSize1, kernel1SlmBufferVariable2->desc.slmValue.slmOffsetValue);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenRuntimeAdjustedSlmAllocationModeWithInlineSlmWhenMutatingKernelAndLocalArgumentsInReverseOrderThenLocalArgumentOffsetsIncludeInlineSlm) {
    constexpr uint32_t inlineSlmSize = 256;
    constexpr size_t initialSlmArg0Size = 512;
    constexpr size_t initialSlmArg1Size = 256;
    constexpr size_t mutatedSlmArg0Size = 1024;
    constexpr size_t mutatedSlmArg1Size = 512;

    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::slmBuffer, kernelAllMask);
    prepareKernelArg(1, L0::MCL::VariableType::slmBuffer, kernelAllMask);

    for (auto kernelImmData : {mockKernelImmData.get(), mockKernelImmData2.get()}) {
        auto &kernelDescriptor = *kernelImmData->kernelDescriptor;
        kernelDescriptor.kernelAttributes.slmInlineSize = inlineSlmSize;
        kernelDescriptor.kernelAttributes.slmAllocationMode = NEO::KernelDescriptor::SlmAllocationMode::runtimeAdjusted;
    }
    mockKernelImmData->kernelDescriptor->patchOffsetInSlmIfRequired(kernel->getCrossThreadDataSpan());
    mockKernelImmData2->kernelDescriptor->patchOffsetInSlmIfRequired(kernel2->getCrossThreadDataSpan());

    EXPECT_EQ(ZE_RESULT_SUCCESS, kernel->setArgSlm(0, initialSlmArg0Size, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, kernel->setArgSlm(1, initialSlmArg1Size, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, kernel2->setArgSlm(0, initialSlmArg0Size, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, kernel2->setArgSlm(1, initialSlmArg1Size, nullptr));

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;
    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->close());

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernelHandle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_kernel_argument_ext_desc_t slmArg0 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    ze_mutable_kernel_argument_ext_desc_t slmArg1 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    slmArg0.argIndex = 0;
    slmArg0.argSize = mutatedSlmArg0Size;
    slmArg0.commandId = commandId;
    slmArg0.pArgValue = nullptr;
    slmArg1.argIndex = 1;
    slmArg1.argSize = mutatedSlmArg1Size;
    slmArg1.commandId = commandId;
    slmArg1.pArgValue = nullptr;
    slmArg1.pNext = &slmArg0;
    mutableCommandsDesc.pNext = &slmArg1;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->close());

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    auto kernelDispatch = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch();
    auto ioh = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::HeapType::indirectObject);
    auto crossThreadData = reinterpret_cast<uint8_t *>(ptrOffset(ioh->getCpuBase(), kernelDispatch->offsets.crossThreadOffset));
    const auto &explicitArgs = mockKernelImmData2->kernelDescriptor->payloadMappings.explicitArgs;
    const auto arg0SlmOffset = explicitArgs[0].as<NEO::ArgDescPointer>().slmOffset;
    const auto arg1SlmOffset = explicitArgs[1].as<NEO::ArgDescPointer>().slmOffset;

    EXPECT_EQ(inlineSlmSize, *reinterpret_cast<uint32_t *>(ptrOffset(crossThreadData, arg0SlmOffset)));
    EXPECT_EQ(inlineSlmSize + mutatedSlmArg0Size, *reinterpret_cast<uint32_t *>(ptrOffset(crossThreadData, arg1SlmOffset)));

    constexpr uint32_t expectedSlmTotalSize = 2 * MemoryConstants::kiloByte;
    EXPECT_EQ(expectedSlmTotalSize, kernelDispatch->slmTotalSizePerThreadGroup);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenRuntimeAdjustedSlmAllocationModeWithInlineSlmWhenMutatingToKernelWithUnsetLocalArgumentsThenLocalArgumentOffsetsIncludeInlineSlm) {
    constexpr uint32_t inlineSlmSize = 256;
    constexpr size_t initialSlmArg0Size = 512;
    constexpr size_t initialSlmArg1Size = 256;
    constexpr size_t mutatedSlmArg0Size = 1024;
    constexpr size_t mutatedSlmArg1Size = 512;

    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::slmBuffer, kernelAllMask);
    prepareKernelArg(1, L0::MCL::VariableType::slmBuffer, kernelAllMask);

    for (auto kernelImmData : {mockKernelImmData.get(), mockKernelImmData2.get()}) {
        auto &kernelDescriptor = *kernelImmData->kernelDescriptor;
        kernelDescriptor.kernelAttributes.slmInlineSize = inlineSlmSize;
        kernelDescriptor.kernelAttributes.slmAllocationMode = NEO::KernelDescriptor::SlmAllocationMode::runtimeAdjusted;
    }
    mockKernelImmData->kernelDescriptor->patchOffsetInSlmIfRequired(kernel->getCrossThreadDataSpan());

    EXPECT_EQ(ZE_RESULT_SUCCESS, kernel->setArgSlm(0, initialSlmArg0Size, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, kernel->setArgSlm(1, initialSlmArg1Size, nullptr));
    EXPECT_EQ(0u, kernel2->getSlmArgSizes()[0]);
    EXPECT_EQ(0u, kernel2->getSlmArgSizes()[1]);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;
    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->close());

    auto inactiveKernelSlmVariables = getVariableList(commandId, L0::MCL::VariableType::slmBuffer, kernel2.get());
    ASSERT_EQ(2u, inactiveKernelSlmVariables.size());
    EXPECT_EQ(inlineSlmSize, inactiveKernelSlmVariables[0]->getDesc().slmValue.slmBaseOffset);
    EXPECT_EQ(undefined<L0::MCL::SlmOffset>, inactiveKernelSlmVariables[1]->getDesc().slmValue.slmBaseOffset);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_kernel_argument_ext_desc_t slmArg0 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    ze_mutable_kernel_argument_ext_desc_t slmArg1 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    slmArg0.argIndex = 0;
    slmArg0.argSize = mutatedSlmArg0Size;
    slmArg0.commandId = commandId;
    slmArg0.pArgValue = nullptr;
    slmArg0.pNext = &slmArg1;
    slmArg1.argIndex = 1;
    slmArg1.argSize = mutatedSlmArg1Size;
    slmArg1.commandId = commandId;
    slmArg1.pArgValue = nullptr;
    mutableCommandsDesc.pNext = &slmArg0;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCommandList->close());

    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    auto kernelDispatch = mutation.kernelGroup->getCurrentMutableKernel()->getKernelDispatch();
    auto ioh = mutableCommandList->getBase()->getCmdContainer().getIndirectHeap(NEO::HeapType::indirectObject);
    auto crossThreadData = reinterpret_cast<uint8_t *>(ptrOffset(ioh->getCpuBase(), kernelDispatch->offsets.crossThreadOffset));
    const auto &explicitArgs = mockKernelImmData2->kernelDescriptor->payloadMappings.explicitArgs;
    const auto arg0SlmOffset = explicitArgs[0].as<NEO::ArgDescPointer>().slmOffset;
    const auto arg1SlmOffset = explicitArgs[1].as<NEO::ArgDescPointer>().slmOffset;

    EXPECT_EQ(inlineSlmSize, *reinterpret_cast<uint32_t *>(ptrOffset(crossThreadData, arg0SlmOffset)));
    EXPECT_EQ(inlineSlmSize + mutatedSlmArg0Size, *reinterpret_cast<uint32_t *>(ptrOffset(crossThreadData, arg1SlmOffset)));

    constexpr uint32_t expectedSlmTotalSize = 2 * MemoryConstants::kiloByte;
    EXPECT_EQ(expectedSlmTotalSize, kernelDispatch->slmTotalSizePerThreadGroup);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenTwoKernelsWhenKernelBufferSetAsArgumentIsFreedThenBufferIsNotUsed) {
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    void *usm1 = allocateUsm(4096);
    ASSERT_NE(nullptr, usm1);
    void *usm2 = allocateUsm(4096);

    auto svmAllocsManager = this->device->getDriverHandle()->getSvmAllocsManager();
    auto allocationProperties = NEO::SVMAllocsManager::SvmAllocationProperties{};
    auto freedMemory = svmAllocsManager->createSVMAlloc(4096, allocationProperties, this->context->rootDeviceIndices, this->context->deviceBitfields);
    ASSERT_NE(nullptr, freedMemory);

    resizeKernelArg(2);
    prepareKernelArg(0, L0::MCL::VariableType::buffer, kernel1Bit | kernel2Bit);
    prepareKernelArg(1, L0::MCL::VariableType::buffer, kernel1Bit | kernel2Bit);

    auto result = kernel->setArgBuffer(0, sizeof(void *), &usm1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel->setArgBuffer(1, sizeof(void *), &usm2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = kernel2->setArgBuffer(0, sizeof(void *), &usm1);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    result = kernel2->setArgBuffer(1, sizeof(void *), &freedMemory);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    svmAllocsManager->freeSVMAlloc(freedMemory);

    result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->updateMutableCommandKernels(1, &commandId, &kernel2Handle);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_mutable_group_count_ext_desc_t groupCountDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_COUNT_EXT_DESC};
    ze_mutable_group_size_ext_desc_t groupSizeDesc = {ZE_STRUCTURE_TYPE_MUTABLE_GROUP_SIZE_EXT_DESC};
    ze_mutable_kernel_argument_ext_desc_t kernelBufferArg1 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};
    ze_mutable_kernel_argument_ext_desc_t kernelBufferArg2 = {ZE_STRUCTURE_TYPE_MUTABLE_KERNEL_ARGUMENT_EXT_DESC};

    mutableCommandsDesc.pNext = &groupCountDesc;

    groupCountDesc.commandId = commandId;
    groupCountDesc.pGroupCount = &this->testGroupCount;
    groupCountDesc.pNext = &groupSizeDesc;

    groupSizeDesc.commandId = commandId;
    groupSizeDesc.groupSizeX = 1;
    groupSizeDesc.groupSizeY = 1;
    groupSizeDesc.groupSizeZ = 1;
    groupSizeDesc.pNext = &kernelBufferArg1;

    kernelBufferArg1.argIndex = 0;
    kernelBufferArg1.argSize = sizeof(void *);
    kernelBufferArg1.commandId = commandId;
    kernelBufferArg1.pArgValue = &usm1;
    kernelBufferArg1.pNext = &kernelBufferArg2;

    kernelBufferArg2.argIndex = 1;
    kernelBufferArg2.argSize = sizeof(void *);
    kernelBufferArg2.commandId = commandId;
    kernelBufferArg2.pArgValue = &usm2;

    result = mutableCommandList->updateMutableCommands(&mutableCommandsDesc);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    result = mutableCommandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto kernel2BufferVariables = getVariableList(commandId, L0::MCL::VariableType::buffer, kernel2.get());
    ASSERT_EQ(2u, kernel2BufferVariables.size());

    auto bufferVarArg1 = kernel2BufferVariables[0];
    auto gpuVa1PatchFullAddress = reinterpret_cast<void *>(bufferVarArg1->getBufferUsages().statelessWithoutOffset[0]);

    auto bufferVarArg2 = kernel2BufferVariables[1];
    auto gpuVa2PatchFullAddress = reinterpret_cast<void *>(bufferVarArg2->getBufferUsages().statelessWithoutOffset[0]);

    uint64_t usmPatchAddressValue = 0;
    memcpy(&usmPatchAddressValue, gpuVa1PatchFullAddress, sizeof(uint64_t));
    EXPECT_EQ(reinterpret_cast<uint64_t>(usm1), usmPatchAddressValue);

    memcpy(&usmPatchAddressValue, gpuVa2PatchFullAddress, sizeof(uint64_t));
    EXPECT_EQ(reinterpret_cast<uint64_t>(usm2), usmPatchAddressValue);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelSWTagsTest,
            givenEnableSWTagsWhenAppendLaunchKernelForTwoKernelMutationGroupThenSingleKernelSwTagIsInserted) {
    using MI_NOOP = typename FamilyType::MI_NOOP;

    // Create a kernel group with two kernels - only the main (active) kernel is dispatched,
    // the other kernel is only command-viewed and must not produce its own SW tag.
    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ASSERT_NE(0u, mutableCommandList->kernelMutations.size());
    auto &mutation = mutableCommandList->kernelMutations[commandId - 1];
    ASSERT_NE(nullptr, mutation.kernelGroup);

    auto cmdStream = mutableCommandList->getBase()->getCmdContainer().getCommandStream();
    auto usedSpaceBefore = cmdStream->getUsed();

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedSpaceAfter = cmdStream->getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    result = mutableCommandList->close();
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(cmdStream->getCpuBase(), usedSpaceBefore), usedSpaceAfter - usedSpaceBefore));
    auto noops = findAll<MI_NOOP *>(cmdList.begin(), cmdList.end());

    // SW tag for the active kernel of the kernel group must be inserted exactly once,
    // the inactive command-viewed kernel must not add its own SW tag.
    uint32_t kernelSwTagMarkerCount = 0;
    for (auto it = noops.begin(); it != noops.end(); ++it) {
        auto noop = genCmdCast<MI_NOOP *>(*(*it));
        if (NEO::SWTags::BaseTag::getMarkerNoopID(SWTags::OpCode::kernelName) == noop->getIdentificationNumber() &&
            noop->getIdentificationNumberRegisterWriteEnable() == true) {
            ++kernelSwTagMarkerCount;
        }
    }
    EXPECT_EQ(1u, kernelSwTagMarkerCount);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableCommandListKernelTest,
            givenForcePipeControlPriorToWalkerWhenAppendLaunchKernelForTwoKernelMutationGroupThenSinglePipeControlIsInsertedBeforeWalker) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;

    debugManager.flags.ForcePipeControlPriorToWalker.set(1);

    mutableCommandIdDesc.flags = kernelIsaMutationFlags;

    auto result = mutableCommandList->getNextCommandId(&mutableCommandIdDesc, 2, kernelMutationGroup, &commandId);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto cmdStream = mutableCommandList->getBase()->getCmdContainer().getCommandStream();
    auto usedSpaceBefore = cmdStream->getUsed();

    result = mutableCommandList->appendLaunchKernel(kernelHandle, this->testGroupCount, nullptr, 0, nullptr, this->testLaunchParams);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    auto usedSpaceAfter = cmdStream->getUsed();
    ASSERT_GT(usedSpaceAfter, usedSpaceBefore);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList, ptrOffset(cmdStream->getCpuBase(), usedSpaceBefore), usedSpaceAfter - usedSpaceBefore));

    auto itorWalker = NEO::UnitTestHelper<FamilyType>::findWalkerTypeCmd(cmdList.begin(), cmdList.end());
    ASSERT_NE(cmdList.end(), itorWalker);

    // ForcePipeControlPriorToWalker must insert exactly one PIPE_CONTROL before the walker.
    auto pipeControls = findAll<PIPE_CONTROL *>(cmdList.begin(), itorWalker);
    EXPECT_EQ(1u, pipeControls.size());
}

} // namespace ult
} // namespace L0
