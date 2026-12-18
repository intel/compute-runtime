/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/cmdcontainer.h"
#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_stream/linear_stream.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/heap_helper.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/kernel/kernel_descriptor.h"
#include "shared/source/memory_manager/allocations_list.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/utilities/kernel_dispatch_stats.h"
#include "shared/source/utilities/pool_allocator_traits.h"
#include "shared/source/utilities/thread_data_hash.h"
#include "shared/source/utilities/thread_data_map.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_allocations_list.h"
#include "shared/test/common/mocks/mock_bindless_heaps_helper.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_memory_operations_handler.h"
#include "shared/test/common/test_macros/hw_test.h"

#include <array>
#include <span>

using namespace NEO;

constexpr uint32_t defaultNumIddsPerBlock = 64;

using CommandContainerFixture = DeviceFixture;
using CommandContainerTest = Test<CommandContainerFixture>;

class MyMockCommandContainer : public CommandContainer {
  public:
    using CommandContainer::allocationIndirectHeaps;
    using CommandContainer::cmdBufferAllocations;
    using CommandContainer::defaultSshSize;
    using CommandContainer::detachReusableCommandBuffer;
    using CommandContainer::dirtyHeaps;
    using CommandContainer::estimatedNumberOfCommands;
    using CommandContainer::getAlignedCmdBufferSize;
    using CommandContainer::immediateReusableAllocationList;
    using CommandContainer::numAppendedCommands;
    using CommandContainer::secondaryCommandStreamForImmediateCmdList;
    using CommandContainer::skipHeapAllocationCreation;

    using CommandContainer::allocateCommandBuffer;

    GraphicsAllocation *allocateCommandBuffer(bool forceHostMemory, size_t requiredUsableSize) override {
        allocateCommandBufferCalled[!!forceHostMemory]++;
        if (forceHostMemory && failHostMemoryCommandBufferAllocation) {
            return nullptr;
        }
        return CommandContainer::allocateCommandBuffer(forceHostMemory, requiredUsableSize);
    }

    uint32_t allocateCommandBufferCalled[2] = {0, 0};
    bool failHostMemoryCommandBufferAllocation = false;
};

struct WhiteboxCommandBufferPoolAllocator : CommandBufferPoolAllocator {
    using CommandBufferPoolAllocator::deferredChunks;
};

struct CommandContainerHeapStateTests : public ::testing::Test {
    MyMockCommandContainer myCommandContainer;
};

TEST_F(CommandContainerHeapStateTests, givenDirtyHeapsWhenSettingStateForAllThenValuesAreCorrect) {
    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), myCommandContainer.dirtyHeaps);
    EXPECT_TRUE(myCommandContainer.isAnyHeapDirty());

    myCommandContainer.setDirtyStateForAllHeaps(false);
    EXPECT_EQ(0u, myCommandContainer.dirtyHeaps);
    EXPECT_FALSE(myCommandContainer.isAnyHeapDirty());

    for (uint32_t i = 0; i < HeapType::numTypes; i++) {
        HeapType heapType = static_cast<HeapType>(i);
        EXPECT_FALSE(myCommandContainer.isHeapDirty(heapType));
    }

    myCommandContainer.setDirtyStateForAllHeaps(true);
    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), myCommandContainer.dirtyHeaps);

    for (uint32_t i = 0; i < HeapType::numTypes; i++) {
        HeapType heapType = static_cast<HeapType>(i);
        EXPECT_TRUE(myCommandContainer.isHeapDirty(heapType));
    }
}

TEST_F(CommandContainerHeapStateTests, givenDirtyHeapsWhenSettingStateForSingleHeapThenValuesAreCorrect) {
    myCommandContainer.dirtyHeaps = 0;
    EXPECT_FALSE(myCommandContainer.isAnyHeapDirty());

    uint32_t controlVariable = 0;
    for (uint32_t i = 0; i < HeapType::numTypes; i++) {
        HeapType heapType = static_cast<HeapType>(i);

        EXPECT_FALSE(myCommandContainer.isHeapDirty(heapType));
        myCommandContainer.setHeapDirty(heapType);
        EXPECT_TRUE(myCommandContainer.isHeapDirty(heapType));
        EXPECT_TRUE(myCommandContainer.isAnyHeapDirty());

        controlVariable |= (1 << i);
        EXPECT_EQ(controlVariable, myCommandContainer.dirtyHeaps);
    }

    for (uint32_t i = 0; i < HeapType::numTypes; i++) {
        HeapType heapType = static_cast<HeapType>(i);
        EXPECT_TRUE(myCommandContainer.isHeapDirty(heapType));
    }
}

TEST_F(CommandContainerTest, givenCmdContainerWhenCreatingCommandBufferThenCorrectAllocationTypeIsSet) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    ASSERT_NE(0u, cmdContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(AllocationType::commandBuffer, cmdContainer.getCmdBufferAllocations()[0]->getAllocationType());

    cmdContainer.allocateNextCommandBuffer();

    ASSERT_LE(2u, cmdContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(AllocationType::commandBuffer, cmdContainer.getCmdBufferAllocations()[1]->getAllocationType());
}

HWTEST_F(CommandContainerTest, givenSimulationModeAndNotWritableCmdBufferAllocationsWhenMarkingForSimulationUploadThenAllCmdBufferAllocationsAreWritableAndRequireInitialUpload) {
    for (auto csrType : {CommandStreamReceiverType::tbx, CommandStreamReceiverType::tbxWithAub, CommandStreamReceiverType::aub, CommandStreamReceiverType::hardwareWithAub}) {
        pDevice->getUltCommandStreamReceiver<FamilyType>().commandStreamReceiverType = csrType;
        CommandContainer cmdContainer;
        cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
        cmdContainer.allocateNextCommandBuffer();
        ASSERT_LE(2u, cmdContainer.getCmdBufferAllocations().size());
        for (auto cmdBufferAllocation : cmdContainer.getCmdBufferAllocations()) {
            cmdBufferAllocation->setTbxWritable(false, GraphicsAllocation::allBanks);
            cmdBufferAllocation->setAubWritable(false, GraphicsAllocation::allBanks);
            cmdBufferAllocation->setSimulationInitialUploadDone(true);
        }

        cmdContainer.markCmdBufferAllocationsForSimulationUpload();

        for (auto cmdBufferAllocation : cmdContainer.getCmdBufferAllocations()) {
            EXPECT_TRUE(cmdBufferAllocation->isTbxWritable(GraphicsAllocation::allBanks));
            EXPECT_TRUE(cmdBufferAllocation->isAubWritable(GraphicsAllocation::allBanks));
            EXPECT_FALSE(cmdBufferAllocation->isSimulationInitialUploadDone());
        }
    }
}

HWTEST_F(CommandContainerTest, givenHardwareModeAndNotWritableCmdBufferAllocationsWhenMarkingForSimulationUploadThenCmdBufferAllocationsAreNotChanged) {
    pDevice->getUltCommandStreamReceiver<FamilyType>().commandStreamReceiverType = CommandStreamReceiverType::hardware;
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer.allocateNextCommandBuffer();
    ASSERT_LE(2u, cmdContainer.getCmdBufferAllocations().size());
    for (auto cmdBufferAllocation : cmdContainer.getCmdBufferAllocations()) {
        cmdBufferAllocation->setTbxWritable(false, GraphicsAllocation::allBanks);
        cmdBufferAllocation->setAubWritable(false, GraphicsAllocation::allBanks);
        cmdBufferAllocation->setSimulationInitialUploadDone(true);
    }

    cmdContainer.markCmdBufferAllocationsForSimulationUpload();

    for (auto cmdBufferAllocation : cmdContainer.getCmdBufferAllocations()) {
        EXPECT_FALSE(cmdBufferAllocation->isTbxWritable(GraphicsAllocation::allBanks));
        EXPECT_FALSE(cmdBufferAllocation->isAubWritable(GraphicsAllocation::allBanks));
        EXPECT_TRUE(cmdBufferAllocation->isSimulationInitialUploadDone());
    }
}

TEST_F(CommandContainerTest, givenCreateSecondaryCmdBufferInHostMemWhenInitializeThenCreateAdditionalLinearStream) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, true);

    EXPECT_NE(cmdContainer.secondaryCommandStreamForImmediateCmdList.get(), nullptr);

    auto secondaryCmdStream = cmdContainer.secondaryCommandStreamForImmediateCmdList.get();
    auto cmdStream = cmdContainer.getCommandStream();

    EXPECT_TRUE(cmdContainer.swapStreams());

    EXPECT_EQ(cmdContainer.getCommandStream(), secondaryCmdStream);
    EXPECT_EQ(cmdContainer.secondaryCommandStreamForImmediateCmdList.get(), cmdStream);
}

TEST_F(CommandContainerTest, whenInitializeThenNotCreateAdditionalLinearStream) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    EXPECT_EQ(cmdContainer.secondaryCommandStreamForImmediateCmdList.get(), nullptr);

    auto cmdStream = cmdContainer.getCommandStream();

    EXPECT_FALSE(cmdContainer.swapStreams());

    EXPECT_EQ(cmdContainer.getCommandStream(), cmdStream);
}

TEST_F(CommandContainerTest, givenTwoCmdContainersWhenSwappingCommandStreamStateThenStreamsCmdBuffersAndResidencyAreExchanged) {
    CommandContainer firstContainer;
    firstContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    CommandContainer secondContainer;
    secondContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);

    auto firstStream = firstContainer.getCommandStream();
    auto secondStream = secondContainer.getCommandStream();
    auto firstCmdBuffer = firstContainer.getCmdBufferAllocations()[0];
    auto secondCmdBuffer = secondContainer.getCmdBufferAllocations()[0];

    MockGraphicsAllocation firstResidentAllocation;
    MockGraphicsAllocation secondResidentAllocation;
    firstContainer.clearResidencyContainer();
    secondContainer.clearResidencyContainer();
    firstContainer.addToResidencyContainer(&firstResidentAllocation);
    secondContainer.addToResidencyContainer(&secondResidentAllocation);

    firstContainer.swapCommandStreamState(secondContainer);

    EXPECT_EQ(secondStream, firstContainer.getCommandStream());
    EXPECT_EQ(firstStream, secondContainer.getCommandStream());
    EXPECT_EQ(&firstContainer, secondStream->getCmdContainer());
    EXPECT_EQ(&secondContainer, firstStream->getCmdContainer());

    ASSERT_EQ(1u, firstContainer.getCmdBufferAllocations().size());
    ASSERT_EQ(1u, secondContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(secondCmdBuffer, firstContainer.getCmdBufferAllocations()[0]);
    EXPECT_EQ(firstCmdBuffer, secondContainer.getCmdBufferAllocations()[0]);

    ASSERT_EQ(1u, firstContainer.getResidencyContainer().size());
    ASSERT_EQ(1u, secondContainer.getResidencyContainer().size());
    EXPECT_EQ(&secondResidentAllocation, firstContainer.getResidencyContainer()[0]);
    EXPECT_EQ(&firstResidentAllocation, secondContainer.getResidencyContainer()[0]);

    // allocation already present in swapped residency container is not duplicated
    firstContainer.addToResidencyContainer(&secondResidentAllocation);
    EXPECT_EQ(1u, firstContainer.getResidencyContainer().size());

    // swapped stream requests next command buffer from container it is currently owned by
    secondStream->getSpace(secondStream->getAvailableSpace());
    EXPECT_EQ(2u, firstContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(1u, secondContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(firstContainer.getCmdBufferAllocations()[1], secondStream->getGraphicsAllocation());

    firstContainer.swapCommandStreamState(secondContainer);

    EXPECT_EQ(firstStream, firstContainer.getCommandStream());
    EXPECT_EQ(secondStream, secondContainer.getCommandStream());
    EXPECT_EQ(&firstContainer, firstStream->getCmdContainer());
    EXPECT_EQ(&secondContainer, secondStream->getCmdContainer());
    EXPECT_EQ(1u, firstContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(2u, secondContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(&firstResidentAllocation, firstContainer.getResidencyContainer()[0]);
    EXPECT_EQ(&secondResidentAllocation, secondContainer.getResidencyContainer()[0]);

    firstContainer.clearResidencyContainer();
    secondContainer.clearResidencyContainer();
}

TEST_F(CommandContainerTest, givenCmdContainerWithoutCommandStreamWhenSwappingCommandStreamStateThenStreamIsMovedToOtherContainer) {
    CommandContainer initializedContainer;
    initializedContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    CommandContainer emptyContainer;

    auto stream = initializedContainer.getCommandStream();
    ASSERT_NE(nullptr, stream);
    ASSERT_EQ(nullptr, emptyContainer.getCommandStream());

    initializedContainer.swapCommandStreamState(emptyContainer);

    EXPECT_EQ(nullptr, initializedContainer.getCommandStream());
    EXPECT_EQ(stream, emptyContainer.getCommandStream());
    EXPECT_EQ(&emptyContainer, stream->getCmdContainer());
    EXPECT_EQ(0u, initializedContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(1u, emptyContainer.getCmdBufferAllocations().size());

    emptyContainer.swapCommandStreamState(initializedContainer);

    EXPECT_EQ(stream, initializedContainer.getCommandStream());
    EXPECT_EQ(nullptr, emptyContainer.getCommandStream());
    EXPECT_EQ(&initializedContainer, stream->getCmdContainer());
    EXPECT_EQ(1u, initializedContainer.getCmdBufferAllocations().size());
    EXPECT_EQ(0u, emptyContainer.getCmdBufferAllocations().size());
}

TEST_F(CommandContainerTest, givenCmdContainerWhenAllocatingHeapsThenSetCorrectAllocationTypes) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    for (uint32_t i = 0; i < HeapType::numTypes; i++) {
        HeapType heapType = static_cast<HeapType>(i);
        auto heap = cmdContainer.getIndirectHeap(heapType);
        if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
            EXPECT_EQ(heap, nullptr);
        } else {
            if (HeapType::indirectObject == heapType) {
                EXPECT_EQ(AllocationType::internalHeap, heap->getGraphicsAllocation()->getAllocationType());
                EXPECT_NE(0u, heap->getHeapGpuStartOffset());
            } else {
                EXPECT_EQ(AllocationType::linearStream, heap->getGraphicsAllocation()->getAllocationType());
                EXPECT_EQ(0u, heap->getHeapGpuStartOffset());
            }
        }
    }
}

TEST_F(CommandContainerTest, givenCommandContainerWhenInitializeThenEverythingIsInitialized) {
    CommandContainer cmdContainer;
    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);

    EXPECT_EQ(pDevice, cmdContainer.getDevice());
    EXPECT_NE(cmdContainer.getHeapHelper(), nullptr);
    EXPECT_EQ(cmdContainer.getCmdBufferAllocations().size(), 1u);
    EXPECT_NE(cmdContainer.getCommandStream(), nullptr);
    EXPECT_EQ(0u, cmdContainer.currentLinearStreamStartOffsetRef());

    for (uint32_t i = 0; i < HeapType::numTypes; i++) {
        auto heapType = static_cast<HeapType>(i);
        auto indirectHeap = cmdContainer.getIndirectHeap(heapType);
        if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
            EXPECT_EQ(indirectHeap, nullptr);
        } else {
            auto heapAllocation = cmdContainer.getIndirectHeapAllocation(heapType);
            EXPECT_EQ(indirectHeap->getGraphicsAllocation(), heapAllocation);
        }
    }

    EXPECT_EQ(cmdContainer.getIddBlock(), nullptr);
    EXPECT_EQ(cmdContainer.getNumIddPerBlock(), defaultNumIddsPerBlock);

    auto &gfxCoreHelper = pDevice->getGfxCoreHelper();

    EXPECT_EQ(cmdContainer.getInstructionHeapBaseAddress(),
              pDevice->getMemoryManager()->getInternalHeapBaseAddress(0, !gfxCoreHelper.useSystemMemoryPlacementForISA(pDevice->getHardwareInfo())));
}

TEST_F(CommandContainerTest, givenCommandContainerWhenHeapNotRequiredThenHeapIsNotInitialized) {
    CommandContainer cmdContainer;
    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);

    EXPECT_EQ(pDevice, cmdContainer.getDevice());
    EXPECT_EQ(cmdContainer.getHeapHelper(), nullptr);
    EXPECT_EQ(cmdContainer.getCmdBufferAllocations().size(), 1u);
    EXPECT_NE(cmdContainer.getCommandStream(), nullptr);

    for (uint32_t i = 0; i < HeapType::numTypes; i++) {
        auto indirectHeap = cmdContainer.getIndirectHeap(static_cast<HeapType>(i));
        EXPECT_EQ(indirectHeap, nullptr);
    }

    EXPECT_EQ(cmdContainer.getIddBlock(), nullptr);
    EXPECT_EQ(cmdContainer.getNumIddPerBlock(), defaultNumIddsPerBlock);

    EXPECT_EQ(cmdContainer.getInstructionHeapBaseAddress(), 0u);
}

TEST_F(CommandContainerTest, givenEnabledLocalMemoryAndIsaInSystemMemoryWhenCmdContainerIsInitializedThenInstructionBaseAddressIsSetToInternalHeap) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.ForceSystemMemoryPlacement.set(1 << (static_cast<uint32_t>(AllocationType::kernelIsa) - 1));

    auto executionEnvironment = new NEO::ExecutionEnvironment();
    const size_t numDevices = 1;
    executionEnvironment->prepareRootDeviceEnvironments(numDevices);
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    auto hwInfo = executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo();
    hwInfo->featureTable.flags.ftrLocalMemory = true;

    auto device = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));

    auto instructionHeapBaseAddress = device->getMemoryManager()->getInternalHeapBaseAddress(0, false);

    CommandContainer cmdContainer;
    auto status = cmdContainer.initialize(device.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);

    EXPECT_EQ(instructionHeapBaseAddress, cmdContainer.getInstructionHeapBaseAddress());
}

TEST_F(CommandContainerTest, givenForceDefaultHeapSizeWhenCmdContainerIsInitializedThenHeapIsCreatedWithProperSize) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceDefaultHeapSize.set(32); // in KB

    auto executionEnvironment = new NEO::ExecutionEnvironment();
    const size_t numDevices = 1;
    executionEnvironment->prepareRootDeviceEnvironments(numDevices);
    executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    auto device = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));

    CommandContainer cmdContainer;
    auto status = cmdContainer.initialize(device.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);

    auto indirectHeap = cmdContainer.getIndirectHeap(IndirectHeap::Type::indirectObject);
    EXPECT_EQ(indirectHeap->getAvailableSpace(), 32 * MemoryConstants::kiloByte);
}

TEST_F(CommandContainerTest, givenCommandContainerDuringInitWhenAllocateGfxMemoryFailsThenErrorIsReturned) {
    auto mockMemoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    mockMemoryManager->failInAllocateWithSizeAndAlignment = true;

    CommandContainer cmdContainer;
    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::outOfDeviceMemory, status);

    mockMemoryManager->failInAllocateWithSizeAndAlignment = false;
}

TEST_F(CommandContainerTest, givenCreateSecondaryCmdBufferInHostMemWhenAllocateSecondaryCmdStreamFailsDuringInitializeThenErrorIsReturned) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.failHostMemoryCommandBufferAllocation = true;
    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, true);
    EXPECT_EQ(CommandContainer::ErrorCode::outOfDeviceMemory, status);
    EXPECT_EQ(1u, cmdContainer.allocateCommandBufferCalled[0]);
    EXPECT_EQ(1u, cmdContainer.allocateCommandBufferCalled[1]);
    EXPECT_EQ(1u, cmdContainer.cmdBufferAllocations.size());
}

TEST_F(CommandContainerTest, givenCmdContainerWithAllocsListWhenAllocateAndResetThenCmdBufferAllocIsReused) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);

    AllocationsList allocList;
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto &cmdBufferAllocs = cmdContainer->getCmdBufferAllocations();
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    EXPECT_EQ(memoryManager->handleFenceCompletionCalled, 0u);
    EXPECT_EQ(cmdBufferAllocs.size(), 1u);
    EXPECT_TRUE(allocList.peekIsEmpty());

    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);

    auto cmdBuffer0 = cmdBufferAllocs[0];
    auto cmdBuffer1 = cmdBufferAllocs[1];

    cmdContainer->reset();
    EXPECT_EQ(memoryManager->handleFenceCompletionCalled, 0u);
    EXPECT_EQ(cmdBufferAllocs.size(), 1u);
    EXPECT_EQ(cmdBufferAllocs[0], cmdBuffer0);
    EXPECT_FALSE(allocList.peekIsEmpty());

    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);
    EXPECT_EQ(cmdBufferAllocs[0], cmdBuffer0);
    EXPECT_EQ(cmdBufferAllocs[1], cmdBuffer1);
    EXPECT_TRUE(allocList.peekIsEmpty());

    cmdContainer.reset();
    EXPECT_EQ(memoryManager->handleFenceCompletionCalled, 0u);
    EXPECT_FALSE(allocList.peekIsEmpty());
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenReusableAllocationsAndRemoveUserFenceInCmdlistResetAndDestroyFlagWhenAllocateAndResetThenHandleFenceCompletionIsCalled) {
    DebugManagerStateRestore restore;
    debugManager.flags.RemoveUserFenceInCmdlistResetAndDestroy.set(0);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);

    AllocationsList allocList;
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto &cmdBufferAllocs = cmdContainer->getCmdBufferAllocations();
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    EXPECT_EQ(0u, memoryManager->handleFenceCompletionCalled);
    EXPECT_EQ(cmdBufferAllocs.size(), 1u);
    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);
    cmdContainer->reset();
    EXPECT_EQ(1u, memoryManager->handleFenceCompletionCalled);
    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);
    cmdContainer->reset();
    EXPECT_EQ(2u, memoryManager->handleFenceCompletionCalled);
    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);
    cmdContainer.reset();
    EXPECT_EQ(4u, memoryManager->handleFenceCompletionCalled);
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenReusableAllocationsAndRemoveUserFenceInCmdlistResetAndDestroyFlagSetWhenAllocateAndResetThenHandleFenceCompletionIsNotCalled) {
    DebugManagerStateRestore restore;
    debugManager.flags.RemoveUserFenceInCmdlistResetAndDestroy.set(1);

    AllocationsList allocList;
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto &cmdBufferAllocs = cmdContainer->getCmdBufferAllocations();
    auto memoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    EXPECT_EQ(0u, memoryManager->handleFenceCompletionCalled);
    EXPECT_EQ(cmdBufferAllocs.size(), 1u);
    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);
    cmdContainer->reset();
    EXPECT_EQ(0u, memoryManager->handleFenceCompletionCalled);
    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);
    cmdContainer->reset();
    EXPECT_EQ(0u, memoryManager->handleFenceCompletionCalled);
    cmdContainer->allocateNextCommandBuffer();
    EXPECT_EQ(cmdBufferAllocs.size(), 2u);
    cmdContainer.reset();
    EXPECT_EQ(0u, memoryManager->handleFenceCompletionCalled);
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCommandContainerDuringInitWhenAllocateHeapMemoryFailsThenErrorIsReturned) {
    CommandContainer cmdContainer;
    auto tempMemoryManager = pDevice->executionEnvironment->memoryManager.release();
    pDevice->executionEnvironment->memoryManager.reset(new FailMemoryManager(1, *pDevice->executionEnvironment));
    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::outOfDeviceMemory, status);
    delete tempMemoryManager;
}

