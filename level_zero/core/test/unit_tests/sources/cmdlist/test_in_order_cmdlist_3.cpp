/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/api/internal/l0_event.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/test/unit_tests/fixtures/in_order_cmd_list_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_event.h"

#include <cstring>
#include <map>
#include <vector>

namespace L0 {
namespace ult {
struct InOrderIpcTests : public InOrderCmdListFixture {
    void SetUp() override {
        InOrderCmdListFixture::SetUp();

        static_cast<NEO::MockMemoryManager *>(device->getDriverHandle()->getMemoryManager())->storeIpcAllocations = true;
        setOpaqueHandleSupport(true);
    }

    void assignInternalHandle(GraphicsAllocation *allocation) {
        auto memoryAllocation = static_cast<MemoryAllocation *>(allocation);
        if (memoryAllocation && memoryAllocation->internalHandle == 0) {
            memoryAllocation->internalHandle = ++internalHandleCounter;
        }
    }

    void enableEventSharing(InOrderFixtureMockEvent &event) {
        event.isSharableCounterBased = true;

        auto &inOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(event.inOrderExecHelper);
        auto &sharableEventDataHelper = static_cast<WhiteboxSharableEventDataHelper &>(inOrderEventHelper.sharableEventDataHelper);

        if (!sharableEventDataHelper.allocation && sharableEventDataHelper.eventDataPtr) {
            // Standalone non-IPC events use local temp storage by default. Switch to a sharable
            // tag node so IPC export paths can be exercised in tests.
            auto savedData = *sharableEventDataHelper.eventDataPtr;
            sharableEventDataHelper.localTempStorage.reset();
            sharableEventDataHelper.eventDataPtr = nullptr;

            auto node = device->getInOrderSharableEventDataAllocator()->getTag();
            node->initialize();
            sharableEventDataHelper.initializeFromTagNode(*node, device->getRootDeviceIndex());
            *sharableEventDataHelper.eventDataPtr = savedData;
        }

        if (event.getInOrderExecEventHelper().isDataAssigned()) {
            assignInternalHandle(event.getInOrderExecEventHelper().getDeviceCounterAllocation());
            assignInternalHandle(event.getInOrderExecEventHelper().getHostCounterAllocation());
            assignInternalHandle(sharableEventDataHelper.allocation);
        }
    }

    void setOpaqueHandleSupport(bool enable) {
        context->settings.useOpaqueHandle = enable ? (OpaqueHandlingType::nthandle | OpaqueHandlingType::pidfd) : OpaqueHandlingType::none;

        auto defaultContext = Context::fromHandle(Context::fromHandle(device->getDriverHandle()->getDefaultContext()));
        defaultContext->settings.useOpaqueHandle = context->settings.useOpaqueHandle;
    }

    uint64_t internalHandleCounter = 0;
};

struct CounterBasedIpcImportTrackingContext : public Context {
    using Context::Context;

    struct ImportCall {
        uint64_t handle = 0;
        NEO::AllocationType allocationType = NEO::AllocationType::unknown;
        bool isHostIpcAllocation = false;
        unsigned int processId = 0;
        bool isOpaqueHandle = false;
        bool hadReservedHandleData = false;
    };

    std::pair<NEO::GraphicsAllocation *, void *> importMemHandle(ze_device_handle_t hDevice, uint64_t handle, NEO::AllocationType allocationType, bool isHostIpcAllocation, unsigned int processId, ze_ipc_memory_flags_t flags, void *reservedHandleData, bool compressedMemory, bool isOpaqueHandle, uint64_t physicalOffset, NEO::SvmAllocationData &importedAllocData) override {
        importCalls.push_back({handle, allocationType, isHostIpcAllocation, processId, isOpaqueHandle, reservedHandleData != nullptr});

        auto allocationIt = allocations.find(handle);
        if (allocationIt == allocations.end()) {
            return {nullptr, nullptr};
        }

        return {allocationIt->second, allocationIt->second->getUnderlyingBuffer()};
    }

    std::vector<ImportCall> importCalls;
    std::map<uint64_t, NEO::GraphicsAllocation *> allocations;
};

HWTEST_F(InOrderIpcTests, givenInvalidCbEventWhenOpenIpcCalledThenReturnError) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto nonTsEvent = createEvents<FamilyType>(1, false);
    auto tsEvent = createEvents<FamilyType>(1, true);

    ze_ipc_event_counter_based_handle_t cbIpcHandle = {};

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

    enableEventSharing(*events[0]);
    enableEventSharing(*events[1]);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);

    enableEventSharing(*events[0]);
    enableEventSharing(*events[1]);

    auto mockMemoryManager = static_cast<NEO::MockMemoryManager *>(device->getDriverHandle()->getMemoryManager());
    EXPECT_EQ(events[0]->getInOrderExecEventHelper().isHostStorageDuplicated() ? 3u : 2u, mockMemoryManager->registerIpcExportedAllocationCalled);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

    EXPECT_EQ(events[0]->getInOrderExecEventHelper().isHostStorageDuplicated() ? 6u : 4u, mockMemoryManager->registerIpcExportedAllocationCalled);

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &cbIpcHandle));

    auto &inOrderExecHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());
    inOrderExecHelper.fromExternalMemory = true;

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

    inOrderExecHelper.fromExternalMemory = false;

    events[0]->makeCounterBasedImplicitlyDisabled(nonTsEvent->getAllocation());
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));
}

HWTEST_F(InOrderIpcTests, givenCbEventWhenCreatingFromApiThenOpenIpcHandle) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    ze_event_counter_based_desc_t counterBasedDesc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE;
    ze_event_handle_t ipcEvent = nullptr;
    ze_event_handle_t nonIpcEvent = nullptr;
    ze_event_handle_t timestampIpcEvent = nullptr;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &nonIpcEvent));

    counterBasedDesc.flags |= ZE_EVENT_COUNTER_BASED_FLAG_IPC;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &ipcEvent));

    counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_IPC | ZE_EVENT_COUNTER_BASED_FLAG_DEVICE_TIMESTAMP;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &timestampIpcEvent));

    counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_IPC | ZE_EVENT_COUNTER_BASED_FLAG_HOST_TIMESTAMP;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &timestampIpcEvent));

    ze_ipc_event_counter_based_handle_t cbIpcHandle = {};

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nonIpcEvent, 0, nullptr, launchParams);
    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, ipcEvent, 0, nullptr, launchParams);

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(nonIpcEvent, &cbIpcHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(ipcEvent, &cbIpcHandle));

    zeEventDestroy(ipcEvent);
    zeEventDestroy(nonIpcEvent);
}

HWTEST_F(InOrderIpcTests, givenCounterBasedEventWhenCreatingThenSharableTagNodeIsUsedOnlyForIpcEvents) {
    ze_event_counter_based_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    desc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE;
    ze_event_handle_t nonIpcHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &desc, &nonIpcHandle));

    auto nonIpcEvent = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(nonIpcHandle));
    auto &nonIpcSharableHelper = static_cast<WhiteboxSharableEventDataHelper &>(static_cast<WhiteboxInOrderExecEventHelper &>(nonIpcEvent->inOrderExecHelper).sharableEventDataHelper);

    EXPECT_EQ(nullptr, nonIpcSharableHelper.allocation);
    EXPECT_NE(nullptr, nonIpcSharableHelper.eventDataPtr);

    desc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_IPC;
    ze_event_handle_t ipcHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &desc, &ipcHandle));

    auto ipcEvent = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(ipcHandle));
    auto &ipcSharableHelper = static_cast<WhiteboxSharableEventDataHelper &>(static_cast<WhiteboxInOrderExecEventHelper &>(ipcEvent->inOrderExecHelper).sharableEventDataHelper);

    EXPECT_NE(nullptr, ipcSharableHelper.allocation);
    EXPECT_NE(nullptr, ipcSharableHelper.eventDataPtr);

    zeEventDestroy(nonIpcHandle);
    zeEventDestroy(ipcHandle);
}

HWTEST_F(InOrderIpcTests, givenIncorrectInternalHandleWhenGetIsCalledThenReturnError) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    ze_ipc_event_counter_based_handle_t zeIpcData = {};

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    auto deviceAlloc = static_cast<MemoryAllocation *>(events[0]->getInOrderExecEventHelper().getDeviceCounterAllocation());
    deviceAlloc->internalHandle = std::numeric_limits<uint64_t>::max();

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    if (events[0]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        deviceAlloc->internalHandle = 1;
        static_cast<MemoryAllocation *>(events[0]->getInOrderExecEventHelper().getHostCounterAllocation())->internalHandle = std::numeric_limits<uint64_t>::max();
        EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));
    }
}

