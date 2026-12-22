/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/command_stream/transfer_direction.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/mocks/mock_os_context.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/api/internal/l0_event.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event_imp.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/fixtures/module_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"
#include "level_zero/core/test/unit_tests/mocks/mock_event.h"
#include "level_zero/core/test/unit_tests/sources/helper/ze_object_utils.h"

namespace L0 {
namespace ult {

struct InOrderFixtureMockEvent : public EventImp<uint32_t> {
    using EventImp<uint32_t>::Event::counterBasedMode;
    using EventImp<uint32_t>::Event::isFromIpcPool;
    using EventImp<uint32_t>::Event::counterBasedFlags;
    using EventImp<uint32_t>::Event::exportedIpcServerHandles;
    using EventImp<uint32_t>::Event::externalEvent;
    using EventImp<uint32_t>::Event::unregisterExportedIpcHandles;
    using EventImp<uint32_t>::Event::isSharableCounterBased;
    using EventImp<uint32_t>::Event::isTimestampEvent;
    using EventImp<uint32_t>::Event::cbEventWithProfiling;
    using EventImp<uint32_t>::Event::inOrderExecHelper;
    using EventImp<uint32_t>::Event::isCbIpcCommunicationUpdateNeeded;
    using EventImp<uint32_t>::isTimestampPopulated;
    using EventImp<uint32_t>::eventPoolAllocation;
    using EventImp<uint32_t>::maxPacketCount;
    using EventImp<uint32_t>::csrs;
    using EventImp<uint32_t>::signalScope;
    using EventImp<uint32_t>::waitScope;
    using EventImp<uint32_t>::unsetCmdQueue;
    using EventImp<uint32_t>::externalInterruptId;
    using EventImp<uint32_t>::latestUsedCmdQueue;
    using EventImp<uint32_t>::isCompleted;
    using EventImp<uint32_t>::isDualCopyOffloadEvent;

    void makeCounterBasedInitiallyDisabled(MultiGraphicsAllocation &poolAllocation) {
        resetInOrderTimestampNode(nullptr, 0);
        counterBasedMode = CounterBasedMode::initiallyDisabled;
        resetCompletionStatus();
        counterBasedFlags = 0;
        this->eventPoolAllocation = &poolAllocation;
        this->hostAddressFromPool = ptrOffset(eventPoolAllocation->getGraphicsAllocation(0)->getUnderlyingBuffer(), eventPoolOffset);
        reset();
    }

    void makeCounterBasedImplicitlyDisabled(MultiGraphicsAllocation &poolAllocation) {
        resetInOrderTimestampNode(nullptr, 0);
        counterBasedMode = CounterBasedMode::implicitlyDisabled;
        resetCompletionStatus();
        counterBasedFlags = 0;
        this->eventPoolAllocation = &poolAllocation;
        this->hostAddressFromPool = ptrOffset(eventPoolAllocation->getGraphicsAllocation(0)->getUnderlyingBuffer(), eventPoolOffset);
        reset();
    }
};

class WhiteboxSharableEventDataHelper : public SharableEventDataHelper {
  public:
    using SharableEventDataHelper::allocation;
    using SharableEventDataHelper::allocationOffset;
    using SharableEventDataHelper::eventDataNode;
    using SharableEventDataHelper::eventDataPtr;
    using SharableEventDataHelper::localTempStorage;
};

class WhiteboxInOrderExecEventHelper : public InOrderExecEventHelper {
  public:
    using InOrderExecEventHelper::baseDeviceAddress;
    using InOrderExecEventHelper::deviceCounterAllocation;
    using InOrderExecEventHelper::fromExternalMemory;
    using InOrderExecEventHelper::hostCounterAllocation;
    using InOrderExecEventHelper::hostStorageDuplicated;
    using InOrderExecEventHelper::imported2WayCounterOffset;
    using InOrderExecEventHelper::imported2WayDeviceCounterHandle;
    using InOrderExecEventHelper::imported2WayExportedPid;
    using InOrderExecEventHelper::imported2WayHostCounterHandle;
    using InOrderExecEventHelper::imported2WayHostCounterOffset;
    using InOrderExecEventHelper::inOrderExecInfo;
    using InOrderExecEventHelper::sharableEventDataHelper;
    using InOrderExecEventHelper::timestampNodes;
    using InOrderExecEventHelper::twoWayIpcSharing;