TEST_F(CommandContainerTest, givenCommandContainerWhenSettingIndirectHeapAllocationThenAllocationIsSet) {
    CommandContainer cmdContainer;
    MockGraphicsAllocation mockAllocation;
    auto heapType = HeapType::dynamicState;
    cmdContainer.setIndirectHeapAllocation(heapType, &mockAllocation);
    EXPECT_EQ(cmdContainer.getIndirectHeapAllocation(heapType), &mockAllocation);
}

TEST_F(CommandContainerTest, givenHeapAllocationsWhenDestroyCommandContainerThenHeapAllocationsAreReused) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto heapAllocationsAddress = cmdContainer->getIndirectHeapAllocation(HeapType::surfaceState)->getUnderlyingBuffer();
    cmdContainer.reset(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    bool status = true;
    for (uint32_t i = 0; i < HeapType::numTypes && !status; i++) {
        auto heapType = static_cast<HeapType>(i);
        if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
            status = status && cmdContainer->getIndirectHeapAllocation(heapType) == nullptr;
        } else {
            status = status && cmdContainer->getIndirectHeapAllocation(heapType)->getUnderlyingBuffer() == heapAllocationsAddress;
        }
    }
    EXPECT_TRUE(status);
}

TEST_F(CommandContainerTest, givenCommandContainerWhenResetThenStateIsReset) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    LinearStream stream;
    uint32_t usedSize = 1;
    cmdContainer.getCommandStream()->getSpace(usedSize);
    EXPECT_EQ(usedSize, cmdContainer.getCommandStream()->getUsed());
    cmdContainer.reset();
    EXPECT_NE(usedSize, cmdContainer.getCommandStream()->getUsed());
    EXPECT_EQ(0u, cmdContainer.getCommandStream()->getUsed());
    EXPECT_EQ(cmdContainer.getIddBlock(), nullptr);
    EXPECT_EQ(cmdContainer.getNumIddPerBlock(), defaultNumIddsPerBlock);
}

TEST_F(CommandContainerTest, givenCommandContainerWhenWantToAddNullPtrToResidencyContainerThenNothingIsAdded) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto size = cmdContainer.getResidencyContainer().size();
    cmdContainer.addToResidencyContainer(nullptr);
    EXPECT_EQ(cmdContainer.getResidencyContainer().size(), size);
}

TEST_F(CommandContainerTest, givenAllocationWithUserManagedResidencyWhenAddingToResidencyContainerThenItIsNotAdded) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto &residencyContainer = cmdContainer.getResidencyContainer();
    auto size = residencyContainer.size();

    MockGraphicsAllocation userManagedAllocation;
    userManagedAllocation.setUserManagedResidency(true);
    cmdContainer.addToResidencyContainer(&userManagedAllocation);
    EXPECT_EQ(size, residencyContainer.size());

    MockGraphicsAllocation driverManagedAllocation;
    cmdContainer.addToResidencyContainer(&driverManagedAllocation);
    ASSERT_EQ(size + 1, residencyContainer.size());
    EXPECT_EQ(&driverManagedAllocation, residencyContainer.back());
}

TEST_F(CommandContainerTest, givenCommandContainerWhenInitializeThenCmdBuffersAreAddedToResidencyContainer) {
    CommandContainer cmdContainer;
    EXPECT_EQ(cmdContainer.getResidencyContainer().size(), 0u);
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, true);
    EXPECT_EQ(cmdContainer.getResidencyContainer().size(), 2u);
    EXPECT_EQ(cmdContainer.getResidencyContainer().size(), cmdContainer.getCmdBufferAllocations().size());
}

TEST_F(CommandContainerTest, givenCommandContainerWhenAllocationAddedTwiceThenSecondAddIsSkipped) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    MockGraphicsAllocation mockAllocation;

    auto sizeBefore = cmdContainer.getResidencyContainer().size();

    cmdContainer.addToResidencyContainer(&mockAllocation);
    auto sizeAfterFirstAdd = cmdContainer.getResidencyContainer().size();

    EXPECT_EQ(sizeBefore + 1, sizeAfterFirstAdd);

    cmdContainer.addToResidencyContainer(&mockAllocation);
    auto sizeAfterSecondAdd = cmdContainer.getResidencyContainer().size();

    EXPECT_EQ(sizeAfterFirstAdd, sizeAfterSecondAdd);
    EXPECT_EQ(cmdContainer.getResidencyContainerStamp(), mockAllocation.getResidencyContainerStamp());
}

TEST_F(CommandContainerTest, givenTwoCommandContainersWhenCreatedThenAssignedStampsAreDistinct) {
    CommandContainer cmdContainer1;
    CommandContainer cmdContainer2;
    EXPECT_NE(cmdContainer1.getResidencyContainerStamp(), cmdContainer2.getResidencyContainerStamp());
    EXPECT_NE(0u, cmdContainer1.getResidencyContainerStamp());
    EXPECT_NE(0u, cmdContainer2.getResidencyContainerStamp());
}

TEST_F(CommandContainerTest, givenAllocationAddedToTwoCommandContainersWhenAddedBackToFirstThenDuplicateRemovedBySortAndUnique) {
    CommandContainer cmdContainer1;
    cmdContainer1.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    CommandContainer cmdContainer2;
    cmdContainer2.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    MockGraphicsAllocation mockAllocation;

    cmdContainer1.addToResidencyContainer(&mockAllocation);
    const auto sizeAfterFirstAddInContainer1 = cmdContainer1.getResidencyContainer().size();

    cmdContainer2.addToResidencyContainer(&mockAllocation);

    cmdContainer1.addToResidencyContainer(&mockAllocation);
    EXPECT_EQ(sizeAfterFirstAddInContainer1 + 1, cmdContainer1.getResidencyContainer().size());

    cmdContainer1.removeDuplicatesFromResidencyContainer();
    EXPECT_EQ(sizeAfterFirstAddInContainer1, cmdContainer1.getResidencyContainer().size());
}

TEST_F(CommandContainerTest, givenAllocationAddedToContainerWhenContainerStampClearedThenAllocationCanBeReAdded) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    MockGraphicsAllocation mockAllocation;

    cmdContainer.addToResidencyContainer(&mockAllocation);
    const auto previousStamp = cmdContainer.getResidencyContainerStamp();

    cmdContainer.clearResidencyContainer();
    EXPECT_EQ(0u, cmdContainer.getResidencyContainer().size());
    EXPECT_NE(previousStamp, cmdContainer.getResidencyContainerStamp());

    cmdContainer.addToResidencyContainer(&mockAllocation);
    EXPECT_EQ(1u, cmdContainer.getResidencyContainer().size());
    EXPECT_EQ(cmdContainer.getResidencyContainerStamp(), mockAllocation.getResidencyContainerStamp());
}

TEST_F(CommandContainerTest, givenAllocationsAddedToContainerWhenResetCalledThenContainerStampIsRefreshed) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    const auto stampBeforeReset = cmdContainer.getResidencyContainerStamp();

    cmdContainer.reset();
    EXPECT_NE(stampBeforeReset, cmdContainer.getResidencyContainerStamp());
}

HWTEST_F(CommandContainerTest, givenCmdContainerWhenInitializeCalledThenSSHHeapHasBindlessOffsetReserved) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->setReservedSshSize(4 * MemoryConstants::pageSize);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setDirtyStateForAllHeaps(false);

    auto heap = cmdContainer->getIndirectHeap(HeapType::surfaceState);

    ASSERT_NE(nullptr, heap);
    EXPECT_EQ(4 * MemoryConstants::pageSize, heap->getUsed());
}

HWTEST_F(CommandContainerTest, givenNotEnoughSpaceInSSHWhenGettingHeapWithRequiredSizeAndAlignmentThenSSHHeapHasBindlessOffsetReserved) {
    using RENDER_SURFACE_STATE = typename FamilyType::RENDER_SURFACE_STATE;
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->setReservedSshSize(4 * MemoryConstants::pageSize);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setDirtyStateForAllHeaps(false);

    auto heap = cmdContainer->getIndirectHeap(HeapType::surfaceState);
    ASSERT_NE(nullptr, heap);
    heap->getSpace(heap->getAvailableSpace());

    cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, sizeof(RENDER_SURFACE_STATE), 0);

    EXPECT_EQ(4 * MemoryConstants::pageSize, heap->getUsed());
    EXPECT_EQ(cmdContainer->getSshAllocations().size(), 1u);
}

TEST_F(CommandContainerTest, givenAvailableSpaceWhenGetHeapWithRequiredSizeAndAlignmentCalledThenExistingAllocationIsReturned) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setDirtyStateForAllHeaps(false);
    HeapType heapTypes[] = {HeapType::surfaceState,
                            HeapType::dynamicState};

    for (auto heapType : heapTypes) {
        auto heapAllocation = cmdContainer->getIndirectHeapAllocation(heapType);
        auto heap = cmdContainer->getIndirectHeap(heapType);

        if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
            EXPECT_EQ(heap, nullptr);
        } else {
            const size_t sizeRequested = 32;
            const size_t alignment = 32;

            EXPECT_GE(heap->getAvailableSpace(), sizeRequested + alignment);
            auto sizeBefore = heap->getUsed();

            auto heapRequested = cmdContainer->getHeapWithRequiredSizeAndAlignment(heapType, sizeRequested, alignment);
            auto newAllocation = heapRequested->getGraphicsAllocation();

            EXPECT_EQ(heap, heapRequested);
            EXPECT_EQ(heapAllocation, newAllocation);

            EXPECT_TRUE((reinterpret_cast<size_t>(heapRequested->getSpace(0)) & (alignment - 1)) == 0);
            EXPECT_FALSE(cmdContainer->isHeapDirty(heapType));

            auto sizeAfter = heapRequested->getUsed();
            EXPECT_EQ(sizeBefore, sizeAfter);
        }
    }
}

TEST_F(CommandContainerTest, givenUnalignedAvailableSpaceWhenGetHeapWithRequiredSizeAndAlignmentCalledThenHeapReturnedIsCorrectlyAligned) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setDirtyStateForAllHeaps(false);
    auto heapAllocation = cmdContainer->getIndirectHeapAllocation(HeapType::surfaceState);
    auto heap = cmdContainer->getIndirectHeap(HeapType::surfaceState);

    const size_t sizeRequested = 32;
    const size_t alignment = 32;

    heap->getSpace(sizeRequested / 2);

    EXPECT_GE(heap->getAvailableSpace(), sizeRequested + alignment);

    auto heapRequested = cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, sizeRequested, alignment);
    auto newAllocation = heapRequested->getGraphicsAllocation();

    EXPECT_EQ(heap, heapRequested);
    EXPECT_EQ(heapAllocation, newAllocation);

    EXPECT_TRUE((reinterpret_cast<size_t>(heapRequested->getSpace(0)) & (alignment - 1)) == 0);
    EXPECT_FALSE(cmdContainer->isHeapDirty(HeapType::surfaceState));
}

TEST_F(CommandContainerTest, givenNoAlignmentAndAvailableSpaceWhenGetHeapWithRequiredSizeAndAlignmentCalledThenHeapReturnedIsNotAligned) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setDirtyStateForAllHeaps(false);
    auto heapAllocation = cmdContainer->getIndirectHeapAllocation(HeapType::surfaceState);
    auto heap = cmdContainer->getIndirectHeap(HeapType::surfaceState);

    const size_t sizeRequested = 32;
    const size_t alignment = 0;

    heap->getSpace(sizeRequested / 2);

    EXPECT_GE(heap->getAvailableSpace(), sizeRequested + alignment);

    auto heapRequested = cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, sizeRequested, alignment);
    auto newAllocation = heapRequested->getGraphicsAllocation();

    EXPECT_EQ(heap, heapRequested);
    EXPECT_EQ(heapAllocation, newAllocation);

    EXPECT_TRUE((reinterpret_cast<size_t>(heapRequested->getSpace(0)) & (sizeRequested / 2)) == sizeRequested / 2);
    EXPECT_FALSE(cmdContainer->isHeapDirty(HeapType::surfaceState));
}

TEST_F(CommandContainerTest, givenNotEnoughSpaceWhenGetHeapWithRequiredSizeAndAlignmentCalledThenNewAllocationIsReturned) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setDirtyStateForAllHeaps(false);
    HeapType heapTypes[] = {HeapType::surfaceState,
                            HeapType::dynamicState};

    for (auto heapType : heapTypes) {
        auto heapAllocation = cmdContainer->getIndirectHeapAllocation(heapType);
        auto heap = cmdContainer->getIndirectHeap(heapType);

        if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
            EXPECT_EQ(heap, nullptr);
        } else {
            const size_t sizeRequested = 32;
            const size_t alignment = 32;
            size_t availableSize = heap->getAvailableSpace();

            heap->getSpace(availableSize - sizeRequested / 2);

            EXPECT_LT(heap->getAvailableSpace(), sizeRequested + alignment);

            auto heapRequested = cmdContainer->getHeapWithRequiredSizeAndAlignment(heapType, sizeRequested, alignment);
            auto newAllocation = heapRequested->getGraphicsAllocation();

            EXPECT_EQ(heap, heapRequested);
            EXPECT_NE(heapAllocation, newAllocation);

            EXPECT_TRUE((reinterpret_cast<size_t>(heapRequested->getSpace(0)) & (alignment - 1)) == 0);
            EXPECT_TRUE(cmdContainer->isHeapDirty(heapType));
        }
    }
}

TEST_F(CommandContainerTest, givenNotEnoughSpaceWhenCreatedAllocationHaveDifferentBaseThenHeapIsDirty) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);

    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setDirtyStateForAllHeaps(false);
    HeapType type = HeapType::indirectObject;

    auto heapAllocation = cmdContainer->getIndirectHeapAllocation(type);
    auto heap = cmdContainer->getIndirectHeap(type);

    const size_t sizeRequested = 32;
    const size_t alignment = 32;
    size_t availableSize = heap->getAvailableSpace();

    heap->getSpace(availableSize - sizeRequested / 2);

    EXPECT_LT(heap->getAvailableSpace(), sizeRequested + alignment);

    auto heapRequested = cmdContainer->getHeapWithRequiredSizeAndAlignment(type, sizeRequested, alignment);
    auto newAllocation = heapRequested->getGraphicsAllocation();

    EXPECT_EQ(heap, heapRequested);
    EXPECT_NE(heapAllocation, newAllocation);

    EXPECT_TRUE((reinterpret_cast<size_t>(heapRequested->getSpace(0)) & (alignment - 1)) == 0);
    EXPECT_FALSE(cmdContainer->isHeapDirty(type));
}

TEST_F(CommandContainerTest, whenAllocateNextCmdBufferIsCalledThenNewAllocationIsCreatedAndCommandStreamReplaced) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto stream = cmdContainer->getCommandStream();
    ASSERT_NE(nullptr, stream);

    auto initialBuffer = stream->getSpace(0);
    EXPECT_NE(nullptr, initialBuffer);

    cmdContainer->allocateNextCommandBuffer();

    auto nextBuffer = stream->getSpace(0);
    auto sizeUsed = stream->getUsed();
    auto availableSize = stream->getMaxAvailableSpace();

    EXPECT_NE(nullptr, nextBuffer);
    EXPECT_EQ(0u, sizeUsed);
    EXPECT_NE(initialBuffer, nextBuffer);
    size_t alignedSize = alignUp<size_t>(CommandContainer::totalCmdBufferSize, MemoryConstants::pageSize64k);
    const size_t cmdBufSize = alignedSize - CommandContainer::cmdBufferReservedSize;
    EXPECT_EQ(cmdBufSize, availableSize);

    ASSERT_EQ(2u, cmdContainer->getCmdBufferAllocations().size());
    EXPECT_EQ(cmdContainer->getCmdBufferAllocations()[1], cmdContainer->getCommandStream()->getGraphicsAllocation());

    auto secondAllocation = cmdContainer->getCmdBufferAllocations()[1];
    EXPECT_EQ(secondAllocation, cmdContainer->getResidencyContainer().back());
}

TEST_F(CommandContainerTest, whenResettingCommandContainerThenStoredCmdBuffersAreFreedAndStreamIsReplacedWithInitialBuffer) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    cmdContainer->allocateNextCommandBuffer();
    cmdContainer->allocateNextCommandBuffer();

    EXPECT_EQ(3u, cmdContainer->getCmdBufferAllocations().size());

    cmdContainer->reset();

    ASSERT_EQ(1u, cmdContainer->getCmdBufferAllocations().size());

    auto stream = cmdContainer->getCommandStream();
    ASSERT_NE(nullptr, stream);

    auto buffer = stream->getSpace(0);
    const size_t cmdBufSize = alignUp<size_t>(CommandContainer::totalCmdBufferSize, MemoryConstants::pageSize64k) - CommandContainer::cmdBufferReservedSize;

    EXPECT_EQ(cmdContainer->getCmdBufferAllocations()[0]->getUnderlyingBuffer(), buffer);
    EXPECT_EQ(cmdBufSize, stream->getMaxAvailableSpace());
}

TEST_F(CommandContainerTest, givenCmdContainerWhenKernelDispatchStatsNotObtainedThenPeekReturnsNullptr) {
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    EXPECT_EQ(nullptr, cmdContainer->peekKernelDispatchStats());

    cmdContainer->obtainKernelDispatchStats();

    EXPECT_NE(nullptr, cmdContainer->peekKernelDispatchStats());
}

TEST_F(CommandContainerTest, givenTrackedKernelDispatchStatsWhenCmdContainerIsResetThenStatsAreCleared) {
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    KernelDispatchStats stats{};
    stats.kernelName = "myKernel";
    cmdContainer->obtainKernelDispatchStats().trackDispatch(stats);
    ASSERT_FALSE(cmdContainer->peekKernelDispatchStats()->isEmpty());

    cmdContainer->reset();

    EXPECT_TRUE(cmdContainer->peekKernelDispatchStats()->isEmpty());
}

TEST_F(CommandContainerTest, givenKernelDescriptorWhenTrackingKernelDispatchStatsThenDispatchParametersAreReported) {
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    KernelDescriptor kernelDescriptor{};
    kernelDescriptor.kernelMetadata.kernelName = "myKernel";
    kernelDescriptor.kernelAttributes.simdSize = 16;
    kernelDescriptor.kernelAttributes.numGrfRequired = 256;
    kernelDescriptor.kernelAttributes.slmInlineSize = 512;
    kernelDescriptor.kernelAttributes.barrierCount = 2;
    kernelDescriptor.kernelAttributes.perThreadScratchSize[0] = 64;
    kernelDescriptor.kernelAttributes.perThreadScratchSize[1] = 128;
    kernelDescriptor.kernelAttributes.flags.usesSystolicPipelineSelectMode = true;

    const uint32_t groupSize[3] = {4, 2, 1};
    cmdContainer->trackKernelDispatchStats(kernelDescriptor, groupSize, 8, 4, 2, 1024, 3, 64, true);

    KernelDispatchStats expectedStats{};
    expectedStats.kernelName = "myKernel";
    expectedStats.globalWorkSize[0] = 32;
    expectedStats.globalWorkSize[1] = 8;
    expectedStats.globalWorkSize[2] = 2;
    expectedStats.localWorkSize[0] = 4;
    expectedStats.localWorkSize[1] = 2;
    expectedStats.localWorkSize[2] = 1;
    expectedStats.simdSize = 16;
    expectedStats.numGrfRequired = 256;
    expectedStats.slmInlineSize = 512;
    expectedStats.slmTotalSizePerThreadGroup = 1024;
    expectedStats.barrierCount = 2;
    expectedStats.perThreadScratchSize[0] = 64;
    expectedStats.perThreadScratchSize[1] = 128;
    expectedStats.threadsPerThreadGroup = 3;
    expectedStats.threadGroupCount = 64;
    expectedStats.usesSystolicMode = true;
    expectedStats.isIndirect = true;

    KernelDispatchStatsTracker expectedTracker;
    expectedTracker.trackDispatch(expectedStats);

    ASSERT_NE(nullptr, cmdContainer->peekKernelDispatchStats());
    EXPECT_EQ(expectedTracker.createReport(), cmdContainer->peekKernelDispatchStats()->createReport());
}

class CommandContainerHeaps : public DeviceFixture,
                              public ::testing::TestWithParam<IndirectHeap::Type> {
  public:
    void SetUp() override {
        DeviceFixture::setUp();
    }

    void TearDown() override {
        DeviceFixture::tearDown();
    }
};

INSTANTIATE_TEST_SUITE_P(
    Device,
    CommandContainerHeaps,
    testing::Values(
        IndirectHeap::Type::dynamicState,
        IndirectHeap::Type::indirectObject,
        IndirectHeap::Type::surfaceState));