HWTEST_F(InOrderIpcTests, givenCounterOffsetWhenOpenIsCalledThenPassCorrectData) {
    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(2, false);

    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);

    // Enable sharing on events[0] first to consume tag #0, so events[1] gets a non-zero allocationOffset.
    enableEventSharing(*events[0]);
    enableEventSharing(*events[1]);
    auto &inOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[1]->inOrderExecHelper);
    auto &sharableEventDataHelper = static_cast<WhiteboxSharableEventDataHelper &>(inOrderEventHelper.sharableEventDataHelper);

    auto communicationAllocation = sharableEventDataHelper.getAllocation();
    EXPECT_NE(0u, sharableEventDataHelper.allocationOffset);

    auto eventDataPtr = inOrderEventHelper.getInOrderExecEventDataPtr();

    eventDataPtr->counterOffset = 0x100;
    eventDataPtr->devicePartitions = 2;
    eventDataPtr->hostPartitions = 3;

    static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get())->numDevicePartitionsToWait = 2;
    static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get())->numHostPartitionsToWait = 3;
    static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();
    auto deviceAlloc = static_cast<MemoryAllocation *>(inOrderEventHelper.getDeviceCounterAllocation());
    auto hostAlloc = static_cast<MemoryAllocation *>(inOrderEventHelper.getHostCounterAllocation());
    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &zeIpcData));

    IpcCounterBasedEventData &ipcData = *reinterpret_cast<IpcCounterBasedEventData *>(zeIpcData.data);

    EXPECT_EQ(0u, ipcData.oneWayCounterValue);
    EXPECT_EQ(0u, ipcData.oneWayPartitionCount);

    EXPECT_TRUE(static_cast<MemoryAllocation *>(communicationAllocation)->internalHandle == ipcData.communicationAllocHandle);
    EXPECT_TRUE(sharableEventDataHelper.allocationOffset == ipcData.allocOffset);
    EXPECT_TRUE(events[1]->counterBasedFlags == ipcData.counterBasedFlags);
    EXPECT_TRUE(events[1]->signalScope == ipcData.signalScopeFlags);
    EXPECT_TRUE(events[1]->waitScope == ipcData.waitScopeFlags);

    EXPECT_EQ(eventDataPtr->deviceAllocIpcHandle, deviceAlloc->internalHandle);
    EXPECT_TRUE(events[1]->getInOrderExecEventHelper().isHostStorageDuplicated() ? hostAlloc->internalHandle : 0u == eventDataPtr->hostAllocIpcHandle);

    EXPECT_TRUE(events[1]->getInOrderExecBaseSignalValue() == eventDataPtr->counterValue);
    EXPECT_TRUE(events[1]->getInOrderAllocationOffset() == eventDataPtr->counterOffset);

    auto expectedOffset = static_cast<uint32_t>(events[1]->getInOrderExecEventHelper().getBaseDeviceAddress() - events[1]->getInOrderExecEventHelper().getDeviceCounterAllocation()->getGpuAddress());
    EXPECT_NE(0u, expectedOffset);

    EXPECT_TRUE(expectedOffset == eventDataPtr->deviceIpcAllocOffset);

    if (events[1]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        auto expectedHostOffset = ptrDiff(events[1]->getInOrderExecEventHelper().getBaseHostCpuAddress(), events[1]->getInOrderExecEventHelper().getHostCounterAllocation()->getUnderlyingBuffer());
        EXPECT_NE(0u, expectedHostOffset);
        EXPECT_EQ(expectedHostOffset, eventDataPtr->hostIpcAllocOffset);
    } else {
        EXPECT_EQ(eventDataPtr->hostIpcAllocOffset, 0u);
    }

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenCounterOffsetWhenSignalingThenRefreshIpcData) {
    NEO::TagAllocatorBase *deviceAllocator = device->getDeviceInOrderCounterAllocator();
    NEO::TagAllocatorBase *hostAllocator = device->getHostInOrderCounterAllocator();

    deviceAllocator->getTag();
    hostAllocator->getTag();

    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto allocator = device->getDeviceInOrderCounterAllocator();
    while (allocator->getGfxAllocations().size() == 1) {
        allocator->getTag();
    }
    allocator->getTag();

    if (immCmdList1->inOrderExecInfo->isHostStorageDuplicated()) {
        while (hostAllocator->getGfxAllocations().size() == 1) {
            hostAllocator->getTag();
        }
        hostAllocator->getTag();
    }

    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(2, false);

    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);

    enableEventSharing(*events[1]);
    assignInternalHandle(immCmdList1->inOrderExecInfo->getDeviceCounterAllocation());
    assignInternalHandle(immCmdList1->inOrderExecInfo->getHostCounterAllocation(0));

    EXPECT_NE(immCmdList1->inOrderExecInfo->getDeviceCounterAllocation(), immCmdList2->inOrderExecInfo->getDeviceCounterAllocation());

    auto &inOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[1]->inOrderExecHelper);

    auto eventDataPtr = inOrderEventHelper.getInOrderExecEventDataPtr();

    static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &zeIpcData));

    {
        auto deviceAlloc = static_cast<MemoryAllocation *>(inOrderEventHelper.getDeviceCounterAllocation());
        EXPECT_EQ(deviceAlloc, immCmdList2->inOrderExecInfo->getDeviceCounterAllocation());
        auto hostAlloc = static_cast<MemoryAllocation *>(inOrderEventHelper.getHostCounterAllocation());

        EXPECT_EQ(eventDataPtr->deviceAllocIpcHandle, deviceAlloc->internalHandle);
        EXPECT_TRUE(events[1]->getInOrderExecEventHelper().isHostStorageDuplicated() ? hostAlloc->internalHandle : 0u == eventDataPtr->hostAllocIpcHandle);

        auto expectedOffset = static_cast<uint32_t>(events[1]->getInOrderExecEventHelper().getBaseDeviceAddress() - events[1]->getInOrderExecEventHelper().getDeviceCounterAllocation()->getGpuAddress());
        EXPECT_NE(0u, expectedOffset);

        EXPECT_TRUE(expectedOffset == eventDataPtr->deviceIpcAllocOffset);

        if (events[1]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
            auto expectedHostOffset = ptrDiff(events[1]->getInOrderExecEventHelper().getBaseHostCpuAddress(), events[1]->getInOrderExecEventHelper().getHostCounterAllocation()->getUnderlyingBuffer());
            EXPECT_NE(0u, expectedHostOffset);
            EXPECT_EQ(expectedHostOffset, eventDataPtr->hostIpcAllocOffset);
        } else {
            EXPECT_EQ(eventDataPtr->hostIpcAllocOffset, 0u);
        }
    }

    immCmdList1->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);

    {
        auto deviceAlloc = static_cast<MemoryAllocation *>(inOrderEventHelper.getDeviceCounterAllocation());
        EXPECT_EQ(deviceAlloc, immCmdList1->inOrderExecInfo->getDeviceCounterAllocation());
        auto hostAlloc = static_cast<MemoryAllocation *>(inOrderEventHelper.getHostCounterAllocation());

        EXPECT_EQ(eventDataPtr->deviceAllocIpcHandle, deviceAlloc->internalHandle);
        EXPECT_TRUE(events[1]->getInOrderExecEventHelper().isHostStorageDuplicated() ? hostAlloc->internalHandle : 0u == eventDataPtr->hostAllocIpcHandle);

        auto expectedOffset = static_cast<uint32_t>(events[1]->getInOrderExecEventHelper().getBaseDeviceAddress() - events[1]->getInOrderExecEventHelper().getDeviceCounterAllocation()->getGpuAddress());
        EXPECT_NE(0u, expectedOffset);

        EXPECT_TRUE(expectedOffset == eventDataPtr->deviceIpcAllocOffset);

        if (events[1]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
            auto expectedHostOffset = ptrDiff(events[1]->getInOrderExecEventHelper().getBaseHostCpuAddress(), events[1]->getInOrderExecEventHelper().getHostCounterAllocation()->getUnderlyingBuffer());
            EXPECT_NE(0u, expectedHostOffset);
            EXPECT_EQ(expectedHostOffset, eventDataPtr->hostIpcAllocOffset);
        } else {
            EXPECT_EQ(eventDataPtr->hostIpcAllocOffset, 0u);
        }
    }

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenNonOpaqueHandleAndCounterOffsetWhenOpenIsCalledThenPassCorrectData) {
    setOpaqueHandleSupport(false);

    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(2, false);

    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);

    // Enable sharing on events[0] first to consume tag #0, so events[1] gets a non-zero allocationOffset.
    enableEventSharing(*events[0]);
    enableEventSharing(*events[1]);
    auto &inOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[1]->inOrderExecHelper);
    auto &sharableEventDataHelper = static_cast<WhiteboxSharableEventDataHelper &>(inOrderEventHelper.sharableEventDataHelper);

    EXPECT_NE(0u, sharableEventDataHelper.allocationOffset);

    auto eventDataPtr = inOrderEventHelper.getInOrderExecEventDataPtr();

    eventDataPtr->counterOffset = 0x100;
    eventDataPtr->devicePartitions = 2;
    eventDataPtr->hostPartitions = 3;

    static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get())->numDevicePartitionsToWait = 2;
    static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get())->numHostPartitionsToWait = 3;
    static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();
    auto deviceAlloc = static_cast<MemoryAllocation *>(inOrderEventHelper.getDeviceCounterAllocation());

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    if (events[1]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &zeIpcData));
    } else {
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &zeIpcData));

        IpcCounterBasedEventData &ipcData = *reinterpret_cast<IpcCounterBasedEventData *>(zeIpcData.data);

        auto expectedOffset = static_cast<uint32_t>(events[1]->getInOrderExecEventHelper().getBaseDeviceAddress() - events[1]->getInOrderExecEventHelper().getDeviceCounterAllocation()->getGpuAddress());
        EXPECT_NE(0u, expectedOffset);

        EXPECT_EQ(deviceAlloc->internalHandle, ipcData.oneWayAllocCounterHandle);
        EXPECT_EQ(eventDataPtr->counterValue, ipcData.oneWayCounterValue);
        EXPECT_EQ(eventDataPtr->devicePartitions, ipcData.oneWayPartitionCount);

        EXPECT_EQ(expectedOffset, ipcData.allocOffset);
        EXPECT_TRUE(events[1]->counterBasedFlags == ipcData.counterBasedFlags);
        EXPECT_TRUE(events[1]->signalScope == ipcData.signalScopeFlags);
        EXPECT_TRUE(events[1]->waitScope == ipcData.waitScopeFlags);
    }
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenNonOpaqueIpcHandleWhenCreatingNewEventThenSetCorrectData) {
    setOpaqueHandleSupport(false);

    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(2, false);

    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);
    // Enable sharing on events[0] first to consume tag #0, so events[1] gets a non-zero allocationOffset.
    enableEventSharing(*events[0]);
    enableEventSharing(*events[1]);

    auto &inOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[1]->getInOrderExecEventHelper());
    auto &sharableEventDataHelper = static_cast<WhiteboxSharableEventDataHelper &>(inOrderEventHelper.sharableEventDataHelper);

    EXPECT_NE(0u, sharableEventDataHelper.allocationOffset);

    auto eventDataPtr = inOrderEventHelper.getInOrderExecEventDataPtr();

    eventDataPtr->counterOffset = 0x100;
    auto eventInOrderInfo = static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get());
    eventInOrderInfo->numDevicePartitionsToWait = 2;
    eventInOrderInfo->numHostPartitionsToWait = 3;
    eventInOrderInfo->initializeAllocationsFromHost();

    eventDataPtr->devicePartitions = 2;
    eventDataPtr->hostPartitions = eventInOrderInfo->isHostStorageDuplicated() ? 3 : 2;

    ze_ipc_event_counter_based_handle_t zeIpcData = {};

    if (events[1]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &zeIpcData));
    } else {
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &zeIpcData));

        ze_event_handle_t newEvent = nullptr;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &newEvent));

        EXPECT_NE(nullptr, newEvent);

        auto newEventMock = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(newEvent));
        auto &newInOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(newEventMock->getInOrderExecEventHelper());

        auto expectedDeviceOffset = inOrderEventHelper.getBaseDeviceAddress() - inOrderEventHelper.getDeviceCounterAllocation()->getGpuAddress();

        EXPECT_EQ(newInOrderEventHelper.getDeviceCounterAllocation()->getGpuAddress() + expectedDeviceOffset, newInOrderEventHelper.getBaseDeviceAddress());
        EXPECT_EQ(eventInOrderInfo->getNumDevicePartitionsToWait(), newInOrderEventHelper.getEventData()->devicePartitions);

        EXPECT_TRUE(newInOrderEventHelper.isFromExternalMemory());

        EXPECT_EQ(newInOrderEventHelper.getDeviceCounterAllocation(), newInOrderEventHelper.getHostCounterAllocation());
        EXPECT_EQ(ptrOffset(newInOrderEventHelper.getHostCounterAllocation()->getUnderlyingBuffer(), expectedDeviceOffset), newInOrderEventHelper.getBaseHostCpuAddress());
        EXPECT_EQ(newInOrderEventHelper.getBaseDeviceAddress(), newInOrderEventHelper.getBaseHostGpuAddress());

        EXPECT_TRUE(newEventMock->isFromIpcPool);
        EXPECT_EQ(newEventMock->signalScope, events[1]->signalScope);
        EXPECT_EQ(newEventMock->waitScope, events[1]->waitScope);
        EXPECT_EQ(newEventMock->getInOrderExecBaseSignalValue(), events[1]->getInOrderExecBaseSignalValue());

        EXPECT_EQ(0u, newEventMock->getInOrderAllocationOffset());

        zeEventCounterBasedCloseIpcHandle(newEvent);
    }
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenIpcHandleWhenCreatingNewEventThenSetCorrectData) {
    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(2, false);

    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, events[1]->toHandle(), 0, nullptr, launchParams);
    // Enable sharing on events[0] first to consume tag #0, so events[1] gets a non-zero allocationOffset.
    enableEventSharing(*events[0]);
    enableEventSharing(*events[1]);

    auto &inOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[1]->getInOrderExecEventHelper());
    auto &sharableEventDataHelper = static_cast<WhiteboxSharableEventDataHelper &>(inOrderEventHelper.sharableEventDataHelper);

    EXPECT_NE(0u, sharableEventDataHelper.allocationOffset);

    auto eventDataPtr = inOrderEventHelper.getInOrderExecEventDataPtr();

    eventDataPtr->counterOffset = 0x100;
    auto eventInOrderInfo = static_cast<WhiteboxInOrderExecInfo *>(inOrderEventHelper.inOrderExecInfo.get());
    eventInOrderInfo->numDevicePartitionsToWait = 2;
    eventInOrderInfo->numHostPartitionsToWait = 3;
    eventInOrderInfo->initializeAllocationsFromHost();

    eventDataPtr->devicePartitions = 2;
    eventDataPtr->hostPartitions = eventInOrderInfo->isHostStorageDuplicated() ? 3 : 2;

    ze_ipc_event_counter_based_handle_t zeIpcData = {};

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[1]->toHandle(), &zeIpcData));

    ze_event_handle_t newEvent = nullptr;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &newEvent));

    EXPECT_NE(nullptr, newEvent);

    auto newEventMock = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(newEvent));
    auto &newInOrderEventHelper = static_cast<WhiteboxInOrderExecEventHelper &>(newEventMock->getInOrderExecEventHelper());

    auto expectedDeviceOffset = inOrderEventHelper.getBaseDeviceAddress() - inOrderEventHelper.getDeviceCounterAllocation()->getGpuAddress();

    EXPECT_EQ(newInOrderEventHelper.getDeviceCounterAllocation()->getGpuAddress() + expectedDeviceOffset, newInOrderEventHelper.getBaseDeviceAddress());
    EXPECT_EQ(eventInOrderInfo->getNumDevicePartitionsToWait(), newInOrderEventHelper.getEventData()->devicePartitions);
    EXPECT_EQ(eventInOrderInfo->isHostStorageDuplicated() ? eventInOrderInfo->getNumHostPartitionsToWait() : eventInOrderInfo->getNumDevicePartitionsToWait(), newInOrderEventHelper.getEventData()->hostPartitions);

    EXPECT_TRUE(newInOrderEventHelper.isFromExternalMemory());
    EXPECT_EQ(eventInOrderInfo->isHostStorageDuplicated(), newInOrderEventHelper.isHostStorageDuplicated());

    if (eventInOrderInfo->isHostStorageDuplicated()) {
        EXPECT_NE(newInOrderEventHelper.getDeviceCounterAllocation(), newInOrderEventHelper.getHostCounterAllocation());

        auto expectedHostOffset = ptrDiff(inOrderEventHelper.getBaseHostCpuAddress(), inOrderEventHelper.getHostCounterAllocation()->getUnderlyingBuffer());
        EXPECT_EQ(ptrOffset(newInOrderEventHelper.getHostCounterAllocation()->getUnderlyingBuffer(), expectedHostOffset), newInOrderEventHelper.getBaseHostCpuAddress());
        EXPECT_EQ(newInOrderEventHelper.getHostCounterAllocation()->getGpuAddress() + expectedHostOffset, newInOrderEventHelper.getBaseHostGpuAddress());
    } else {
        EXPECT_EQ(newInOrderEventHelper.getDeviceCounterAllocation(), newInOrderEventHelper.getHostCounterAllocation());
        EXPECT_EQ(ptrOffset(newInOrderEventHelper.getHostCounterAllocation()->getUnderlyingBuffer(), expectedDeviceOffset), newInOrderEventHelper.getBaseHostCpuAddress());
        EXPECT_EQ(newInOrderEventHelper.getBaseDeviceAddress(), newInOrderEventHelper.getBaseHostGpuAddress());
    }

    EXPECT_TRUE(newEventMock->isFromIpcPool);
    EXPECT_EQ(newEventMock->signalScope, events[1]->signalScope);
    EXPECT_EQ(newEventMock->waitScope, events[1]->waitScope);
    EXPECT_EQ(newEventMock->getInOrderExecBaseSignalValue(), events[1]->getInOrderExecBaseSignalValue());

    EXPECT_EQ(eventDataPtr->counterOffset, newEventMock->getInOrderAllocationOffset());

    zeEventCounterBasedCloseIpcHandle(newEvent);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenIpcHandleWhenOpeningThenImportedAllocationsAreNotTrackedBySvmManager) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    auto svmAllocsManager = device->getDriverHandle()->getSvmAllocsManager();
    const auto numSvmAllocsBeforeOpen = svmAllocsManager->getNumAllocs();

    ze_event_handle_t newEvent = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &newEvent));

    auto &newHelper = Event::fromHandle(newEvent)->getInOrderExecEventHelper();
    EXPECT_TRUE(newHelper.is2WayIpcSharingEnabled());
    EXPECT_EQ(numSvmAllocsBeforeOpen, svmAllocsManager->getNumAllocs());
    EXPECT_EQ(nullptr, svmAllocsManager->getSVMAlloc(reinterpret_cast<void *>(newHelper.getDeviceCounterAllocation()->getGpuAddress())));
    EXPECT_EQ(nullptr, svmAllocsManager->getSVMAlloc(reinterpret_cast<void *>(newHelper.getHostCounterAllocation()->getGpuAddress())));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCloseIpcHandle(newEvent));

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenNonOpaqueIpcHandleWhenOpeningThenImportedAllocationIsNotTrackedBySvmManager) {
    setOpaqueHandleSupport(false);

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    if (events[0]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        GTEST_SKIP();
    }

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    auto svmAllocsManager = device->getDriverHandle()->getSvmAllocsManager();
    const auto numSvmAllocsBeforeOpen = svmAllocsManager->getNumAllocs();

    ze_event_handle_t newEvent = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &newEvent));

    auto &newHelper = Event::fromHandle(newEvent)->getInOrderExecEventHelper();
    EXPECT_FALSE(newHelper.is2WayIpcSharingEnabled());
    EXPECT_EQ(numSvmAllocsBeforeOpen, svmAllocsManager->getNumAllocs());
    EXPECT_EQ(nullptr, svmAllocsManager->getSVMAlloc(reinterpret_cast<void *>(newHelper.getDeviceCounterAllocation()->getGpuAddress())));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCloseIpcHandle(newEvent));

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenOpaqueIpcHandleWhenOpeningThenImportCommunicationAndCounterAllocationsAsOpaqueHandles) {
    constexpr uint64_t communicationHandle = 0x1234;
    constexpr uint64_t deviceCounterHandle = 0x2345;
    constexpr uint64_t hostCounterHandle = 0x3456;
    constexpr unsigned int exporterProcessId = 0x4567;

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    auto rootDeviceIndex = device->getRootDeviceIndex();

    auto communicationAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::InOrderExecEventDataNodeType::getAllocationType()});
    auto deviceCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<true>::getAllocationType()});
    auto hostCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<false>::getAllocationType()});

    ASSERT_NE(nullptr, communicationAllocation);
    ASSERT_NE(nullptr, deviceCounterAllocation);
    ASSERT_NE(nullptr, hostCounterAllocation);

    auto eventData = reinterpret_cast<NEO::InOrderExecEventData *>(communicationAllocation->getUnderlyingBuffer());
    eventData->deviceAllocIpcHandle = deviceCounterHandle;
    eventData->hostAllocIpcHandle = hostCounterHandle;
    eventData->counterValue = 1;
    eventData->deviceIpcAllocOffset = 0;
    eventData->hostIpcAllocOffset = 0;
    eventData->counterOffset = 0;
    eventData->devicePartitions = 1;
    eventData->hostPartitions = 1;
    eventData->exporterProcessId = exporterProcessId;

    IpcCounterBasedEventData ipcData = {};
    ipcData.communicationAllocHandle = communicationHandle;
    ipcData.processId = exporterProcessId;
    ipcData.counterBasedFlags = ZE_EVENT_COUNTER_BASED_FLAG_IPC;
    ipcData.signalScopeFlags = ZE_EVENT_SCOPE_FLAG_HOST;
    ipcData.waitScopeFlags = ZE_EVENT_SCOPE_FLAG_HOST;

    CounterBasedIpcImportTrackingContext trackingContext(driverHandle.get());
    trackingContext.settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    trackingContext.settings.handleType = IpcHandleType::fdHandle;
    trackingContext.allocations[communicationHandle] = communicationAllocation;
    trackingContext.allocations[deviceCounterHandle] = deviceCounterAllocation;
    trackingContext.allocations[hostCounterHandle] = hostCounterAllocation;

    VariableBackup<ze_context_handle_t> defaultContextBackup(&driverHandle->defaultContext, trackingContext.toHandle());

    auto deviceHandle = device->toHandle();
    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, Event::openCounterBasedIpcHandle(ipcData, &importedEventHandle, driverHandle.get(), &trackingContext, 1, &deviceHandle));
    ASSERT_NE(nullptr, importedEventHandle);

    ASSERT_EQ(3u, trackingContext.importCalls.size());
    EXPECT_EQ(communicationHandle, trackingContext.importCalls[0].handle);
    EXPECT_EQ(NEO::InOrderExecEventDataNodeType::getAllocationType(), trackingContext.importCalls[0].allocationType);
    EXPECT_TRUE(trackingContext.importCalls[0].isHostIpcAllocation);
    EXPECT_TRUE(trackingContext.importCalls[0].isOpaqueHandle);

    EXPECT_EQ(deviceCounterHandle, trackingContext.importCalls[1].handle);
    EXPECT_EQ(NEO::DeviceAllocNodeType<true>::getAllocationType(), trackingContext.importCalls[1].allocationType);
    EXPECT_FALSE(trackingContext.importCalls[1].isHostIpcAllocation);
    EXPECT_TRUE(trackingContext.importCalls[1].isOpaqueHandle);

    EXPECT_EQ(hostCounterHandle, trackingContext.importCalls[2].handle);
    EXPECT_EQ(NEO::DeviceAllocNodeType<false>::getAllocationType(), trackingContext.importCalls[2].allocationType);
    EXPECT_TRUE(trackingContext.importCalls[2].isHostIpcAllocation);
    EXPECT_TRUE(trackingContext.importCalls[2].isOpaqueHandle);

    for (const auto &importCall : trackingContext.importCalls) {
        EXPECT_EQ(exporterProcessId, importCall.processId);
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCloseIpcHandle(importedEventHandle));
}

