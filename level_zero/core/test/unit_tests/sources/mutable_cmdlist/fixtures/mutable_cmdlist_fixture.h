/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/definitions/engine_group_types.h"
#include "shared/test/common/helpers/variable_backup.h"

#include "level_zero/core/source/cmdlist/cmdlist_launch_params.h"
#include "level_zero/core/test/unit_tests/fixtures/bcs_split_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/module_fixture.h"
#include "level_zero/core/test/unit_tests/sources/mutable_cmdlist/mocks/mock_mutable_cmdlist.h"

namespace NEO {
class GraphicsAllocation;
} // namespace NEO

namespace L0 {
struct Event;
struct Kernel;

namespace ult {

struct MutableCommandListFixtureInit : public ModuleImmutableDataFixture {
    static constexpr uint16_t defaultCrossThreadOffset = 64;
    static constexpr uint16_t defaultNextArgOffset = 32;
    static constexpr uint32_t crossThreadInitSize = 1024;
    static constexpr uint32_t kernelIsaMutationFlags = ZE_MUTABLE_COMMAND_EXT_FLAG_KERNEL_ARGUMENTS |
                                                       ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_COUNT |
                                                       ZE_MUTABLE_COMMAND_EXT_FLAG_GROUP_SIZE |
                                                       ZE_MUTABLE_COMMAND_EXT_FLAG_KERNEL_INSTRUCTION;

    static constexpr uint32_t kernel1Bit = (1u << 0);
    static constexpr uint32_t kernel2Bit = (1u << 1);
    static constexpr uint32_t kernelAllMask = kernel1Bit | kernel2Bit;

    void setUp(bool createInOrder, int32_t useSemaphore64);
    void tearDown();

    std::unique_ptr<MockImmutableData> prepareKernelImmData(uint32_t isaSize);
    std::unique_ptr<MockModule> prepareModule(MockImmutableData *immData);
    std::unique_ptr<MutableCommandList> createMutableCmdList();
    L0::Event *createTestEvent(bool cbEvent, bool signalScope, bool timestamp, bool externalMemory, bool externalFlag);
    void *allocateUsm(size_t size);
    void *allocateDeviceUsm(size_t size);
    NEO::GraphicsAllocation *getUsmAllocation(void *usm);
    void resizeKernelArg(uint32_t resize);
    void prepareKernelArg(uint16_t argIndex, L0::MCL::VariableType varType, uint32_t kernelMask);
    std::vector<L0::MCL::Variable *> getVariableList(uint64_t commandId, L0::MCL::VariableType varType, L0::Kernel *kernelOption);
    void overridePatchedScratchAddress(uint64_t scratchAddress);
    void enableCooperativeSyncBuffer(uint32_t kernelMask);
    void setupGroupCountOffsets(uint32_t kernelMask);
    bool isAllocationInMutableResidency(MutableCommandList *mcl, NEO::GraphicsAllocation *allocation) const;
    void prepareBigIsaKernel();

    void fillOffsets(CrossThreadDataOffset offsets[3], uint32_t srcOffset, size_t num) {
        for (size_t i = 0; i < num; ++i) {
            offsets[i] = srcOffset + static_cast<decltype(srcOffset)>(i * sizeof(srcOffset));
        }
    };

    template <typename FamilyType>
    void waitCbEventBelongToCurrentMutateToDifferent();

    template <typename FamilyType>
    void waitCbEventBelongToCurrentMutateToCurrent();

    template <typename FamilyType>
    void waitCbEventBelongToDifferentMutateToCurrent();

    template <typename FamilyType>
    void waitCbEventBelongToDifferentNoopMutateBack();

    template <typename FamilyType>
    void waitCbEventBelongToDifferentMutateToDifferent();

    struct MutableWaitEventsOnAppendOperationsData {
        CommandToPatchContainer *outWaitCmds = nullptr;

        ze_event_handle_t signalEvent = nullptr;
        ze_event_handle_t *waitEvents = nullptr;

        ze_image_handle_t srcImageHandle = nullptr;
        ze_image_handle_t dstImageHandle = nullptr;

        uint32_t numWaitEvents = 0;
        ze_result_t result = ZE_RESULT_SUCCESS;

        bool skipAddingWaitEventsToResidency = false;
        bool cbEventAsWaitEvent = false;
    };

    using MutableEventOnAppendOperationCallback = void (MutableCommandListFixtureInit::*)(MutableWaitEventsOnAppendOperationsData *callbackData);

    void mutableWaitEventsOnAppendBarrierCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendRangesBarrierCallback(MutableWaitEventsOnAppendOperationsData *callbackData);