TEST_P(CommandContainerHeaps, givenCommandContainerWhenGetAllowHeapGrowCalledThenHeapIsReturned) {
    HeapType heapType = GetParam();

    CommandContainer cmdContainer;

    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
        EXPECT_EQ(cmdContainer.getIndirectHeap(heapType), nullptr);
    } else {
        auto usedSpaceBefore = cmdContainer.getIndirectHeap(heapType)->getUsed();
        size_t size = 5000;
        void *ptr = cmdContainer.getHeapSpaceAllowGrow(heapType, size);
        ASSERT_NE(nullptr, ptr);

        auto usedSpaceAfter = cmdContainer.getIndirectHeap(heapType)->getUsed();
        ASSERT_EQ(usedSpaceBefore + size, usedSpaceAfter);
    }
}

TEST_P(CommandContainerHeaps, givenCommandContainerWhenGetingMoreThanAvailableSizeThenBiggerHeapIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);

    HeapType heapType = GetParam();

    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer.setDirtyStateForAllHeaps(false);
    auto heap = cmdContainer.getIndirectHeap(heapType);
    if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
        EXPECT_EQ(heap, nullptr);
    } else {
        auto usedSpaceBefore = heap->getUsed();
        auto availableSizeBefore = heap->getAvailableSpace();

        void *ptr = cmdContainer.getHeapSpaceAllowGrow(heapType, availableSizeBefore + 1);
        ASSERT_NE(nullptr, ptr);

        auto usedSpaceAfter = heap->getUsed();
        auto availableSizeAfter = heap->getAvailableSpace();
        EXPECT_GT(usedSpaceAfter + availableSizeAfter, usedSpaceBefore + availableSizeBefore);
        EXPECT_EQ(!cmdContainer.isHeapDirty(heapType), heapType == IndirectHeap::Type::indirectObject);
    }
}

TEST_P(CommandContainerHeaps, givenCommandContainerForDifferentRootDevicesThenHeapsAreCreatedWithCorrectRootDeviceIndex) {
    HeapType heapType = GetParam();

    auto executionEnvironment = new NEO::ExecutionEnvironment();
    const size_t numDevices = 2;

    executionEnvironment->prepareRootDeviceEnvironments(numDevices);
    for (auto i = 0u; i < numDevices; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment->calculateMaxOsContextCount();
    auto device0 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));
    auto device1 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 1u));

    CommandContainer cmdContainer0;
    cmdContainer0.initialize(device0.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    CommandContainer cmdContainer1;
    cmdContainer1.initialize(device1.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    if (!pDevice->getHardwareInfo().capabilityTable.supportsImages && HeapType::dynamicState == heapType) {
        EXPECT_EQ(cmdContainer0.getIndirectHeap(heapType), nullptr);
        EXPECT_EQ(cmdContainer1.getIndirectHeap(heapType), nullptr);
    } else {
        uint32_t heapRootDeviceIndex0 = cmdContainer0.getIndirectHeap(heapType)->getGraphicsAllocation()->getRootDeviceIndex();
        EXPECT_EQ(device0->getRootDeviceIndex(), heapRootDeviceIndex0);

        uint32_t heapRootDeviceIndex1 = cmdContainer1.getIndirectHeap(heapType)->getGraphicsAllocation()->getRootDeviceIndex();
        EXPECT_EQ(device1->getRootDeviceIndex(), heapRootDeviceIndex1);
    }
}

TEST_F(CommandContainerHeaps, givenCommandContainerForDifferentRootDevicesThenCmdBufferAllocationIsCreatedWithCorrectRootDeviceIndex) {
    auto executionEnvironment = new NEO::ExecutionEnvironment();
    const size_t numDevices = 2;

    executionEnvironment->prepareRootDeviceEnvironments(numDevices);
    for (auto i = 0u; i < numDevices; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment->calculateMaxOsContextCount();
    auto device0 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));
    auto device1 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 1u));

    CommandContainer cmdContainer0;
    cmdContainer0.initialize(device0.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(1u, cmdContainer0.getCmdBufferAllocations().size());
    uint32_t cmdBufferAllocationIndex0 = cmdContainer0.getCmdBufferAllocations().front()->getRootDeviceIndex();
    EXPECT_EQ(device0->getRootDeviceIndex(), cmdBufferAllocationIndex0);

    CommandContainer cmdContainer1;
    cmdContainer1.initialize(device1.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(1u, cmdContainer1.getCmdBufferAllocations().size());
    uint32_t cmdBufferAllocationIndex1 = cmdContainer1.getCmdBufferAllocations().front()->getRootDeviceIndex();
    EXPECT_EQ(device1->getRootDeviceIndex(), cmdBufferAllocationIndex1);
}

TEST_F(CommandContainerHeaps, givenCommandContainerForDifferentRootDevicesThenInternalHeapIsCreatedWithCorrectRootDeviceIndex) {
    auto executionEnvironment = new NEO::ExecutionEnvironment();
    const size_t numDevices = 2;
    executionEnvironment->prepareRootDeviceEnvironments(numDevices);
    for (auto i = 0u; i < numDevices; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    executionEnvironment->calculateMaxOsContextCount();
    auto device0 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));
    auto device1 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 1u));

    auto &gfxCoreHelper0 = device0->getGfxCoreHelper();
    auto &gfxCoreHelper1 = device1->getGfxCoreHelper();

    CommandContainer cmdContainer0;
    cmdContainer0.initialize(device0.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    bool useLocalMemory0 = !gfxCoreHelper0.useSystemMemoryPlacementForISA(device0->getHardwareInfo());
    uint64_t baseAddressHeapDevice0 = device0->getMemoryManager()->getInternalHeapBaseAddress(device0->getRootDeviceIndex(), useLocalMemory0);
    EXPECT_EQ(cmdContainer0.getInstructionHeapBaseAddress(), baseAddressHeapDevice0);

    CommandContainer cmdContainer1;
    cmdContainer1.initialize(device1.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    bool useLocalMemory1 = !gfxCoreHelper1.useSystemMemoryPlacementForISA(device0->getHardwareInfo());
    uint64_t baseAddressHeapDevice1 = device1->getMemoryManager()->getInternalHeapBaseAddress(device1->getRootDeviceIndex(), useLocalMemory1);
    EXPECT_EQ(cmdContainer1.getInstructionHeapBaseAddress(), baseAddressHeapDevice1);
}

TEST_F(CommandContainerTest, givenCommandContainerWhenDestructionThenNonHeapAllocationAreNotDestroyed) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer());
    MockGraphicsAllocation alloc;
    size_t size = 0x1000;
    alloc.setSize(size);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->getDeallocationContainer().push_back(&alloc);
    cmdContainer.reset();
    EXPECT_EQ(alloc.getUnderlyingBufferSize(), size);
}

TEST_F(CommandContainerTest, givenContainerAllocatesNextCommandBufferWhenResettingContainerThenExpectFirstCommandBufferAllocationIsReused) {
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto stream = cmdContainer->getCommandStream();
    ASSERT_NE(nullptr, stream);
    auto firstCmdBufferAllocation = stream->getGraphicsAllocation();
    ASSERT_NE(nullptr, firstCmdBufferAllocation);
    auto firstCmdBufferCpuPointer = stream->getSpace(0);
    EXPECT_EQ(firstCmdBufferCpuPointer, firstCmdBufferAllocation->getUnderlyingBuffer());

    cmdContainer->allocateNextCommandBuffer();
    auto secondCmdBufferAllocation = stream->getGraphicsAllocation();
    ASSERT_NE(nullptr, secondCmdBufferAllocation);
    EXPECT_NE(firstCmdBufferAllocation, secondCmdBufferAllocation);
    auto secondCmdBufferCpuPointer = stream->getSpace(0);
    EXPECT_EQ(secondCmdBufferCpuPointer, secondCmdBufferAllocation->getUnderlyingBuffer());
    EXPECT_NE(firstCmdBufferCpuPointer, secondCmdBufferCpuPointer);

    cmdContainer->reset();

    auto aferResetCmdBufferAllocation = stream->getGraphicsAllocation();
    ASSERT_NE(nullptr, aferResetCmdBufferAllocation);
    auto afterResetCmdBufferCpuPointer = stream->getSpace(0);
    EXPECT_EQ(afterResetCmdBufferCpuPointer, aferResetCmdBufferAllocation->getUnderlyingBuffer());

    EXPECT_EQ(firstCmdBufferAllocation, aferResetCmdBufferAllocation);
    EXPECT_EQ(firstCmdBufferCpuPointer, afterResetCmdBufferCpuPointer);

    bool firstAllocationFound = false;
    auto &residencyContainer = cmdContainer->getResidencyContainer();
    for (auto *allocation : residencyContainer) {
        if (allocation == firstCmdBufferAllocation) {
            firstAllocationFound = true;
            break;
        }
    }
    EXPECT_TRUE(firstAllocationFound);
}

class MyLinearStreamMock : public LinearStream {
  public:
    using LinearStream::cmdContainer;
};

TEST_F(CommandContainerTest, givenCmdContainerWhenContainerIsInitializedThenStreamContainsContainerPtr) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    EXPECT_EQ(reinterpret_cast<MyLinearStreamMock *>(cmdContainer.getCommandStream())->cmdContainer, &cmdContainer);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenContainerIsInitializedThenStreamSizeEqualAlignedTotalCmdBuffSizeDecreasedOfReservedSize) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    size_t alignedSize = alignUp<size_t>(CommandContainer::totalCmdBufferSize, MemoryConstants::pageSize64k);
    EXPECT_EQ(cmdContainer.getCommandStream()->getMaxAvailableSpace(), alignedSize - CommandContainer::cmdBufferReservedSize);
}

TEST_F(CommandContainerTest, GivenCmdContainerAndDebugFlagWhenContainerIsInitializedThenStreamSizeEqualsAlignedTotalCmdBuffSizeDecreasedOfReservedSize) {
    DebugManagerStateRestore restorer;

    debugManager.flags.OverrideCmdListCmdBufferSizeInKb.set(0);
    MyMockCommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    size_t alignedSize = alignUp<size_t>(cmdContainer.getAlignedCmdBufferSize(), MemoryConstants::pageSize64k);
    EXPECT_EQ(cmdContainer.getCommandStream()->getMaxAvailableSpace(), alignedSize - MyMockCommandContainer::cmdBufferReservedSize);

    auto newSizeInKB = 512;
    debugManager.flags.OverrideCmdListCmdBufferSizeInKb.set(newSizeInKB);
    MyMockCommandContainer cmdContainer2;
    cmdContainer2.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    alignedSize = alignUp<size_t>(cmdContainer.getAlignedCmdBufferSize(), MemoryConstants::pageSize64k);
    EXPECT_EQ(cmdContainer2.getCommandStream()->getMaxAvailableSpace(), alignedSize - MyMockCommandContainer::cmdBufferReservedSize);
}

static size_t getExpectedCmdBufferSize(size_t numCommands) {
    return alignUp<size_t>(numCommands * CommandContainer::estimatedCmdBufferSizePerCommand + CommandContainer::cmdBufferReservedSize, MemoryConstants::pageSize64k);
}

TEST_F(CommandContainerTest, givenEstimatedNumberOfCommandsSetWhenContainerIsInitializedThenCommandBufferIsAllocatedWithEstimatedSize) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.setEstimatedNumberOfCommands(8);

    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto expectedAlignedSize = getExpectedCmdBufferSize(8);
    EXPECT_EQ(expectedAlignedSize, cmdContainer.getAlignedCmdBufferSize());
    EXPECT_EQ(expectedAlignedSize - MyMockCommandContainer::cmdBufferReservedSize, cmdContainer.getCommandStream()->getMaxAvailableSpace());
    EXPECT_LT(cmdContainer.getCommandStream()->getMaxAvailableSpace(), MyMockCommandContainer::defaultListCmdBufferSize);
}

TEST_F(CommandContainerTest, givenNoEstimatedNumberOfCommandsWhenGettingAlignedCmdBufferSizeThenLegacyDefaultSizeIsUsed) {
    MyMockCommandContainer cmdContainer;

    EXPECT_EQ(0u, cmdContainer.estimatedNumberOfCommands);
    EXPECT_EQ(alignUp<size_t>(CommandContainer::totalCmdBufferSize, MemoryConstants::pageSize64k), cmdContainer.getAlignedCmdBufferSize());
}

TEST_F(CommandContainerTest, givenEstimatedNumberOfCommandsWhenGettingAlignedCmdBufferSizeThenSizeIsEstimatedWithoutPowerOfTwoRounding) {
    MyMockCommandContainer cmdContainer;

    cmdContainer.setEstimatedNumberOfCommands(1500);
    EXPECT_EQ(getExpectedCmdBufferSize(1500), cmdContainer.getAlignedCmdBufferSize());

    cmdContainer.setEstimatedNumberOfCommands(4);
    EXPECT_LT(cmdContainer.getAlignedCmdBufferSize(), alignUp<size_t>(CommandContainer::totalCmdBufferSize, MemoryConstants::pageSize64k));
}

TEST_F(CommandContainerTest, givenEstimatedNumberOfCommandsAndAppendedCommandsWhenGettingAlignedCmdBufferSizeThenOnlyRemainingCommandsAreEstimated) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.setEstimatedNumberOfCommands(1500);
    cmdContainer.numAppendedCommands = 999;
    cmdContainer.incrementNumAppendedCommands();
    EXPECT_EQ(1000u, cmdContainer.getNumAppendedCommands());
    EXPECT_EQ(getExpectedCmdBufferSize(500), cmdContainer.getAlignedCmdBufferSize());

    cmdContainer.numAppendedCommands = 1600;
    EXPECT_EQ(getExpectedCmdBufferSize(1), cmdContainer.getAlignedCmdBufferSize());
}

TEST_F(CommandContainerTest, givenEstimatedNumberOfCommandsWhenChainingAfterAppendedCommandsThenNextCmdBufferIsSizedForRemainingCommandsAndResetRestoresFullEstimate) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.setEstimatedNumberOfCommands(1500);
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto fullSize = getExpectedCmdBufferSize(1500);
    auto firstCmdBuffer = cmdContainer.getCommandStream()->getGraphicsAllocation();
    EXPECT_EQ(fullSize - CommandContainer::cmdBufferReservedSize, cmdContainer.getCommandStream()->getMaxAvailableSpace());

    cmdContainer.numAppendedCommands = 1400;
    cmdContainer.closeAndAllocateNextCommandBuffer();

    EXPECT_EQ(getExpectedCmdBufferSize(100) - CommandContainer::cmdBufferReservedSize, cmdContainer.getCommandStream()->getMaxAvailableSpace());
    EXPECT_NE(firstCmdBuffer, cmdContainer.getCommandStream()->getGraphicsAllocation());

    auto firstCmdBufferBase = firstCmdBuffer->getUnderlyingBuffer();
    auto lastUsableByteOfFirstCmdBuffer = ptrOffset(firstCmdBufferBase, fullSize - CommandContainer::cmdBufferReservedSize - 1);
    EXPECT_EQ(firstCmdBufferBase, cmdContainer.findCpuBaseForCmdBufferAddress(lastUsableByteOfFirstCmdBuffer));

    cmdContainer.reset();
    EXPECT_EQ(0u, cmdContainer.getNumAppendedCommands());
    EXPECT_EQ(firstCmdBuffer, cmdContainer.getCommandStream()->getGraphicsAllocation());
    EXPECT_EQ(fullSize - CommandContainer::cmdBufferReservedSize, cmdContainer.getCommandStream()->getMaxAvailableSpace());
}

TEST_F(CommandContainerTest, givenEstimatedNumberOfCommandsAndOverrideFlagWhenGettingAlignedCmdBufferSizeThenOverrideTakesPrecedence) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverrideCmdListCmdBufferSizeInKb.set(512);

    auto expectedSize = alignUp<size_t>(512 * MemoryConstants::kiloByte + CommandContainer::cmdBufferReservedSize, MemoryConstants::pageSize64k);

    MyMockCommandContainer cmdContainerWithEstimate;
    cmdContainerWithEstimate.setEstimatedNumberOfCommands(1);
    EXPECT_EQ(expectedSize, cmdContainerWithEstimate.getAlignedCmdBufferSize());

    MyMockCommandContainer cmdContainerWithoutEstimate;
    EXPECT_EQ(expectedSize, cmdContainerWithoutEstimate.getAlignedCmdBufferSize());
}

TEST_F(CommandContainerTest, givenCmdContainerWhenAllocatingNextCmdBufferThenStreamSizeEqualAlignedTotalCmdBuffSizeDecreasedOfReservedSize) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer.allocateNextCommandBuffer();
    size_t alignedSize = alignUp<size_t>(CommandContainer::totalCmdBufferSize, MemoryConstants::pageSize64k);
    EXPECT_EQ(cmdContainer.getCommandStream()->getMaxAvailableSpace(), alignedSize - CommandContainer::cmdBufferReservedSize);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenCloseAndAllocateNextCommandBufferCalledThenBBEndPlacedAtEndOfLinearStream) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto &gfxCoreHelper = pDevice->getGfxCoreHelper();
    auto ptr = cmdContainer.getCommandStream()->getSpace(0u);
    cmdContainer.closeAndAllocateNextCommandBuffer();
    EXPECT_EQ(memcmp(ptr, gfxCoreHelper.getBatchBufferEndReference(), gfxCoreHelper.getBatchBufferEndSize()), 0);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenCloseAndAllocateNextCommandBufferCalledThenNewCmdBufferAllocationCreated) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(cmdContainer.getCmdBufferAllocations().size(), 1u);
    cmdContainer.closeAndAllocateNextCommandBuffer();
    EXPECT_EQ(cmdContainer.getCmdBufferAllocations().size(), 2u);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenSetCmdBufferThenCmdBufferSetCorrectly) {
    CommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    AllocationProperties properties{pDevice->getRootDeviceIndex(),
                                    true /* allocateMemory*/,
                                    2048,
                                    AllocationType::commandBuffer,
                                    (pDevice->getNumGenericSubDevices() > 1u) /* multiOsContextCapable */,
                                    false,
                                    pDevice->getDeviceBitfield()};

    auto alloc = pDevice->getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);
    cmdContainer.setCmdBuffer(alloc);
    EXPECT_EQ(cmdContainer.getCommandStream()->getGraphicsAllocation(), alloc);
    pDevice->getMemoryManager()->freeGraphicsMemory(alloc);
}

TEST_F(CommandContainerTest, givenRequiredUsableSizeAboveDefaultWhenAllocatingAndSettingCommandBufferThenCommandStreamFitsRequiredSize) {
    MyMockCommandContainer cmdContainer;
    ASSERT_EQ(CommandContainer::ErrorCode::success, cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false));

    const size_t requiredUsableSize = cmdContainer.getCommandStream()->getMaxAvailableSpace() + 1;
    auto alloc = cmdContainer.allocateCommandBuffer(false, requiredUsableSize);
    ASSERT_NE(nullptr, alloc);
    cmdContainer.getCmdBufferAllocations().push_back(alloc);
    cmdContainer.setCmdBuffer(alloc);

    EXPECT_GE(alloc->getUnderlyingBufferSize(), requiredUsableSize + CommandContainer::cmdBufferReservedSize);
    EXPECT_EQ(alloc->getUnderlyingBufferSize() - CommandContainer::cmdBufferReservedSize, cmdContainer.getCommandStream()->getMaxAvailableSpace());
}

TEST_F(CommandContainerTest, givenRequiredUsableSizeWithinDefaultWhenAllocatingCommandBufferThenDefaultSizeIsUsed) {
    MyMockCommandContainer cmdContainer;
    ASSERT_EQ(CommandContainer::ErrorCode::success, cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false));

    auto alloc = cmdContainer.allocateCommandBuffer(false, MemoryConstants::kiloByte);
    ASSERT_NE(nullptr, alloc);
    cmdContainer.getCmdBufferAllocations().push_back(alloc);

    EXPECT_EQ(cmdContainer.getAlignedCmdBufferSize(), alloc->getUnderlyingBufferSize());
}

TEST_F(CommandContainerTest, givenCmdContainerWhenReuseExistingCmdBufferWithoutAnyAllocationInListThenReturnNullptr) {
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    cmdContainer->setImmediateCmdListCsr(csr);
    cmdContainer->immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    EXPECT_EQ(cmdContainer->reuseExistingCmdBuffer(), nullptr);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenCmdContainerWhenReuseExistingCmdBufferWithAllocationInListAndCsrTaskCountLowerThanAllocationThenReturnNullptr) {
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    *csr.tagAddress = 0u;
    *csr.ucTagAddress = 0u;

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->setImmediateCmdListCsr(&csr);
    cmdContainer->immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    cmdContainer->getCmdBufferAllocations()[0]->updateTaskCount(10, 0);
    auto currectContainerSize = cmdContainer->getCmdBufferAllocations().size();
    cmdContainer->addCurrentCommandBufferToReusableAllocationList();
    EXPECT_EQ(cmdContainer->getCmdBufferAllocations().size(), currectContainerSize - 1);

    EXPECT_EQ(cmdContainer->reuseExistingCmdBuffer(), nullptr);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenCmdContainerWhenReuseExistingCmdBufferWithAllocationInListAndCsrTaskCountSameAsAllocationThenReturnAlloc) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    *csr.ucTagAddress = 10u;

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->setImmediateCmdListCsr(&csr);
    cmdContainer->immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    cmdContainer->getCmdBufferAllocations()[0]->updateTaskCount(10, 0);
    cmdContainer->addCurrentCommandBufferToReusableAllocationList();

    auto currectContainerSize = cmdContainer->getCmdBufferAllocations().size();
    EXPECT_NE(cmdContainer->reuseExistingCmdBuffer(), nullptr);
    EXPECT_EQ(cmdContainer->getCmdBufferAllocations().size(), currectContainerSize + 1);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