HWTEST_F(InOrderIpcTests, givenOpaqueIpcHandleWithoutHostCounterHandleWhenOpeningThenDeviceCounterIsImportedWithHostAccess) {
    constexpr uint64_t communicationHandle = 0x1234;
    constexpr uint64_t deviceCounterHandle = 0x2345;
    constexpr unsigned int exporterProcessId = 0x4567;

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    auto rootDeviceIndex = device->getRootDeviceIndex();

    auto communicationAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::InOrderExecEventDataNodeType::getAllocationType()});
    auto deviceCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<true>::getAllocationType()});

    ASSERT_NE(nullptr, communicationAllocation);
    ASSERT_NE(nullptr, deviceCounterAllocation);

    auto eventData = reinterpret_cast<NEO::InOrderExecEventData *>(communicationAllocation->getUnderlyingBuffer());
    *eventData = {};
    eventData->deviceAllocIpcHandle = deviceCounterHandle;
    eventData->counterValue = 1;
    eventData->devicePartitions = 1;
    eventData->hostPartitions = 1;
    eventData->exporterProcessId = exporterProcessId;

    IpcCounterBasedEventData ipcData = {};
    ipcData.communicationAllocHandle = communicationHandle;
    ipcData.processId = exporterProcessId;
    ipcData.counterBasedFlags = ZE_EVENT_COUNTER_BASED_FLAG_IPC;
    ipcData.signalScopeFlags = ZE_EVENT_SCOPE_FLAG_HOST;
    ipcData.waitScopeFlags = ZE_EVENT_SCOPE_FLAG_HOST;

    CounterBasedIpcImportTrackingContext trackingContext(driverHandle.get());
    trackingContext.settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    trackingContext.settings.handleType = IpcHandleType::fdHandle;
    trackingContext.allocations[communicationHandle] = communicationAllocation;
    trackingContext.allocations[deviceCounterHandle] = deviceCounterAllocation;

    VariableBackup<ze_context_handle_t> defaultContextBackup(&driverHandle->defaultContext, trackingContext.toHandle());

    auto deviceHandle = device->toHandle();
    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, Event::openCounterBasedIpcHandle(ipcData, &importedEventHandle, driverHandle.get(), &trackingContext, 1, &deviceHandle));
    ASSERT_NE(nullptr, importedEventHandle);

    ASSERT_EQ(2u, trackingContext.importCalls.size());
    EXPECT_EQ(deviceCounterHandle, trackingContext.importCalls[1].handle);
    EXPECT_TRUE(trackingContext.importCalls[1].isHostIpcAllocation);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCloseIpcHandle(importedEventHandle));
}

HWTEST_F(InOrderIpcTests, given2WayIpcHandleWithReservedDataWhenOpeningThenReservedHandleDataIsForwardedToGetMemHandlePtr) {
    constexpr uint64_t communicationHandle = 0x1234;
    constexpr uint64_t deviceCounterHandle = 0x2345;
    constexpr uint64_t hostCounterHandle = 0x3456;
    constexpr unsigned int exporterProcessId = 0x4567;

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    auto rootDeviceIndex = device->getRootDeviceIndex();

    auto communicationAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::InOrderExecEventDataNodeType::getAllocationType()});
    auto deviceCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<true>::getAllocationType()});
    auto hostCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<false>::getAllocationType()});

    ASSERT_NE(nullptr, communicationAllocation);
    ASSERT_NE(nullptr, deviceCounterAllocation);
    ASSERT_NE(nullptr, hostCounterAllocation);

    auto eventData = reinterpret_cast<NEO::InOrderExecEventData *>(communicationAllocation->getUnderlyingBuffer());
    eventData->deviceAllocIpcHandle = deviceCounterHandle;
    eventData->hostAllocIpcHandle = hostCounterHandle;
    eventData->counterValue = 1;
    eventData->deviceIpcAllocOffset = 0;
    eventData->hostIpcAllocOffset = 0;
    eventData->counterOffset = 0;
    eventData->devicePartitions = 1;
    eventData->hostPartitions = 1;
    eventData->exporterProcessId = exporterProcessId;

    IpcCounterBasedEventData ipcData = {};
    ipcData.communicationAllocHandle = communicationHandle;
    ipcData.processId = exporterProcessId;
    ipcData.counterBasedFlags = ZEX_COUNTER_BASED_EVENT_FLAG_IPC;
    memset(ipcData.reservedHandleData, 0xcd, sizeof(ipcData.reservedHandleData));

    CounterBasedIpcImportTrackingContext trackingContext(driverHandle.get());
    trackingContext.settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    trackingContext.settings.handleType = IpcHandleType::fdHandle;
    trackingContext.allocations[communicationHandle] = communicationAllocation;
    trackingContext.allocations[deviceCounterHandle] = deviceCounterAllocation;
    trackingContext.allocations[hostCounterHandle] = hostCounterAllocation;

    VariableBackup<ze_context_handle_t> defaultContextBackup(&driverHandle->defaultContext, trackingContext.toHandle());

    auto deviceHandle = device->toHandle();
    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, Event::openCounterBasedIpcHandle(ipcData, &importedEventHandle, driverHandle.get(), &trackingContext, 1, &deviceHandle));
    ASSERT_NE(nullptr, importedEventHandle);

    ASSERT_EQ(3u, trackingContext.importCalls.size());
    EXPECT_EQ(communicationHandle, trackingContext.importCalls[0].handle);
    EXPECT_TRUE(trackingContext.importCalls[0].hadReservedHandleData);
    EXPECT_FALSE(trackingContext.importCalls[1].hadReservedHandleData);
    EXPECT_FALSE(trackingContext.importCalls[2].hadReservedHandleData);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCloseIpcHandle(importedEventHandle));
}

HWTEST_F(InOrderIpcTests, given2WayIpcHandleWithEmptyReservedDataWhenOpeningThenNullReservedHandleDataIsForwardedToGetMemHandlePtr) {
    constexpr uint64_t communicationHandle = 0x1234;
    constexpr uint64_t deviceCounterHandle = 0x2345;
    constexpr uint64_t hostCounterHandle = 0x3456;
    constexpr unsigned int exporterProcessId = 0x4567;

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    auto rootDeviceIndex = device->getRootDeviceIndex();

    auto communicationAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::InOrderExecEventDataNodeType::getAllocationType()});
    auto deviceCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<true>::getAllocationType()});
    auto hostCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<false>::getAllocationType()});

    ASSERT_NE(nullptr, communicationAllocation);
    ASSERT_NE(nullptr, deviceCounterAllocation);
    ASSERT_NE(nullptr, hostCounterAllocation);

    auto eventData = reinterpret_cast<NEO::InOrderExecEventData *>(communicationAllocation->getUnderlyingBuffer());
    eventData->deviceAllocIpcHandle = deviceCounterHandle;
    eventData->hostAllocIpcHandle = hostCounterHandle;
    eventData->counterValue = 1;
    eventData->devicePartitions = 1;
    eventData->hostPartitions = 1;
    eventData->exporterProcessId = exporterProcessId;

    IpcCounterBasedEventData ipcData = {};
    ipcData.communicationAllocHandle = communicationHandle;
    ipcData.processId = exporterProcessId;
    ipcData.counterBasedFlags = ZEX_COUNTER_BASED_EVENT_FLAG_IPC;

    CounterBasedIpcImportTrackingContext trackingContext(driverHandle.get());
    trackingContext.settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    trackingContext.settings.handleType = IpcHandleType::fdHandle;
    trackingContext.allocations[communicationHandle] = communicationAllocation;
    trackingContext.allocations[deviceCounterHandle] = deviceCounterAllocation;
    trackingContext.allocations[hostCounterHandle] = hostCounterAllocation;

    VariableBackup<ze_context_handle_t> defaultContextBackup(&driverHandle->defaultContext, trackingContext.toHandle());

    auto deviceHandle = device->toHandle();
    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, Event::openCounterBasedIpcHandle(ipcData, &importedEventHandle, driverHandle.get(), &trackingContext, 1, &deviceHandle));
    ASSERT_NE(nullptr, importedEventHandle);

    ASSERT_EQ(3u, trackingContext.importCalls.size());
    EXPECT_FALSE(trackingContext.importCalls[0].hadReservedHandleData);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCloseIpcHandle(importedEventHandle));
}