    InOrderExecEventData *getInOrderExecEventDataPtr() {
        return static_cast<WhiteboxSharableEventDataHelper &>(sharableEventDataHelper).eventDataPtr;
    }
};

class WhiteboxInOrderExecInfo : public InOrderExecInfo {
  public:
    using InOrderExecInfo::numDevicePartitionsToWait;
    using InOrderExecInfo::numHostPartitionsToWait;
    using InOrderExecInfo::tempTimestampNodes;
};

struct InOrderCmdListFixture : public ::Test<ModuleFixture> {
    void SetUp() override {
        NEO::debugManager.flags.ForcePreemptionMode.set(static_cast<int32_t>(NEO::PreemptionMode::Disabled));
        NEO::debugManager.flags.ResolveDependenciesViaPipeControls.set(0u);
        NEO::debugManager.flags.ProgramQueueSwitchPointAfterBlit.set(0);

        ::Test<ModuleFixture>::SetUp();
        createKernel();

        const_cast<KernelDescriptor &>(kernel->getKernelDescriptor()).kernelAttributes.flags.usesPrintf = false;
    }

    void TearDown() override {
        events.clear();

        ::Test<ModuleFixture>::TearDown();
    }

    DestroyableZeUniquePtr<InOrderFixtureMockEvent> createAggregatedEvent(uint64_t counterValue, uint64_t incrementValue, uint64_t *deviceAddress) {
        ze_event_handle_t outEvent = nullptr;
        ze_event_counter_based_external_aggregate_storage_desc_t aggregateStorageProperties = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_AGGREGATE_STORAGE_DESC};
        aggregateStorageProperties.completionValue = counterValue;
        aggregateStorageProperties.deviceAddress = deviceAddress;
        aggregateStorageProperties.incrementValue = incrementValue;

        ze_event_counter_based_desc_t counterBasedDesc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
        counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE;
        counterBasedDesc.pNext = &aggregateStorageProperties;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &outEvent));