struct CommandBufferReuseFixture : DeviceFixture {
    struct Csr : MockCommandStreamReceiver {
        Csr(ExecutionEnvironment &executionEnvironment, uint32_t rootDeviceIndex, DeviceBitfield deviceBitfield)
            : MockCommandStreamReceiver(executionEnvironment, rootDeviceIndex, deviceBitfield) {
            this->tagAddress = normalTags.data();
            this->ucTagAddress = ucTags.data();
            this->immWritePostSyncWriteOffset = sizeof(TagAddressType);
        }

        SubmissionStatus flushTagUpdate() override {
            flushTagUpdateCalls++;
            this->latestFlushedTaskCount = ++this->taskCount;
            return SubmissionStatus::success;
        }

        using CommandStreamReceiver::ucTagAddress;
        std::array<TagAddressType, 2> normalTags = {};
        std::array<TagAddressType, 2> ucTags = {};
        uint32_t flushTagUpdateCalls = 0;
    };

    void setUp() {
        debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
        debugManager.flags.SetAmountOfReusableAllocations.set(0);
        DeviceFixture::setUp();
        maxContextCount = std::make_unique<VariableBackup<uint32_t>>(&MemoryManager::maxOsContextCount, MemoryManager::maxOsContextCount + 2);
        mainCsr = createCsr(aub_stream::ENGINE_RCS, pDevice->getDeviceBitfield());
        copyCsr = createCsr(aub_stream::ENGINE_BCS, DeviceBitfield{3});
        mainCsr->taskCount = mainTaskCount;
        copyCsr->taskCount = copyTaskCount;
    }

    void tearDown() {
        mainCsr->normalTags.fill(std::numeric_limits<TagAddressType>::max());
        copyCsr->normalTags.fill(std::numeric_limits<TagAddressType>::max());
        allocations.freeAllGraphicsAllocations(pDevice);
        copyCsr.reset();
        mainCsr.reset();
        maxContextCount.reset();
        DeviceFixture::tearDown();
    }

    std::unique_ptr<Csr> createCsr(aub_stream::EngineType engineType, DeviceBitfield deviceBitfield) {
        auto csr = std::make_unique<Csr>(*pDevice->getExecutionEnvironment(), pDevice->getRootDeviceIndex(), deviceBitfield);
        auto context = pDevice->getMemoryManager()->createAndRegisterOsContext(csr.get(), EngineDescriptorHelper::getDefaultDescriptor({engineType, EngineUsage::regular}, deviceBitfield));
        csr->setupContext(*context);
        return csr;
    }

    MockGraphicsAllocation *addAllocation() {
        auto allocation = std::make_unique<MockGraphicsAllocation>(nullptr, MemoryConstants::pageSize);
        allocation->setAllocationType(AllocationType::commandBuffer);
        auto result = allocation.release();
        allocations.pushTailOne(*result);
        return result;
    }

    void recordUsage(GraphicsAllocation &allocation) {
        allocation.updateTaskCount(mainTaskCount, mainCsr->getOsContext().getContextId());
        allocation.updateTaskCount(copyTaskCount, copyCsr->getOsContext().getContextId());
    }

    std::unique_ptr<MyMockCommandContainer> createContainer(bool immediate) {
        auto container = std::make_unique<MyMockCommandContainer>();
        if (immediate) {
            container->setImmediateCmdListCsr(mainCsr.get());
        }
        EXPECT_EQ(CommandContainer::ErrorCode::success, container->initialize(pDevice, &allocations, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false));
        if (immediate) {
            container->fillReusableAllocationLists();
        }
        return container;
    }

    std::unique_ptr<GraphicsAllocation> detachCommandBuffer(size_t requiredSize, bool forceHostMemory, CommandStreamReceiver *csr) {
        MyMockCommandContainer container;
        EXPECT_EQ(CommandContainer::ErrorCode::success, container.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false));
        container.setImmediateCmdListCsr(csr);
        return container.detachReusableCommandBuffer(allocations, requiredSize, forceHostMemory);
    }

    static constexpr TaskCountType mainTaskCount = 2;
    static constexpr TaskCountType copyTaskCount = 5;
    DebugManagerStateRestore restore;
    std::unique_ptr<VariableBackup<uint32_t>> maxContextCount;
    std::unique_ptr<Csr> mainCsr;
    std::unique_ptr<Csr> copyCsr;
    MockAllocationsList allocations;
};

using CommandBufferReuseTests = Test<CommandBufferReuseFixture>;

TEST_F(CommandBufferReuseTests, givenOnePendingEngineWhenDetachingCommandBufferThenAllRecordedContextsMustComplete) {
    auto allocation = addAllocation();
    recordUsage(*allocation);

    mainCsr->normalTags.fill(mainTaskCount);
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));

    mainCsr->normalTags.fill(0);
    copyCsr->ucTags.fill(copyTaskCount);
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));

    mainCsr->normalTags.fill(mainTaskCount);
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, mainCsr.get()).get());
}

TEST_F(CommandBufferReuseTests, givenCompletedEnginesWhenDetachingCommandBufferThenEachEngineCanUseEitherCompletionTag) {
    for (const bool mainUc : {false, true}) {
        for (const bool copyUc : {false, true}) {
            auto allocation = addAllocation();
            recordUsage(*allocation);
            mainCsr->normalTags.fill(mainUc ? 0 : mainTaskCount);
            mainCsr->ucTags.fill(mainUc ? mainTaskCount : 0);
            copyCsr->normalTags.fill(copyUc ? 0 : copyTaskCount);
            copyCsr->ucTags.fill(copyUc ? copyTaskCount : 0);

            EXPECT_EQ(allocation, detachCommandBuffer(0, false, mainCsr.get()).get());
        }
    }
}

TEST_F(CommandBufferReuseTests, givenPendingPartitionWhenDetachingCommandBufferThenOneCompletedPartitionIsInsufficient) {
    auto allocation = addAllocation();
    recordUsage(*allocation);
    mainCsr->normalTags.fill(mainTaskCount);

    copyCsr->normalTags[0] = copyTaskCount;
    copyCsr->ucTags[1] = copyTaskCount;
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));

    copyCsr->normalTags[1] = copyTaskCount;
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, mainCsr.get()).get());
}

TEST_F(CommandBufferReuseTests, givenDifferentEngineTagStridesWhenDetachingCommandBufferThenEachEnginesPartitionTagsAreChecked) {
    const auto allocation = addAllocation();
    recordUsage(*allocation);
    mainCsr->normalTags.fill(mainTaskCount);

    std::array<TagAddressType, 3> normalCopyTags{copyTaskCount, copyTaskCount, 0};
    std::array<TagAddressType, 3> ucCopyTags{0, copyTaskCount, copyTaskCount};
    VariableBackup<volatile TagAddressType *> normalTagsBackup(&copyCsr->tagAddress, normalCopyTags.data());
    VariableBackup<volatile TagAddressType *> ucTagsBackup(&copyCsr->ucTagAddress, ucCopyTags.data());
    VariableBackup<uint32_t> strideBackup(&copyCsr->immWritePostSyncWriteOffset, 2 * sizeof(TagAddressType));

    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));
    normalCopyTags[2] = copyTaskCount;
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, mainCsr.get()).get());
}

TEST_F(CommandBufferReuseTests, givenNullOrUnusedRequestingCsrWhenDetachingCommandBufferThenRecordedUsersAreStillChecked) {
    auto allocation = addAllocation();
    allocation->updateTaskCount(copyTaskCount, copyCsr->getOsContext().getContextId());

    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, nullptr));
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));

    copyCsr->normalTags.fill(copyTaskCount);
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, nullptr).get());
}

TEST_F(CommandBufferReuseTests, givenUnusedCommandBufferWhenDetachingThenCompletionTagsAreNotRequired) {
    auto allocation = addAllocation();
    mainCsr->tagAddress = nullptr;
    mainCsr->ucTagAddress = nullptr;
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, mainCsr.get()).get());
    EXPECT_EQ(0u, mainCsr->flushTagUpdateCalls);
    EXPECT_EQ(0u, copyCsr->flushTagUpdateCalls);
}

TEST_F(CommandBufferReuseTests, givenSingleUserWithMissingTagsWhenDetachingThenOnlyAnAvailableCompletedTagAllowsReuse) {
    auto allocation = addAllocation();
    allocation->updateTaskCount(mainTaskCount, mainCsr->getOsContext().getContextId());
    mainCsr->tagAddress = nullptr;
    mainCsr->ucTagAddress = nullptr;
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));

    mainCsr->ucTagAddress = mainCsr->ucTags.data();
    mainCsr->ucTags.fill(mainTaskCount);
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, mainCsr.get()).get());

    allocation = addAllocation();
    allocation->updateTaskCount(mainTaskCount, mainCsr->getOsContext().getContextId());
    mainCsr->ucTagAddress = nullptr;
    mainCsr->tagAddress = mainCsr->normalTags.data();
    mainCsr->normalTags.fill(mainTaskCount);
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, mainCsr.get()).get());
}

TEST_F(CommandBufferReuseTests, givenUnresolvedUsedContextWhenDetachingThenCompletedKnownContextsDoNotAllowReuse) {
    auto allocation = addAllocation();
    recordUsage(*allocation);
    mainCsr->normalTags.fill(mainTaskCount);
    copyCsr->normalTags.fill(copyTaskCount);
    pDevice->getMemoryManager()->unregisterEngineForCsr(copyCsr.get());

    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));
}

TEST_F(CommandBufferReuseTests, givenNotReadyTaskCountWhenDetachingThenMaximumTagDoesNotAllowReuse) {
    auto allocation = addAllocation();
    allocation->updateTaskCount(CompletionStamp::notReady, mainCsr->getOsContext().getContextId());
    mainCsr->normalTags.fill(std::numeric_limits<TagAddressType>::max());
    mainCsr->ucTags.fill(std::numeric_limits<TagAddressType>::max());

    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, mainCsr.get()));
}

TEST_F(CommandBufferReuseTests, givenReadyCommandBufferWhenDetachingThenSizeTypeAndPlacementMustMatch) {
    auto allocation = addAllocation();
    EXPECT_EQ(nullptr, detachCommandBuffer(MemoryConstants::pageSize + 1, false, nullptr));
    EXPECT_EQ(nullptr, detachCommandBuffer(0, true, nullptr));

    allocation->setAllocationType(AllocationType::internalHeap);
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, nullptr));
    allocation->setAllocationType(AllocationType::commandBuffer);
    allocation->storageInfo.subDeviceBitfield = 2;
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, nullptr));
    allocation->storageInfo.subDeviceBitfield = 0;
    EXPECT_EQ(allocation, detachCommandBuffer(0, false, nullptr).get());
}

TEST_F(CommandBufferReuseTests, givenRetiredBufferTransferredToSharedCacheWhenCreatingAnotherContainerThenPendingCopyPreventsReuse) {
    auto container = createContainer(true);
    auto allocation = container->getCommandStream()->getGraphicsAllocation();
    recordUsage(*allocation);
    container->addCurrentCommandBufferToReusableAllocationList();
    container.reset();

    mainCsr->normalTags.fill(mainCsr->peekTaskCount());
    container = createContainer(false);
    EXPECT_NE(allocation, container->getCommandStream()->getGraphicsAllocation());
    EXPECT_TRUE(allocations.peekContains(*allocation));

    copyCsr->normalTags.fill(copyTaskCount);
    container->allocateNextCommandBuffer();
    EXPECT_EQ(allocation, container->getCommandStream()->getGraphicsAllocation());
}

TEST_F(CommandBufferReuseTests, givenReadySharedBufferWhenPrivateCacheIsEmptyThenFallbackReturnsAndOwnsAllocation) {
    auto container = createContainer(true);
    auto sharedAllocation = container->allocateCommandBuffer(false);
    recordUsage(*sharedAllocation);
    allocations.pushTailOne(*sharedAllocation);
    mainCsr->normalTags.fill(mainTaskCount);

    EXPECT_EQ(nullptr, container->reuseExistingCmdBuffer());
    EXPECT_TRUE(allocations.peekContains(*sharedAllocation));

    copyCsr->normalTags.fill(copyTaskCount);
    EXPECT_EQ(sharedAllocation, container->reuseExistingCmdBuffer());
    EXPECT_TRUE(allocations.peekIsEmpty());
    EXPECT_EQ(sharedAllocation, container->getCmdBufferAllocations().back());
}

TEST_F(CommandBufferReuseTests, givenMissingCopyTagUpdateWhenRetiringThenReuseWaitsForExistingCompletionUpdatesWithoutFlushingCopy) {
    auto container = createContainer(true);
    auto allocation = container->getCommandStream()->getGraphicsAllocation();
    recordUsage(*allocation);
    container->addCurrentCommandBufferToReusableAllocationList();

    EXPECT_EQ(1u, mainCsr->flushTagUpdateCalls);
    EXPECT_EQ(0u, copyCsr->flushTagUpdateCalls);
    EXPECT_LT(copyCsr->peekLatestFlushedTaskCount(), copyTaskCount);
    EXPECT_EQ(copyTaskCount, allocation->getTaskCount(copyCsr->getOsContext().getContextId()));
    EXPECT_EQ(0u, copyCsr->waitForCompletionWithTimeoutCalled);
    mainCsr->normalTags.fill(mainCsr->peekTaskCount());
    EXPECT_EQ(nullptr, container->reuseExistingCmdBuffer());

    copyCsr->flushTagUpdateIfRequired(copyTaskCount);
    EXPECT_EQ(nullptr, container->reuseExistingCmdBuffer());
    copyCsr->normalTags.fill(copyCsr->peekTaskCount());
    EXPECT_EQ(allocation, container->reuseExistingCmdBuffer());
}

TEST_F(CommandBufferReuseTests, givenCopyTagUpdateAlreadyScheduledWhenRetiringThenNoRedundantCopyFlushIsSubmitted) {
    auto container = createContainer(true);
    recordUsage(*container->getCommandStream()->getGraphicsAllocation());
    copyCsr->latestFlushedTaskCount = copyTaskCount;
    container->addCurrentCommandBufferToReusableAllocationList();

    EXPECT_EQ(1u, mainCsr->flushTagUpdateCalls);
    EXPECT_EQ(0u, copyCsr->flushTagUpdateCalls);
}

TEST_F(CommandBufferReuseTests, givenUnsubmittedCopyTaskCountWhenRetiringThenCopyTagIsNotFlushedAndReuseIsBlocked) {
    auto container = createContainer(true);
    auto allocation = container->getCommandStream()->getGraphicsAllocation();
    allocation->updateTaskCount(CompletionStamp::notReady, copyCsr->getOsContext().getContextId());
    container->addCurrentCommandBufferToReusableAllocationList();
    EXPECT_EQ(0u, copyCsr->flushTagUpdateCalls);
    EXPECT_EQ(nullptr, container->reuseExistingCmdBuffer());
}

TEST_F(CommandBufferReuseTests, givenOnlyMainEngineUsesBufferWhenRetiringThenCopyEngineIsNotFlushed) {
    auto container = createContainer(true);
    container->addCurrentCommandBufferToReusableAllocationList();

    EXPECT_EQ(1u, mainCsr->flushTagUpdateCalls);
    EXPECT_EQ(0u, copyCsr->flushTagUpdateCalls);
}

TEST_F(CommandBufferReuseTests, givenActiveBufferWhenContainerIsDestroyedThenUsageIsPreservedWithoutFlushingTags) {
    auto container = createContainer(true);
    auto allocation = container->getCommandStream()->getGraphicsAllocation();
    recordUsage(*allocation);
    container.reset();

    EXPECT_TRUE(allocations.peekContains(*allocation));
    EXPECT_EQ(0u, mainCsr->flushTagUpdateCalls);
    EXPECT_EQ(0u, copyCsr->flushTagUpdateCalls);
    EXPECT_EQ(mainTaskCount, allocation->getTaskCount(mainCsr->getOsContext().getContextId()));
    EXPECT_EQ(copyTaskCount, allocation->getTaskCount(copyCsr->getOsContext().getContextId()));
}

TEST_F(CommandBufferReuseTests, givenReusableBufferSmallerThanRequiredUsableSizeWhenReusingThenItIsNotReturned) {
    auto container = createContainer(true);
    auto allocation = container->getCommandStream()->getGraphicsAllocation();
    const size_t defaultUsableSize = container->getCommandStream()->getMaxAvailableSpace();
    container->addCurrentCommandBufferToReusableAllocationList();
    mainCsr->normalTags.fill(mainCsr->peekTaskCount());

    EXPECT_EQ(nullptr, container->reuseExistingCmdBuffer(false, defaultUsableSize + 1));
    EXPECT_EQ(allocation, container->reuseExistingCmdBuffer(false, defaultUsableSize));
}

TEST_F(CommandBufferReuseTests, givenNoSharedCacheWhenPrivateCacheIsEmptyThenNoBufferIsReused) {
    MyMockCommandContainer container;
    container.setImmediateCmdListCsr(mainCsr.get());
    ASSERT_EQ(CommandContainer::ErrorCode::success, container.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false));
    container.fillReusableAllocationLists();

    EXPECT_EQ(nullptr, container.reuseExistingCmdBuffer());
}

TEST_F(CommandBufferReuseTests, givenUnsubmittedTaskCountWhenSharingActiveBufferThenNoTagUpdateIsRequestedForThatCount) {
    debugManager.flags.RemoveUserFenceInCmdlistResetAndDestroy.set(1);
    auto container = createContainer(true);
    auto allocation = container->getCommandStream()->getGraphicsAllocation();
    recordUsage(*allocation);
    allocation->updateTaskCount(CompletionStamp::notReady, mainCsr->getOsContext().getContextId());
    container.reset();

    EXPECT_EQ(0u, mainCsr->flushTagUpdateCalls);
    EXPECT_EQ(0u, copyCsr->flushTagUpdateCalls);
    copyCsr->normalTags.fill(copyTaskCount);
    EXPECT_EQ(nullptr, detachCommandBuffer(0, false, nullptr));
}

TEST_F(CommandBufferReuseTests, givenCommandBufferPoolViewUsedByCopyEngineWhenImmediateContainerRetiresItThenViewIsReturnedToPoolOnlyAfterBothEnginesComplete) {
    debugManager.flags.EnableCommandBufferPoolAllocator.set(1);
    auto container = createContainer(true);

    auto retiredCmdBuffer = container->getCommandStream()->getGraphicsAllocation();
    ASSERT_TRUE(retiredCmdBuffer->isView());
    retiredCmdBuffer->updateTaskCount(copyTaskCount, copyCsr->getOsContext().getContextId());
    const auto retiredMainTaskCount = mainCsr->peekTaskCount() + 1;

    container->addCurrentCommandBufferToReusableAllocationList();

    auto &deferredChunks = static_cast<WhiteboxCommandBufferPoolAllocator &>(pDevice->getCommandBufferPoolAllocator()).deferredChunks;
    ASSERT_EQ(1u, deferredChunks.size());
    const auto &snapshot = deferredChunks[0].snapshot;
    EXPECT_EQ(2u, snapshot.size());
    EXPECT_NE(snapshot.end(), std::find(snapshot.begin(), snapshot.end(), std::pair<CommandStreamReceiver *, TaskCountType>{mainCsr.get(), retiredMainTaskCount}));
    EXPECT_NE(snapshot.end(), std::find(snapshot.begin(), snapshot.end(), std::pair<CommandStreamReceiver *, TaskCountType>{copyCsr.get(), copyTaskCount}));

    mainCsr->normalTags.fill(retiredMainTaskCount);
    copyCsr->normalTags.fill(copyTaskCount - 1);
    auto busyCmdBuffer = container->allocateCommandBuffer(false);
    ASSERT_NE(nullptr, busyCmdBuffer);
    container->getCmdBufferAllocations().push_back(busyCmdBuffer);
    container->setCmdBuffer(busyCmdBuffer);
    EXPECT_EQ(1u, deferredChunks.size());

    copyCsr->normalTags.fill(copyTaskCount);
    auto nextCmdBuffer = container->allocateCommandBuffer(false);
    ASSERT_NE(nullptr, nextCmdBuffer);
    container->getCmdBufferAllocations().push_back(nextCmdBuffer);
    EXPECT_TRUE(deferredChunks.empty());
}

HWTEST_F(CommandContainerTest, GivenCmdContainerWhenContainerIsInitializedThenSurfaceStateIndirectHeapSizeIsCorrect) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    auto size = cmdContainer.allocationIndirectHeaps[IndirectHeap::Type::surfaceState]->getUnderlyingBufferSize();
    constexpr size_t expectedHeapSize = MemoryConstants::pageSize64k;
    EXPECT_EQ(expectedHeapSize, size);
}