HWTEST_F(InOrderIpcTests, given1WayIpcHandleWhenOpeningThenNullReservedHandleDataIsForwardedToGetMemHandlePtr) {
    constexpr uint64_t deviceCounterHandle = 0x2345;
    constexpr unsigned int exporterProcessId = 0x4567;

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    auto rootDeviceIndex = device->getRootDeviceIndex();

    auto deviceCounterAllocation = memoryManager->allocateGraphicsMemoryWithProperties(NEO::MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize, NEO::DeviceAllocNodeType<true>::getAllocationType()});
    ASSERT_NE(nullptr, deviceCounterAllocation);

    IpcCounterBasedEventData ipcData = {};
    ipcData.oneWayAllocCounterHandle = deviceCounterHandle;
    ipcData.processId = exporterProcessId;
    ipcData.oneWayCounterValue = 1;
    ipcData.oneWayPartitionCount = 1;
    ipcData.counterBasedFlags = ZEX_COUNTER_BASED_EVENT_FLAG_IPC;

    CounterBasedIpcImportTrackingContext trackingContext(driverHandle.get());
    trackingContext.settings.useOpaqueHandle = OpaqueHandlingType::none;
    trackingContext.settings.handleType = IpcHandleType::fdHandle;
    trackingContext.allocations[deviceCounterHandle] = deviceCounterAllocation;

    VariableBackup<ze_context_handle_t> defaultContextBackup(&driverHandle->defaultContext, trackingContext.toHandle());

    auto deviceHandle = device->toHandle();
    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, Event::openCounterBasedIpcHandle(ipcData, &importedEventHandle, driverHandle.get(), &trackingContext, 1, &deviceHandle));
    ASSERT_NE(nullptr, importedEventHandle);

    ASSERT_EQ(1u, trackingContext.importCalls.size());
    EXPECT_EQ(deviceCounterHandle, trackingContext.importCalls[0].handle);
    EXPECT_FALSE(trackingContext.importCalls[0].isOpaqueHandle);
    EXPECT_FALSE(trackingContext.importCalls[0].hadReservedHandleData);
    EXPECT_TRUE(trackingContext.importCalls[0].isHostIpcAllocation);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCloseIpcHandle(importedEventHandle));
}

HWTEST_F(InOrderIpcTests, givenInvalidInternalHandleWhenOpenCalledThenReturnError) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    auto deviceAlloc = static_cast<MemoryAllocation *>(events[0]->getInOrderExecEventHelper().getDeviceCounterAllocation());
    deviceAlloc->internalHandle = NEO::MockMemoryManager::invalidSharedHandle;

    ze_ipc_event_counter_based_handle_t cbIpcHandle = {};

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

    ze_event_handle_t newEvent = nullptr;

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, zeEventCounterBasedOpenIpcHandle(context->toHandle(), cbIpcHandle, &newEvent));

    if (events[0]->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        deviceAlloc->internalHandle = 1;
        static_cast<MemoryAllocation *>(events[0]->getInOrderExecEventHelper().getHostCounterAllocation())->internalHandle = NEO::MockMemoryManager::invalidSharedHandle;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

        EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, zeEventCounterBasedOpenIpcHandle(context->toHandle(), cbIpcHandle, &newEvent));
    }
}

HWTEST_F(InOrderIpcTests, givenTbxModeWhenOpenIsCalledThenSetAllocationParams) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto ultCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(device->getNEODevice()->getDefaultEngine().commandStreamReceiver);
    ultCsr->commandStreamReceiverType = CommandStreamReceiverType::tbx;

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    ze_ipc_event_counter_based_handle_t cbIpcHandle = {};

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

    ze_event_handle_t newEvent = nullptr;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), cbIpcHandle, &newEvent));

    auto newEventMock = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(newEvent));

    EXPECT_TRUE(newEventMock->getInOrderExecEventHelper().getDeviceCounterAllocation()->getAubInfo().writeMemoryOnly);

    if (newEventMock->getInOrderExecEventHelper().isHostStorageDuplicated()) {
        EXPECT_TRUE(newEventMock->getInOrderExecEventHelper().getHostCounterAllocation()->getAubInfo().writeMemoryOnly);
    }

    zeEventCounterBasedCloseIpcHandle(newEvent);
}

HWTEST_F(InOrderIpcTests, givenCounterBasedEventWhenOpeningIpcHandleThenImportedEventReportsSameFlags) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    ze_event_counter_based_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    desc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE |
                 ZE_EVENT_COUNTER_BASED_FLAG_HOST_VISIBLE | ZE_EVENT_COUNTER_BASED_FLAG_IPC;

    ze_event_handle_t exportedEvent = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &desc, &exportedEvent));

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, exportedEvent, 0, nullptr, launchParams);

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(exportedEvent, &zeIpcData));

    ze_event_handle_t importedEvent = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &importedEvent));

    ze_event_counter_based_flags_t exportedFlags = 0;
    ze_event_counter_based_flags_t importedFlags = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeEventGetCounterBasedFlags(exportedEvent, &exportedFlags));
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeEventGetCounterBasedFlags(importedEvent, &importedFlags));

    EXPECT_EQ(static_cast<uint32_t>(desc.flags), exportedFlags);
    EXPECT_EQ(exportedFlags, importedFlags);

    zeEventCounterBasedCloseIpcHandle(importedEvent);
    zeEventDestroy(exportedEvent);
}

HWTEST_F(InOrderIpcTests, givenIncorrectParamsWhenUsingIpcApisThenReturnError) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    ze_ipc_event_counter_based_handle_t cbIpcHandle = {};

    ze_event_handle_t nullEvent = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(nullEvent, &cbIpcHandle));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), nullptr));

    events[0]->makeCounterBasedInitiallyDisabled(pool->getAllocation());
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &cbIpcHandle));

    ze_context_handle_t nullContext = nullptr;
    ze_event_handle_t newEvent = nullptr;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedOpenIpcHandle(nullContext, cbIpcHandle, &newEvent));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zeEventCounterBasedOpenIpcHandle(context->toHandle(), cbIpcHandle, nullptr));
}