        auto eventObj = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(outEvent));

        return DestroyableZeUniquePtr<InOrderFixtureMockEvent>(eventObj);
    }

    DestroyableZeUniquePtr<InOrderFixtureMockEvent> createStandaloneCbEvent(const ze_base_desc_t *pNext) {
        constexpr uint32_t counterBasedFlags = (ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE | ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_NON_IMMEDIATE);

        const EventDescriptor eventDescriptor = {
            .eventPoolAllocation = nullptr,
            .extensions = pNext,
            .totalEventSize = 0,
            .maxPacketsCount = 0,
            .counterBasedFlags = counterBasedFlags,
            .index = 0,
            .signalScope = 0,
            .waitScope = 0,
            .timestampPool = false,
            .kernelMappedTsPoolFlag = false,
            .importedIpcPool = false,
            .ipcPool = false,
            .externalEvent = false,
        };

        standaloneCbEventStorage.push_back(1);

        uint64_t *hostAddress = &(standaloneCbEventStorage.data()[standaloneCbEventStorage.size() - 1]);
        uint64_t *deviceAddress = reinterpret_cast<uint64_t *>(0xABCDEF010000ULL);

        ze_result_t result = ZE_RESULT_SUCCESS;
        auto event = static_cast<InOrderFixtureMockEvent *>(Event::create<uint64_t>(eventDescriptor, device, result));
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);

        event->getInOrderExecEventHelper().assignData(1, 0, 1, 1, nullptr, nullptr, castToUint64(deviceAddress), 0, hostAddress, 0, 0, true, true);

        return DestroyableZeUniquePtr<InOrderFixtureMockEvent>(event);
    }

    template <typename GfxFamily>
    std::unique_ptr<L0::EventPool> createEvents(uint32_t numEvents, bool timestampEvent) {
        ze_event_pool_desc_t eventPoolDesc = {};
        eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;
        eventPoolDesc.count = numEvents;

        ze_event_pool_counter_based_exp_desc_t counterBasedExtension = {ZE_STRUCTURE_TYPE_COUNTER_BASED_EVENT_POOL_EXP_DESC};
        counterBasedExtension.flags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE | ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_NON_IMMEDIATE;
        eventPoolDesc.pNext = &counterBasedExtension;

        if (timestampEvent) {
            eventPoolDesc.flags |= ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;
        }

        ze_event_desc_t eventDesc = {};
        eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;

        auto eventPool = std::unique_ptr<L0::EventPool>(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));

        for (uint32_t i = 0; i < numEvents; i++) {
            eventDesc.index = i;
            events.emplace_back(DestroyableZeUniquePtr<InOrderFixtureMockEvent>(static_cast<InOrderFixtureMockEvent *>(Event::create<typename GfxFamily::TimestampPacketType>(eventPool.get(), &eventDesc, device, returnValue))));
            EXPECT_EQ(Event::CounterBasedMode::explicitlyEnabled, events.back()->counterBasedMode);
            EXPECT_TRUE(events.back()->isCounterBased());
            EXPECT_EQ(counterBasedExtension.flags, events.back()->counterBasedFlags);
        }

        return eventPool;
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createImmCmdList() {
        return createImmCmdListImpl<gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>>(false);
    }

    template <GFXCORE_FAMILY gfxCoreFamily, typename CmdListT>
    DestroyableZeUniquePtr<CmdListT> createImmCmdListImpl(bool copyOffloadEnabled, bool inOrderExecution = true) {
        auto cmdList = makeZeUniquePtr<CmdListT>();

        auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;

        ze_command_queue_desc_t desc = {};
        desc.flags = inOrderExecution ? ZE_COMMAND_QUEUE_FLAG_IN_ORDER : 0;

        mockCmdQs.emplace_back(std::make_unique<Mock<CommandQueue>>(device, csr, &desc));

        cmdList->cmdQImmediate = mockCmdQs[createdCmdLists].get();
        cmdList->cmdListType = CommandList::CommandListType::typeImmediate;
        cmdList->initialize(device, NEO::EngineGroupType::renderCompute, 0u);
        cmdList->commandContainer.setImmediateCmdListCsr(csr);
        if (inOrderExecution) {
            cmdList->enableInOrderExecution();
        }

        if (copyOffloadEnabled) {
            cmdList->enableCopyOperationOffload();
            cmdList->copyOperationFenceSupported = device->getProductHelper().isDeviceToHostCopySignalingFenceRequired();
            if (inOrderExecution && preallocateCopyOffloadHostCounterSlots && cmdList->inOrderExecInfo->isHostStorageDuplicated()) {
                for (size_t queueIndex = 0; queueIndex < DualStreamCopyOffload::numCopyOffloadQueues; queueIndex++) {
                    if (cmdList->cmdQImmediateCopyOffload[queueIndex]) {
                        cmdList->inOrderExecInfo->addHostCounterSlot(DualStreamCopyOffload::getHostCounterSlot(queueIndex), device->getHostInOrderCounterAllocator()->getTag());
                    }
                }
            }
        }

        if (inOrderExecution) {
            completeHostAddress<gfxCoreFamily>(cmdList.get());
        }

        createdCmdLists++;

        return cmdList;
    }

    template <GFXCORE_FAMILY gfxCoreFamily, typename CmdListT>
    void completeHostAddress(CmdListT *cmdList) {
        uint64_t maxValue = std::numeric_limits<uint64_t>::max();
        for (uint32_t hostCounterSlot = 0; hostCounterSlot < NEO::InOrderExecInfo::maxHostCounterSlots; hostCounterSlot++) {
            if ((hostCounterSlot > 0) && !cmdList->inOrderExecInfo->hasHostCounterSlot(hostCounterSlot)) {
                continue;
            }
            void *hostAddress = ptrOffset(cmdList->inOrderExecInfo->getBaseHostAddress(hostCounterSlot), cmdList->inOrderExecInfo->getAllocationOffset());
            for (uint32_t i = 0; i < cmdList->inOrderExecInfo->getNumHostPartitionsToWait(); i++) {
                memcpy(hostAddress, &maxValue, sizeof(maxValue));
                hostAddress = ptrOffset(hostAddress, device->getL0GfxCoreHelper().getImmediateWritePostSyncOffset());
            }
        }
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>> createRegularCmdList(bool copyOnly) {
        auto cmdList = makeZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>>();

        auto csr = device->getNEODevice()->getDefaultEngine().commandStreamReceiver;

        ze_command_queue_desc_t desc = {};

        mockCmdQs.emplace_back(std::make_unique<Mock<CommandQueue>>(device, csr, &desc));

        auto engineType = copyOnly ? EngineGroupType::copy : EngineGroupType::renderCompute;

        cmdList->initialize(device, engineType, ZE_COMMAND_LIST_FLAG_IN_ORDER);

        createdCmdLists++;

        return cmdList;
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createCopyOnlyImmCmdList() {
        auto cmdList = createImmCmdList<gfxCoreFamily>();

        cmdList->engineGroupType = EngineGroupType::copy;

        mockCopyOsContext = std::make_unique<NEO::MockOsContext>(0, NEO::EngineDescriptorHelper::getDefaultDescriptor({device->getProductHelper().getDefaultCopyEngine(), EngineUsage::regular}, DeviceBitfield(1)));
        cmdList->getCsr(false)->setupContext(*mockCopyOsContext);
        return cmdList;
    }

    template <typename FamilyType>
    GenCmdList::iterator findBltFillCmd(GenCmdList::iterator begin, GenCmdList::iterator end) {
        using XY_COPY_BLT = typename std::remove_const<decltype(FamilyType::cmdInitXyCopyBlt)>::type;

        if constexpr (!std::is_same<XY_COPY_BLT, typename FamilyType::XY_BLOCK_COPY_BLT>::value) {
            auto fillItor = find<typename FamilyType::MEM_SET *>(begin, end);
            if (fillItor != end) {
                return fillItor;
            }
        }

        return find<typename FamilyType::XY_COLOR_BLT *>(begin, end);
    }

    void *allocHostMem(size_t size) {
        ze_host_mem_alloc_desc_t desc = {};
        void *ptr = nullptr;
        context->allocHostMem(&desc, size, 1, &ptr);

        return ptr;
    }

    void *allocDeviceMem(size_t size) {
        void *alloc = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        context->allocDeviceMem(device->toHandle(), &deviceDesc, size, 4096u, &alloc);

        return alloc;
    }

    template <typename GfxFamily>
    bool verifyInOrderDependency(GenCmdList::iterator &cmd, uint64_t counter, uint64_t syncVa, bool qwordCounter, bool isBcs);

    template <typename GfxFamily>
    typename GfxFamily::PIPE_CONTROL *findInOrderCounterSignalPipeControl(GenCmdList &cmdList, uint64_t deviceSyncVa);

    template <typename FamilyType>
    void expectEventEndTimestampAfterDcFlush(GenCmdList &cmdList, uint64_t eventAddress, uint64_t completionAddress, GenCmdList::iterator &completionItor);

    template <typename FamilyType>
    void expectEventEndTimestampAfterDcFlushAndInOrderCounterSignal(GenCmdList &cmdList, uint64_t eventAddress, uint64_t completionAddress, uint64_t counterAddress);

    template <typename FamilyType, typename CmdListType>
    void appendLaunchKernelAndExpectEventEndTimestampAfterDcFlush(CmdListType &commandList);

    DebugManagerStateRestore restorer;
    std::unique_ptr<NEO::MockOsContext> mockCopyOsContext;

    uint32_t createdCmdLists = 0;
    std::vector<DestroyableZeUniquePtr<InOrderFixtureMockEvent>> events;
    std::vector<std::unique_ptr<Mock<CommandQueue>>> mockCmdQs;
    std::vector<uint64_t> standaloneCbEventStorage;
    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    ze_group_count_t groupCount = {3, 2, 1};
    CmdListKernelLaunchParams launchParams = {};
    CmdListMemoryCopyParams copyParams = {};
    bool preallocateCopyOffloadHostCounterSlots = true;
};

template <typename GfxFamily>
bool InOrderCmdListFixture::verifyInOrderDependency(GenCmdList::iterator &cmd, uint64_t counter, uint64_t syncVa, bool qwordCounter, bool isBcs) {
    using MI_SEMAPHORE_WAIT = typename GfxFamily::MI_SEMAPHORE_WAIT;
    using MI_LOAD_REGISTER_IMM = typename GfxFamily::MI_LOAD_REGISTER_IMM;

    const bool useSemaphore64bCmd = this->device->getNEODevice()->getDeviceInfo().semaphore64bCmdSupport;
    const bool lriRequired = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(qwordCounter, useSemaphore64bCmd);

    if (lriRequired) {
        auto lri = genCmdCast<MI_LOAD_REGISTER_IMM *>(*cmd);
        if (!lri) {
            return false;
        }

        uint32_t base = (isBcs) ? RegisterOffsets::bcs0Base : 0x0;
        EXPECT_EQ(getLowPart(counter), lri->getDataDword());
        EXPECT_EQ(RegisterOffsets::csGprR0 + base, lri->getRegisterOffset());

        lri++;

        EXPECT_EQ(getHighPart(counter), lri->getDataDword());
        EXPECT_EQ(RegisterOffsets::csGprR0 + 4 + base, lri->getRegisterOffset());

        std::advance(cmd, 2);
    }

    auto semaphoreCmd = genCmdCast<MI_SEMAPHORE_WAIT *>(*cmd);
    if (!semaphoreCmd) {
        return false;
    }

    EXPECT_EQ(syncVa, NEO::UnitTestHelper<GfxFamily>::getSemaphoreWaitAddress(semaphoreCmd));
    EXPECT_EQ(MI_SEMAPHORE_WAIT::COMPARE_OPERATION::COMPARE_OPERATION_SAD_GREATER_THAN_OR_EQUAL_SDD, semaphoreCmd->getCompareOperation());

    if (qwordCounter) {
        if (lriRequired) {
            EXPECT_EQ(0u, NEO::UnitTestHelper<GfxFamily>::getSemaphoreWaitData(semaphoreCmd));
        } else {
            EXPECT_EQ(counter, NEO::UnitTestHelper<GfxFamily>::getSemaphoreWaitData(semaphoreCmd));
        }
    } else {
        EXPECT_EQ(0u, getHighPart(counter));
        EXPECT_EQ(getLowPart(counter), NEO::UnitTestHelper<GfxFamily>::getSemaphoreWaitData(semaphoreCmd));
    }

    cmd++;
    return true;
}

template <typename GfxFamily>
typename GfxFamily::PIPE_CONTROL *InOrderCmdListFixture::findInOrderCounterSignalPipeControl(GenCmdList &cmdList, uint64_t deviceSyncVa) {
    using PIPE_CONTROL = typename GfxFamily::PIPE_CONTROL;

    auto pipeControls = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
    for (auto &it : pipeControls) {
        auto pcCmd = genCmdCast<PIPE_CONTROL *>(*it);
        if (pcCmd == nullptr || pcCmd->getPostSyncOperation() == PIPE_CONTROL::POST_SYNC_OPERATION::POST_SYNC_OPERATION_NO_WRITE) {
            continue;
        }

        uint64_t address = pcCmd->getAddress();

        if (address == deviceSyncVa) {
            return pcCmd;
        }
    }

    return nullptr;
}

template <typename FamilyType>
void InOrderCmdListFixture::expectEventEndTimestampAfterDcFlush(GenCmdList &cmdList, uint64_t eventAddress, uint64_t completionAddress, GenCmdList::iterator &completionItor) {
    using WalkerType = typename FamilyType::DefaultWalkerType;
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using MI_STORE_REGISTER_MEM = typename FamilyType::MI_STORE_REGISTER_MEM;

    completionItor = cmdList.end();
    auto walkers = NEO::UnitTestHelper<FamilyType>::findAllWalkerTypeCmds(cmdList.begin(), cmdList.end());
    ASSERT_FALSE(walkers.empty());
    for (auto &walkerItor : walkers) {
        EXPECT_NE(eventAddress, genCmdCast<WalkerType *>(*walkerItor)->getPostSync().getDestinationAddress());
    }

    auto dcFlushItor = std::find_if(walkers.back(), cmdList.end(), [](void *cmd) {
        auto pipeControl = genCmdCast<PIPE_CONTROL *>(cmd);
        return pipeControl && pipeControl->getDcFlushEnable();
    });
    ASSERT_NE(cmdList.end(), dcFlushItor);

    completionItor = std::find_if(dcFlushItor, cmdList.end(), [completionAddress](void *cmd) {
        auto storeRegister = genCmdCast<MI_STORE_REGISTER_MEM *>(cmd);
        return storeRegister && storeRegister->getMemoryAddress() == completionAddress;
    });
    EXPECT_NE(cmdList.end(), completionItor);
}

template <typename FamilyType>
void InOrderCmdListFixture::expectEventEndTimestampAfterDcFlushAndInOrderCounterSignal(GenCmdList &cmdList, uint64_t eventAddress, uint64_t completionAddress, uint64_t counterAddress) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    GenCmdList::iterator completionItor;
    expectEventEndTimestampAfterDcFlush<FamilyType>(cmdList, eventAddress, completionAddress, completionItor);
    if (completionItor == cmdList.end()) {
        return;
    }

    auto counterSignalItor = std::find_if(completionItor, cmdList.end(), [counterAddress](void *cmd) {
        if (auto storeData = genCmdCast<MI_STORE_DATA_IMM *>(cmd)) {
            return storeData->getAddress() == counterAddress;
        }
        auto pipeControl = genCmdCast<PIPE_CONTROL *>(cmd);
        return pipeControl && pipeControl->getPostSyncOperation() != PIPE_CONTROL::POST_SYNC_OPERATION::POST_SYNC_OPERATION_NO_WRITE && pipeControl->getAddress() == counterAddress;
    });
    EXPECT_NE(cmdList.end(), counterSignalItor);
}