HWTEST_F(CommandContainerTest, givenCmdContainerHasImmediateCsrWhenGettingHeapWithoutEnsuringSpaceThenExpectNullptrReturnedOrUnrecoverable) {
    MyMockCommandContainer cmdContainer;
    auto &containerSshReserve = cmdContainer.getSurfaceStateHeapReserve();
    EXPECT_NE(nullptr, containerSshReserve.indirectHeapReservation);
    auto &containerDshReserve = cmdContainer.getDynamicStateHeapReserve();
    EXPECT_NE(nullptr, containerDshReserve.indirectHeapReservation);

    NEO::ReservedIndirectHeap reservedSsh(nullptr, false);
    NEO::ReservedIndirectHeap reservedDsh(nullptr, false);

    auto sshHeapPtr = &reservedSsh;
    auto dshHeapPtr = &reservedDsh;

    HeapReserveArguments sshReserveArgs = {sshHeapPtr, 0, 0};
    HeapReserveArguments dshReserveArgs = {dshHeapPtr, 0, 0};

    const size_t dshAlign = NEO::EncodeDispatchKernel<FamilyType>::getDefaultDshAlignment();
    const size_t sshAlign = NEO::EncodeDispatchKernel<FamilyType>::getDefaultSshAlignment();

    sshReserveArgs.alignment = sshAlign;
    dshReserveArgs.alignment = dshAlign;

    cmdContainer.enableHeapSharing();
    EXPECT_TRUE(cmdContainer.immediateCmdListSharedHeap(HeapType::surfaceState));
    EXPECT_TRUE(cmdContainer.immediateCmdListSharedHeap(HeapType::dynamicState));
    EXPECT_FALSE(cmdContainer.immediateCmdListSharedHeap(HeapType::indirectObject));

    cmdContainer.setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    cmdContainer.immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    cmdContainer.setNumIddPerBlock(1);
    auto code = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, code);

    EXPECT_EQ(nullptr, cmdContainer.getIndirectHeap(HeapType::dynamicState));
    EXPECT_EQ(nullptr, cmdContainer.getIndirectHeap(HeapType::surfaceState));

    EXPECT_THROW(cmdContainer.getHeapSpaceAllowGrow(HeapType::dynamicState, 0), std::exception);
    EXPECT_THROW(cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::dynamicState, 0, 0), std::exception);

    EXPECT_THROW(cmdContainer.getHeapSpaceAllowGrow(HeapType::surfaceState, 0), std::exception);
    EXPECT_THROW(cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, 0, 0), std::exception);

    auto &ultCsr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    ultCsr.recursiveLockCounter = 0;

    sshReserveArgs.size = 0;
    dshReserveArgs.size = 0;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, false);
    EXPECT_EQ(1u, ultCsr.recursiveLockCounter);

    EXPECT_EQ(nullptr, cmdContainer.getIndirectHeap(HeapType::dynamicState));
    EXPECT_EQ(nullptr, reservedDsh.getCpuBase());

    EXPECT_NE(nullptr, cmdContainer.getIndirectHeap(HeapType::surfaceState));
    EXPECT_NE(nullptr, reservedSsh.getCpuBase());
    EXPECT_EQ(cmdContainer.getIndirectHeap(HeapType::surfaceState)->getCpuBase(), reservedSsh.getCpuBase());

    EXPECT_THROW(cmdContainer.getHeapSpaceAllowGrow(HeapType::dynamicState, 0), std::exception);
    EXPECT_THROW(cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::dynamicState, 0, 0), std::exception);

    EXPECT_NO_THROW(cmdContainer.getHeapSpaceAllowGrow(HeapType::surfaceState, 0));
    EXPECT_NO_THROW(cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, 0, 0));

    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, true);
    EXPECT_EQ(2u, ultCsr.recursiveLockCounter);

    ASSERT_NE(nullptr, cmdContainer.getIndirectHeap(HeapType::dynamicState));
    ASSERT_NE(nullptr, cmdContainer.getIndirectHeap(HeapType::surfaceState));

    auto sshHeap = cmdContainer.getIndirectHeap(HeapType::surfaceState);
    EXPECT_NE(nullptr, sshHeap);

    size_t sizeUsedDsh = 0;
    size_t sizeUsedSsh = sshHeap->getUsed();
    size_t initSshSize = sizeUsedSsh;

    constexpr size_t misAlignedSize = 3;
    sshReserveArgs.size = misAlignedSize;
    dshReserveArgs.size = misAlignedSize;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, true);
    EXPECT_EQ(3u, ultCsr.recursiveLockCounter);

    auto dshHeap = cmdContainer.getIndirectHeap(HeapType::dynamicState);
    EXPECT_NE(nullptr, dshHeap);

    EXPECT_EQ(sshHeapPtr->getCpuBase(), sshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(dshHeapPtr->getCpuBase(), dshReserveArgs.indirectHeapReservation->getCpuBase());

    EXPECT_EQ(sshHeap->getCpuBase(), sshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(dshHeap->getCpuBase(), dshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(sshHeap->getHeapSizeInPages(), sshReserveArgs.indirectHeapReservation->getHeapSizeInPages());
    EXPECT_EQ(dshHeap->getHeapSizeInPages(), dshReserveArgs.indirectHeapReservation->getHeapSizeInPages());
    EXPECT_EQ(sshHeap->getGraphicsAllocation(), sshReserveArgs.indirectHeapReservation->getGraphicsAllocation());
    EXPECT_EQ(dshHeap->getGraphicsAllocation(), dshReserveArgs.indirectHeapReservation->getGraphicsAllocation());

    sshHeapPtr->getSpace(misAlignedSize);
    dshHeapPtr->getSpace(misAlignedSize);

    EXPECT_EQ(0u, sshHeapPtr->getAvailableSpace());
    EXPECT_EQ(0u, dshHeapPtr->getAvailableSpace());

    sshReserveArgs.size = sshAlign;
    dshReserveArgs.size = dshAlign;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, true);
    EXPECT_EQ(4u, ultCsr.recursiveLockCounter);

    EXPECT_EQ(sshHeapPtr->getCpuBase(), sshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(dshHeapPtr->getCpuBase(), dshReserveArgs.indirectHeapReservation->getCpuBase());

    sshHeapPtr->align(sshAlign);
    sshHeapPtr->getSpace(sshAlign);

    dshHeapPtr->align(dshAlign);
    dshHeapPtr->getSpace(dshAlign);

    EXPECT_EQ(0u, sshHeapPtr->getAvailableSpace());
    EXPECT_EQ(0u, dshHeapPtr->getAvailableSpace());

    EXPECT_EQ(sshHeap->getCpuBase(), sshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(dshHeap->getCpuBase(), dshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(sshHeap->getHeapSizeInPages(), sshReserveArgs.indirectHeapReservation->getHeapSizeInPages());
    EXPECT_EQ(dshHeap->getHeapSizeInPages(), dshReserveArgs.indirectHeapReservation->getHeapSizeInPages());
    EXPECT_EQ(sshHeap->getGraphicsAllocation(), sshReserveArgs.indirectHeapReservation->getGraphicsAllocation());
    EXPECT_EQ(dshHeap->getGraphicsAllocation(), dshReserveArgs.indirectHeapReservation->getGraphicsAllocation());

    sizeUsedDsh = dshHeap->getUsed();
    sizeUsedSsh = sshHeap->getUsed();

    EXPECT_EQ(2 * sshAlign + initSshSize, sizeUsedSsh);
    EXPECT_EQ(2 * dshAlign, sizeUsedDsh);

    constexpr size_t nonZeroSshSize = 4 * MemoryConstants::kiloByte;
    constexpr size_t nonZeroDshSize = 4 * MemoryConstants::kiloByte;
    sshReserveArgs.size = nonZeroSshSize;
    dshReserveArgs.size = nonZeroDshSize;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, true);
    EXPECT_EQ(5u, ultCsr.recursiveLockCounter);

    dshHeap = cmdContainer.getIndirectHeap(HeapType::dynamicState);
    EXPECT_NE(nullptr, dshHeap);
    sshHeap = cmdContainer.getIndirectHeap(HeapType::surfaceState);
    EXPECT_NE(nullptr, sshHeap);

    EXPECT_EQ(sshHeap->getCpuBase(), sshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(dshHeap->getCpuBase(), dshReserveArgs.indirectHeapReservation->getCpuBase());
    EXPECT_EQ(sshHeap->getHeapSizeInPages(), sshReserveArgs.indirectHeapReservation->getHeapSizeInPages());
    EXPECT_EQ(dshHeap->getHeapSizeInPages(), dshReserveArgs.indirectHeapReservation->getHeapSizeInPages());
    EXPECT_EQ(sshHeap->getGraphicsAllocation(), sshReserveArgs.indirectHeapReservation->getGraphicsAllocation());
    EXPECT_EQ(dshHeap->getGraphicsAllocation(), dshReserveArgs.indirectHeapReservation->getGraphicsAllocation());

    sizeUsedDsh = dshHeap->getUsed();
    sizeUsedSsh = sshHeap->getUsed();

    size_t sizeReserveUsedDsh = reservedDsh.getUsed();
    size_t sizeReserveUsedSsh = reservedSsh.getUsed();

    EXPECT_EQ(sizeUsedDsh, sizeReserveUsedDsh + nonZeroDshSize);
    EXPECT_EQ(sizeUsedSsh, sizeReserveUsedSsh + nonZeroSshSize);

    EXPECT_EQ(nonZeroDshSize, reservedDsh.getAvailableSpace());
    EXPECT_EQ(nonZeroSshSize, reservedSsh.getAvailableSpace());

    EXPECT_EQ(sizeUsedDsh, reservedDsh.getMaxAvailableSpace());
    EXPECT_EQ(sizeUsedSsh, reservedSsh.getMaxAvailableSpace());

    void *dshReservePtr = reservedDsh.getSpace(64);
    void *sshReservePtr = reservedSsh.getSpace(64);

    EXPECT_EQ(ptrOffset(reservedDsh.getCpuBase(), sizeReserveUsedDsh), dshReservePtr);
    EXPECT_EQ(ptrOffset(reservedSsh.getCpuBase(), sizeReserveUsedSsh), sshReservePtr);

    auto alignedHeapDsh = cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::dynamicState, 128, 128);
    auto alignedHeapSsh = cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, 128, 128);

    EXPECT_EQ(dshHeap, alignedHeapDsh);
    EXPECT_EQ(sshHeap, alignedHeapSsh);

    dshHeap->getSpace(dshHeap->getAvailableSpace() - 32);
    sshHeap->getSpace(sshHeap->getAvailableSpace() - 32);

    EXPECT_THROW(cmdContainer.getHeapSpaceAllowGrow(HeapType::dynamicState, 64), std::exception);
    EXPECT_THROW(cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::dynamicState, 64, 64), std::exception);

    EXPECT_THROW(cmdContainer.getHeapSpaceAllowGrow(HeapType::surfaceState, 64), std::exception);
    EXPECT_THROW(cmdContainer.getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, 64, 64), std::exception);
}

HWTEST_F(CommandContainerTest, givenCmdContainerUsedInRegularCmdListWhenGettingHeapWithEnsuringSpaceThenExpectCorrectHeap) {
    if (!pDevice->getDeviceInfo().imageSupport) {
        GTEST_SKIP();
    }

    const size_t dshAlign = NEO::EncodeDispatchKernel<FamilyType>::getDefaultDshAlignment();
    const size_t sshAlign = NEO::EncodeDispatchKernel<FamilyType>::getDefaultSshAlignment();

    MyMockCommandContainer cmdContainer;
    constexpr size_t zeroSize = 0;
    NEO::ReservedIndirectHeap reservedSsh(nullptr, zeroSize);
    NEO::ReservedIndirectHeap reservedDsh(nullptr, zeroSize);

    auto sshHeapPtr = &reservedSsh;
    auto dshHeapPtr = &reservedDsh;

    HeapReserveArguments sshReserveArgs = {sshHeapPtr, 0, sshAlign};
    HeapReserveArguments dshReserveArgs = {dshHeapPtr, 0, dshAlign};

    auto code = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, code);

    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, true);

    EXPECT_EQ(nullptr, sshReserveArgs.indirectHeapReservation);
    EXPECT_EQ(nullptr, dshReserveArgs.indirectHeapReservation);

    auto dsh = cmdContainer.getIndirectHeap(HeapType::dynamicState);
    auto ssh = cmdContainer.getIndirectHeap(HeapType::surfaceState);

    EXPECT_EQ(0u, reservedDsh.getAvailableSpace());
    EXPECT_EQ(0u, reservedSsh.getAvailableSpace());

    EXPECT_NE(nullptr, dsh);
    EXPECT_NE(nullptr, ssh);

    dsh->getSpace(dsh->getAvailableSpace() - 64);

    constexpr size_t nonZeroSize = 4 * MemoryConstants::kiloByte;
    sshReserveArgs.size = nonZeroSize;
    dshReserveArgs.size = nonZeroSize;
    sshReserveArgs.indirectHeapReservation = sshHeapPtr;
    dshReserveArgs.indirectHeapReservation = dshHeapPtr;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, true);

    dsh = cmdContainer.getIndirectHeap(HeapType::dynamicState);
    EXPECT_EQ(dsh->getMaxAvailableSpace(), dsh->getAvailableSpace());

    EXPECT_EQ(nullptr, sshReserveArgs.indirectHeapReservation);
    EXPECT_EQ(nullptr, dshReserveArgs.indirectHeapReservation);
}

HWTEST_F(CommandContainerTest, givenCmdContainerUsingPrivateHeapsWhenGettingReserveHeapThenExpectReserveNullified) {
    const bool dshSupport = pDevice->getDeviceInfo().imageSupport;
    MyMockCommandContainer cmdContainer;
    NEO::ReservedIndirectHeap reservedSsh(nullptr);
    NEO::ReservedIndirectHeap reservedDsh(nullptr);

    auto sshHeapPtr = &reservedSsh;
    auto dshHeapPtr = &reservedDsh;

    const size_t dshAlign = NEO::EncodeDispatchKernel<FamilyType>::getDefaultDshAlignment();
    const size_t sshAlign = NEO::EncodeDispatchKernel<FamilyType>::getDefaultSshAlignment();

    HeapReserveArguments sshReserveArgs = {sshHeapPtr, 0, sshAlign};
    HeapReserveArguments dshReserveArgs = {dshHeapPtr, 0, dshAlign};

    auto code = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, code);

    constexpr size_t nonZeroSshSize = 4 * MemoryConstants::kiloByte;
    constexpr size_t nonZeroDshSize = 4 * MemoryConstants::kiloByte + 64;
    sshReserveArgs.size = nonZeroSshSize;
    dshReserveArgs.size = nonZeroDshSize;

    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, dshSupport);

    if (dshSupport) {
        auto dshHeap = cmdContainer.getIndirectHeap(HeapType::dynamicState);
        ASSERT_NE(nullptr, dshHeap);
        EXPECT_EQ(nullptr, dshReserveArgs.indirectHeapReservation);
    }

    auto sshHeap = cmdContainer.getIndirectHeap(HeapType::surfaceState);
    ASSERT_NE(nullptr, sshHeap);
    EXPECT_EQ(nullptr, sshReserveArgs.indirectHeapReservation);
}

HWTEST_F(CommandContainerTest,
         givenCmdContainerUsesSharedHeapsWhenGettingSpaceAfterMisalignedHeapCurrentPointerAndAlignmentIsProvidedThenExpectToProvideAlignmentPaddingToReserveHeap) {
    const bool dshSupport = pDevice->getDeviceInfo().imageSupport;
    MyMockCommandContainer cmdContainer;
    NEO::ReservedIndirectHeap reservedSsh(nullptr, false);
    NEO::ReservedIndirectHeap reservedDsh(nullptr, false);

    auto sshHeapPtr = &reservedSsh;
    auto dshHeapPtr = &reservedDsh;

    constexpr size_t dshExampleAlignment = 64;
    constexpr size_t sshExampleAlignment = 64;

    HeapReserveArguments sshReserveArgs = {sshHeapPtr, 0, sshExampleAlignment};
    HeapReserveArguments dshReserveArgs = {dshHeapPtr, 0, dshExampleAlignment};

    cmdContainer.enableHeapSharing();
    cmdContainer.setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    cmdContainer.immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    cmdContainer.setNumIddPerBlock(1);

    auto code = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, code);

    constexpr size_t misalignedSize = 11;
    sshReserveArgs.size = misalignedSize;
    dshReserveArgs.size = misalignedSize;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, dshSupport);

    size_t oldUsedDsh = 0;
    if (dshSupport) {
        auto dshHeap = cmdContainer.getIndirectHeap(HeapType::dynamicState);
        ASSERT_NE(nullptr, dshHeap);

        size_t sizeUsedDsh = dshHeap->getUsed();
        size_t sizeReserveUsedDsh = reservedDsh.getUsed();
        EXPECT_EQ(sizeUsedDsh, sizeReserveUsedDsh + misalignedSize);
        EXPECT_EQ(misalignedSize, reservedDsh.getAvailableSpace());
        EXPECT_EQ(sizeUsedDsh, reservedDsh.getMaxAvailableSpace());

        void *dshReservePtr = reservedDsh.getSpace(8);
        EXPECT_EQ(ptrOffset(reservedDsh.getCpuBase(), sizeReserveUsedDsh), dshReservePtr);

        oldUsedDsh = sizeUsedDsh;
    }

    size_t oldUsedSsh = 0;
    auto sshHeap = cmdContainer.getIndirectHeap(HeapType::surfaceState);
    ASSERT_NE(nullptr, sshHeap);

    size_t sizeUsedSsh = sshHeap->getUsed();
    size_t sizeReserveUsedSsh = reservedSsh.getUsed();
    EXPECT_EQ(sizeUsedSsh, sizeReserveUsedSsh + misalignedSize);
    EXPECT_EQ(misalignedSize, reservedSsh.getAvailableSpace());
    EXPECT_EQ(sizeUsedSsh, reservedSsh.getMaxAvailableSpace());

    void *sshReservePtr = reservedSsh.getSpace(8);
    EXPECT_EQ(ptrOffset(reservedSsh.getCpuBase(), sizeReserveUsedSsh), sshReservePtr);

    oldUsedSsh = sizeUsedSsh;

    constexpr size_t zeroSize = 0;
    sshReserveArgs.size = zeroSize;
    dshReserveArgs.size = zeroSize;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, dshSupport);
    if (dshSupport) {
        auto dshHeap = cmdContainer.getIndirectHeap(HeapType::dynamicState);
        ASSERT_NE(nullptr, dshHeap);

        size_t sizeUsedDsh = dshHeap->getUsed();
        size_t sizeReserveUsedDsh = reservedDsh.getUsed();
        EXPECT_EQ(oldUsedDsh, sizeUsedDsh);
        EXPECT_EQ(zeroSize, reservedDsh.getAvailableSpace());
        EXPECT_EQ(sizeReserveUsedDsh, reservedDsh.getMaxAvailableSpace());
    }

    sshHeap = cmdContainer.getIndirectHeap(HeapType::surfaceState);
    ASSERT_NE(nullptr, sshHeap);

    sizeUsedSsh = sshHeap->getUsed();
    sizeReserveUsedSsh = reservedSsh.getUsed();
    EXPECT_EQ(oldUsedSsh, sizeUsedSsh);
    EXPECT_EQ(zeroSize, reservedSsh.getAvailableSpace());
    EXPECT_EQ(sizeReserveUsedSsh, reservedSsh.getMaxAvailableSpace());

    sshReserveArgs.size = misalignedSize;
    dshReserveArgs.size = misalignedSize;
    cmdContainer.reserveSpaceForDispatch(sshReserveArgs, dshReserveArgs, dshSupport);
    if (dshSupport) {
        auto dshHeap = cmdContainer.getIndirectHeap(HeapType::dynamicState);
        ASSERT_NE(nullptr, dshHeap);

        size_t alignedDshSize = alignUp(misalignedSize, dshExampleAlignment);

        size_t sizeUsedDsh = dshHeap->getUsed();
        size_t sizeReserveUsedDsh = reservedDsh.getUsed();
        EXPECT_EQ(sizeUsedDsh, sizeReserveUsedDsh + alignedDshSize);
        EXPECT_EQ(alignedDshSize, reservedDsh.getAvailableSpace());
        EXPECT_EQ(sizeUsedDsh, reservedDsh.getMaxAvailableSpace());

        void *dshReservePtr = reservedDsh.getSpace(4);
        EXPECT_EQ(ptrOffset(reservedDsh.getCpuBase(), sizeReserveUsedDsh), dshReservePtr);
    }

    sshHeap = cmdContainer.getIndirectHeap(HeapType::surfaceState);
    ASSERT_NE(nullptr, sshHeap);

    size_t alignedSshSize = alignUp(misalignedSize, sshExampleAlignment);

    sizeUsedSsh = sshHeap->getUsed();
    sizeReserveUsedSsh = reservedSsh.getUsed();
    EXPECT_EQ(sizeUsedSsh, sizeReserveUsedSsh + alignedSshSize);
    EXPECT_EQ(alignedSshSize, reservedSsh.getAvailableSpace());
    EXPECT_EQ(sizeUsedSsh, reservedSsh.getMaxAvailableSpace());

    sshReservePtr = reservedSsh.getSpace(4);
    EXPECT_EQ(ptrOffset(reservedSsh.getCpuBase(), sizeReserveUsedSsh), sshReservePtr);
}

struct MockHeapHelper : public HeapHelper {
  public:
    using HeapHelper::storageForReuse;
};

TEST_F(CommandContainerTest, givenImmediateCmdListCsrNotSetWhenInitializingCmdContainerThenHeapHelperUsesDefaultCsrStorageForReuse) {
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    EXPECT_EQ(CommandContainer::ErrorCode::success,
              cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false));

    auto heapHelper = reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper());
    ASSERT_NE(nullptr, heapHelper);
    EXPECT_EQ(pDevice->getDefaultEngine().commandStreamReceiver->getInternalAllocationStorage(), heapHelper->storageForReuse);
}