HWTEST_F(InOrderIpcTests, givenIpcHandleWhenOpenedThen2WayIpcSharingIsEnabledAndImportDataIsStored) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());
    auto exporterEventDataPtr = exporterHelper.getInOrderExecEventDataPtr();

    static_cast<WhiteboxInOrderExecInfo *>(exporterHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    EXPECT_NE(0u, exporterEventDataPtr->exporterProcessId);

    ze_event_handle_t newEvent = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &newEvent));

    auto newEventMock = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(newEvent));
    auto &newHelper = static_cast<WhiteboxInOrderExecEventHelper &>(newEventMock->getInOrderExecEventHelper());

    EXPECT_TRUE(newHelper.twoWayIpcSharing);

    EXPECT_EQ(exporterEventDataPtr->deviceAllocIpcHandle, newHelper.imported2WayDeviceCounterHandle);
    EXPECT_EQ(exporterEventDataPtr->deviceIpcAllocOffset, newHelper.imported2WayCounterOffset);
    EXPECT_EQ(exporterEventDataPtr->exporterProcessId, newHelper.imported2WayExportedPid);

    EXPECT_FALSE(newHelper.is2WayIpcImportRefreshNeeded());

    zeEventCounterBasedCloseIpcHandle(newEvent);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenExporterSetsNewAllocDataWhenImporterQueriesStatusThenRefreshAllocations) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());

    static_cast<WhiteboxInOrderExecInfo *>(exporterHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    ze_event_handle_t newEvent = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &newEvent));

    auto newEventMock = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(newEvent));
    auto &newHelper = static_cast<WhiteboxInOrderExecEventHelper &>(newEventMock->getInOrderExecEventHelper());

    EXPECT_FALSE(newHelper.is2WayIpcImportRefreshNeeded());

    auto oldBaseDeviceAddress = newHelper.getBaseDeviceAddress();

    auto eventDataPtr = newHelper.getInOrderExecEventDataPtr();
    eventDataPtr->deviceAllocIpcHandle = exporterHelper.getInOrderExecEventDataPtr()->deviceAllocIpcHandle;
    eventDataPtr->deviceIpcAllocOffset = exporterHelper.getInOrderExecEventDataPtr()->deviceIpcAllocOffset + 8;
    eventDataPtr->exporterProcessId = exporterHelper.getInOrderExecEventDataPtr()->exporterProcessId;

    EXPECT_TRUE(newHelper.is2WayIpcImportRefreshNeeded());

    newEventMock->refreshImported2WayIpcCbData();

    EXPECT_FALSE(newHelper.is2WayIpcImportRefreshNeeded());

    EXPECT_NE(oldBaseDeviceAddress, newHelper.getBaseDeviceAddress());

    EXPECT_EQ(eventDataPtr->deviceAllocIpcHandle, newHelper.imported2WayDeviceCounterHandle);
    EXPECT_EQ(eventDataPtr->deviceIpcAllocOffset, newHelper.imported2WayCounterOffset);
    EXPECT_EQ(eventDataPtr->exporterProcessId, newHelper.imported2WayExportedPid);

    zeEventCounterBasedCloseIpcHandle(newEvent);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenExporterSetsNewHostAllocDataWhenImporterQueriesStatusThenRefreshAllocations) {
    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());
    ASSERT_TRUE(exporterHelper.isHostStorageDuplicated());

    static_cast<WhiteboxInOrderExecInfo *>(exporterHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    ze_event_handle_t newEvent = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &newEvent));

    auto newEventMock = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(newEvent));
    auto &newHelper = static_cast<WhiteboxInOrderExecEventHelper &>(newEventMock->getInOrderExecEventHelper());

    EXPECT_FALSE(newHelper.is2WayIpcImportRefreshNeeded());

    auto oldBaseHostGpuAddress = newHelper.getBaseHostGpuAddress();

    auto eventDataPtr = newHelper.getInOrderExecEventDataPtr();
    eventDataPtr->hostIpcAllocOffset = exporterHelper.getInOrderExecEventDataPtr()->hostIpcAllocOffset + 8;

    EXPECT_TRUE(newHelper.is2WayIpcImportRefreshNeeded());

    newEventMock->refreshImported2WayIpcCbData();

    EXPECT_FALSE(newHelper.is2WayIpcImportRefreshNeeded());

    EXPECT_NE(oldBaseHostGpuAddress, newHelper.getBaseHostGpuAddress());

    EXPECT_EQ(eventDataPtr->hostAllocIpcHandle, newHelper.imported2WayHostCounterHandle);
    EXPECT_EQ(eventDataPtr->hostIpcAllocOffset, newHelper.imported2WayHostCounterOffset);

    zeEventCounterBasedCloseIpcHandle(newEvent);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenExportedEventWhenSignalledOnOtherHostCounterSlotThenHostIpcDataIsExportedAgain) {
    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto &inOrderExecInfo = immCmdList->inOrderExecInfo;
    ASSERT_TRUE(inOrderExecInfo->isHostStorageDuplicated());

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    auto eventDataPtr = exporterHelper.getInOrderExecEventDataPtr();
    const auto deviceIpcAllocOffset = eventDataPtr->deviceIpcAllocOffset;
    const auto hostIpcAllocOffset = eventDataPtr->hostIpcAllocOffset;

    constexpr uint32_t newHostCounterSlot = 2;
    inOrderExecInfo->addHostCounterSlot(newHostCounterSlot, device->getHostInOrderCounterAllocator()->getTag());
    assignInternalHandle(inOrderExecInfo->getHostCounterAllocation(newHostCounterSlot));

    events[0]->updateInOrderExecState(inOrderExecInfo, inOrderExecInfo->getCounterValue(), inOrderExecInfo->getAllocationOffset(), newHostCounterSlot);

    EXPECT_EQ(newHostCounterSlot, exporterHelper.getHostCounterSlot());
    EXPECT_EQ(inOrderExecInfo->getBaseHostGpuAddress(newHostCounterSlot), exporterHelper.getBaseHostGpuAddress());
    EXPECT_EQ(deviceIpcAllocOffset, eventDataPtr->deviceIpcAllocOffset);
    EXPECT_NE(hostIpcAllocOffset, eventDataPtr->hostIpcAllocOffset);
    EXPECT_EQ(ptrDiff(inOrderExecInfo->getBaseHostAddress(newHostCounterSlot), inOrderExecInfo->getHostCounterAllocation(newHostCounterSlot)->getUnderlyingBuffer()), eventDataPtr->hostIpcAllocOffset);
    EXPECT_EQ(static_cast<MemoryAllocation *>(inOrderExecInfo->getHostCounterAllocation(newHostCounterSlot))->internalHandle, eventDataPtr->hostAllocIpcHandle);
    EXPECT_FALSE(exporterHelper.is2WayIpcImportRefreshNeeded());

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, given2WayIpcEventWhenCheckingCommunicationUpdateThenCompareDeviceAndHostCounterAddresses) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    auto event = events[0].get();
    auto &helper = static_cast<WhiteboxInOrderExecEventHelper &>(event->getInOrderExecEventHelper());
    const auto deviceGpuVa = helper.getBaseDeviceAddress();
    const auto hostGpuVa = helper.getBaseHostGpuAddress();

    EXPECT_FALSE(event->isCbIpcCommunicationUpdateNeeded(deviceGpuVa + sizeof(uint64_t), hostGpuVa + sizeof(uint64_t)));

    helper.set2WayIpcSharingEnabled(true);
    EXPECT_FALSE(event->isCbIpcCommunicationUpdateNeeded(deviceGpuVa, hostGpuVa));
    EXPECT_TRUE(event->isCbIpcCommunicationUpdateNeeded(deviceGpuVa, hostGpuVa + sizeof(uint64_t)));
    EXPECT_TRUE(event->isCbIpcCommunicationUpdateNeeded(deviceGpuVa + sizeof(uint64_t), hostGpuVa));
    helper.set2WayIpcSharingEnabled(false);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenNon2WayIpcEventWhenCheckingRefreshNeededThenReturnFalse) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    auto &helper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());

    EXPECT_FALSE(helper.twoWayIpcSharing);
    EXPECT_FALSE(helper.is2WayIpcImportRefreshNeeded());

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenNon2WayIpcEventWhenQueryingStatusAndWaitingThenNoImportIsTriggeredOnHotPath) {
    auto mockMemoryManager = static_cast<NEO::MockMemoryManager *>(device->getDriverHandle()->getMemoryManager());

    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto waitCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    auto &helper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());
    EXPECT_FALSE(helper.twoWayIpcSharing);
    EXPECT_TRUE(helper.isDataAssigned());

    auto importCallsBefore = mockMemoryManager->capturedIsHostIpcAllocation.size();

    events[0]->queryStatus(0);
    EXPECT_FALSE(helper.is2WayIpcImportRefreshNeeded());

    auto eventHandle = events[0]->toHandle();
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = true};
    EXPECT_EQ(ZE_RESULT_SUCCESS, waitCmdList->appendWaitOnEvents(1, &eventHandle, waitEventsParameters));
    EXPECT_FALSE(helper.is2WayIpcImportRefreshNeeded());

    EXPECT_EQ(importCallsBefore, mockMemoryManager->capturedIsHostIpcAllocation.size());

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(waitCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenExporterWhenGettingIpcHandleThenExporterDoesNotRefreshItself) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());

    static_cast<WhiteboxInOrderExecInfo *>(exporterHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    auto eventDataPtr = exporterHelper.getInOrderExecEventDataPtr();
    EXPECT_EQ(eventDataPtr->deviceAllocIpcHandle, exporterHelper.imported2WayDeviceCounterHandle);
    EXPECT_EQ(eventDataPtr->deviceIpcAllocOffset, exporterHelper.imported2WayCounterOffset);
    EXPECT_EQ(eventDataPtr->exporterProcessId, exporterHelper.imported2WayExportedPid);

    EXPECT_FALSE(exporterHelper.is2WayIpcImportRefreshNeeded());

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenImportedEventWhenHostSynchronizeThenImplicitlyRefreshAllocations) {
    NEO::TagAllocatorBase *deviceAllocator = device->getDeviceInOrderCounterAllocator();
    NEO::TagAllocatorBase *hostAllocator = device->getHostInOrderCounterAllocator();

    deviceAllocator->getTag();
    hostAllocator->getTag();

    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto allocator = device->getDeviceInOrderCounterAllocator();
    while (allocator->getGfxAllocations().size() == 1) {
        allocator->getTag();
    }
    allocator->getTag();

    if (immCmdList1->inOrderExecInfo->isHostStorageDuplicated()) {
        while (hostAllocator->getGfxAllocations().size() == 1) {
            hostAllocator->getTag();
        }
        hostAllocator->getTag();
    }

    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_NE(immCmdList1->inOrderExecInfo->getDeviceCounterAllocation(), immCmdList2->inOrderExecInfo->getDeviceCounterAllocation());

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList1->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    enableEventSharing(*events[0]);
    assignInternalHandle(immCmdList2->inOrderExecInfo->getDeviceCounterAllocation());
    assignInternalHandle(immCmdList2->inOrderExecInfo->getHostCounterAllocation(0));

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->inOrderExecHelper);
    static_cast<WhiteboxInOrderExecInfo *>(exporterHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &importedEventHandle));

    auto importedEvent = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(importedEventHandle));
    auto &importedHelper = static_cast<WhiteboxInOrderExecEventHelper &>(importedEvent->getInOrderExecEventHelper());

    EXPECT_TRUE(importedHelper.twoWayIpcSharing);
    EXPECT_FALSE(importedHelper.is2WayIpcImportRefreshNeeded());

    auto cachedHandleBefore = importedHelper.imported2WayDeviceCounterHandle;

    // simulate that the open happened in a different process
    constexpr unsigned int fakeImporterPid = 99999;
    importedHelper.imported2WayExportedPid = fakeImporterPid;

    // re-signal original event on cmdlist2 (different allocations) -> updates shared InOrderExecEventData
    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    auto exporterEventData = exporterHelper.getInOrderExecEventDataPtr();

    // shared data was updated with new allocation info
    EXPECT_NE(cachedHandleBefore, exporterEventData->deviceAllocIpcHandle);
    EXPECT_NE(fakeImporterPid, exporterEventData->exporterProcessId);

    // importer should detect a refresh is needed
    EXPECT_TRUE(importedHelper.is2WayIpcImportRefreshNeeded());

    // complete the counter so hostSynchronize returns
    auto *hostAddr = importedHelper.getBaseHostCpuAddress();
    *hostAddr = std::numeric_limits<uint64_t>::max();

    // hostSynchronize triggers implicit refresh via handlePreQueryStatusOperationsAndCheckCompletion -> refreshImported2WayIpcCbData
    EXPECT_EQ(ZE_RESULT_SUCCESS, importedEvent->hostSynchronize(0));

    // verify refresh happened: cached values updated to match current shared data
    EXPECT_FALSE(importedHelper.is2WayIpcImportRefreshNeeded());
    EXPECT_EQ(exporterEventData->deviceAllocIpcHandle, importedHelper.imported2WayDeviceCounterHandle);
    EXPECT_EQ(exporterEventData->deviceIpcAllocOffset, importedHelper.imported2WayCounterOffset);
    EXPECT_EQ(exporterEventData->exporterProcessId, importedHelper.imported2WayExportedPid);
    EXPECT_NE(fakeImporterPid, importedHelper.imported2WayExportedPid);

    zeEventCounterBasedCloseIpcHandle(importedEventHandle);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList1.get());
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenImportedEventWhenAppendWaitOnEventsThenImplicitlyRefreshAllocations) {
    NEO::TagAllocatorBase *deviceAllocator = device->getDeviceInOrderCounterAllocator();
    NEO::TagAllocatorBase *hostAllocator = device->getHostInOrderCounterAllocator();

    deviceAllocator->getTag();
    hostAllocator->getTag();

    auto immCmdList1 = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto allocator = device->getDeviceInOrderCounterAllocator();
    while (allocator->getGfxAllocations().size() == 1) {
        allocator->getTag();
    }
    allocator->getTag();

    if (immCmdList1->inOrderExecInfo->isHostStorageDuplicated()) {
        while (hostAllocator->getGfxAllocations().size() == 1) {
            hostAllocator->getTag();
        }
        hostAllocator->getTag();
    }

    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();

    EXPECT_NE(immCmdList1->inOrderExecInfo->getDeviceCounterAllocation(), immCmdList2->inOrderExecInfo->getDeviceCounterAllocation());

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList1->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    enableEventSharing(*events[0]);
    assignInternalHandle(immCmdList2->inOrderExecInfo->getDeviceCounterAllocation());
    assignInternalHandle(immCmdList2->inOrderExecInfo->getHostCounterAllocation(0));

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->inOrderExecHelper);
    static_cast<WhiteboxInOrderExecInfo *>(exporterHelper.inOrderExecInfo.get())->initializeAllocationsFromHost();

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &importedEventHandle));

    auto importedEvent = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(importedEventHandle));
    auto &importedHelper = static_cast<WhiteboxInOrderExecEventHelper &>(importedEvent->getInOrderExecEventHelper());

    EXPECT_TRUE(importedHelper.twoWayIpcSharing);
    EXPECT_FALSE(importedHelper.is2WayIpcImportRefreshNeeded());

    auto cachedHandleBefore = importedHelper.imported2WayDeviceCounterHandle;

    // simulate that the open happened in a different process
    constexpr unsigned int fakeImporterPid = 99999;
    importedHelper.imported2WayExportedPid = fakeImporterPid;

    // re-signal original event on cmdlist2 (different allocations) -> updates shared InOrderExecEventData
    immCmdList2->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    auto exporterEventData = exporterHelper.getInOrderExecEventDataPtr();

    EXPECT_NE(cachedHandleBefore, exporterEventData->deviceAllocIpcHandle);
    EXPECT_TRUE(importedHelper.is2WayIpcImportRefreshNeeded());

    auto baseDeviceAddressBefore = importedHelper.getBaseDeviceAddress();

    // use a third cmdlist for waiting (to avoid isCbEventBoundToCmdList skip)
    auto immCmdList3 = createImmCmdList<FamilyType::gfxCoreFamily>();

    // appendWaitOnEvents triggers implicit refresh via event->refreshImported2WayIpcCbData()
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = true};
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList3->appendWaitOnEvents(1, &importedEventHandle, waitEventsParameters));

    // verify refresh happened
    EXPECT_FALSE(importedHelper.is2WayIpcImportRefreshNeeded());
    EXPECT_EQ(exporterEventData->deviceAllocIpcHandle, importedHelper.imported2WayDeviceCounterHandle);
    EXPECT_EQ(exporterEventData->deviceIpcAllocOffset, importedHelper.imported2WayCounterOffset);
    EXPECT_EQ(exporterEventData->exporterProcessId, importedHelper.imported2WayExportedPid);
    EXPECT_NE(fakeImporterPid, importedHelper.imported2WayExportedPid);
    EXPECT_NE(baseDeviceAddressBefore, importedHelper.getBaseDeviceAddress());

    zeEventCounterBasedCloseIpcHandle(importedEventHandle);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList1.get());
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList3.get());
}

using InOrderRegularCmdListTests = InOrderCmdListFixture;
HWTEST_F(InOrderRegularCmdListTests, givenInOrderCmdListWhenQueryingRequiredSizeThenExpectCorrectValues) {
    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(0);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);

    auto deviceRequiredSize = regularCmdList->getInOrderExecDeviceRequiredSize();
    EXPECT_EQ(sizeof(uint64_t), deviceRequiredSize);
    auto deviceNodeAddress = regularCmdList->getInOrderExecDeviceGpuAddress();
    EXPECT_NE(0u, deviceNodeAddress);
    auto hostRequiredSize = regularCmdList->getInOrderExecHostRequiredSize();
    EXPECT_EQ(0u, hostRequiredSize);
    auto hostNodeAddress = regularCmdList->getInOrderExecHostGpuAddress(0);
    EXPECT_EQ(0u, hostNodeAddress);

    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);

    regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    hostRequiredSize = regularCmdList->getInOrderExecHostRequiredSize();
    EXPECT_EQ(sizeof(uint64_t), hostRequiredSize);
    hostNodeAddress = regularCmdList->getInOrderExecHostGpuAddress(0);
    EXPECT_NE(0u, hostNodeAddress);
}

HWTEST_F(InOrderRegularCmdListTests, givenInOrderCmdListWhenClearingInOrderExecCounterAllocationThenResetHostCounterStorage) {
    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    auto *hostAddress = regularCmdList->inOrderExecInfo->getBaseHostAddress(0);
    ASSERT_NE(nullptr, hostAddress);

    *hostAddress = 0x1234;
    regularCmdList->clearInOrderExecCounterAllocation();

    EXPECT_EQ(regularCmdList->inOrderExecInfo->getInitialCounterValue(), *hostAddress);
}