template <typename FamilyType, typename CmdListType>
void InOrderCmdListFixture::appendLaunchKernelAndExpectEventEndTimestampAfterDcFlush(CmdListType &commandList) {
    commandList.dcFlushSupport = true;
    commandList.compactL3FlushEventPacket = true;
    commandList.crossEngineCacheFlushRequired = true;

    auto eventPool = createEvents<FamilyType>(1, true);
    auto cmdStream = commandList.getCmdContainer().getCommandStream();
    auto offset = cmdStream->getUsed();

    EXPECT_EQ(ZE_RESULT_SUCCESS, commandList.appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams));

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));

    GenCmdList::iterator completionItor;
    expectEventEndTimestampAfterDcFlush<FamilyType>(cmdList, events[0]->getGpuAddress(device), events[0]->getCompletionFieldGpuAddress(device), completionItor);
}

struct ProgrammaticWaitFixture : public InOrderCmdListFixture {
    void SetUp() override {
        NEO::debugManager.flags.EnableWalkerPostSyncSkip.set(0);
        InOrderCmdListFixture::SetUp();
        auto &descriptor = const_cast<NEO::KernelDescriptor &>(kernel->getKernelDescriptor());
        descriptor.kernelAttributes.hasImageWriteArg = false;
    }

    CmdListKernelLaunchParams consumerLaunchParams = {};
};