    void mutableWaitEventsOnAppendImageCopyFromMemoryCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendImageCopyFromMemoryExtCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendImageCopyToMemoryCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendImageCopyToMemoryExtCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendImageCopyCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendImageCopyRegionCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendMemoryCopyCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendMemoryCopyRegionCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendMemoryCopyWithParametersCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendMemoryCopyFromContextCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendMemoryFillCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendMemoryFillWithParametersCallback(MutableWaitEventsOnAppendOperationsData *callbackData);

    void mutableWaitEventsOnAppendWaitOnEventsCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendWriteGlobalTimestampCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendQueryKernelTimestampsCallback(MutableWaitEventsOnAppendOperationsData *callbackData);
    void mutableWaitEventsOnAppendHostFunctionCallback(MutableWaitEventsOnAppendOperationsData *callbackData);

    template <typename FamilyType>
    void mutableWaitEventsOnAppendOperations(MutableEventOnAppendOperationCallback callback,
                                             bool doNotSelectWaitEvents,
                                             bool createCbEvent,
                                             bool doNotGetNextCommandId);

    ze_mutable_command_id_ext_desc_t mutableCommandIdDesc = {ZE_STRUCTURE_TYPE_MUTABLE_COMMAND_ID_EXT_DESC};
    ze_mutable_commands_ext_desc_t mutableCommandsDesc = {ZE_STRUCTURE_TYPE_MUTABLE_COMMANDS_EXT_DESC};

    CmdListKernelLaunchParams testLaunchParams = {};

    std::vector<void *> usmAllocations;
    std::vector<void *> deviceUsmAllocations;
    std::vector<ze_event_handle_t> eventHandles;
    std::vector<L0::Event *> events;
    std::vector<ze_event_pool_handle_t> eventPoolHandles;
    std::vector<void *> externalStorages;

    std::unique_ptr<MockImmutableData> mockKernelImmData;
    std::unique_ptr<MockImmutableData> mockKernelImmData2;
    std::unique_ptr<MockImmutableData> mockKernelImmDataBigIsa;
    std::unique_ptr<MutableCommandList> mutableCommandList;
    std::unique_ptr<MockKernel> kernel;
    std::unique_ptr<MockKernel> kernel2;
    std::unique_ptr<MockKernel> kernelBigIsa;
    std::unique_ptr<MockModule> module2;
    std::unique_ptr<MockModule> moduleBigIsa;
    std::unique_ptr<VariableBackup<::NEO::HardwareInfo>> backupHwInfo;

    uint64_t commandId = 0;
    uint64_t externalEventCounterValue = 0x10;
    uint64_t *externalEventDeviceAddress = nullptr;
    uint64_t externalEventIncrementValue = 0x2;

    uintptr_t nextIsaPtr = 0x1234000;

    ze_kernel_handle_t kernelHandle = nullptr;
    ze_kernel_handle_t kernel2Handle = nullptr;
    ze_kernel_handle_t kernelBigIsaHandle = nullptr;
    ze_kernel_handle_t kernelMutationGroup[2] = {};

    ze_group_count_t testGroupCount = {1, 1, 1};

    uint32_t kernelArgCount = 0;
    uint32_t eventsInPoolCount = 32;
    uint32_t currentEventPoolIndex = 0;

    ::NEO::EngineGroupType engineGroupType;

    uint16_t crossThreadOffset = defaultCrossThreadOffset;
    uint16_t nextArgOffset = defaultNextArgOffset;

    bool createInOrder = false;
    bool createCopyOffload = false;
    bool l3FlushAfterPostSyncEnabled = false;
    bool qwordInUse = false;
    bool sem64bSupport = false;
    bool lriRequired = false;
};

template <bool createInOrderT, int32_t useSemaphore64>
struct MutableCommandListFixture : public MutableCommandListFixtureInit {
    void setUp() {
        MutableCommandListFixtureInit::setUp(createInOrderT, useSemaphore64);
    }
};

struct MutableCommandListSWTagsFixture : public MutableCommandListFixture<false, -1> {
    void setUp();
};

struct MutableCommandListDualStreamCopyOffloadFixture : public MutableCommandListFixture<true, 0> {
    void setUp();

    std::unique_ptr<VariableBackup<NEO::HardwareInfo>> hwInfoBackup;
};

struct MutableCommandListRecordedBcsSplitFixture : public MutableCommandListFixture<true, 0> {
    void setUp();

    static constexpr uint32_t numCopyEngines = 4;

    RecordedBcsSplitSetup recordedBcsSplitSetup;
};

struct WhiteBoxMutableResidencyAllocations : public ::L0::MCL::MutableResidencyAllocations {
    using MutableResidencyAllocations::addedAllocations;
};

} // namespace ult
} // namespace L0
