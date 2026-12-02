/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_container/implicit_scaling.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/mutable_cmdlist/mutable_command_walker_hw.h"
#include "level_zero/core/test/unit_tests/sources/mutable_cmdlist/fixtures/mutable_hw_command_fixture.h"

namespace L0 {

namespace ult {

using MutableHwCommandTest = Test<MutableHwCommandFixture>;

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenCallingBasicGettersThenCorrectValuesAreReturned) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);

    EXPECT_EQ(this->indirectOffset, mutableWalker->getIndirectOffset());
    EXPECT_EQ(this->scratchOffset, mutableWalker->getScratchOffset());
    EXPECT_EQ(this->cmdBufferGpuPtr, mutableWalker->getWalkerCmdPointer());

    size_t inlineDataOffset = offsetof(WalkerType, TheStructure.Common.InlineData);
    EXPECT_EQ(inlineDataOffset, mutableWalker->getInlineDataOffset());

    auto walkerInlineDataPtr = ptrOffset(this->cmdBufferGpuPtr, inlineDataOffset);
    EXPECT_EQ(walkerInlineDataPtr, mutableWalker->getInlineDataPointer());

    auto cmdBufferInlineDataPtr = ptrOffset(this->cmdBufferCpuPtr, inlineDataOffset);
    EXPECT_EQ(cmdBufferInlineDataPtr, mutableWalker->getHostMemoryInlineDataPointer());

    size_t inlineDataSize = sizeof(WalkerType::TheStructure.Common.InlineData);
    EXPECT_EQ(inlineDataSize, mutableWalker->getInlineDataSize());

    auto mutableWalkerHw = static_cast<L0::MCL::MutableComputeWalkerHw<FamilyType> *>(this->mutableWalker.get());
    EXPECT_EQ(sizeof(WalkerType), mutableWalkerHw->getCommandSize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerMatchesComputeWalkerWhenObjectIsCreatedAndCopiedFromCpuMemoryThenExactCopyIsExpected) {
    using WalkerType = typename FamilyType::PorWalkerType;
    constexpr size_t dispatchPartSize = offsetof(WalkerType, TheStructure.Common.PostSync);
    constexpr size_t walkerSize = sizeof(WalkerType);
    constexpr size_t inlinePostSyncSize = walkerSize - dispatchPartSize;

    void *inlinePostSyncCmdBuffer = ptrOffset(this->cmdBufferGpuPtr, dispatchPartSize);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, false);
    void *inlinePostSyncCpuBuffer = ptrOffset(this->cmdBufferCpuPtr, dispatchPartSize);
    auto cpuBufferWalkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);
    // dummy post sync address in inline/post sync part of walker
    cpuBufferWalkerCmd->getPostSync().setDestinationAddress(0x2000);
    // dummy kernel start address in dispatch part of walker
    cpuBufferWalkerCmd->getInterfaceDescriptor().setKernelStartPointer(0xFF000);

    // true, true will do the full copy of compute walker
    mutableWalker->saveCpuBufferIntoGpuBuffer(true, true);
    EXPECT_EQ(0, memcmp(this->cmdBufferCpuPtr, this->cmdBufferGpuPtr, this->walkerCmdSize));

    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    // true, false parameter will not save post syncs to gpu buffer, but kernel ISA start address
    mutableWalker->saveCpuBufferIntoGpuBuffer(true, false);
    EXPECT_NE(0, memcmp(this->cmdBufferCpuPtr, this->cmdBufferGpuPtr, this->walkerCmdSize));
    EXPECT_EQ(0, memcmp(this->cmdBufferCpuPtr, this->cmdBufferGpuPtr, dispatchPartSize));
    EXPECT_NE(0, memcmp(inlinePostSyncCpuBuffer, inlinePostSyncCmdBuffer, inlinePostSyncSize));

    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    // false, true parameter will save post syncs to gpu buffer, but not kernel ISA start address
    mutableWalker->saveCpuBufferIntoGpuBuffer(false, true);
    EXPECT_NE(0, memcmp(this->cmdBufferCpuPtr, this->cmdBufferGpuPtr, this->walkerCmdSize));
    EXPECT_NE(0, memcmp(this->cmdBufferCpuPtr, this->cmdBufferGpuPtr, dispatchPartSize));
    EXPECT_EQ(0, memcmp(inlinePostSyncCpuBuffer, inlinePostSyncCmdBuffer, inlinePostSyncSize));

    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    // false, false will not copy any data
    mutableWalker->saveCpuBufferIntoGpuBuffer(false, false);
    EXPECT_NE(0, memcmp(this->cmdBufferCpuPtr, this->cmdBufferGpuPtr, this->walkerCmdSize));
    EXPECT_NE(0, memcmp(this->cmdBufferCpuPtr, this->cmdBufferGpuPtr, dispatchPartSize));
    EXPECT_NE(0, memcmp(inlinePostSyncCpuBuffer, inlinePostSyncCmdBuffer, inlinePostSyncSize));
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenSettingLocalIdsWalkOrderParametersThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;
    constexpr uint32_t emitLocalValue = 0b111;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    uint32_t walkOrder = 1;
    bool generateLocalId = true;

    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 3);
    EXPECT_EQ(emitLocalValue, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());

    EXPECT_EQ(0u, walkerCmd->getEmitLocalId());
    EXPECT_EQ(false, walkerCmd->getGenerateLocalId());
    EXPECT_EQ(0u, walkerCmd->getWalkOrder());

    generateLocalId = false;

    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 3);
    EXPECT_EQ(0u, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());

    walkOrder = 3;
    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 3);
    EXPECT_EQ(0u, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    generateLocalId = true;

    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 3);
    EXPECT_EQ(emitLocalValue, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());

    EXPECT_EQ(emitLocalValue, walkerCmd->getEmitLocalId());
    EXPECT_EQ(generateLocalId, walkerCmd->getGenerateLocalId());
    EXPECT_EQ(walkOrder, walkerCmd->getWalkOrder());

    // if cpu buffer is the same as argument, further update is stopped, verify it by cleaning gpu buffer
    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 0);
    EXPECT_EQ(emitLocalValue, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());

    EXPECT_EQ(0u, walkerCmd->getEmitLocalId());
    EXPECT_EQ(false, walkerCmd->getGenerateLocalId());
    EXPECT_EQ(0u, walkerCmd->getWalkOrder());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWith2LocalIdChannelsWhenSettingLocalIdsWalkOrderParametersThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    constexpr uint32_t emitLocalValue2 = 0b11;
    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    uint32_t walkOrder = 1;
    bool generateLocalId = true;

    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 2);
    EXPECT_EQ(emitLocalValue2, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWith1LocalIdChannelWhenSettingLocalIdsWalkOrderParametersThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    constexpr uint32_t emitLocalValue = 0b1;
    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    uint32_t walkOrder = 1;
    bool generateLocalId = true;

    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 1);
    EXPECT_EQ(emitLocalValue, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWithZeroLocalIdChannelsWhenSettingLocalIdsThenEmitLocalIdsIsNotSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    uint32_t walkOrder = 1;
    bool generateLocalId = true;

    mutableWalker->setGenerateLocalId(generateLocalId, walkOrder, 0);
    EXPECT_EQ(0u, cpuBuffer->getEmitLocalId());
    EXPECT_EQ(generateLocalId, cpuBuffer->getGenerateLocalId());
    EXPECT_EQ(walkOrder, cpuBuffer->getWalkOrder());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenSettingThreadsPerGroupThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    uint32_t numThreadPerThreadGroup = 4;

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setNumberThreadsPerThreadGroup(numThreadPerThreadGroup);
    EXPECT_EQ(numThreadPerThreadGroup, cpuBuffer->getInterfaceDescriptor().getNumberOfThreadsInGpgpuThreadGroup());
    EXPECT_EQ(0u, walkerCmd->getInterfaceDescriptor().getNumberOfThreadsInGpgpuThreadGroup());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setNumberThreadsPerThreadGroup(numThreadPerThreadGroup);
    EXPECT_EQ(numThreadPerThreadGroup, cpuBuffer->getInterfaceDescriptor().getNumberOfThreadsInGpgpuThreadGroup());
    EXPECT_EQ(numThreadPerThreadGroup, walkerCmd->getInterfaceDescriptor().getNumberOfThreadsInGpgpuThreadGroup());

    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    mutableWalker->setNumberThreadsPerThreadGroup(numThreadPerThreadGroup);
    EXPECT_EQ(numThreadPerThreadGroup, cpuBuffer->getInterfaceDescriptor().getNumberOfThreadsInGpgpuThreadGroup());
    EXPECT_EQ(0u, walkerCmd->getInterfaceDescriptor().getNumberOfThreadsInGpgpuThreadGroup());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenSettingNumberOfWorkGroupsThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    std::array<uint32_t, 3> numberWorkGroups = {4, 2, 2};

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setNumberWorkGroups(numberWorkGroups);

    EXPECT_EQ(numberWorkGroups[0], cpuBuffer->getThreadGroupIdXDimension());
    EXPECT_EQ(numberWorkGroups[1], cpuBuffer->getThreadGroupIdYDimension());
    EXPECT_EQ(numberWorkGroups[2], cpuBuffer->getThreadGroupIdZDimension());
    EXPECT_EQ(0u, walkerCmd->getThreadGroupIdXDimension());
    EXPECT_EQ(0u, walkerCmd->getThreadGroupIdYDimension());
    EXPECT_EQ(0u, walkerCmd->getThreadGroupIdZDimension());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setNumberWorkGroups(numberWorkGroups);

    EXPECT_EQ(numberWorkGroups[0], cpuBuffer->getThreadGroupIdXDimension());
    EXPECT_EQ(numberWorkGroups[1], cpuBuffer->getThreadGroupIdYDimension());
    EXPECT_EQ(numberWorkGroups[2], cpuBuffer->getThreadGroupIdZDimension());
    EXPECT_EQ(numberWorkGroups[0], walkerCmd->getThreadGroupIdXDimension());
    EXPECT_EQ(numberWorkGroups[1], walkerCmd->getThreadGroupIdYDimension());
    EXPECT_EQ(numberWorkGroups[2], walkerCmd->getThreadGroupIdZDimension());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenSettingGroupSizeThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    std::array<uint32_t, 3> workgroupSize = {4, 2, 2};

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setWorkGroupSize(workgroupSize, 3u);

    EXPECT_EQ(workgroupSize[0] - 1, cpuBuffer->getLocalXMaximum());
    EXPECT_EQ(workgroupSize[1] - 1, cpuBuffer->getLocalYMaximum());
    EXPECT_EQ(workgroupSize[2] - 1, cpuBuffer->getLocalZMaximum());
    EXPECT_EQ(0u, walkerCmd->getLocalXMaximum());
    EXPECT_EQ(0u, walkerCmd->getLocalYMaximum());
    EXPECT_EQ(0u, walkerCmd->getLocalZMaximum());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setWorkGroupSize(workgroupSize, 3u);

    EXPECT_EQ(workgroupSize[0] - 1, cpuBuffer->getLocalXMaximum());
    EXPECT_EQ(workgroupSize[1] - 1, cpuBuffer->getLocalYMaximum());
    EXPECT_EQ(workgroupSize[2] - 1, cpuBuffer->getLocalZMaximum());
    EXPECT_EQ(workgroupSize[0] - 1, walkerCmd->getLocalXMaximum());
    EXPECT_EQ(workgroupSize[1] - 1, walkerCmd->getLocalYMaximum());
    EXPECT_EQ(workgroupSize[2] - 1, walkerCmd->getLocalZMaximum());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenFewerLocalIdDimensionsThanWorkGroupDimensionsWhenSettingGroupSizeThenAllLocalIdMaximumsSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    std::array<uint32_t, 3> workgroupSize = {4, 2, 2};

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setWorkGroupSize(workgroupSize, 1u);

    EXPECT_EQ(workgroupSize[0] - 1, cpuBuffer->getLocalXMaximum());
    EXPECT_EQ(workgroupSize[1] - 1, cpuBuffer->getLocalYMaximum());
    EXPECT_EQ(workgroupSize[2] - 1, cpuBuffer->getLocalZMaximum());
    EXPECT_EQ(workgroupSize[0] - 1, walkerCmd->getLocalXMaximum());
    EXPECT_EQ(workgroupSize[1] - 1, walkerCmd->getLocalYMaximum());
    EXPECT_EQ(workgroupSize[2] - 1, walkerCmd->getLocalZMaximum());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenSettingExecutionMaskThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    uint32_t executionMask = 1;

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setExecutionMask(executionMask);
    EXPECT_EQ(executionMask, cpuBuffer->getExecutionMask());
    EXPECT_EQ(0u, walkerCmd->getExecutionMask());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->setExecutionMask(executionMask);
    EXPECT_EQ(executionMask, cpuBuffer->getExecutionMask());
    EXPECT_EQ(executionMask, walkerCmd->getExecutionMask());

    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    mutableWalker->setExecutionMask(executionMask);
    EXPECT_EQ(executionMask, cpuBuffer->getExecutionMask());
    EXPECT_EQ(0u, walkerCmd->getExecutionMask());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenUpdateSlmThenCorrectValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    uint32_t slmSize = 4u * MemoryConstants::kiloByte;
    auto expectedSlmSizeValue = NEO::EncodeDispatchKernel<FamilyType>::computeSlmValues(neoDevice->getHardwareInfo(), slmSize, neoDevice->getReleaseHelper());

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->updateSlmSize(*this->neoDevice, slmSize);

    EXPECT_EQ(expectedSlmSizeValue, cpuBuffer->getInterfaceDescriptor().getSharedLocalMemorySize());
    EXPECT_EQ(0u, walkerCmd->getInterfaceDescriptor().getSharedLocalMemorySize());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->updateSlmSize(*this->neoDevice, slmSize);
    EXPECT_EQ(expectedSlmSizeValue, cpuBuffer->getInterfaceDescriptor().getSharedLocalMemorySize());
    EXPECT_EQ(expectedSlmSizeValue, walkerCmd->getInterfaceDescriptor().getSharedLocalMemorySize());

    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    mutableWalker->updateSlmSize(*this->neoDevice, slmSize);
    EXPECT_EQ(expectedSlmSizeValue, cpuBuffer->getInterfaceDescriptor().getSharedLocalMemorySize());
    EXPECT_EQ(0u, walkerCmd->getInterfaceDescriptor().getSharedLocalMemorySize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenDebugFlagOverridesSlmAndUpdateSlmCalledThenOverrideValueSet) {
    using WalkerType = typename FamilyType::PorWalkerType;
    DebugManagerStateRestore restorer;

    auto walkerCmd = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    uint32_t slmSize = 4u * MemoryConstants::kiloByte;
    constexpr uint32_t overrideSlmSize = 16u * MemoryConstants::kiloByte;

    auto expectedSlmSizeValue = NEO::EncodeDispatchKernel<FamilyType>::computeSlmValues(neoDevice->getHardwareInfo(), overrideSlmSize, neoDevice->getReleaseHelper());

    debugManager.flags.OverrideSlmAllocationSize.set(expectedSlmSizeValue);

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->updateSlmSize(*this->neoDevice, slmSize);

    EXPECT_EQ(expectedSlmSizeValue, cpuBuffer->getInterfaceDescriptor().getSharedLocalMemorySize());
    EXPECT_EQ(0u, walkerCmd->getInterfaceDescriptor().getSharedLocalMemorySize());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    cpuBuffer = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    mutableWalker->updateSlmSize(*this->neoDevice, slmSize);
    EXPECT_EQ(expectedSlmSizeValue, cpuBuffer->getInterfaceDescriptor().getSharedLocalMemorySize());
    EXPECT_EQ(expectedSlmSizeValue, walkerCmd->getInterfaceDescriptor().getSharedLocalMemorySize());

    memset(this->cmdBufferGpuPtr, 0, this->walkerCmdSize);

    mutableWalker->updateSlmSize(*this->neoDevice, slmSize);
    EXPECT_EQ(expectedSlmSizeValue, cpuBuffer->getInterfaceDescriptor().getSharedLocalMemorySize());
    EXPECT_EQ(0u, walkerCmd->getInterfaceDescriptor().getSharedLocalMemorySize());
}

HWTEST2_F(MutableHwCommandTest,
          givenMutableComputeWalkerWhenSettingThreadGroupDispatchFieldsFromEncodersThenCorrectFieldsAreSet,
          IsAtLeastXeHpcCore) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    alignas(8) uint8_t controlWalkerBuffer[sizeof(WalkerType)];
    auto controlWalker = reinterpret_cast<WalkerType *>(controlWalkerBuffer);
    *controlWalker = walkerTemplate;
    auto controlIdd = controlWalker->getInterfaceDescriptor();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    auto walkerArgs = createMutableWalkerSpecificFieldsArguments();
    fillWalkerFields<WalkerType>(controlWalkerBuffer);

    NEO::EncodeDispatchKernel<FamilyType>::encodeThreadGroupDispatch(controlIdd, *neoDevice, neoDevice->getHardwareInfo(),
                                                                     walkerArgs.threadGroupDimensions, walkerArgs.threadGroupCount,
                                                                     walkerArgs.requiredThreadGroupDispatchSize, walkerArgs.grfCount,
                                                                     walkerArgs.threadsPerThreadGroup, walkerArgs.slmTotalSizePerThreadGroup > 0, *controlWalker);
    NEO::EncodeWalkerArgs encodeWalkerArgs{
        .kernelExecutionType = NEO::KernelExecutionType::defaultType,
        .requiredDispatchWalkOrder = NEO::RequiredDispatchWalkOrder::none,
        .maxFrontEndThreads = neoDevice->getDeviceInfo().maxFrontEndThreads,
        .requiredSystemFence = false,
        .hasSample = false};

    NEO::EncodeDispatchKernel<FamilyType>::encodeComputeDispatchAllWalker(*controlWalker, &controlIdd, neoDevice->getRootDeviceEnvironment(), encodeWalkerArgs);

    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);
    walkerArgs.updateGroupCount = true;

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdCpu = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);
    auto iddCpu = walkerCmdCpu->getInterfaceDescriptor();

    EXPECT_EQ(controlIdd.getThreadGroupDispatchSize(), iddCpu.getThreadGroupDispatchSize());
    if constexpr (requires { &WalkerType::getComputeDispatchAllWalkerEnable; }) {
        EXPECT_EQ(controlWalker->getComputeDispatchAllWalkerEnable(), walkerCmdCpu->getComputeDispatchAllWalkerEnable());
    }

    this->stageCommit = false;
    walkerArgs.updateGroupCount = false;
    walkerArgs.updateGroupSize = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdGpu = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);
    auto iddGpu = walkerCmdGpu->getInterfaceDescriptor();

    EXPECT_EQ(controlIdd.getThreadGroupDispatchSize(), iddGpu.getThreadGroupDispatchSize());
    if constexpr (requires { &WalkerType::getComputeDispatchAllWalkerEnable; }) {
        EXPECT_EQ(controlWalker->getComputeDispatchAllWalkerEnable(), walkerCmdGpu->getComputeDispatchAllWalkerEnable());
    }
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenSettingPreferredSlmSizeFieldsFromEncodersThenCorrectFieldsAreSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    alignas(8) uint8_t controlWalkerBuffer[sizeof(WalkerType)];
    auto controlWalker = reinterpret_cast<WalkerType *>(controlWalkerBuffer);
    *controlWalker = walkerTemplate;
    auto controlIdd = controlWalker->getInterfaceDescriptor();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);

    this->slmTotalSizePerThreadGroup = 4 * MemoryConstants::kiloByte;
    auto walkerArgs = createMutableWalkerSpecificFieldsArguments();
    walkerArgs.isSlmKernel = true;
    walkerArgs.updateSlm = true;

    fillWalkerFields<WalkerType>(controlWalkerBuffer);

    NEO::EncodeSlmSizePerSubSliceArgs slmArgs{
        .threadsPerThreadGroup = walkerArgs.threadsPerThreadGroup,
        .workloadThreadGroupCount = walkerArgs.threadGroupCount,
        .slmTotalSizePerThreadGroup = walkerArgs.slmTotalSizePerThreadGroup,
        .grfCount = walkerArgs.grfCount,
        .slmPolicy = static_cast<NEO::SlmPolicy>(walkerArgs.slmPolicy)};

    NEO::EncodeDispatchKernel<FamilyType>::encodeSlmSizePerSubSlice(&controlIdd, neoDevice->getRootDeviceEnvironment(), slmArgs);

    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdCpu = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);
    auto iddCpu = walkerCmdCpu->getInterfaceDescriptor();

    EXPECT_EQ(controlIdd.getPreferredSlmAllocationSize(), iddCpu.getPreferredSlmAllocationSize());

    this->stageCommit = false;
    walkerArgs.updateSlm = false;
    walkerArgs.updateGroupSize = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdGpu = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);
    auto iddGpu = walkerCmdGpu->getInterfaceDescriptor();

    EXPECT_EQ(controlIdd.getPreferredSlmAllocationSize(), iddGpu.getPreferredSlmAllocationSize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerOnSlmKernelWhenSettingPreferredSlmSizeFieldsFromEncodersAndNoUpdateRequiredThenNoFieldsAreSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);

    this->slmTotalSizePerThreadGroup = 4 * MemoryConstants::kiloByte;
    auto walkerArgs = createMutableWalkerSpecificFieldsArguments();
    walkerArgs.isSlmKernel = true;
    walkerArgs.updateSlm = false;
    walkerArgs.updateGroupSize = false;

    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdCpu = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);
    auto iddCpu = walkerCmdCpu->getInterfaceDescriptor();

    EXPECT_EQ(0u, iddCpu.getPreferredSlmAllocationSize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerOnSlmKernelWhenOnlyGroupCountIsUpdatedThenPreferredSlmSizeIsEncodedForNewGroupCount) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    alignas(8) uint8_t controlWalkerBuffer[sizeof(WalkerType)];
    auto controlWalker = reinterpret_cast<WalkerType *>(controlWalkerBuffer);
    *controlWalker = walkerTemplate;
    auto controlIdd = controlWalker->getInterfaceDescriptor();

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);

    this->slmTotalSizePerThreadGroup = 4 * MemoryConstants::kiloByte;
    auto walkerArgs = createMutableWalkerSpecificFieldsArguments();
    walkerArgs.isSlmKernel = true;
    walkerArgs.updateGroupCount = true;

    NEO::EncodeSlmSizePerSubSliceArgs slmArgs{
        .threadsPerThreadGroup = walkerArgs.threadsPerThreadGroup,
        .workloadThreadGroupCount = walkerArgs.threadGroupCount,
        .slmTotalSizePerThreadGroup = walkerArgs.slmTotalSizePerThreadGroup,
        .grfCount = walkerArgs.grfCount,
        .slmPolicy = static_cast<NEO::SlmPolicy>(walkerArgs.slmPolicy)};

    NEO::EncodeDispatchKernel<FamilyType>::encodeSlmSizePerSubSlice(&controlIdd, neoDevice->getRootDeviceEnvironment(), slmArgs);
    if (controlIdd.getPreferredSlmAllocationSize() == 0u) {
        GTEST_SKIP();
    }

    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdCpu = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);
    auto iddCpu = walkerCmdCpu->getInterfaceDescriptor();

    EXPECT_EQ(controlIdd.getPreferredSlmAllocationSize(), iddCpu.getPreferredSlmAllocationSize());

    this->stageCommit = false;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdGpu = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);
    auto iddGpu = walkerCmdGpu->getInterfaceDescriptor();

    EXPECT_EQ(controlIdd.getPreferredSlmAllocationSize(), iddGpu.getPreferredSlmAllocationSize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerWhenSettingImplicitScalingFieldsFromEncodersThenCorrectFieldsAreSet) {
    using WalkerType = typename FamilyType::PorWalkerType;

    auto walkerTemplate = FamilyType::template getInitGpuWalker<WalkerType>();
    alignas(8) uint8_t controlWalkerBuffer[sizeof(WalkerType)];
    auto controlWalker = reinterpret_cast<WalkerType *>(controlWalkerBuffer);
    *controlWalker = walkerTemplate;

    this->stageCommit = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);

    auto walkerArgs = createMutableWalkerSpecificFieldsArguments();
    walkerArgs.updateGroupCount = true;
    walkerArgs.partitionCount = 2;
    neoDevice->deviceBitfield.reset();
    neoDevice->deviceBitfield.set(0b11);

    fillWalkerFields<WalkerType>(controlWalkerBuffer);

    NEO::ImplicitScalingDispatchCommandArgs implicitScalingArgs{
        0x1000,                          // workPartitionAllocationGpuVa
        neoDevice,                       // device
        nullptr,                         // outWalkerPtr
        walkerArgs.requiredPartitionDim, // requiredPartitionDim
        walkerArgs.partitionCount,       // partitionCount
        walkerArgs.totalWorkGroupSize,   // workgroupSize
        walkerArgs.threadGroupCount,     // threadGroupCount
        false,                           // useSecondaryBatchBuffer
        true,                            // apiSelfCleanup
        false,                           // dcFlush
        false,                           // forceExecutionOnSingleTile
        true,                            // blockDispatchToCommandBuffer
        false};                          // isRequiredDispatchWorkGroupOrder

    NEO::ImplicitScalingDispatch<FamilyType>::dispatchCommands(this->commandStream,
                                                               *controlWalker,
                                                               neoDevice->getDeviceBitfield(),
                                                               implicitScalingArgs);

    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdCpu = reinterpret_cast<WalkerType *>(this->cmdBufferCpuPtr);

    EXPECT_EQ(controlWalker->getPartitionType(), walkerCmdCpu->getPartitionType());
    EXPECT_EQ(controlWalker->getPartitionSize(), walkerCmdCpu->getPartitionSize());

    this->stageCommit = false;
    walkerArgs.updateGroupCount = false;
    walkerArgs.updateGroupSize = true;
    createDefaultMutableWalker<FamilyType, WalkerType>(&walkerTemplate, true, true);
    fillWalkerFields<WalkerType>(this->cmdBufferCpuPtr);

    mutableWalker->updateSpecificFields(*neoDevice, walkerArgs);
    auto walkerCmdGpu = reinterpret_cast<WalkerType *>(this->cmdBufferGpuPtr);

    EXPECT_EQ(controlWalker->getPartitionType(), walkerCmdGpu->getPartitionType());
    EXPECT_EQ(controlWalker->getPartitionSize(), walkerCmdGpu->getPartitionSize());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            MutableHwCommandTest,
            givenMutableComputeWalkerCreatedCommandViewWhenDeletingCommandViewThenIsSuccessfullyFreed) {
    void *cmdView = L0::MCL::MutableComputeWalkerHw<FamilyType>::createCommandBuffer();
    L0::MCL::MutableComputeWalkerHw<FamilyType>::deleteCommandBuffer(cmdView);
    cmdView = nullptr;
    L0::MCL::MutableComputeWalkerHw<FamilyType>::deleteCommandBuffer(cmdView);
}
} // namespace ult
} // namespace L0