struct MultiTileInOrderCmdListFixture : public InOrderCmdListFixture {
    void SetUp() override {
        NEO::debugManager.flags.CreateMultipleSubDevices.set(partitionCount);
        NEO::debugManager.flags.EnableImplicitScaling.set(4);
        NEO::debugManager.flags.EnableWalkerPostSyncSkip.set(0);

        InOrderCmdListFixture::SetUp();
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createMultiTileImmCmdList() {
        auto cmdList = createImmCmdList<gfxCoreFamily>();

        cmdList->partitionCount = partitionCount;

        return cmdList;
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>>> createMultiTileRegularCmdList(bool copyOnly) {
        auto cmdList = createRegularCmdList<gfxCoreFamily>(copyOnly);

        cmdList->partitionCount = partitionCount;

        return cmdList;
    }

    const uint32_t partitionCount = 2;
};

struct MultiTileSynchronizedDispatchFixture : public MultiTileInOrderCmdListFixture {
    void SetUp() override {
        NEO::debugManager.flags.ForceSynchronizedDispatchMode.set(1);
        MultiTileInOrderCmdListFixture::SetUp();
    }
};

struct AggregatedBcsSplitTests : public ::testing::Test {
    using MockEvent = WhiteBox<L0::EventImp<uint64_t>>;

    virtual bool useAggregatedEventsMode() const { return true; }

    void SetUp() override {
        debugManager.flags.SplitBcsAggregatedEventsMode.set(useAggregatedEventsMode() ? 1 : 0);
        debugManager.flags.SplitBcsCopy.set(1);
        debugManager.flags.SplitBcsCopyOffloadOnly.set(0);
        debugManager.flags.SplitBcsRequiredTileCount.set(expectedTileCount);
        debugManager.flags.SplitBcsRequiredEnginesCount.set(expectedEnginesCount);
        debugManager.flags.SplitBcsMask.set(0b11110);
        debugManager.flags.SplitBcsTransferDirectionMask.set(transferDirectionMask);
        debugManager.flags.SkipHpBcsInitialization.set(skipHpBcsInitialization);

        createDevice();
        context = Context::fromHandle(driverHandle->getDefaultContext());
        cmdList = createCmdList(true);
    }

    void createDevice() {
        auto hwInfo = *NEO::defaultHwInfo;
        hwInfo.featureTable.ftrBcsInfo = 0b111111111;
        hwInfo.capabilityTable.blitterOperationsSupported = true;
        auto neoDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo, 0);

        NEO::DeviceVector devices;
        devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));