HWTEST_F(InOrderRegularCmdListTests, givenOutOfOrderCmdListWhenClearingInOrderExecCounterAllocationThenDoNothing) {
    auto cmdList = makeZeUniquePtr<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    ASSERT_EQ(ZE_RESULT_SUCCESS, cmdList->initialize(device, EngineGroupType::renderCompute, 0u));
    EXPECT_FALSE(cmdList->isInOrderExecutionEnabled());
    EXPECT_EQ(nullptr, cmdList->inOrderExecInfo.get());

    cmdList->clearInOrderExecCounterAllocation();

    EXPECT_EQ(nullptr, cmdList->inOrderExecInfo.get());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            InOrderRegularCmdListTests,
            givenPatchPreambleWhenExecutingInOrderCommandListThenPatchInOrderExecInfoSpace) {
    using MI_STORE_DATA_IMM = typename FamilyType::MI_STORE_DATA_IMM;

    ze_command_queue_desc_t desc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    auto mockCmdQHw = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &desc);
    mockCmdQHw->initialize(false, false, false);
    mockCmdQHw->setPatchingPreamble(true);

    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(0);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->close();

    auto deviceNodeAddress = regularCmdList->getInOrderExecDeviceGpuAddress();

    void *queueCpuBase = mockCmdQHw->commandStream.getCpuBase();
    auto usedSpaceBefore = mockCmdQHw->commandStream.getUsed();
    auto commandListHandle = regularCmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    auto returnValue = mockCmdQHw->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    auto usedSpaceAfter = mockCmdQHw->commandStream.getUsed();

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(queueCpuBase, usedSpaceBefore),
        usedSpaceAfter - usedSpaceBefore));
    auto sdiCmds = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
    ASSERT_LT(1u, sdiCmds.size());

    auto storeDataDeviceInOrderNoop = reinterpret_cast<MI_STORE_DATA_IMM *>(*sdiCmds[0]);
    EXPECT_EQ(deviceNodeAddress, storeDataDeviceInOrderNoop->getAddress());
    EXPECT_TRUE(storeDataDeviceInOrderNoop->getStoreQword());
    EXPECT_EQ(0u, storeDataDeviceInOrderNoop->getDataDword0());
    EXPECT_EQ(0u, storeDataDeviceInOrderNoop->getDataDword1());

    debugManager.flags.InOrderDuplicatedCounterStorageEnabled.set(1);
    cmdList.clear();

    regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->close();

    deviceNodeAddress = regularCmdList->getInOrderExecDeviceGpuAddress();
    auto hostNodeAddress = regularCmdList->getInOrderExecHostGpuAddress(0);

    usedSpaceBefore = mockCmdQHw->commandStream.getUsed();
    commandListHandle = regularCmdList->toHandle();
    returnValue = mockCmdQHw->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    usedSpaceAfter = mockCmdQHw->commandStream.getUsed();

    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(queueCpuBase, usedSpaceBefore),
        usedSpaceAfter - usedSpaceBefore));
    sdiCmds = findAll<MI_STORE_DATA_IMM *>(cmdList.begin(), cmdList.end());
    ASSERT_LT(2u, sdiCmds.size());

    storeDataDeviceInOrderNoop = reinterpret_cast<MI_STORE_DATA_IMM *>(*sdiCmds[0]);
    EXPECT_EQ(deviceNodeAddress, storeDataDeviceInOrderNoop->getAddress());
    EXPECT_TRUE(storeDataDeviceInOrderNoop->getStoreQword());
    EXPECT_EQ(0u, storeDataDeviceInOrderNoop->getDataDword0());
    EXPECT_EQ(0u, storeDataDeviceInOrderNoop->getDataDword1());

    auto storeDataHostInOrderNoop = reinterpret_cast<MI_STORE_DATA_IMM *>(*sdiCmds[1]);
    EXPECT_EQ(hostNodeAddress, storeDataHostInOrderNoop->getAddress());
    EXPECT_TRUE(storeDataHostInOrderNoop->getStoreQword());
    EXPECT_EQ(0u, storeDataHostInOrderNoop->getDataDword0());
    EXPECT_EQ(0u, storeDataHostInOrderNoop->getDataDword1());
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            InOrderRegularCmdListTests,
            givenPatchPreambleWhenExecutingInOrderCommandListThenResetLastWaitedCounterValue) {
    ze_command_queue_desc_t desc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    auto mockCmdQHw = makeZeUniquePtr<MockCommandQueueHw<FamilyType::gfxCoreFamily>>(device, device->getNEODevice()->getDefaultEngine().commandStreamReceiver, &desc);
    mockCmdQHw->initialize(false, false, false);
    mockCmdQHw->setPatchingPreamble(true);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->close();

    auto &inOrderExecInfo = *regularCmdList->inOrderExecInfo;
    const uint64_t staleValue = inOrderExecInfo.getInitialCounterValue() + 10;
    inOrderExecInfo.setLastWaitedCounterValue(staleValue, 0);
    EXPECT_TRUE(inOrderExecInfo.isCounterAlreadyDone(staleValue, 0));

    auto commandListHandle = regularCmdList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    auto returnValue = mockCmdQHw->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);

    EXPECT_FALSE(inOrderExecInfo.isCounterAlreadyDone(staleValue, 0));
    EXPECT_TRUE(inOrderExecInfo.isCounterAlreadyDone(inOrderExecInfo.getInitialCounterValue(), 0));
}

HWTEST_F(InOrderIpcTests, givenUnsignaledSharedEventWhenExporterSignalsThenImporterRefreshesAllocations) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());

    enableEventSharing(*events[0]);
    assignInternalHandle(immCmdList->inOrderExecInfo->getDeviceCounterAllocation());
    assignInternalHandle(immCmdList->inOrderExecInfo->getHostCounterAllocation(0));

    // get IPC handle - exports allocs normally
    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    // open IPC handle - should succeed creating event with null allocs (zero handles in shared data)
    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &importedEventHandle));

    auto importedEvent = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(importedEventHandle));
    auto &importedHelper = static_cast<WhiteboxInOrderExecEventHelper &>(importedEvent->getInOrderExecEventHelper());

    EXPECT_TRUE(importedHelper.twoWayIpcSharing);
    EXPECT_EQ(nullptr, importedHelper.getDeviceCounterAllocation());
    EXPECT_EQ(nullptr, importedHelper.getHostCounterAllocation());
    EXPECT_EQ(0u, importedHelper.getBaseDeviceAddress());
    EXPECT_EQ(0u, importedHelper.getBaseHostGpuAddress());
    EXPECT_EQ(nullptr, importedHelper.getBaseHostCpuAddress());
    EXPECT_FALSE(importedHelper.isHostStorageDuplicated());

    // no refresh needed yet - shared data still zeroed
    EXPECT_FALSE(importedHelper.is2WayIpcImportRefreshNeeded());

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    auto exporterEventDataPtr = exporterHelper.getInOrderExecEventDataPtr();

    // importer should detect refresh is needed (shared data now has non-zero handle)
    EXPECT_TRUE(importedHelper.is2WayIpcImportRefreshNeeded());

    // appendWaitOnEvents triggers implicit refresh via refreshImported2WayIpcCbData
    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = true};
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList2->appendWaitOnEvents(1, &importedEventHandle, waitEventsParameters));

    // verify refresh happened: allocs populated, hostStorageDuplicated correct
    EXPECT_FALSE(importedHelper.is2WayIpcImportRefreshNeeded());
    EXPECT_NE(nullptr, importedHelper.getDeviceCounterAllocation());
    EXPECT_NE(nullptr, importedHelper.getHostCounterAllocation());
    EXPECT_NE(0u, importedHelper.getBaseDeviceAddress());

    EXPECT_EQ(exporterHelper.isHostStorageDuplicated(), importedHelper.isHostStorageDuplicated());
    EXPECT_EQ(exporterHelper.hostStorageDuplicated, importedHelper.isHostStorageDuplicated());

    EXPECT_EQ(exporterEventDataPtr->deviceAllocIpcHandle, importedHelper.imported2WayDeviceCounterHandle);
    EXPECT_EQ(exporterEventDataPtr->deviceIpcAllocOffset, importedHelper.imported2WayCounterOffset);
    EXPECT_EQ(exporterEventDataPtr->exporterProcessId, importedHelper.imported2WayExportedPid);

    zeEventCounterBasedCloseIpcHandle(importedEventHandle);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenUnsignaledSharedEventWhenImporterSignalsThenExporterRefreshesAllocations) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());

    enableEventSharing(*events[0]);
    assignInternalHandle(immCmdList->inOrderExecInfo->getDeviceCounterAllocation());
    assignInternalHandle(immCmdList->inOrderExecInfo->getHostCounterAllocation(0));

    // capture eventDataPtr after migration to tag node (before migration it points to released local temp storage)
    auto exporterEventDataPtr = exporterHelper.getInOrderExecEventDataPtr();

    // get IPC handle - exports allocs normally
    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    // open IPC handle - succeeds with null allocs (zero handles in shared data)
    ze_event_handle_t importedEventHandle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedOpenIpcHandle(context->toHandle(), zeIpcData, &importedEventHandle));

    auto importedEvent = static_cast<InOrderFixtureMockEvent *>(Event::fromHandle(importedEventHandle));
    auto &importedHelper = static_cast<WhiteboxInOrderExecEventHelper &>(importedEvent->getInOrderExecEventHelper());

    EXPECT_TRUE(importedHelper.twoWayIpcSharing);
    EXPECT_EQ(nullptr, importedHelper.getDeviceCounterAllocation());
    EXPECT_EQ(nullptr, importedHelper.getHostCounterAllocation());

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, importedEventHandle, 0, nullptr, launchParams);

    // importer should detect refresh needed (shared data now has non-zero handles)
    EXPECT_TRUE(exporterHelper.is2WayIpcImportRefreshNeeded());

    // appendWaitOnEvents on imported event triggers refresh
    auto immCmdList2 = createImmCmdList<FamilyType::gfxCoreFamily>();
    auto exporterEventHandle = events[0]->toHandle();
    CmdListWaitEventParameters waitEventsParameters{
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
        .apiRequest = true};
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList2->appendWaitOnEvents(1, &exporterEventHandle, waitEventsParameters));

    // verify exporter refresh happened
    EXPECT_FALSE(exporterHelper.is2WayIpcImportRefreshNeeded());
    EXPECT_NE(nullptr, exporterHelper.getDeviceCounterAllocation());
    EXPECT_NE(nullptr, exporterHelper.getHostCounterAllocation());
    EXPECT_NE(0u, exporterHelper.getBaseDeviceAddress());
    EXPECT_EQ(exporterEventDataPtr->deviceAllocIpcHandle, importedHelper.imported2WayDeviceCounterHandle);
    EXPECT_EQ(exporterEventDataPtr->deviceIpcAllocOffset, importedHelper.imported2WayCounterOffset);
    EXPECT_EQ(exporterEventDataPtr->exporterProcessId, importedHelper.imported2WayExportedPid);

    EXPECT_EQ(exporterHelper.isHostStorageDuplicated(), importedHelper.isHostStorageDuplicated());
    EXPECT_EQ(exporterHelper.hostStorageDuplicated, importedHelper.isHostStorageDuplicated());

    zeEventCounterBasedCloseIpcHandle(importedEventHandle);

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList2.get());
}

HWTEST_F(InOrderIpcTests, givenSocketHandleSharingNotSupportedWhenGettingCounterBasedIpcHandleThenHandlesAreNotTracked) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);
    enableEventSharing(*events[0]);

    EXPECT_FALSE(Context::fromHandle(device->getDriverHandle()->getDefaultContext())->isSocketHandleSharingSupported());
    EXPECT_TRUE(events[0]->exportedIpcServerHandles.empty());

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    EXPECT_TRUE(events[0]->exportedIpcServerHandles.empty());
}

HWTEST_F(InOrderIpcTests, givenValidEventDataWhenImportCbAllocationsCalledThenReturnsAllocs) {
    auto immCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto pool = createEvents<FamilyType>(1, false);

    auto &exporterHelper = static_cast<WhiteboxInOrderExecEventHelper &>(events[0]->getInOrderExecEventHelper());

    immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, events[0]->toHandle(), 0, nullptr, launchParams);

    enableEventSharing(*events[0]);

    ze_ipc_event_counter_based_handle_t zeIpcData = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedGetIpcHandle(events[0]->toHandle(), &zeIpcData));

    auto exporterEventDataPtr = exporterHelper.getInOrderExecEventDataPtr();
    ASSERT_NE(nullptr, exporterEventDataPtr);
    EXPECT_NE(0u, exporterEventDataPtr->deviceAllocIpcHandle);

    auto result = Event::importCbAllocationsForIpcFor2WaySharing(*device, *exporterEventDataPtr, true);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result.result);
    EXPECT_NE(nullptr, result.deviceAlloc);
    EXPECT_NE(nullptr, result.hostAlloc);

    auto memoryManager = device->getNEODevice()->getMemoryManager();
    memoryManager->freeGraphicsMemory(result.deviceAlloc);
    if (result.deviceAlloc != result.hostAlloc) {
        memoryManager->freeGraphicsMemory(result.hostAlloc);
    }

    completeHostAddress<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(immCmdList.get());
}

HWTEST_F(InOrderIpcTests, givenCachedImportHandleWhenMultipleGetAndClearThenRefCountIsCorrect) {
    auto *driverHandle = device->getDriverHandle();
    auto &cache = driverHandle->opaqueHandleImportCache;

    const uint64_t testCacheId = 0xABCD;
    const uint64_t testFd = 42;

    EXPECT_EQ(0u, cache.count(testCacheId));

    driverHandle->setCachedImportHandle(testCacheId, testFd);
    EXPECT_EQ(1u, cache.count(testCacheId));
    EXPECT_EQ(1u, cache[testCacheId].refCount);

    uint64_t outHandle = 0;
    EXPECT_TRUE(driverHandle->tryGetCachedImportHandle(testCacheId, outHandle));
    EXPECT_EQ(2u, cache[testCacheId].refCount);

    driverHandle->clearCachedImportHandle(testCacheId);
    EXPECT_EQ(1u, cache.count(testCacheId));
    EXPECT_EQ(1u, cache[testCacheId].refCount);

    driverHandle->clearCachedImportHandle(testCacheId);
    EXPECT_EQ(0u, cache.count(testCacheId));
}

HWTEST_F(InOrderIpcTests, givenEventWithExportedIpcHandlesWhenUnregisterCalledThenHandlesAreCleared) {
    auto pool = createEvents<FamilyType>(1, false);

    events[0]->exportedIpcServerHandles.push_back(111u);
    events[0]->exportedIpcServerHandles.push_back(222u);

    EXPECT_FALSE(events[0]->exportedIpcServerHandles.empty());
    events[0]->unregisterExportedIpcHandles();
    EXPECT_TRUE(events[0]->exportedIpcServerHandles.empty());
}

HWTEST_F(InOrderIpcTests, givenEventWithNoExportedIpcHandlesWhenUnregisterCalledThenNothingHappens) {
    auto pool = createEvents<FamilyType>(1, false);

    EXPECT_TRUE(events[0]->exportedIpcServerHandles.empty());
    events[0]->unregisterExportedIpcHandles();
    EXPECT_TRUE(events[0]->exportedIpcServerHandles.empty());
}