TEST_F(CommandContainerTest, givenImmediateCmdListCsrSetWhenInitializingCmdContainerThenHeapHelperUsesImmediateCsrStorageForReuse) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);

    auto defaultCsr = pDevice->getDefaultEngine().commandStreamReceiver;

    VariableBackup<uint32_t> maxOsContextCountBackup(&MemoryManager::maxOsContextCount, MemoryManager::maxOsContextCount + 1);
    MockCommandStreamReceiver immediateCsr(*pDevice->getExecutionEnvironment(), pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield());
    auto osContext = pDevice->getMemoryManager()->createAndRegisterOsContext(&immediateCsr,
                                                                             EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    immediateCsr.setupContext(*osContext);

    EXPECT_NE(&defaultCsr->getOsContext(), &immediateCsr.getOsContext());
    EXPECT_NE(defaultCsr->getOsContext().getContextId(), immediateCsr.getOsContext().getContextId());

    auto collectAllocations = [](AllocationsList &allocationsList) {
        std::vector<GraphicsAllocation *> allocations;
        for (size_t index = 0; index < MockAllocationsList::whiteboxCast(allocationsList).peekSize(); index++) {
            allocations.push_back(MockAllocationsList::whiteboxCast(allocationsList).peekAt(index));
        }
        return allocations;
    };

    auto &defaultCsrAllocationsForReuse = defaultCsr->getInternalAllocationStorage()->getAllocationsForReuse();
    auto &immediateCsrAllocationsForReuse = immediateCsr.getInternalAllocationStorage()->getAllocationsForReuse();

    auto defaultCsrAllocationsBefore = collectAllocations(defaultCsrAllocationsForReuse);
    EXPECT_TRUE(immediateCsrAllocationsForReuse.peekIsEmpty());

    std::vector<GraphicsAllocation *> heapAllocations;
    {
        auto cmdContainer = std::make_unique<MyMockCommandContainer>();
        cmdContainer->setImmediateCmdListCsr(&immediateCsr);
        EXPECT_EQ(CommandContainer::ErrorCode::success,
                  cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false));

        auto heapHelper = reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper());
        ASSERT_NE(nullptr, heapHelper);
        EXPECT_EQ(immediateCsr.getInternalAllocationStorage(), heapHelper->storageForReuse);
        EXPECT_NE(defaultCsr->getInternalAllocationStorage(), heapHelper->storageForReuse);

        for (uint32_t heapType = 0; heapType < IndirectHeap::Type::numTypes; heapType++) {
            if (auto heapAllocation = cmdContainer->getIndirectHeapAllocation(static_cast<HeapType>(heapType))) {
                heapAllocations.push_back(heapAllocation);
            }
        }
        EXPECT_FALSE(heapAllocations.empty());
    }

    // heaps are returned to the immediate cmd list csr storage, default engine csr storage is left untouched
    EXPECT_EQ(heapAllocations, collectAllocations(immediateCsrAllocationsForReuse));
    EXPECT_EQ(defaultCsrAllocationsBefore, collectAllocations(defaultCsrAllocationsForReuse));

    // next cmd container using the same csr reuses the heaps taken from that csr storage
    {
        auto cmdContainer = std::make_unique<MyMockCommandContainer>();
        cmdContainer->setImmediateCmdListCsr(&immediateCsr);
        EXPECT_EQ(CommandContainer::ErrorCode::success,
                  cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false));

        for (uint32_t heapType = 0; heapType < IndirectHeap::Type::numTypes; heapType++) {
            auto heapAllocation = cmdContainer->getIndirectHeapAllocation(static_cast<HeapType>(heapType));
            if (heapAllocation == nullptr) {
                continue;
            }
            EXPECT_NE(heapAllocations.end(), std::find(heapAllocations.begin(), heapAllocations.end(), heapAllocation));
        }
        EXPECT_TRUE(immediateCsrAllocationsForReuse.peekIsEmpty());
    }
}

TEST_F(CommandContainerTest, givenCmdContainerWhenFillReusableAllocationListsThenAllocListsNotEmptyAndMadeResident) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    auto heapHelper = reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper());

    EXPECT_EQ(cmdContainer->immediateReusableAllocationList, nullptr);
    EXPECT_TRUE(heapHelper->storageForReuse->getAllocationsForReuse().peekIsEmpty());
    auto actualResidencyContainerSize = cmdContainer->getResidencyContainer().size();
    cmdContainer->fillReusableAllocationLists();
    ASSERT_NE(cmdContainer->immediateReusableAllocationList, nullptr);
    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());
    EXPECT_FALSE(heapHelper->storageForReuse->getAllocationsForReuse().peekIsEmpty());
    EXPECT_NE(MockAllocationsList::whiteboxCast(heapHelper->storageForReuse->getAllocationsForReuse()).peekFront()->getResidencyTaskCount(csr->getOsContext().getContextId()), GraphicsAllocation::objectNotResident);
    EXPECT_EQ(cmdContainer->getResidencyContainer().size(), actualResidencyContainerSize);
    auto &heapsForReuse = MockAllocationsList::whiteboxCast(heapHelper->storageForReuse->getAllocationsForReuse());
    const auto &csrResidency = csr->getResidencyAllocations();
    for (size_t index = 0; index < heapsForReuse.peekSize(); index++) {
        auto *heapNode = heapsForReuse.peekAt(index);
        EXPECT_NE(std::find(csrResidency.begin(), csrResidency.end(), heapNode), csrResidency.end());
    }

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCreateSecondaryCmdBufferInHostMemWhenFillReusableAllocationListsThenCreateAlocsForSecondaryCmdBuffer) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, true);
    cmdContainer->setImmediateCmdListCsr(csr);

    auto actualResidencyContainerSize = cmdContainer->getResidencyContainer().size();
    EXPECT_EQ(cmdContainer->immediateReusableAllocationList, nullptr);

    cmdContainer->fillReusableAllocationLists();

    ASSERT_NE(cmdContainer->immediateReusableAllocationList, nullptr);
    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());
    EXPECT_EQ(cmdContainer->getResidencyContainer().size(), actualResidencyContainerSize);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenSecondCmdContainerCreatedAfterFirstCmdContainerDestroyedAndReusableAllocationsListUsedThenCommandBuffersAllocationsAreReused) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, true);

    EXPECT_EQ(1u, cmdContainer->allocateCommandBufferCalled[0]); // forceHostMemory = 0
    EXPECT_EQ(1u, cmdContainer->allocateCommandBufferCalled[1]); // forceHostMemory = 1
    EXPECT_TRUE(allocList.peekIsEmpty());

    cmdContainer.reset();
    EXPECT_FALSE(allocList.peekIsEmpty());

    cmdContainer = std::make_unique<MyMockCommandContainer>();
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, true);

    EXPECT_EQ(0u, cmdContainer->allocateCommandBufferCalled[0]); // forceHostMemory = 0
    EXPECT_EQ(0u, cmdContainer->allocateCommandBufferCalled[1]); // forceHostMemory = 1

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenImmediateReusableAllocationNotUsedByOsContextWhenObtainNextCommandBufferAllocationThenBufferIsReused) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.SetAmountOfReusableAllocations.set(1);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);
    cmdContainer->fillReusableAllocationLists();

    size_t alignedSize = cmdContainer->getAlignedCmdBufferSize();
    auto cmdBuffer = cmdContainer->immediateReusableAllocationList->detachAllocation(alignedSize, nullptr, false, cmdContainer->getImmediateCmdListCsr(), AllocationType::commandBuffer).release();
    EXPECT_NE(cmdBuffer, nullptr);

    cmdContainer->immediateReusableAllocationList->pushTailOne(*cmdBuffer);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenAllocateCommandBufferInHostMemoryCalledThenForceSystemMemoryFlagSetInAllocationStorageInfo) {
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, true);

    auto commandBufferAllocation = cmdContainer->allocateCommandBuffer(true /*forceHostMemory*/);
    EXPECT_TRUE(commandBufferAllocation->storageInfo.systemMemoryForced);
    pDevice->getMemoryManager()->freeGraphicsMemory(commandBufferAllocation);
    cmdContainer.reset();
}

TEST_F(CommandContainerTest, givenCmdContainerWhenFillReusableAllocationListsWithSharedHeapsEnabledThenOnlyOneHeapFilled) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<CommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;

    AllocationsList allocList;
    cmdContainer->enableHeapSharing();
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    auto &reusableHeapsList = MockAllocationsList::whiteboxCast(reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper())->storageForReuse->getAllocationsForReuse());

    EXPECT_TRUE(reusableHeapsList.peekIsEmpty());
    cmdContainer->fillReusableAllocationLists();
    EXPECT_FALSE(reusableHeapsList.peekIsEmpty());
    EXPECT_EQ(reusableHeapsList.peekSize(), 1u);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenFillReusableAllocationListsWithGlobalSshEnabledThenTwoHeapsFilled) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.UseExternalAllocatorForSshAndDsh.set(true);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);

    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;

    auto mockHelper = std::make_unique<MockBindlesHeapsHelper>(pDevice, pDevice->getNumGenericSubDevices() > 1);
    mockHelper->globalBindlessDsh = false;
    pDevice->getExecutionEnvironment()->rootDeviceEnvironments[pDevice->getRootDeviceIndex()]->bindlessHeapsHelper.reset(mockHelper.release());

    auto cmdContainer = std::make_unique<CommandContainer>();
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    auto &reusableHeapsList = MockAllocationsList::whiteboxCast(reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper())->storageForReuse->getAllocationsForReuse());

    EXPECT_TRUE(reusableHeapsList.peekIsEmpty());

    cmdContainer->fillReusableAllocationLists();
    EXPECT_FALSE(reusableHeapsList.peekIsEmpty());
    auto expectedHeapCount = hardwareInfo.capabilityTable.supportsImages ? 2u : 1u;
    EXPECT_EQ(reusableHeapsList.peekSize(), expectedHeapCount);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenFillReusableAllocationListsWithoutHeapsThenAllocListNotEmpty) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);

    EXPECT_EQ(cmdContainer->immediateReusableAllocationList, nullptr);
    cmdContainer->fillReusableAllocationLists();
    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenFillReusableAllocationListsAndDestroyCmdContainerThenGlobalAllocListNotEmpty) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);

    EXPECT_EQ(cmdContainer->immediateReusableAllocationList, nullptr);
    EXPECT_TRUE(allocList.peekIsEmpty());

    cmdContainer->fillReusableAllocationLists();

    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());
    EXPECT_TRUE(allocList.peekIsEmpty());

    cmdContainer.reset();

    EXPECT_FALSE(allocList.peekIsEmpty());

    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCmdContainerWithoutGlobalListWhenFillReusableAllocationListsAndDestroyCmdContainerThenImmediateListUnused) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);

    EXPECT_EQ(cmdContainer->immediateReusableAllocationList, nullptr);
    cmdContainer->fillReusableAllocationLists();
    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());
    cmdContainer->handleCmdBufferAllocations(0);
    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());

    cmdContainer->immediateReusableAllocationList->freeAllGraphicsAllocations(pDevice);
    cmdContainer->getCmdBufferAllocations().pop_back();
}

TEST_F(CommandContainerTest, givenCmdContainerWhenFillReusableAllocationListsWithSpecifiedAmountThenAllocationsCreated) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(10);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    EXPECT_EQ(cmdContainer->immediateReusableAllocationList, nullptr);
    cmdContainer->fillReusableAllocationLists();
    EXPECT_EQ(MockAllocationsList::whiteboxCast(*cmdContainer->immediateReusableAllocationList).peekSize(), 10u);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCommandBufferAllocationFailsWhenFillReusableAllocationListsThenNoAllocationIsAdded) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(2);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->setImmediateCmdListCsr(csr);
    const auto commandBufferAllocationsBefore = cmdContainer->allocateCommandBufferCalled[0];

    auto mockMemoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    mockMemoryManager->isMockHostMemoryManager = true;
    mockMemoryManager->forceFailureInPrimaryAllocation = true;
    cmdContainer->fillReusableAllocationLists();
    mockMemoryManager->forceFailureInPrimaryAllocation = false;
    mockMemoryManager->isMockHostMemoryManager = false;

    ASSERT_NE(cmdContainer->immediateReusableAllocationList, nullptr);
    EXPECT_TRUE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());
    EXPECT_EQ(commandBufferAllocationsBefore + 1, cmdContainer->allocateCommandBufferCalled[0]);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenHostCommandBufferAllocationFailsWhenFillReusableAllocationListsThenOnlyDeviceAllocationIsAdded) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(2);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, true);
    cmdContainer->setImmediateCmdListCsr(csr);

    cmdContainer->failHostMemoryCommandBufferAllocation = true;
    cmdContainer->fillReusableAllocationLists();

    ASSERT_NE(cmdContainer->immediateReusableAllocationList, nullptr);
    ASSERT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());
    EXPECT_EQ(1u, MockAllocationsList::whiteboxCast(*cmdContainer->immediateReusableAllocationList).peekSize());
    EXPECT_FALSE(MockAllocationsList::whiteboxCast(*cmdContainer->immediateReusableAllocationList).peekFront()->storageInfo.systemMemoryForced);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenHeapAllocationFailsWhenFillReusableAllocationListsThenNoHeapIsStoredForReuse) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);
    auto heapHelper = reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper());

    auto mockMemoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    mockMemoryManager->isMockHostMemoryManager = true;
    mockMemoryManager->forceFailureInPrimaryAllocation = true;
    cmdContainer->fillReusableAllocationLists();
    mockMemoryManager->forceFailureInPrimaryAllocation = false;
    mockMemoryManager->isMockHostMemoryManager = false;

    ASSERT_NE(cmdContainer->immediateReusableAllocationList, nullptr);
    EXPECT_TRUE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());
    EXPECT_TRUE(heapHelper->storageForReuse->getAllocationsForReuse().peekIsEmpty());
    EXPECT_EQ(nullptr, cmdContainer->getThreadDataMapStorage()->getGraphicsAllocation());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenHeapAllocationFailsWhenInsertingIntoThreadDataMapThenThreadDataIsNotInserted) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    HeapHelper heapHelper(pDevice, csr->getInternalAllocationStorage(), false);
    ThreadDataMap threadDataMap(&heapHelper, pDevice->getRootDeviceIndex(), 64u);
    const std::array<uint8_t, 64> threadData = {1u, 2u, 3u};

    auto mockMemoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    mockMemoryManager->isMockHostMemoryManager = true;
    mockMemoryManager->forceFailureInPrimaryAllocation = true;
    threadDataMap.insert(0x1234u, threadData);
    mockMemoryManager->forceFailureInPrimaryAllocation = false;
    mockMemoryManager->isMockHostMemoryManager = false;

    EXPECT_EQ(nullptr, threadDataMap.getStorage()->getGraphicsAllocation());
    EXPECT_FALSE(threadDataMap.find(0x1234u, threadData, {}).has_value());
}

TEST_F(CommandContainerTest, givenHeapAllocationFailsWhenReallocatingThreadDataMapThenStorageAndEntriesAreKept) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    HeapHelper heapHelper(pDevice, csr->getInternalAllocationStorage(), false);
    ThreadDataMap threadDataMap(&heapHelper, pDevice->getRootDeviceIndex(), 64u);
    const std::array<uint8_t, 64> threadData = {1u, 2u, 3u};

    ASSERT_TRUE(threadDataMap.reallocateMap());
    threadDataMap.insert(0x1234u, threadData);
    auto storageAllocation = threadDataMap.getStorage()->getGraphicsAllocation();
    auto offset = threadDataMap.find(0x1234u, threadData, {});
    ASSERT_TRUE(offset.has_value());

    auto mockMemoryManager = static_cast<MockMemoryManager *>(pDevice->getMemoryManager());
    mockMemoryManager->isMockHostMemoryManager = true;
    mockMemoryManager->forceFailureInPrimaryAllocation = true;
    EXPECT_FALSE(threadDataMap.reallocateMap());
    mockMemoryManager->forceFailureInPrimaryAllocation = false;
    mockMemoryManager->isMockHostMemoryManager = false;

    EXPECT_EQ(storageAllocation, threadDataMap.getStorage()->getGraphicsAllocation());
    EXPECT_EQ(offset, threadDataMap.find(0x1234u, threadData, {}));
}

TEST_F(CommandContainerTest, givenCmdContainerAndCsrWhenGetHeapWithRequiredSizeAndAlignmentThenReuseAllocationIfAvailable) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<CommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    cmdContainer->fillReusableAllocationLists();
    auto &reusableHeapsList = MockAllocationsList::whiteboxCast(reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper())->storageForReuse->getAllocationsForReuse());
    auto baseAlloc = cmdContainer->getIndirectHeapAllocation(HeapType::surfaceState);
    auto reusableAlloc = reusableHeapsList.peekBack();

    cmdContainer->getIndirectHeap(HeapType::surfaceState)->getSpace(cmdContainer->getIndirectHeap(HeapType::surfaceState)->getMaxAvailableSpace());
    auto heap = cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, 1024, 1024);

    auto &productHelper = pDevice->getProductHelper();
    bool useLinearStreamHeapPoolAllocator = LinearStreamPoolTraits::isEnabled(productHelper);
    if (useLinearStreamHeapPoolAllocator) {
        EXPECT_TRUE(heap->getGraphicsAllocation()->isView());
        EXPECT_NE(heap->getGraphicsAllocation(), reusableAlloc);
        EXPECT_FALSE(reusableHeapsList.peekContains(*baseAlloc));
    } else {
        EXPECT_EQ(heap->getGraphicsAllocation(), reusableAlloc);
        EXPECT_FALSE(reusableHeapsList.peekContains(*baseAlloc));
        cmdContainer->clearResidencyContainer();
        EXPECT_TRUE(reusableHeapsList.peekContains(*baseAlloc));
    }

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenImmediateCmdListCsrWhenHeapIsReplacedThenOldHeapStaysResidentUntilResidencyContainerIsCleared) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<CommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);
    auto &reusableHeapsList = MockAllocationsList::whiteboxCast(reinterpret_cast<MockHeapHelper *>(cmdContainer->getHeapHelper())->storageForReuse->getAllocationsForReuse());
    auto &residencyContainer = cmdContainer->getResidencyContainer();

    // as after the previous submission
    cmdContainer->clearResidencyContainer();

    // commands appended since then use the heap until it is full
    auto ioh = cmdContainer->getIndirectHeap(HeapType::indirectObject);
    if (ioh == nullptr) {
        cmdContainer.reset();
        allocList.freeAllGraphicsAllocations(pDevice);
        GTEST_SKIP();
    }
    auto oldAlloc = ioh->getGraphicsAllocation();
    ioh->getSpace(ioh->getAvailableSpace());

    auto heap = cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::indirectObject, 1024, 0);
    auto newAlloc = heap->getGraphicsAllocation();
    EXPECT_NE(oldAlloc, newAlloc);

    // so the pending submission has to make both heaps resident, and the old one must not be
    // reused before it was flushed
    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), oldAlloc));
    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), newAlloc));
    EXPECT_FALSE(reusableHeapsList.peekContains(*oldAlloc));

    cmdContainer->clearResidencyContainer();
    EXPECT_TRUE(residencyContainer.empty());
    EXPECT_TRUE(reusableHeapsList.peekContains(*oldAlloc));

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenFillReusableAllocationListsAndFlagDisabledThenAllocListEmpty) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    cmdContainer->fillReusableAllocationLists();
    EXPECT_TRUE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenInternalHeapPoolAllocatorEnabledWhenFillReusableAllocationListsThenSkipHeapFilling) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(1);
    debugManager.flags.ForceDefaultHeapSize.set(64);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    auto actualResidencyContainerSize = cmdContainer->getResidencyContainer().size();

    cmdContainer->fillReusableAllocationLists();

    // when InternalHeap pool allocator is enabled, only indirectObject heap should be skipped (not dynamicState, surfaceState)
    EXPECT_EQ(cmdContainer->getResidencyContainer().size(), actualResidencyContainerSize);
    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenLinearStreamPoolAllocatorEnabledWhenFillReusableAllocationListsThenSkipSurfaceAndDynamicHeaps) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(1);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    auto actualResidencyContainerSize = cmdContainer->getResidencyContainer().size();

    cmdContainer->fillReusableAllocationLists();

    EXPECT_EQ(cmdContainer->getResidencyContainer().size(), actualResidencyContainerSize);
    EXPECT_FALSE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerHeapStateTests, givenCmdContainerWhenSettingHeapAddressModelThenGeterReturnsTheSameValue) {
    myCommandContainer.setHeapAddressModel(HeapAddressModel::globalStateless);
    EXPECT_EQ(HeapAddressModel::globalStateless, myCommandContainer.getHeapAddressModel());

    myCommandContainer.setHeapAddressModel(HeapAddressModel::globalBindless);
    EXPECT_EQ(HeapAddressModel::globalBindless, myCommandContainer.getHeapAddressModel());

    myCommandContainer.setHeapAddressModel(HeapAddressModel::globalBindful);
    EXPECT_EQ(HeapAddressModel::globalBindful, myCommandContainer.getHeapAddressModel());
}

TEST_F(CommandContainerTest, givenGlobalHeapModelSelectedWhenCmdContainerIsInitializedThenNoSurfaceAndDynamicHeapCreated) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.setHeapAddressModel(HeapAddressModel::globalStateless);
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    EXPECT_EQ(nullptr, cmdContainer.getIndirectHeap(NEO::HeapType::surfaceState));
    EXPECT_EQ(nullptr, cmdContainer.getIndirectHeap(NEO::HeapType::dynamicState));
}

TEST_F(CommandContainerTest, givenCmdContainerAllocatesIndirectHeapWhenGettingMemoryPlacementThenFlagMatchesGraphicsAllocationPlacement) {
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    EXPECT_EQ(cmdContainer->isIndirectHeapInLocalMemory(), cmdContainer->getIndirectHeap(NEO::HeapType::indirectObject)->getGraphicsAllocation()->isAllocatedInLocalMemoryPool());
}

TEST_F(CommandContainerTest, givenCmdContainerSetToSbaTrackingWhenStateHeapsConsumedAndContainerResetThenHeapsCurrentPositionRetained) {
    bool useDsh = pDevice->getHardwareInfo().capabilityTable.supportsImages;

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    cmdContainer->setStateBaseAddressTracking(true);
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    NEO::IndirectHeap *ioh = cmdContainer->getIndirectHeap(NEO::HeapType::indirectObject);
    ioh->getSpace(64);

    NEO::IndirectHeap *ssh = cmdContainer->getIndirectHeap(NEO::HeapType::surfaceState);
    ssh->getSpace(64);
    size_t sshUsed = ssh->getUsed();

    NEO::IndirectHeap *dsh = cmdContainer->getIndirectHeap(NEO::HeapType::dynamicState);
    size_t dshUsed = 0;
    if (useDsh) {
        dsh->getSpace(64);
        dshUsed = dsh->getUsed();
    }

    cmdContainer->reset();

    EXPECT_EQ(0u, ioh->getUsed());
    EXPECT_EQ(sshUsed, ssh->getUsed());
    if (useDsh) {
        EXPECT_EQ(dshUsed, dsh->getUsed());
    }
}