        for (uint32_t i = 1; i < expectedNumRootDevices; i++) {
            auto neoRootDevice = NEO::MockDevice::createWithExecutionEnvironment<NEO::MockDevice>(&hwInfo, neoDevice->getExecutionEnvironment(), i);
            devices.push_back(std::unique_ptr<NEO::Device>(neoRootDevice));
        }

        driverHandle = std::make_unique<Mock<L0::DriverHandle>>();
        driverHandle->initialize(std::move(devices));
        setupFabricDriverModels(*driverHandle);

        this->device = driverHandle->devices[0];

        bcsSplit = static_cast<Device *>(device)->bcsSplit.get();
    }

    uint32_t queryCopyOrdinal() {
        uint32_t count = 0;
        device->getCommandQueueGroupProperties(&count, nullptr);

        std::vector<ze_command_queue_group_properties_t> groups;
        groups.resize(count);

        device->getCommandQueueGroupProperties(&count, groups.data());

        for (uint32_t i = 0; i < count; i++) {
            if (groups[i].flags == ZE_COMMAND_QUEUE_GROUP_PROPERTY_FLAG_COPY) {
                return i;
            }
        }

        EXPECT_TRUE(false);
        return 0;
    }

    DestroyableZeUniquePtr<L0::CommandList> createCmdList(bool copyOnly) {
        ze_result_t returnValue;

        ze_command_queue_desc_t desc = {};
        desc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
        desc.ordinal = copyOnly ? queryCopyOrdinal() : 0;

        DestroyableZeUniquePtr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                                         &desc,
                                                                                         false,
                                                                                         copyOnly ? NEO::EngineGroupType::copy : NEO::EngineGroupType::compute,
                                                                                         returnValue));

        auto &inOrderExecInfo = commandList->getInOrderExecInfo();
        if (inOrderExecInfo->isHostStorageDuplicated() && commandList->isDualStreamCopyOffloadOperation(true)) {
            for (size_t queueIndex = 0; queueIndex < DualStreamCopyOffload::numCopyOffloadQueues; queueIndex++) {
                inOrderExecInfo->addHostCounterSlot(DualStreamCopyOffload::getHostCounterSlot(queueIndex), device->getHostInOrderCounterAllocator()->getTag());
            }
        }
        for (uint32_t hostCounterSlot = 0; hostCounterSlot < NEO::InOrderExecInfo::maxHostCounterSlots; hostCounterSlot++) {
            if ((hostCounterSlot == 0) || inOrderExecInfo->hasHostCounterSlot(hostCounterSlot)) {
                *inOrderExecInfo->getBaseHostAddress(hostCounterSlot) = std::numeric_limits<uint64_t>::max();
            }
        }

        return commandList;
    }

    void *allocHostMem() {
        void *alloc = nullptr;
        ze_host_mem_alloc_desc_t deviceDesc = {};
        context->allocHostMem(&deviceDesc, copySize, 4096, &alloc);

        return alloc;
    }

    void *allocDeviceMem(L0::Device *device) {
        void *alloc = nullptr;
        ze_device_mem_alloc_desc_t deviceDesc = {};
        ze_result_t result = context->allocDeviceMem(device->toHandle(), &deviceDesc, copySize, 4096u, &alloc);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        return alloc;
    }

    DestroyableZeUniquePtr<MockEvent> createAggregatedEvent(uint64_t counterValue, uint64_t incrementValue, uint64_t *deviceAddress) {
        ze_event_handle_t outEvent = nullptr;
        ze_event_counter_based_external_aggregate_storage_desc_t aggregateStorageProperties = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_EXTERNAL_AGGREGATE_STORAGE_DESC};
        aggregateStorageProperties.completionValue = counterValue;
        aggregateStorageProperties.deviceAddress = deviceAddress;
        aggregateStorageProperties.incrementValue = incrementValue;

        ze_event_counter_based_desc_t counterBasedDesc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
        counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE;
        counterBasedDesc.pNext = &aggregateStorageProperties;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &outEvent));

        auto eventObj = static_cast<MockEvent *>(Event::fromHandle(outEvent));

        return DestroyableZeUniquePtr<MockEvent>(eventObj);
    }

    DebugManagerStateRestore restore;
    CmdListMemoryCopyParams copyParams = {};
    std::unique_ptr<Mock<L0::DriverHandle>> driverHandle;
    L0::Device *device = nullptr;
    DestroyableZeUniquePtr<L0::CommandList> cmdList;
    BcsSplit *bcsSplit = nullptr;
    Context *context = nullptr;
    const size_t copySize = 4 * MemoryConstants::megaByte;
    const int32_t transferDirectionMask = ~(1 << static_cast<int32_t>(TransferDirection::localToLocal));

    uint32_t expectedTileCount = 1;
    uint32_t expectedEnginesCount = 4;
    int32_t skipHpBcsInitialization = 0;
    uint32_t expectedNumRootDevices = 1;
};