using InOrderCmdListTests = InOrderCmdListFixture;

HWCMDTEST_F(IGFX_XE_HP_CORE,
            InOrderCmdListTests,
            givenExternalEventWithNoPatchPreambleDataWhenAppendWaitOnPatchPreambleThenNoCommandIsDispatched) {
    ze_event_counter_based_desc_t counterBasedDesc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_GRAPH_EXTERNAL;

    ze_event_handle_t handle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &handle));
    auto eventObj = Event::fromHandle(handle);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->assignInOrderExecInfoToEvent(eventObj, false);

    regularCmdList->allowCbWaitEventsNoopDispatch = false;

    size_t sizeBefore = regularCmdList->commandContainer.getCommandStream()->getUsed();
    regularCmdList->appendWaitOnPatchPreamble(eventObj->getInOrderExecEventHelper(), nullptr, false, false);
    size_t sizeAfter = regularCmdList->commandContainer.getCommandStream()->getUsed();

    EXPECT_EQ(sizeBefore, sizeAfter);

    zeEventDestroy(handle);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            InOrderCmdListTests,
            givenExternalEventWithNoPatchPreambleDataAndAllowedNoopDispatchWhenAppendWaitOnPatchPreambleThenNoopCommandSpaceIsDispatched) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;

    uint8_t noopedSpace[sizeof(MI_SEMAPHORE_WAIT) + 2 * sizeof(MI_LOAD_REGISTER_IMM)] = {};

    ze_event_counter_based_desc_t counterBasedDesc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_GRAPH_EXTERNAL;

    ze_event_handle_t handle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &handle));
    auto eventObj = Event::fromHandle(handle);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->assignInOrderExecInfoToEvent(eventObj, false);

    const bool useSemaphore64bCmd = device->getDeviceInfo().semaphore64bCmdSupport;
    const bool qwordIndirect = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(regularCmdList->isQwordInOrderCounter(), useSemaphore64bCmd);

    regularCmdList->allowCbWaitEventsNoopDispatch = true;

    size_t sizeBefore = regularCmdList->commandContainer.getCommandStream()->getUsed();
    regularCmdList->appendWaitOnPatchPreamble(eventObj->getInOrderExecEventHelper(), nullptr, false, false);
    size_t sizeAfter = regularCmdList->commandContainer.getCommandStream()->getUsed();
    EXPECT_NE(sizeBefore, sizeAfter);

    size_t expectedSize = sizeof(MI_SEMAPHORE_WAIT);
    if (qwordIndirect) {
        expectedSize += 2 * sizeof(MI_LOAD_REGISTER_IMM);
    }
    EXPECT_EQ(sizeAfter - sizeBefore, expectedSize);
    EXPECT_EQ(0, memcmp(noopedSpace, ptrOffset(regularCmdList->commandContainer.getCommandStream()->getCpuBase(), sizeBefore), expectedSize));

    zeEventDestroy(handle);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            InOrderCmdListTests,
            givenExternalEventWithPatchPreambleDataWhenAppendWaitOnPatchPreambleThenCommandIsDispatched) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    using MI_LOAD_REGISTER_IMM = typename FamilyType::MI_LOAD_REGISTER_IMM;

    ze_event_counter_based_desc_t counterBasedDesc = {ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC};
    counterBasedDesc.flags = ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_NON_IMMEDIATE | ZE_EVENT_COUNTER_BASED_FLAG_GRAPH_EXTERNAL;

    ze_event_handle_t handle = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventCounterBasedCreate(context, device, &counterBasedDesc, &handle));
    auto eventObj = Event::fromHandle(handle);

    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    regularCmdList->assignInOrderExecInfoToEvent(eventObj, false);

    const bool useSemaphore64bCmd = device->getDeviceInfo().semaphore64bCmdSupport;
    const bool qwordIndirect = NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(regularCmdList->isQwordInOrderCounter(), useSemaphore64bCmd);

    constexpr uint64_t counter = 5;
    constexpr uint64_t deviceGpuAddress = 0xABC000;
    MockGraphicsAllocation patchPreambleAlloc(nullptr, deviceGpuAddress, 0);

    eventObj->getInOrderExecEventHelper().assignPatchPreambleData(counter, nullptr, 0u, nullptr, deviceGpuAddress, &patchPreambleAlloc);

    bool skipAddingWaitEventsToResidency = true;

    size_t sizeBefore = regularCmdList->commandContainer.getCommandStream()->getUsed();
    regularCmdList->appendWaitOnPatchPreamble(eventObj->getInOrderExecEventHelper(), nullptr, skipAddingWaitEventsToResidency, false);
    size_t sizeAfter = regularCmdList->commandContainer.getCommandStream()->getUsed();
    EXPECT_NE(sizeBefore, sizeAfter);

    size_t expectedSize = sizeof(MI_SEMAPHORE_WAIT);
    if (qwordIndirect) {
        expectedSize += 2 * sizeof(MI_LOAD_REGISTER_IMM);
    }
    EXPECT_EQ(sizeAfter - sizeBefore, expectedSize);

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(regularCmdList->commandContainer.getCommandStream()->getCpuBase(), sizeBefore),
        sizeAfter - sizeBefore));

    size_t expectedCmds = qwordIndirect ? 3 : 1;
    ASSERT_EQ(expectedCmds, cmdList.size());

    auto it = cmdList.begin();
    if (qwordIndirect) {
        auto lriCmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*it);
        EXPECT_NE(nullptr, lriCmd);
        EXPECT_EQ(0x2600u, lriCmd->getRegisterOffset());
        EXPECT_EQ(getLowPart(counter), lriCmd->getDataDword());
        ++it;
        lriCmd = genCmdCast<MI_LOAD_REGISTER_IMM *>(*it);
        EXPECT_NE(nullptr, lriCmd);
        EXPECT_EQ(0x2604u, lriCmd->getRegisterOffset());
        EXPECT_EQ(getHighPart(counter), lriCmd->getDataDword());
        ++it;
    }
    auto semaphoreCmd = genCmdCast<MI_SEMAPHORE_WAIT *>(*it);
    EXPECT_NE(nullptr, semaphoreCmd);
    EXPECT_EQ(deviceGpuAddress, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitAddress(semaphoreCmd));
    if (qwordIndirect == false) {
        EXPECT_EQ(counter, NEO::UnitTestHelper<FamilyType>::getSemaphoreWaitData(semaphoreCmd));
    }

    auto &cmdlistResidency = regularCmdList->commandContainer.getResidencyContainer();
    EXPECT_EQ(cmdlistResidency.end(), std::find(cmdlistResidency.begin(), cmdlistResidency.end(), &patchPreambleAlloc));

    skipAddingWaitEventsToResidency = false;
    regularCmdList->appendWaitOnPatchPreamble(eventObj->getInOrderExecEventHelper(), nullptr, skipAddingWaitEventsToResidency, false);
    EXPECT_NE(cmdlistResidency.end(), std::find(cmdlistResidency.begin(), cmdlistResidency.end(), &patchPreambleAlloc));

    zeEventDestroy(handle);
}

template <typename FamilyType>
void testExternalTypeSignalEventForPropertyAndCommand(InOrderFixtureMockEvent *event,
                                                      WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>> *cmdList,
                                                      bool externalEvent, bool externalFlag) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;

    // do not test when both bool paramters are false
    ASSERT_TRUE(externalEvent || externalFlag);

    if (externalEvent) {
        EXPECT_TRUE(event->isExternalEvent());
    }

    size_t sizeBefore = cmdList->commandContainer.getCommandStream()->getUsed();
    CmdListSignalEventParameters signalEventParameters = {
        .relaxedOrderingDispatch = false,
        .apiRequestForGraphExternal = externalFlag};

    auto ret = cmdList->appendSignalEvent(event->toHandle(), signalEventParameters);
    ASSERT_EQ(ZE_RESULT_SUCCESS, ret);
    size_t sizeAfter = cmdList->commandContainer.getCommandStream()->getUsed();
    EXPECT_NE(sizeBefore, sizeAfter);

    GenCmdList cmdListParsed;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdListParsed,
        ptrOffset(cmdList->commandContainer.getCommandStream()->getCpuBase(), sizeBefore),
        sizeAfter - sizeBefore));

    if (externalFlag) {
        EXPECT_TRUE(event->getApiRequiredGraphExternalEvent());
    } else {
        EXPECT_FALSE(event->getApiRequiredGraphExternalEvent());
    }

    // since it is host visible event, so PIPE_CONTROL w/ post sync
    uint64_t deviceAllocGpuVa = event->getInOrderExecEventHelper().getBaseDeviceAddress() + event->getInOrderAllocationOffset();
    uint64_t counterValue = event->getInOrderExecBaseSignalValue();

    bool inOrderPostSyncFound = false;
    for (auto &cmd : cmdListParsed) {
        auto pipeControl = genCmdCast<PIPE_CONTROL *>(cmd);
        if (pipeControl) {
            if (pipeControl->getPostSyncOperation() == PIPE_CONTROL::POST_SYNC_OPERATION::POST_SYNC_OPERATION_WRITE_IMMEDIATE_DATA) {
                if (deviceAllocGpuVa == NEO::UnitTestHelper<FamilyType>::getPipeControlPostSyncAddress(*pipeControl) &&
                    counterValue == pipeControl->getImmediateData()) {
                    inOrderPostSyncFound = true;
                    break;
                }
            }
        }
    }
    EXPECT_TRUE(inOrderPostSyncFound);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            InOrderCmdListTests,
            givenRegularCbEventWhenAppendSignalWithApiRequiredGraphExternalFlagThenEventPropertySetAndCommandDispatched) {
    auto eventPool = createEvents<FamilyType>(1, false);
    auto event = events[0].get();
    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);

    testExternalTypeSignalEventForPropertyAndCommand<FamilyType>(event, regularCmdList.get(), false, true);
}

HWCMDTEST_F(IGFX_XE_HP_CORE,
            InOrderCmdListTests,
            givenExternalCbEventWhenAppendSignalWithoutApiRequiredGraphExternalFlagThenEventPropertyNotSetAndCommandDispatched) {
    auto eventPool = createEvents<FamilyType>(1, false);
    auto event = events[0].get();
    event->externalEvent = true;
    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);

    testExternalTypeSignalEventForPropertyAndCommand<FamilyType>(event, regularCmdList.get(), true, false);
}

template <typename BaseFixture>
struct InOrderCmdListWaitSpaceFixture : public BaseFixture {
    template <GFXCORE_FAMILY gfxCoreFamily>
    bool isCmdBufferSwitchedWhenCheckingSpace(size_t availableSpace) {
        auto immCmdList = this->template createImmCmdList<gfxCoreFamily>();
        immCmdList->checkAvailableSpace(0, false, commonImmediateCommandSize, false);

        auto cmdStream = immCmdList->getCmdContainer().getCommandStream();
        cmdStream->getSpace(cmdStream->getAvailableSpace() - availableSpace);
        auto cmdBuffer = cmdStream->getGraphicsAllocation();

        EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->checkAvailableSpace(1, false, commonImmediateCommandSize, false));
        return cmdBuffer != immCmdList->getCmdContainer().getCommandStream()->getGraphicsAllocation();
    }

    template <typename FamilyType>
    size_t getWaitEventSize() const {
        size_t semaphoreWaitSize = NEO::EncodeSemaphore<FamilyType>::getSizeMiSemaphoreWait();
        if (NEO::InOrderProgrammingHelpers::isLriFor64bDataProgrammingRequired(FamilyType::isQwordInOrderCounter, this->device->getDeviceInfo().semaphore64bCmdSupport)) {
            semaphoreWaitSize += 2 * NEO::EncodeSetMMIO<FamilyType>::sizeIMM;
        }
        const bool atomicSignalling = this->device->getNEODevice()->getGfxCoreHelper().inOrderAtomicSignallingEnabled();
        const size_t devicePartitionCount = atomicSignalling ? 1 : this->device->getNEODevice()->getDeviceBitfield().count();
        return devicePartitionCount * semaphoreWaitSize;
    }

    template <typename FamilyType>
    void verifyWaitEventsBudget() {
        const size_t requiredSize = commonImmediateCommandSize + getWaitEventSize<FamilyType>();

        EXPECT_TRUE(isCmdBufferSwitchedWhenCheckingSpace<FamilyType::gfxCoreFamily>(requiredSize - 1));
        EXPECT_FALSE(isCmdBufferSwitchedWhenCheckingSpace<FamilyType::gfxCoreFamily>(requiredSize));
    }

    template <typename FamilyType>
    void verifyEmittedWaitOnCbEventSize() {
        auto signalCmdList = this->template createImmCmdList<FamilyType::gfxCoreFamily>();
        signalCmdList->partitionCount = static_cast<uint32_t>(this->device->getNEODevice()->getDeviceBitfield().count());
        auto waitCmdList = this->template createImmCmdList<FamilyType::gfxCoreFamily>();

        auto eventPool = this->template createEvents<FamilyType>(1, false);
        auto eventHandle = this->events[0]->toHandle();
        EXPECT_EQ(ZE_RESULT_SUCCESS, signalCmdList->appendLaunchKernel(this->kernel->toHandle(), this->groupCount, eventHandle, 0, nullptr, this->launchParams));

        auto cmdStream = waitCmdList->getCmdContainer().getCommandStream();
        const size_t usedBefore = cmdStream->getUsed();

        CmdListWaitEventParameters waitEventParams = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, waitCmdList->::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>::appendWaitOnEvents(1, &eventHandle, waitEventParams));

        EXPECT_EQ(getWaitEventSize<FamilyType>(), cmdStream->getUsed() - usedBefore);
    }
};