TEST_F(CommandContainerTest, givenCmdContainerSetToSbaTrackingWhenContainerIsInitializedThenSurfaceHeapDefaultValueIsUsed) {
    const size_t sshDefaultSize = 2 * HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState);
    auto &productHelper = pDevice->getProductHelper();
    auto &gfxCoreHelper = pDevice->getGfxCoreHelper();
    auto expectedSshSize = gfxCoreHelper.getDefaultSshSize(productHelper);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, sshDefaultSize, true, false);
    EXPECT_EQ(expectedSshSize, cmdContainer->defaultSshSize);

    cmdContainer = std::make_unique<MyMockCommandContainer>();
    cmdContainer->setStateBaseAddressTracking(true);
    cmdContainer->initialize(pDevice, nullptr, sshDefaultSize, true, false);
    EXPECT_EQ(2 * HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), cmdContainer->defaultSshSize);
}

HWTEST_F(CommandContainerTest,
         givenCmdContainerUsingPrimaryBatchBufferWhenCloseAndAllocateNextCommandBufferCalledThenNewCmdBufferAllocationCreatedAndChainedWithOldCmdBuffer) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    CommandContainer cmdContainer;
    cmdContainer.setUsingPrimaryBuffer(true);
    EXPECT_TRUE(cmdContainer.isUsingPrimaryBuffer());
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 1u);
    auto firstCmdBufferAllocation = cmdContainer.getCmdBufferAllocations()[0];

    cmdContainer.closeAndAllocateNextCommandBuffer();

    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 2u);
    auto chainedCmdBufferAllocation = cmdContainer.getCmdBufferAllocations()[1];
    auto bbStartGpuAddress = chainedCmdBufferAllocation->getGpuAddress();

    auto bbStart = genCmdCast<MI_BATCH_BUFFER_START *>(firstCmdBufferAllocation->getUnderlyingBuffer());
    ASSERT_NE(nullptr, bbStart);
    EXPECT_EQ(bbStartGpuAddress, bbStart->getBatchBufferStartAddress());
    EXPECT_EQ(MI_BATCH_BUFFER_START::SECOND_LEVEL_BATCH_BUFFER::SECOND_LEVEL_BATCH_BUFFER_FIRST_LEVEL_BATCH, bbStart->getSecondLevelBatchBuffer());

    size_t expectedEndSize = alignUp(sizeof(MI_BATCH_BUFFER_START), CommandContainer::minCmdBufferPtrAlign);
    cmdContainer.endAlignedPrimaryBuffer();

    void *endPtr = cmdContainer.getEndCmdPtr();
    uint64_t endGpuVa = cmdContainer.getEndCmdGpuAddress();
    size_t alignedSize = cmdContainer.getAlignedPrimarySize();

    EXPECT_EQ(chainedCmdBufferAllocation->getUnderlyingBuffer(), endPtr);
    EXPECT_EQ(chainedCmdBufferAllocation->getGpuAddress(), endGpuVa);
    EXPECT_EQ(expectedEndSize, alignedSize);
}

HWTEST_F(CommandContainerTest,
         givenCmdContainerUsingPrimaryBatchBufferWhenCloseAndAllocateMultipleCommandBuffersThenNewCmdBufferAllocationsCreatedAndChainedWithOldCmdBuffers) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    CommandContainer cmdContainer;
    cmdContainer.setUsingPrimaryBuffer(true);
    EXPECT_TRUE(cmdContainer.isUsingPrimaryBuffer());
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 1u);
    auto firstCmdBufferAllocation = cmdContainer.getCmdBufferAllocations()[0];

    size_t consumedSize = sizeof(int);
    cmdContainer.getCommandStream()->getSpace(consumedSize);
    size_t expectedEndSize = alignUp(sizeof(MI_BATCH_BUFFER_START) + consumedSize, CommandContainer::minCmdBufferPtrAlign);

    cmdContainer.closeAndAllocateNextCommandBuffer();

    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 2u);
    auto chainedCmdBufferAllocation = cmdContainer.getCmdBufferAllocations()[1];
    auto bbStartGpuAddress = chainedCmdBufferAllocation->getGpuAddress();

    auto bbStart = genCmdCast<MI_BATCH_BUFFER_START *>(ptrOffset(firstCmdBufferAllocation->getUnderlyingBuffer(), consumedSize));
    ASSERT_NE(nullptr, bbStart);
    EXPECT_EQ(bbStartGpuAddress, bbStart->getBatchBufferStartAddress());
    EXPECT_EQ(MI_BATCH_BUFFER_START::SECOND_LEVEL_BATCH_BUFFER::SECOND_LEVEL_BATCH_BUFFER_FIRST_LEVEL_BATCH, bbStart->getSecondLevelBatchBuffer());

    consumedSize *= 2;
    cmdContainer.getCommandStream()->getSpace(consumedSize);
    cmdContainer.closeAndAllocateNextCommandBuffer();

    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 3u);
    auto closingCmdBufferAllocation = cmdContainer.getCmdBufferAllocations()[2];

    bbStartGpuAddress = closingCmdBufferAllocation->getGpuAddress();

    bbStart = genCmdCast<MI_BATCH_BUFFER_START *>(ptrOffset(chainedCmdBufferAllocation->getUnderlyingBuffer(), consumedSize));
    ASSERT_NE(nullptr, bbStart);
    EXPECT_EQ(bbStartGpuAddress, bbStart->getBatchBufferStartAddress());
    EXPECT_EQ(MI_BATCH_BUFFER_START::SECOND_LEVEL_BATCH_BUFFER::SECOND_LEVEL_BATCH_BUFFER_FIRST_LEVEL_BATCH, bbStart->getSecondLevelBatchBuffer());

    consumedSize = alignUp(sizeof(MI_BATCH_BUFFER_START), CommandContainer::minCmdBufferPtrAlign) - sizeof(MI_BATCH_BUFFER_START);
    cmdContainer.getCommandStream()->getSpace(consumedSize);

    cmdContainer.endAlignedPrimaryBuffer();

    void *endPtr = cmdContainer.getEndCmdPtr();
    uint64_t endGpuVa = cmdContainer.getEndCmdGpuAddress();
    size_t alignedSize = cmdContainer.getAlignedPrimarySize();

    EXPECT_EQ(ptrOffset(closingCmdBufferAllocation->getUnderlyingBuffer(), consumedSize), endPtr);
    EXPECT_EQ(closingCmdBufferAllocation->getGpuAddress() + consumedSize, endGpuVa);
    EXPECT_EQ(expectedEndSize, alignedSize);
}

HWTEST_F(CommandContainerTest,
         givenCmdContainerUsingPrimaryBatchBufferWhenEndingPrimaryBufferAndFirstChainInUseThenProvideFirstChainBufferAlignedSize) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    CommandContainer cmdContainer;
    cmdContainer.setUsingPrimaryBuffer(true);
    EXPECT_TRUE(cmdContainer.isUsingPrimaryBuffer());
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 1u);
    auto firstCmdBufferAllocation = cmdContainer.getCmdBufferAllocations()[0];

    size_t consumedSize = 20;
    cmdContainer.getCommandStream()->getSpace(consumedSize);

    size_t expectedEndSize = alignUp(sizeof(MI_BATCH_BUFFER_START) + consumedSize, CommandContainer::minCmdBufferPtrAlign);
    void *expectedEndPtr = ptrOffset(firstCmdBufferAllocation->getUnderlyingBuffer(), consumedSize);
    uint64_t expectedEndGpuVa = firstCmdBufferAllocation->getGpuAddress() + consumedSize;

    cmdContainer.endAlignedPrimaryBuffer();

    void *endPtr = cmdContainer.getEndCmdPtr();
    uint64_t endGpuVa = cmdContainer.getEndCmdGpuAddress();
    size_t alignedSize = cmdContainer.getAlignedPrimarySize();

    EXPECT_EQ(expectedEndPtr, endPtr);
    EXPECT_EQ(expectedEndGpuVa, endGpuVa);
    EXPECT_EQ(expectedEndSize, alignedSize);

    cmdContainer.reset();
    EXPECT_EQ(nullptr, cmdContainer.getEndCmdPtr());
    EXPECT_EQ(0u, cmdContainer.getEndCmdGpuAddress());
    EXPECT_EQ(0u, cmdContainer.getAlignedPrimarySize());
}

HWTEST_F(CommandContainerTest,
         givenCmdContainerUsingPrimaryBatchBufferWhenEndingPrimaryBufferWhenSecondChainInUseThenProvideFirstChainBufferAlignedSize) {
    using MI_BATCH_BUFFER_START = typename FamilyType::MI_BATCH_BUFFER_START;

    CommandContainer cmdContainer;
    cmdContainer.setUsingPrimaryBuffer(true);
    EXPECT_TRUE(cmdContainer.isUsingPrimaryBuffer());
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 1u);

    size_t consumedSize = 28;
    cmdContainer.getCommandStream()->getSpace(consumedSize);
    void *bbStartSpace = ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), consumedSize);
    size_t expectedEndSize = alignUp(sizeof(MI_BATCH_BUFFER_START) + consumedSize, CommandContainer::minCmdBufferPtrAlign);

    cmdContainer.closeAndAllocateNextCommandBuffer();
    ASSERT_EQ(cmdContainer.getCmdBufferAllocations().size(), 2u);
    auto secondCmdBufferAllocation = cmdContainer.getCmdBufferAllocations()[1];

    auto bbStart = genCmdCast<MI_BATCH_BUFFER_START *>(bbStartSpace);
    ASSERT_NE(nullptr, bbStart);
    EXPECT_EQ(secondCmdBufferAllocation->getGpuAddress(), bbStart->getBatchBufferStartAddress());
    EXPECT_EQ(MI_BATCH_BUFFER_START::SECOND_LEVEL_BATCH_BUFFER::SECOND_LEVEL_BATCH_BUFFER_FIRST_LEVEL_BATCH, bbStart->getSecondLevelBatchBuffer());

    consumedSize = 64;
    cmdContainer.getCommandStream()->getSpace(consumedSize);

    void *expectedEndPtr = ptrOffset(secondCmdBufferAllocation->getUnderlyingBuffer(), consumedSize);
    uint64_t expectedEndGpuVa = secondCmdBufferAllocation->getGpuAddress() + consumedSize;
    cmdContainer.endAlignedPrimaryBuffer();

    void *endPtr = cmdContainer.getEndCmdPtr();
    uint64_t endGpuVa = cmdContainer.getEndCmdGpuAddress();
    size_t alignedSize = cmdContainer.getAlignedPrimarySize();

    EXPECT_EQ(expectedEndPtr, endPtr);
    EXPECT_EQ(expectedEndGpuVa, endGpuVa);
    EXPECT_EQ(expectedEndSize, alignedSize);

    cmdContainer.reset();
    EXPECT_EQ(nullptr, cmdContainer.getEndCmdPtr());
    EXPECT_EQ(0u, cmdContainer.getEndCmdGpuAddress());
    EXPECT_EQ(0u, cmdContainer.getAlignedPrimarySize());
}

TEST_F(CommandContainerTest, givenCmdContainerWhenImmediateCmdListCsrIsSetThenCommandStreamHasCmdContainerSetToNullptr) {
    CommandContainer cmdContainer;
    cmdContainer.setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    EXPECT_EQ(cmdContainer.getCommandStream()->getCmdContainer(), nullptr);
}

TEST_F(CommandContainerTest, givenCmdContainerWithImmediateCsrWhenCreatingSecondaryCmdBufferThenSecondaryStreamHasCmdContainerSetToNullptr) {
    MyMockCommandContainer cmdContainer;
    cmdContainer.setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    constexpr bool createSecondary = true;
    cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, createSecondary);
    ASSERT_NE(nullptr, cmdContainer.secondaryCommandStreamForImmediateCmdList.get());
    EXPECT_EQ(cmdContainer.secondaryCommandStreamForImmediateCmdList->getCmdContainer(), nullptr);
}

TEST_F(CommandContainerTest, givenCmdContainerWhenOldHeapIsStoredAndResetContainerThenUseStorageForReuseForStoredHeap) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);

    MyMockCommandContainer cmdContainer;

    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);
    auto &deallocationList = cmdContainer.getDeallocationContainer();

    EXPECT_EQ(0u, deallocationList.size());
    auto ioh = cmdContainer.getIndirectHeap(NEO::HeapType::indirectObject);
    auto iohOldAllocation = ioh->getGraphicsAllocation();

    ioh->getSpace(ioh->getAvailableSpace());
    cmdContainer.getHeapWithRequiredSizeAndAlignment(NEO::HeapType::indirectObject, 64, 1);
    EXPECT_EQ(1u, deallocationList.size());
    auto iohAllocIt = std::find(deallocationList.begin(),
                                deallocationList.end(),
                                iohOldAllocation);
    EXPECT_NE(deallocationList.end(), iohAllocIt);

    cmdContainer.reset();
    EXPECT_EQ(0u, deallocationList.size());

    auto internalStorage = pDevice->getDefaultEngine().commandStreamReceiver->getInternalAllocationStorage();

    auto &productHelper = pDevice->getProductHelper();
    bool usePoolAllocator = InternalHeapPoolTraits::isEnabled(productHelper);
    if (usePoolAllocator) {
        auto iohReusedAllocation = internalStorage->obtainReusableAllocation(iohOldAllocation->getUnderlyingBufferSize(),
                                                                             iohOldAllocation->getAllocationType())
                                       .release();
        EXPECT_EQ(nullptr, iohReusedAllocation);
    } else {
        auto iohReusedAllocation = internalStorage->obtainReusableAllocation(iohOldAllocation->getUnderlyingBufferSize(),
                                                                             iohOldAllocation->getAllocationType())
                                       .release();
        EXPECT_EQ(iohOldAllocation, iohReusedAllocation);
        pDevice->getMemoryManager()->freeGraphicsMemory(iohReusedAllocation);
    }

    auto ssh = cmdContainer.getIndirectHeap(NEO::HeapType::surfaceState);
    auto sshOldAllocation = ssh->getGraphicsAllocation();

    ssh->getSpace(ssh->getAvailableSpace());
    cmdContainer.getHeapWithRequiredSizeAndAlignment(NEO::HeapType::surfaceState, 64, 1);
    EXPECT_EQ(1u, deallocationList.size());
    auto sshAllocIt = std::find(deallocationList.begin(),
                                deallocationList.end(),
                                sshOldAllocation);
    EXPECT_NE(deallocationList.end(), sshAllocIt);

    auto sshOldBufferSize = sshOldAllocation->getUnderlyingBufferSize();
    auto sshOldAllocType = sshOldAllocation->getAllocationType();

    cmdContainer.reset();
    EXPECT_EQ(0u, deallocationList.size());

    usePoolAllocator = LinearStreamPoolTraits::isEnabled(productHelper);
    if (usePoolAllocator) {
        auto sshReusedAllocation = internalStorage->obtainReusableAllocation(sshOldBufferSize, sshOldAllocType).release();
        EXPECT_EQ(nullptr, sshReusedAllocation);
    } else {
        auto sshReusedAllocation = internalStorage->obtainReusableAllocation(sshOldBufferSize, sshOldAllocType).release();
        EXPECT_EQ(sshOldAllocation, sshReusedAllocation);
        pDevice->getMemoryManager()->freeGraphicsMemory(sshReusedAllocation);
    }
}

TEST_F(CommandContainerTest, givenCmdContainerWhenNonHeapIsStoredAndResetContainerThenNonHeapAllocationIsNotStoredForReuse) {
    MyMockCommandContainer cmdContainer;

    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);
    auto &deallocationList = cmdContainer.getDeallocationContainer();
    EXPECT_EQ(0u, deallocationList.size());

    constexpr size_t mockBufferSize = 64;
    uint8_t mockBuffer[mockBufferSize];
    MockGraphicsAllocation otherAllocation(mockBuffer, mockBufferSize);
    GraphicsAllocation *nonHeapAllocation = &otherAllocation;
    deallocationList.push_back(nonHeapAllocation);

    cmdContainer.reset();

    auto internalStorage = pDevice->getDefaultEngine().commandStreamReceiver->getInternalAllocationStorage();
    auto reusedAllocation = internalStorage->obtainReusableAllocation(nonHeapAllocation->getUnderlyingBufferSize(),
                                                                      nonHeapAllocation->getAllocationType())
                                .release();
    EXPECT_EQ(nullptr, reusedAllocation);
}

TEST_F(CommandContainerTest, givenHeaplessCmdContainerWhenResetContainerThenNoHeapInStorageForReuse) {
    MyMockCommandContainer cmdContainer;

    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);
    auto &deallocationList = cmdContainer.getDeallocationContainer();

    EXPECT_EQ(0u, deallocationList.size());

    cmdContainer.reset();
    EXPECT_EQ(0u, deallocationList.size());
}

TEST_F(CommandContainerTest, givenInitializedContainerWhenSearchedAddressIsWithinCommandStreamThenReturnCommandStreamCpuBase) {
    MyMockCommandContainer cmdContainer;

    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);

    void *cmdBuffer = ptrOffset(cmdContainer.getCommandStream()->getCpuBase(), 0x100);
    void *cpuBase = cmdContainer.findCpuBaseForCmdBufferAddress(cmdBuffer);
    EXPECT_EQ(cmdContainer.getCommandStream()->getCpuBase(), cpuBase);
}

TEST_F(CommandContainerTest, givenInitializedContainerWithTwoCommandBuffersWhenSearchedAddressIsWithinOldCommandBufferThenReturnOldCommandBufferCpuBase) {
    MyMockCommandContainer cmdContainer;

    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);

    void *expectedCpuBase = cmdContainer.getCommandStream()->getCpuBase();
    void *cmdBuffer = ptrOffset(expectedCpuBase, 0x200);
    cmdContainer.allocateNextCommandBuffer();
    EXPECT_NE(expectedCpuBase, cmdContainer.getCommandStream()->getCpuBase());

    void *cpuBase = cmdContainer.findCpuBaseForCmdBufferAddress(cmdBuffer);
    EXPECT_EQ(expectedCpuBase, cpuBase);
}

TEST_F(CommandContainerTest, givenOldCommandBufferLargerThanDefaultWhenSearchedAddressIsBeyondDefaultUsableSpaceThenReturnOldCommandBufferCpuBase) {
    MyMockCommandContainer cmdContainer;
    ASSERT_EQ(CommandContainer::ErrorCode::success, cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false));

    const size_t defaultUsableSize = cmdContainer.getCommandStream()->getMaxAvailableSpace();
    auto largeAlloc = cmdContainer.allocateCommandBuffer(false, 2 * defaultUsableSize);
    ASSERT_NE(nullptr, largeAlloc);
    cmdContainer.getCmdBufferAllocations().push_back(largeAlloc);
    cmdContainer.setCmdBuffer(largeAlloc);
    cmdContainer.allocateNextCommandBuffer();

    void *expectedCpuBase = largeAlloc->getUnderlyingBuffer();
    void *cmdBuffer = ptrOffset(expectedCpuBase, defaultUsableSize + 0x100);
    EXPECT_EQ(expectedCpuBase, cmdContainer.findCpuBaseForCmdBufferAddress(cmdBuffer));
}

TEST_F(CommandContainerTest, givenInitializedContainerWhenSearchedAddressIsOutsideCommandStreamThenReturnNullptr) {
    MyMockCommandContainer cmdContainer;

    auto status = cmdContainer.initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    EXPECT_EQ(CommandContainer::ErrorCode::success, status);
    cmdContainer.allocateNextCommandBuffer();

    void *cmdBuffer = reinterpret_cast<void *>(0x1);
    void *cpuBase = cmdContainer.findCpuBaseForCmdBufferAddress(cmdBuffer);
    EXPECT_EQ(nullptr, cpuBase);

    cmdBuffer = reinterpret_cast<void *>(std::numeric_limits<uintptr_t>::max());
    cpuBase = cmdContainer.findCpuBaseForCmdBufferAddress(cmdBuffer);
    EXPECT_EQ(nullptr, cpuBase);
}

TEST_F(CommandContainerTest, givenIndirectHeapInDeallocationContainerWhenSearchedAddressIsWithinOldIndirectHeapThenReturnThatAllocation) {
    std::unique_ptr<CommandContainer> cmdContainer(new CommandContainer());
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto currentIndirectHeapAllocation = cmdContainer->getIndirectHeapAllocation(HeapType::indirectObject);
    ASSERT_NE(nullptr, currentIndirectHeapAllocation);
    EXPECT_EQ(currentIndirectHeapAllocation, cmdContainer->findGraphicsAllocationForCpuAddress(currentIndirectHeapAllocation->getUnderlyingBuffer()));

    uint8_t oldIndirectHeapStorage[256] = {};
    constexpr uint64_t oldIndirectHeapGpuAddress = 0x1234000u;
    MockGraphicsAllocation oldIndirectHeapAllocation(oldIndirectHeapStorage, oldIndirectHeapGpuAddress, sizeof(oldIndirectHeapStorage));
    cmdContainer->getDeallocationContainer().push_back(&oldIndirectHeapAllocation);

    void *addressWithinOldHeap = ptrOffset(oldIndirectHeapStorage, 0x40);
    EXPECT_EQ(&oldIndirectHeapAllocation, cmdContainer->findGraphicsAllocationForCpuAddress(addressWithinOldHeap));

    void *addressOutsideAnyAllocation = reinterpret_cast<void *>(std::numeric_limits<uintptr_t>::max());
    EXPECT_EQ(nullptr, cmdContainer->findGraphicsAllocationForCpuAddress(addressOutsideAnyAllocation));

    cmdContainer->getDeallocationContainer().clear();
}

TEST_F(CommandContainerTest, givenPoolAllocatorEnabledWhenAllocatingCommandBufferThenViewAllocationIsReturned) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(1);

    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto &cmdBufferAllocations = cmdContainer->getCmdBufferAllocations();
    ASSERT_EQ(1u, cmdBufferAllocations.size());

    auto cmdBufferAllocation = cmdBufferAllocations[0];
    EXPECT_TRUE(cmdBufferAllocation->isView());
    EXPECT_NE(nullptr, cmdBufferAllocation->getParentAllocation());

    auto &poolAllocator = pDevice->getCommandBufferPoolAllocator();
    EXPECT_TRUE(poolAllocator.isPoolBuffer(cmdBufferAllocation->getParentAllocation()));
}