struct CopyOffloadInOrderFixture : public InOrderCmdListFixture {
    void SetUp() override {
        debugManager.flags.EnableLocalMemory.set(1);
        debugManager.flags.EnableBlitterForEnqueueOperations.set(1);
        debugManager.flags.SkipHpBcsInitialization.set(skipHpBcsInitialization);
        backupHwInfo = std::make_unique<VariableBackup<NEO::HardwareInfo>>(defaultHwInfo.get());
        defaultHwInfo->capabilityTable.blitterOperationsSupported = true;
        defaultHwInfo->featureTable.ftrBcsInfo = bcsInfoMask;
        InOrderCmdListFixture::SetUp();
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createImmCmdListWithOffload() {
        return createImmCmdListImpl<gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>>(true);
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createImmCmdListWithOffloadHint(ze_command_queue_priority_t priority) {
        ze_command_queue_desc_t queueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
        queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER | ZE_COMMAND_QUEUE_FLAG_COPY_OFFLOAD_HINT;
        queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
        queueDesc.priority = priority;
        ze_command_list_handle_t cmdListHandle = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreateImmediate(context->toHandle(), device->toHandle(), &queueDesc, &cmdListHandle));
        return DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>>(static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>> *>(CommandList::fromHandle(cmdListHandle)));
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createOutOfOrderImmCmdListWithOffload() {
        return createImmCmdListImpl<gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>>(true, false);
    }

    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>> createMultiTileImmCmdListWithOffload(uint32_t partitionCount) {
        auto cmdList = createImmCmdListWithOffload<gfxCoreFamily>();
        cmdList->partitionCount = partitionCount;
        return cmdList;
    }

    uint32_t copyData1 = 0;
    uint32_t copyData2 = 0;
    const CopyOffloadMode nonDualStreamMode = CopyOffloadModes::dualStream + 1;
    std::unique_ptr<VariableBackup<NEO::HardwareInfo>> backupHwInfo;
    NEO::BcsInfoMask bcsInfoMask = 0b111;
    int32_t skipHpBcsInitialization = 0;
};

struct CopyOffloadWriteEngineInOrderFixture : public CopyOffloadInOrderFixture {
    void SetUp() override {
        debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
        debugManager.flags.EnableCopyWithStagingBuffers.set(0);
        debugManager.flags.CopyOffloadWriteEngine.set(1);
        bcsInfoMask = 0b1111;
        CopyOffloadInOrderFixture::SetUp();
    }
};

struct CopyOffloadWriteEngineWithoutHpCopyEngineInOrderFixture : public CopyOffloadWriteEngineInOrderFixture {
    void SetUp() override {
        skipHpBcsInitialization = 1;
        CopyOffloadWriteEngineInOrderFixture::SetUp();
    }
};

struct CopyOffloadWriteEngineSingleCopyEngineInOrderFixture : public CopyOffloadInOrderFixture {
    void SetUp() override {
        debugManager.flags.OverrideCopyOffloadMode.set(CopyOffloadModes::dualStream);
        debugManager.flags.EnableCopyWithStagingBuffers.set(0);
        debugManager.flags.CopyOffloadWriteEngine.set(1);
        const auto productHelper = NEO::ProductHelper::create(defaultHwInfo->platform.eProductFamily);
        bcsInfoMask = 0;
        bcsInfoMask.set(NEO::EngineHelpers::getBcsIndex(productHelper->getDefaultCopyEngine()));
        CopyOffloadInOrderFixture::SetUp();
    }
};

} // namespace ult
} // namespace L0