using InOrderCmdListWaitSpaceTests = InOrderCmdListWaitSpaceFixture<InOrderCmdListFixture>;

HWTEST_F(InOrderCmdListWaitSpaceTests, givenWaitEventsWhenCheckingSpaceThenEventWaitIsBudgetedForEachDevicePartitionToWait) {
    verifyWaitEventsBudget<FamilyType>();
}

HWTEST_F(InOrderCmdListWaitSpaceTests, givenCbEventWhenAppendingWaitThenEmittedSizeMatchesWaitEventBudget) {
    verifyEmittedWaitOnCbEventSize<FamilyType>();
}

using MultiTileInOrderCmdListWaitSpaceTests = InOrderCmdListWaitSpaceFixture<MultiTileInOrderCmdListFixture>;

HWTEST2_F(MultiTileInOrderCmdListWaitSpaceTests, givenMultiTileDeviceWhenCheckingSpaceForWaitEventsThenEventWaitIsBudgetedForEachDevicePartitionToWait, IsAtLeastXeHpcCore) {
    verifyWaitEventsBudget<FamilyType>();
}

HWTEST2_F(MultiTileInOrderCmdListWaitSpaceTests, givenMultiTileDeviceAndCbEventWhenAppendingWaitThenEmittedSizeMatchesWaitEventBudget, IsAtLeastXeHpcCore) {
    verifyEmittedWaitOnCbEventSize<FamilyType>();
}

HWTEST2_F(InOrderCmdListTests, givenInOrderCmdListWhenCheckingIfImplicitDependencyIsReplaceableThenOnlySingleQueueDependencyIsReplaceable, MatchAny) {
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    CmdListKernelLaunchParams params = {};

    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    cmdList->setTextureCacheFlushPending(false);
    EXPECT_TRUE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    params.relaxedOrderingDispatch = true;
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));
    params.relaxedOrderingDispatch = false;

    cmdList->partitionCount = 2;
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));
    cmdList->partitionCount = 1;

    cmdList->latestFlushIsDualCopyOffload = true;
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));
    cmdList->latestFlushIsDualCopyOffload = false;

    cmdList->implicitDependencyOnPreviousCsrPending = true;
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));
    cmdList->implicitDependencyOnPreviousCsrPending = false;

    cmdList->setTextureCacheFlushPending(true);
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));
    cmdList->setTextureCacheFlushPending(false);

    EXPECT_TRUE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    auto mutableCmdList = makeZeUniquePtr<MutableLikeCommandList<FamilyType::gfxCoreFamily>>();
    mutableCmdList->initialize(device, NEO::EngineGroupType::renderCompute, ZE_COMMAND_LIST_FLAG_IN_ORDER);
    EXPECT_EQ(ZE_RESULT_SUCCESS, mutableCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    mutableCmdList->setTextureCacheFlushPending(false);
    EXPECT_FALSE(mutableCmdList->isImplicitInOrderDependencyReplaceable(params));
}

HWTEST2_F(InOrderCmdListTests, givenPreviousOperationIsNotKernelWhenCheckingIfImplicitDependencyIsReplaceableThenItIsNotReplaceable, MatchAny) {
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    CmdListKernelLaunchParams params = {};
    auto srcBuffer = allocDeviceMem(64);
    auto dstBuffer = allocDeviceMem(64);

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    cmdList->setTextureCacheFlushPending(false);
    EXPECT_TRUE(cmdList->latestOperationIsUserKernel);
    EXPECT_TRUE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendMemoryCopy(dstBuffer, srcBuffer, 64, nullptr, 0, nullptr, copyParams));
    cmdList->setTextureCacheFlushPending(false);
    EXPECT_FALSE(cmdList->latestOperationIsUserKernel);
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    cmdList->setTextureCacheFlushPending(false);
    EXPECT_TRUE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendBarrier(cmdList->toHandle(), nullptr, 0, nullptr));
    EXPECT_FALSE(cmdList->latestOperationIsUserKernel);
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->reset());
    EXPECT_FALSE(cmdList->latestOperationIsUserKernel);

    context->freeMem(srcBuffer);
    context->freeMem(dstBuffer);
}

HWTEST2_F(InOrderCmdListTests, givenPreviousOperationIsBuiltInKernelWhenCheckingIfImplicitDependencyIsReplaceableThenItIsNotReplaceable, MatchAny) {
    auto cmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    CmdListKernelLaunchParams params = {};

    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    cmdList->setTextureCacheFlushPending(false);
    EXPECT_TRUE(cmdList->isImplicitInOrderDependencyReplaceable(params));

    CmdListKernelLaunchParams builtInLaunchParams = {};
    builtInLaunchParams.isBuiltInKernel = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, builtInLaunchParams));
    cmdList->setTextureCacheFlushPending(false);
    EXPECT_FALSE(cmdList->latestOperationIsUserKernel);
    EXPECT_FALSE(cmdList->isImplicitInOrderDependencyReplaceable(params));
}

template <GFXCORE_FAMILY gfxCoreFamily>
struct ImplicitDependencySkippingCmdList : public WhiteBox<L0::CommandListCoreFamily<gfxCoreFamily>> {
    bool canSkipImplicitInOrderDependency(CmdListKernelLaunchParams &launchParams, const Kernel &kernel) override {
        return this->isImplicitInOrderDependencyReplaceable(launchParams);
    }
};

struct InOrderImplicitDependencySkipTests : public InOrderCmdListFixture {
    template <GFXCORE_FAMILY gfxCoreFamily>
    DestroyableZeUniquePtr<ImplicitDependencySkippingCmdList<gfxCoreFamily>> createSkippingCmdList() {
        auto cmdList = makeZeUniquePtr<ImplicitDependencySkippingCmdList<gfxCoreFamily>>();
        cmdList->initialize(device, NEO::EngineGroupType::renderCompute, ZE_COMMAND_LIST_FLAG_IN_ORDER);
        return cmdList;
    }

    struct SyncCommands {
        size_t semaphores = 0;
        size_t barriers = 0;
    };

    template <typename FamilyType, typename CmdListT>
    SyncCommands appendKernelAndCountSyncCommands(CmdListT &cmdList, uint32_t numWaitEvents, ze_event_handle_t *waitEvents) {
        using WalkerType = typename FamilyType::DefaultWalkerType;
        auto cmdStream = cmdList.getCmdContainer().getCommandStream();
        auto offset = cmdStream->getUsed();
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList.appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, numWaitEvents, waitEvents, launchParams));

        GenCmdList commands;
        EXPECT_TRUE(CmdParse<FamilyType>::parseCommandBuffer(commands, ptrOffset(cmdStream->getCpuBase(), offset), cmdStream->getUsed() - offset));
        auto walker = find<WalkerType *>(commands.begin(), commands.end());
        EXPECT_NE(commands.end(), walker);

        SyncCommands syncCommands = {};
        syncCommands.semaphores = findAll<typename FamilyType::MI_SEMAPHORE_WAIT *>(commands.begin(), walker).size();
        syncCommands.barriers = findAll<typename FamilyType::PIPE_CONTROL *>(commands.begin(), walker).size();
        if constexpr (!std::is_same_v<typename FamilyType::StallingBarrierType, typename FamilyType::PIPE_CONTROL>) {
            syncCommands.barriers += findAll<typename FamilyType::StallingBarrierType *>(commands.begin(), walker).size();
        }
        return syncCommands;
    }
};

HWTEST2_F(InOrderImplicitDependencySkipTests, givenImplicitDependencySkippedWhenAppendingKernelThenNoImplicitWaitIsProgrammedAndProfilingStateIsCleared, IsAtLeastXeCore) {
    auto regularCmdList = createRegularCmdList<FamilyType::gfxCoreFamily>(false);
    auto skippingCmdList = createSkippingCmdList<FamilyType::gfxCoreFamily>();

    SyncCommands syncCommands[2];
    uint32_t i = 0;
    for (auto cmdList : {static_cast<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>> *>(regularCmdList.get()),
                         static_cast<WhiteBox<L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>> *>(skippingCmdList.get())}) {
        EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
        cmdList->setTextureCacheFlushPending(false);
        cmdList->latestOperationSignaledOutsideInOrderCounter = true;
        syncCommands[i++] = appendKernelAndCountSyncCommands<FamilyType>(*cmdList, 0, nullptr);
    }

    EXPECT_LT(syncCommands[1].semaphores + syncCommands[1].barriers, syncCommands[0].semaphores + syncCommands[0].barriers);
    EXPECT_EQ(0u, syncCommands[1].semaphores);
    EXPECT_FALSE(skippingCmdList->latestOperationSignaledOutsideInOrderCounter);
}

HWTEST2_F(InOrderImplicitDependencySkipTests, givenImplicitDependencySkippedWhenAppendingKernelWaitingOnCounterBasedEventFromSameCmdListThenEventWaitIsProgrammed, IsAtLeastXeCore) {
    auto eventPool = createEvents<FamilyType>(1, false);
    auto eventHandle = events[0]->toHandle();

    auto cmdList = createSkippingCmdList<FamilyType::gfxCoreFamily>();
    EXPECT_EQ(ZE_RESULT_SUCCESS, cmdList->appendLaunchKernel(kernel->toHandle(), groupCount, eventHandle, 0, nullptr, launchParams));
    cmdList->setTextureCacheFlushPending(false);

    auto syncCommands = appendKernelAndCountSyncCommands<FamilyType>(*cmdList, 1, &eventHandle);

    EXPECT_NE(0u, syncCommands.semaphores);
}

template <GFXCORE_FAMILY gfxCoreFamily>
class FailingCounterSignalCmdList : public WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>> {
  public:
    using BaseClass = WhiteBox<L0::CommandListCoreFamilyImmediate<gfxCoreFamily>>;
    using BaseClass::BaseClass;
    using BaseClass::handlePostStagingTransferSync;

    ze_result_t flushInOrderCounterSignal() override { return ZE_RESULT_ERROR_DEVICE_LOST; }
};

HWTEST_F(InOrderCmdListTests, givenInOrderCounterSignalFlushFailureWhenHandlingPostStagingTransferSyncThenErrorIsReturned) {
    auto immCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, FailingCounterSignalCmdList<FamilyType::gfxCoreFamily>>(false);
    auto eventPool = createEvents<FamilyType>(1, false);

    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, immCmdList->handlePostStagingTransferSync(events[0].get(), false, events[0]->toHandle(), false));
}

HWTEST_F(InOrderCmdListTests, givenSubCmdListCounterSignalFlushFailureWhenAppendingImmediateSplitCallWithBarrierThenErrorIsReturned) {
    auto mainCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>(false, false);
    mainCmdList->setCmdListContext(context->toHandle());
    auto subCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, FailingCounterSignalCmdList<FamilyType::gfxCoreFamily>>(false);

    auto csr = mainCmdList->getCsr(false);
    csr->getNextBarrierCount();
    *csr->getBarrierCountTagAddress() = 0;
    ASSERT_TRUE(mainCmdList->isBarrierRequired());

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();
    VariableBackup<std::vector<L0::CommandList *>> cmdListsBackup(&bcsSplit->cmdLists, std::vector<L0::CommandList *>{subCmdList.get()});

    uint32_t appendCallCount = 0;
    BcsSplit::AppendCallFuncT<FamilyType::gfxCoreFamily> appendCall = [&](L0::CommandListCoreFamily<FamilyType::gfxCoreFamily> *, const BcsSplitParams::CopyParams &, size_t, ze_event_handle_t, uint64_t) {
        appendCallCount++;
        return ZE_RESULT_SUCCESS;
    };

    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, bcsSplit->appendImmediateSplitCall<FamilyType::gfxCoreFamily>(mainCmdList.get(), BcsSplitParams::MemCopy{}, MemoryConstants::pageSize, nullptr, 0, nullptr,
                                                                                                         false, true, NEO::TransferDirection::localToLocal, 0, appendCall));
    EXPECT_EQ(0u, appendCallCount);

    bcsSplit->events.releaseResources();
}

HWTEST_F(InOrderCmdListTests, givenMainCmdListCounterSignalFlushFailureWhenAppendingImmediateSplitCallThenErrorIsReturnedAfterSubCopies) {
    auto mainCmdList = createImmCmdListImpl<FamilyType::gfxCoreFamily, FailingCounterSignalCmdList<FamilyType::gfxCoreFamily>>(false);
    mainCmdList->setCmdListContext(context->toHandle());
    auto subCmdList = createImmCmdList<FamilyType::gfxCoreFamily>();

    auto bcsSplit = static_cast<Device *>(device)->bcsSplit.get();
    VariableBackup<std::vector<L0::CommandList *>> cmdListsBackup(&bcsSplit->cmdLists, std::vector<L0::CommandList *>{subCmdList.get()});

    uint32_t appendCallCount = 0;
    BcsSplit::AppendCallFuncT<FamilyType::gfxCoreFamily> appendCall = [&](L0::CommandListCoreFamily<FamilyType::gfxCoreFamily> *, const BcsSplitParams::CopyParams &, size_t, ze_event_handle_t, uint64_t) {
        appendCallCount++;
        return ZE_RESULT_SUCCESS;
    };

    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, bcsSplit->appendImmediateSplitCall<FamilyType::gfxCoreFamily>(mainCmdList.get(), BcsSplitParams::MemCopy{}, MemoryConstants::pageSize, nullptr, 0, nullptr,
                                                                                                         false, true, NEO::TransferDirection::localToLocal, 0, appendCall));
    EXPECT_EQ(1u, appendCallCount);

    bcsSplit->events.releaseResources();
}

} // namespace ult
} // namespace L0