TEST_F(CommandContainerTest, givenPoolAllocatorEnabledWhenCommandBufferAddedToResidencyThenViewIsInResidencyContainer) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(1);

    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto &cmdBufferAllocations = cmdContainer->getCmdBufferAllocations();
    ASSERT_EQ(1u, cmdBufferAllocations.size());

    auto cmdBufferAllocation = cmdBufferAllocations[0];
    ASSERT_TRUE(cmdBufferAllocation->isView());

    auto parentAllocation = cmdBufferAllocation->getParentAllocation();
    auto &residencyContainer = cmdContainer->getResidencyContainer();

    bool viewFoundInResidency = std::find(residencyContainer.begin(), residencyContainer.end(), cmdBufferAllocation) != residencyContainer.end();
    EXPECT_TRUE(viewFoundInResidency);

    bool parentFoundInResidency = std::find(residencyContainer.begin(), residencyContainer.end(), parentAllocation) != residencyContainer.end();
    EXPECT_FALSE(parentFoundInResidency);
}

TEST_F(CommandContainerTest, givenPoolAllocatorEnabledWhenContainerIsResetThenPoolBuffersAreFreedToPoolNotToReusableList) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(1);

    AllocationsList allocList;
    auto cmdContainer = std::make_unique<CommandContainer>();
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto &cmdBufferAllocations = cmdContainer->getCmdBufferAllocations();
    ASSERT_EQ(1u, cmdBufferAllocations.size());
    ASSERT_TRUE(cmdBufferAllocations[0]->isView());

    cmdContainer->allocateNextCommandBuffer();
    ASSERT_EQ(2u, cmdBufferAllocations.size());
    ASSERT_TRUE(cmdBufferAllocations[1]->isView());

    cmdContainer->reset();

    EXPECT_EQ(1u, cmdBufferAllocations.size());
    EXPECT_TRUE(allocList.peekIsEmpty());
}

HWTEST_F(CommandContainerTest, givenPoolAllocatorEnabledWhenAddCurrentCommandBufferToReusableAllocationListThenPoolBufferIsFreedToPoolNotToReusableList) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(1);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(&csr);
    cmdContainer->immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    auto &cmdBufferAllocations = cmdContainer->getCmdBufferAllocations();
    ASSERT_EQ(1u, cmdBufferAllocations.size());
    ASSERT_TRUE(cmdBufferAllocations[0]->isView());

    auto viewAllocation = cmdBufferAllocations[0];
    auto &residencyContainer = cmdContainer->getResidencyContainer();
    bool viewInResidencyBefore = std::find(residencyContainer.begin(), residencyContainer.end(), viewAllocation) != residencyContainer.end();
    EXPECT_TRUE(viewInResidencyBefore);

    cmdContainer->addCurrentCommandBufferToReusableAllocationList();

    EXPECT_EQ(0u, cmdBufferAllocations.size());
    EXPECT_TRUE(cmdContainer->immediateReusableAllocationList->peekIsEmpty());

    bool viewInResidencyAfter = std::find(residencyContainer.begin(), residencyContainer.end(), viewAllocation) != residencyContainer.end();
    EXPECT_FALSE(viewInResidencyAfter);
}

HWTEST_F(CommandContainerTest, givenCommandBufferPoolAndImmediateCmdListWhenCurrentCommandBufferIsRetiredThenItsViewIsReleasedOnlyAfterItsTaskCountIsCompleted) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(1);

    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();
    csr.callFlushTagUpdate = false;
    *csr.tagAddress = 0u;
    *csr.ucTagAddress = 0u;
    const auto retiredTaskCount = csr.peekTaskCount() + 1;

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    AllocationsList allocList;
    cmdContainer->setImmediateCmdListCsr(&csr);
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    auto retiredCmdBuffer = cmdContainer->getCommandStream()->getGraphicsAllocation();
    ASSERT_TRUE(retiredCmdBuffer->isView());

    cmdContainer->addCurrentCommandBufferToReusableAllocationList();

    auto &deferredChunks = static_cast<WhiteboxCommandBufferPoolAllocator &>(pDevice->getCommandBufferPoolAllocator()).deferredChunks;
    ASSERT_EQ(1u, deferredChunks.size());
    EXPECT_EQ(retiredCmdBuffer, deferredChunks[0].view);
    auto &snapshot = deferredChunks[0].snapshot;
    auto csrEntry = std::find_if(snapshot.begin(), snapshot.end(), [&csr](const auto &entry) { return entry.first == &csr; });
    ASSERT_NE(snapshot.end(), csrEntry);
    EXPECT_EQ(retiredTaskCount, csrEntry->second);

    auto busyCmdBuffer = cmdContainer->allocateCommandBuffer(false);
    ASSERT_NE(nullptr, busyCmdBuffer);
    cmdContainer->getCmdBufferAllocations().push_back(busyCmdBuffer);
    cmdContainer->setCmdBuffer(busyCmdBuffer);
    EXPECT_EQ(1u, deferredChunks.size());

    *csr.tagAddress = retiredTaskCount;
    auto nextCmdBuffer = cmdContainer->allocateCommandBuffer(false);
    ASSERT_NE(nullptr, nextCmdBuffer);
    cmdContainer->getCmdBufferAllocations().push_back(nextCmdBuffer);
    EXPECT_TRUE(deferredChunks.empty());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenInternalHeapPoolAllocatorEnabledWhenGrowingIohThenOldPoolViewStaysResidentUntilResidencyContainerIsCleared) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(1);
    debugManager.flags.ForceDefaultHeapSize.set(64);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(&csr);

    auto ioh = cmdContainer->getIndirectHeap(HeapType::indirectObject);
    ASSERT_NE(nullptr, ioh);

    auto oldIohAllocation = ioh->getGraphicsAllocation();
    ASSERT_NE(nullptr, oldIohAllocation);
    ASSERT_TRUE(oldIohAllocation->isView());
    ASSERT_NE(nullptr, oldIohAllocation->getParentAllocation());
    EXPECT_TRUE(pDevice->getInternalHeapPoolAllocator().isPoolBuffer(oldIohAllocation->getParentAllocation()));

    auto &residencyContainer = cmdContainer->getResidencyContainer();
    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), oldIohAllocation));

    ioh->getSpace(ioh->getAvailableSpace());
    cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::indirectObject, 64, 1);

    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), oldIohAllocation));

    cmdContainer->clearResidencyContainer();
    EXPECT_TRUE(residencyContainer.empty());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenInternalHeapPoolAllocatorEnabledAndIohLargerThanPoolThresholdWhenGrowingIohThenStandaloneAllocationStaysInResidency) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(1);
    debugManager.flags.ForceDefaultHeapSize.set(4096);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(&csr);

    auto ioh = cmdContainer->getIndirectHeap(HeapType::indirectObject);
    ASSERT_NE(nullptr, ioh);

    auto oldIohAllocation = ioh->getGraphicsAllocation();
    ASSERT_NE(nullptr, oldIohAllocation);
    ASSERT_FALSE(oldIohAllocation->isView());

    auto &residencyContainer = cmdContainer->getResidencyContainer();
    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), oldIohAllocation));

    ioh->getSpace(ioh->getAvailableSpace());
    cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::indirectObject, 64, 1);

    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), oldIohAllocation));

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenInternalHeapPoolAllocatorDisabledWhenGrowingIohThenOldAllocationStaysInResidency) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableInternalHeapPoolAllocator.set(0);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(&csr);

    auto ioh = cmdContainer->getIndirectHeap(HeapType::indirectObject);
    ASSERT_NE(nullptr, ioh);

    auto oldIohAllocation = ioh->getGraphicsAllocation();
    ASSERT_NE(nullptr, oldIohAllocation);
    ASSERT_FALSE(oldIohAllocation->isView());

    auto &residencyContainer = cmdContainer->getResidencyContainer();
    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), oldIohAllocation));

    ioh->getSpace(ioh->getAvailableSpace());
    cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::indirectObject, 64, 1);

    EXPECT_NE(residencyContainer.end(), std::find(residencyContainer.begin(), residencyContainer.end(), oldIohAllocation));

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenUnusedCommandBufferWhenReusingThenFastPathReturnsImmediately) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->setImmediateCmdListCsr(&csr);
    cmdContainer->immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    auto cmdBufferAllocation = cmdContainer->getCmdBufferAllocations()[0];
    cmdBufferAllocation->updateTaskCount(GraphicsAllocation::objectNotUsed, csr.getOsContext().getContextId());

    cmdContainer->addCurrentCommandBufferToReusableAllocationList();

    auto reusedBuffer = cmdContainer->reuseExistingCmdBuffer();
    EXPECT_NE(reusedBuffer, nullptr);
    EXPECT_EQ(reusedBuffer, cmdBufferAllocation);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

HWTEST_F(CommandContainerTest, givenUsedCommandBufferWhenReusingThenSlowPathChecksTagAddress) {
    DebugManagerStateRestore restore;
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);

    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto &csr = pDevice->getUltCommandStreamReceiver<FamilyType>();

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), false, false);
    cmdContainer->setImmediateCmdListCsr(&csr);
    cmdContainer->immediateReusableAllocationList = std::make_unique<NEO::AllocationsList>();

    auto cmdBufferAllocation = cmdContainer->getCmdBufferAllocations()[0];
    cmdBufferAllocation->updateTaskCount(1u, csr.getOsContext().getContextId());

    auto tagAddress = csr.getTagAddress();
    if (tagAddress) {
        *tagAddress = 1u;
    }

    cmdContainer->addCurrentCommandBufferToReusableAllocationList();

    auto reusedBuffer = cmdContainer->reuseExistingCmdBuffer();
    EXPECT_NE(reusedBuffer, nullptr);
    EXPECT_EQ(reusedBuffer, cmdBufferAllocation);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenPooledAllocationWhenReleasingHeapThenAllocationIsFreedFromOperationsHandler) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.SetAmountOfReusableAllocations.set(1);
    debugManager.flags.EnableCommandBufferPoolAllocator.set(0);
    debugManager.flags.EnableLinearStreamPoolAllocator.set(0);
    debugManager.flags.EnableInternalHeapPoolAllocator.set(1);
    debugManager.flags.ForceDefaultHeapSize.set(64);
    auto cmdContainer = std::make_unique<MyMockCommandContainer>();
    auto csr = pDevice->getDefaultEngine().commandStreamReceiver;
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->setImmediateCmdListCsr(csr);

    auto memoryOperationsInterface = reinterpret_cast<MockMemoryOperations *>(pDevice->getExecutionEnvironment()->rootDeviceEnvironments[pDevice->getRootDeviceIndex()]->memoryOperationsInterface.get());
    memoryOperationsInterface->captureGfxAllocationsForMakeResident = true;

    auto allocPtr = cmdContainer->getIndirectHeap(HeapType::indirectObject)->getGraphicsAllocation();

    memoryOperationsInterface->makeResident(pDevice, std::span<GraphicsAllocation *>(&allocPtr, 1), false, false);

    EXPECT_EQ(1u, memoryOperationsInterface->gfxAllocationsForMakeResident.size());
    cmdContainer.reset();
    EXPECT_EQ(1, memoryOperationsInterface->freeCalledCount);
    EXPECT_EQ(0u, memoryOperationsInterface->gfxAllocationsForMakeResident.size());
    allocList.freeAllGraphicsAllocations(pDevice);
}

struct MockContainerIOHCache : public CommandContainer {
    using CommandContainer::allocationIndirectHeaps;
    using CommandContainer::extractCommonThreadData;
    using CommandContainer::heapHelper;
    using CommandContainer::indirectHeaps;
    using CommandContainer::threadDataMap;
};

TEST_F(CommandContainerTest, givenIOHCacheEnabledWhenNoDataCachedThenTryGetCachedIohOffsetReturnsNullopt) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    const uint8_t ctd[] = {1, 2, 3, 4};
    const uint8_t ptd[] = {5, 6, 7, 8};

    auto result = cmdContainer->getCachedIohOffset(12345u, {ctd, sizeof(ctd)}, {ptd, sizeof(ptd)});
    EXPECT_FALSE(result.has_value());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenIOHCacheEnabledWhenThreadDataRegisteredAndExtractedThenTryGetCachedIohOffsetReturnsOffset) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    const uint8_t ctd[] = {1, 2, 3, 4};
    const uint8_t ptd[] = {5, 6, 7, 8};
    auto hash = ThreadDataHash::computeThreadDataHash({ctd, sizeof(ctd)}, {ptd, sizeof(ptd)});

    cmdContainer->registerThreadData(hash, {ctd, sizeof(ctd)}, {ptd, sizeof(ptd)});

    auto residencyBefore = cmdContainer->getResidencyContainer().size();
    cmdContainer->extractCommonThreadData();

    auto result = cmdContainer->getCachedIohOffset(hash, {ctd, sizeof(ctd)}, {ptd, sizeof(ptd)});
    EXPECT_TRUE(result.has_value());

    auto storageAlloc = cmdContainer->getThreadDataMapStorage()->getGraphicsAllocation();
    ASSERT_NE(nullptr, storageAlloc);
    auto &residency = cmdContainer->getResidencyContainer();
    EXPECT_GT(residency.size(), residencyBefore);
    EXPECT_NE(std::find(residency.begin(), residency.end(), storageAlloc), residency.end());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenIOHCacheEnabledWhenSurfaceStateHeapExhaustedThenCommonThreadDataNotExtracted) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    const uint8_t data[] = {1, 2, 3, 4};
    auto hash = ThreadDataHash::computeThreadDataHash({data, sizeof(data)}, {});
    cmdContainer->registerThreadData(hash, {data, sizeof(data)}, {});

    auto ssh = cmdContainer->getIndirectHeap(HeapType::surfaceState);
    ASSERT_NE(nullptr, ssh);
    auto sshAllocBefore = ssh->getGraphicsAllocation();
    ssh->getSpace(ssh->getMaxAvailableSpace());
    cmdContainer->getHeapWithRequiredSizeAndAlignment(HeapType::surfaceState, 1024, 1024);

    EXPECT_NE(sshAllocBefore, cmdContainer->getIndirectHeap(HeapType::surfaceState)->getGraphicsAllocation());
    EXPECT_FALSE(cmdContainer->getCachedIohOffset(hash, {data, sizeof(data)}, {}).has_value());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenIOHCacheEnabledWhenTwoDifferentThreadDataShareSameHashThenGetCachedIohOffsetReturnsCorrectOffset) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    // Simulate a hash collision: two different data items sharing the same hash
    constexpr uint64_t collisionHash = 42u;

    const uint8_t combinedA[] = {1, 2, 3, 4};
    const uint8_t combinedB[] = {5, 6, 7, 8};

    cmdContainer->registerThreadData(collisionHash, {combinedA, sizeof(combinedA)}, {});
    cmdContainer->extractCommonThreadData();

    cmdContainer->registerThreadData(collisionHash, {combinedB, sizeof(combinedB)}, {});
    cmdContainer->extractCommonThreadData();

    const uint8_t ctdA[] = {1, 2};
    const uint8_t ptdA[] = {3, 4};
    const uint8_t ctdB[] = {5, 6};
    const uint8_t ptdB[] = {7, 8};

    auto resultA = cmdContainer->getCachedIohOffset(collisionHash, {ctdA, sizeof(ctdA)}, {ptdA, sizeof(ptdA)});
    auto resultB = cmdContainer->getCachedIohOffset(collisionHash, {ctdB, sizeof(ctdB)}, {ptdB, sizeof(ptdB)});

    EXPECT_TRUE(resultA.has_value());
    EXPECT_TRUE(resultB.has_value());
    EXPECT_NE(*resultA, *resultB);

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenIOHCacheEnabledWhenMakeThreadDataCacheResidentThenAllocationMadeResident) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    const uint8_t data[] = {1, 2, 3, 4};
    cmdContainer->registerThreadData(42u, {data, sizeof(data)}, {});
    cmdContainer->extractCommonThreadData();

    auto expectedAlloc = cmdContainer->getThreadDataMapStorage()->getGraphicsAllocation();
    ASSERT_NE(nullptr, expectedAlloc);

    cmdContainer->clearResidencyContainer();
    auto residencyBefore = cmdContainer->getResidencyContainer().size();
    cmdContainer->makeThreadDataMapResident();
    auto &residency = cmdContainer->getResidencyContainer();
    EXPECT_GT(residency.size(), residencyBefore);
    EXPECT_NE(std::find(residency.begin(), residency.end(), expectedAlloc), residency.end());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenIOHCacheEnabledWhenMakeThreadDataCacheResidentWithEmptyStorageThenResidencyContainerNotChanged) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);

    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto residencyBefore = cmdContainer->getResidencyContainer().size();

    // No data inserted, storage has no allocation
    cmdContainer->makeThreadDataMapResident();
    EXPECT_EQ(residencyBefore, cmdContainer->getResidencyContainer().size());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenThreadDataMapWhenStorageHasSpaceThenPreviousEntriesRetainedAfterInsert) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->threadDataMap = std::make_unique<ThreadDataMap>(
        cmdContainer->heapHelper.get(), pDevice->getRootDeviceIndex(), MemoryConstants::cacheLineSize);

    const uint8_t data1[] = {1, 2, 3};
    auto hash1 = ThreadDataHash::computeThreadDataHash({data1, sizeof(data1)}, {});
    cmdContainer->registerThreadData(hash1, {data1, sizeof(data1)}, {});
    cmdContainer->extractCommonThreadData();
    ASSERT_TRUE(cmdContainer->getCachedIohOffset(hash1, {data1, sizeof(data1)}, {}).has_value());

    const uint8_t data2[] = {4, 5, 6, 7};
    auto hash2 = ThreadDataHash::computeThreadDataHash({data2, sizeof(data2)}, {});
    cmdContainer->registerThreadData(hash2, {data2, sizeof(data2)}, {});
    cmdContainer->extractCommonThreadData();

    EXPECT_TRUE(cmdContainer->getCachedIohOffset(hash1, {data1, sizeof(data1)}, {}).has_value());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenIOHCacheEnabledWhenTrackerIsEmptyThenExtractCommonThreadDataDoesNotStoreAnyData) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    cmdContainer->extractCommonThreadData();

    const uint8_t data[] = {1, 2, 3, 4};
    auto hash = ThreadDataHash::computeThreadDataHash({data, sizeof(data)}, {});
    EXPECT_FALSE(cmdContainer->getCachedIohOffset(hash, {data, sizeof(data)}, {}).has_value());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenThreadDataMapWhenStorageExhaustedThenReallocateCalledAndMapCleared) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->threadDataMap = std::make_unique<ThreadDataMap>(
        cmdContainer->heapHelper.get(), pDevice->getRootDeviceIndex(), MemoryConstants::cacheLineSize);

    const uint8_t data1[] = {1, 2, 3};
    auto hash1 = ThreadDataHash::computeThreadDataHash({data1, sizeof(data1)}, {});
    cmdContainer->registerThreadData(hash1, {data1, sizeof(data1)}, {});
    cmdContainer->extractCommonThreadData();
    ASSERT_TRUE(cmdContainer->getCachedIohOffset(hash1, {data1, sizeof(data1)}, {}).has_value());

    alignas(MemoryConstants::cacheLineSize) uint8_t tinyBuf[1]{};
    cmdContainer->getThreadDataMapStorage()->replaceBuffer(tinyBuf, sizeof(tinyBuf));

    const uint8_t data2[] = {4, 5, 6, 7, 8, 9, 10, 11};
    auto hash2 = ThreadDataHash::computeThreadDataHash({data2, sizeof(data2)}, {});
    cmdContainer->registerThreadData(hash2, {data2, sizeof(data2)}, {});
    cmdContainer->extractCommonThreadData();

    EXPECT_FALSE(cmdContainer->getCachedIohOffset(hash1, {data1, sizeof(data1)}, {}).has_value());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}

TEST_F(CommandContainerTest, givenCachedThreadDataWhenFindCalledWithMismatchedDataThenNulloptReturned) {
    auto cmdContainer = std::make_unique<MockContainerIOHCache>();
    cmdContainer->setImmediateCmdListCsr(pDevice->getDefaultEngine().commandStreamReceiver);
    AllocationsList allocList;
    cmdContainer->initialize(pDevice, &allocList, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);
    cmdContainer->threadDataMap = std::make_unique<ThreadDataMap>(
        cmdContainer->heapHelper.get(), pDevice->getRootDeviceIndex(), MemoryConstants::cacheLineSize);

    const uint8_t ctd[] = {1, 2, 3, 4};
    const uint8_t ptd[] = {5, 6, 7, 8};
    auto hash = ThreadDataHash::computeThreadDataHash({ctd, sizeof(ctd)}, {ptd, sizeof(ptd)});

    cmdContainer->registerThreadData(hash, {ctd, sizeof(ctd)}, {ptd, sizeof(ptd)});
    cmdContainer->extractCommonThreadData();

    EXPECT_TRUE(cmdContainer->getCachedIohOffset(hash, {ctd, sizeof(ctd)}, {ptd, sizeof(ptd)}).has_value());

    EXPECT_FALSE(cmdContainer->getCachedIohOffset(hash, {ctd, 3}, {ptd, sizeof(ptd)}).has_value());

    const uint8_t wrongCtd[] = {9, 2, 3, 4};
    EXPECT_FALSE(cmdContainer->getCachedIohOffset(hash, {wrongCtd, sizeof(wrongCtd)}, {ptd, sizeof(ptd)}).has_value());

    const uint8_t wrongPtd[] = {5, 6, 7, 9};
    EXPECT_FALSE(cmdContainer->getCachedIohOffset(hash, {ctd, sizeof(ctd)}, {wrongPtd, sizeof(wrongPtd)}).has_value());

    cmdContainer.reset();
    allocList.freeAllGraphicsAllocations(pDevice);
}
