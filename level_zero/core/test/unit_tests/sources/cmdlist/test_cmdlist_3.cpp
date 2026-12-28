/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/encode_surface_state.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/tag_allocator.h"
#include "shared/test/common/cmd_parse/gen_cmd_parse.h"
#include "shared/test/common/helpers/unit_test_helper.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_allocations_list.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/image/image_hw.h"
#include "level_zero/core/test/unit_tests/fixtures/cmdlist_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"
#include "level_zero/core/test/unit_tests/mocks/mock_event.h"

#include "test_traits_common.h"

using namespace NEO;

namespace L0 {
namespace ult {
using CommandListCreateTests = Test<CommandListCreateFixture>;

struct MemoryManagerCommandListCreateNegativeTest : public NEO::MockMemoryManager {
    MemoryManagerCommandListCreateNegativeTest(NEO::ExecutionEnvironment &executionEnvironment) : NEO::MockMemoryManager(const_cast<NEO::ExecutionEnvironment &>(executionEnvironment)) {}
    NEO::GraphicsAllocation *allocateGraphicsMemoryWithProperties(const NEO::AllocationProperties &properties) override {
        if (forceFailureInPrimaryAllocation) {
            return nullptr;
        }
        return NEO::MemoryManager::allocateGraphicsMemoryWithProperties(properties);
    }
    bool forceFailureInPrimaryAllocation = false;
};

template <int32_t stateBaseAddressTracking>
struct CommandListCreateNegativeFixture {
    void setUp() {
        debugManager.flags.EnableStateBaseAddressTracking.set(stateBaseAddressTracking);

        executionEnvironment = new NEO::ExecutionEnvironment();
        executionEnvironment->prepareRootDeviceEnvironments(numRootDevices);
        for (uint32_t i = 0; i < numRootDevices; i++) {
            executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(NEO::defaultHwInfo.get());
            executionEnvironment->rootDeviceEnvironments[i]->initGmm();
        }

        memoryManager = new MemoryManagerCommandListCreateNegativeTest(*executionEnvironment);
        executionEnvironment->memoryManager.reset(memoryManager);

        std::vector<std::unique_ptr<NEO::Device>> devices;
        for (uint32_t i = 0; i < numRootDevices; i++) {
            neoDevice = NEO::MockDevice::create<NEO::MockDevice>(executionEnvironment, i);
            devices.push_back(std::unique_ptr<NEO::Device>(neoDevice));
        }

        driverHandle = std::make_unique<Mock<L0::DriverHandle>>();
        driverHandle->initialize(std::move(devices));

        device = driverHandle->devices[0];
    }
    void tearDown() {
    }

    DebugManagerStateRestore restorer;

    NEO::ExecutionEnvironment *executionEnvironment = nullptr;
    std::unique_ptr<Mock<L0::DriverHandle>> driverHandle;
    NEO::MockDevice *neoDevice = nullptr;
    L0::Device *device = nullptr;
    MemoryManagerCommandListCreateNegativeTest *memoryManager = nullptr;
    const uint32_t numRootDevices = 1u;
};

using CommandListCreateNegativeTest = Test<CommandListCreateNegativeFixture<0>>;

TEST_F(CommandListCreateNegativeTest, whenDeviceAllocationFailsDuringCommandListCreateThenAppropriateValueIsReturned) {
    ze_result_t returnValue;
    memoryManager->forceFailureInPrimaryAllocation = true;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, returnValue);
    ASSERT_EQ(nullptr, commandList);
}

TEST_F(CommandListCreateNegativeTest, whenDeviceAllocationFailsDuringCreateCommandListFromDeviceThenOutOfDeviceMemoryErrorIsReturned) {
    ze_command_list_handle_t commandList = nullptr;
    ze_command_list_desc_t desc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
    memoryManager->forceFailureInPrimaryAllocation = true;
    auto returnValue = device->createCommandList(&desc, &commandList);
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, returnValue);
    ASSERT_EQ(nullptr, commandList);
}

using CommandListCreateNegativeStateBaseAddressTest = Test<CommandListCreateNegativeFixture<1>>;

HWTEST_F(CommandListCreateNegativeStateBaseAddressTest, GivenStateBaseAddressTrackingWhenDeviceAllocationFailsDuringCommandListCreateThenCacheIsNotInvalidatedAndAppropriateValueIsReturned) {
    auto &csr = neoDevice->getUltCommandStreamReceiver<FamilyType>();
    auto &csrStream = csr.commandStream;

    auto sizeUsedBefore = csrStream.getUsed();

    ze_result_t returnValue;
    memoryManager->forceFailureInPrimaryAllocation = true;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, returnValue);
    ASSERT_EQ(nullptr, commandList);

    EXPECT_EQ(sizeUsedBefore, csrStream.getUsed());
}

TEST_F(CommandListCreateNegativeTest, whenDeviceAllocationFailsDuringCommandListImmediateCreateThenAppropriateValueIsReturned) {
    ze_result_t returnValue;
    const ze_command_queue_desc_t desc = {};
    bool internalEngine = true;
    memoryManager->forceFailureInPrimaryAllocation = true;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                              &desc,
                                                                              internalEngine,
                                                                              NEO::EngineGroupType::renderCompute,
                                                                              returnValue));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, returnValue);
    ASSERT_EQ(nullptr, commandList);
}

HWTEST_F(CommandListCreateTests, givenHostAllocInMapWhenGettingAllocInRangeThenAllocFromMapReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));
    EXPECT_EQ(commandList->getHostPtrMap().size(), 1u);

    auto newBufferPtr = ptrOffset(cpuPtr, 0x10);
    auto newBufferSize = allocSize - 0x20;
    auto newAlloc = commandList->getAllocationFromHostPtrMap(newBufferPtr, newBufferSize, false);
    EXPECT_NE(newAlloc, nullptr);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenReadOnlyHostAllocInMapWhenWritableAllocIsRequiredThenAllocFromMapIsNotReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    alloc.readOnlyGpuResource = true;
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));

    auto insideBufferPtr = ptrOffset(cpuPtr, 0x10);
    auto insideBufferSize = allocSize - 0x20;

    EXPECT_EQ(&alloc, commandList->getAllocationFromHostPtrMap(cpuPtr, allocSize, false, nullptr, false));
    EXPECT_EQ(nullptr, commandList->getAllocationFromHostPtrMap(cpuPtr, allocSize, false, nullptr, true));

    EXPECT_EQ(&alloc, commandList->getAllocationFromHostPtrMap(insideBufferPtr, insideBufferSize, false, nullptr, false));
    EXPECT_EQ(nullptr, commandList->getAllocationFromHostPtrMap(insideBufferPtr, insideBufferSize, false, nullptr, true));
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenReadOnlyHostAllocInMapWhenHostPtrAllocIsRequestedAsCopyDestinationThenWritableAllocReplacesItInMap) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    auto readOnlyAlloc = new NEO::MockGraphicsAllocation(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    readOnlyAlloc->allocationType = NEO::AllocationType::externalHostPtr;
    readOnlyAlloc->readOnlyGpuResource = true;
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, readOnlyAlloc));

    EXPECT_EQ(readOnlyAlloc, commandList->getHostPtrAlloc(cpuPtr, allocSize, true, false));

    auto destinationAlloc = commandList->getHostPtrAlloc(cpuPtr, allocSize, false, false);
    ASSERT_NE(nullptr, destinationAlloc);
    EXPECT_NE(readOnlyAlloc, destinationAlloc);
    EXPECT_FALSE(destinationAlloc->isReadOnlyGpuResource());

    ASSERT_EQ(1u, commandList->getHostPtrMap().size());
    EXPECT_EQ(destinationAlloc, commandList->getHostPtrMap().begin()->second);

    auto &deallocationContainer = commandList->commandContainer.getDeallocationContainer();
    auto readOnlyAllocPosition = std::find(deallocationContainer.begin(), deallocationContainer.end(), readOnlyAlloc);
    ASSERT_NE(deallocationContainer.end(), readOnlyAllocPosition);
    deallocationContainer.erase(readOnlyAllocPosition);
    delete readOnlyAlloc;
    EXPECT_EQ(deallocationContainer.end(), std::find(deallocationContainer.begin(), deallocationContainer.end(), destinationAlloc));
}

HWTEST_F(CommandListCreateTests, givenHostAllocInMapWhenSizeIsOutOfRangeThenNullPtrReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));
    EXPECT_EQ(commandList->getHostPtrMap().size(), 1u);

    auto newBufferPtr = ptrOffset(cpuPtr, 0x10);
    auto newBufferSize = allocSize + 0x20;
    auto newAlloc = commandList->getAllocationFromHostPtrMap(newBufferPtr, newBufferSize, false);
    EXPECT_EQ(newAlloc, nullptr);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenHostAllocInMapWhenPtrIsOutOfRangeThenNullPtrReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));
    EXPECT_EQ(commandList->getHostPtrMap().size(), 1u);

    auto newBufferPtr = reinterpret_cast<const void *>(gpuAddress - 0x100);
    auto newBufferSize = allocSize - 0x200;
    auto newAlloc = commandList->getAllocationFromHostPtrMap(newBufferPtr, newBufferSize, false);
    EXPECT_EQ(newAlloc, nullptr);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenHostAllocInMapWhenGetHostPtrAllocCalledThenCorrectOffsetIsSet) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));
    EXPECT_EQ(commandList->getHostPtrMap().size(), 1u);

    size_t expectedOffset = 0x10;
    auto newBufferPtr = ptrOffset(cpuPtr, expectedOffset);
    auto newBufferSize = allocSize - 0x20;
    auto newAlloc = commandList->getHostPtrAlloc(newBufferPtr, newBufferSize, false, false);
    EXPECT_NE(nullptr, newAlloc);
    commandList->hostPtrMap.clear();
}

class DeviceHostPtrFailMock : public MockDeviceImp {
  public:
    using MockDeviceImp::MockDeviceImp;
    NEO::GraphicsAllocation *allocateMemoryFromHostPtr(const void *buffer, size_t size, bool hostCopyAllowed) override {
        return nullptr;
    }
    const NEO::HardwareInfo &getHwInfo() const override {
        return neoDevice->getHardwareInfo();
    }
};

HWTEST_F(CommandListCreateTests, givenInvalidPtrWhenResolveAlignedAllocationCalledThenNullptrReturned) {
    auto failDevice = std::make_unique<DeviceHostPtrFailMock>(device->getNEODevice());
    failDevice->neoDevice = device->getNEODevice();
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(failDevice.get(), NEO::EngineGroupType::copy, 0u);

    size_t cmdListHostPtrSize = MemoryConstants::pageSize;
    void *cmdListHostBuffer = reinterpret_cast<void *>(0x1234);
    AlignedAllocationData outData = {};
    outData = commandList->resolveAlignedAllocation(device, cmdListHostBuffer, cmdListHostPtrSize, nullptr, {});
    EXPECT_EQ(nullptr, outData.alloc);
}

HWTEST_F(CommandListCreateTests, givenZeroBufferSizeWhenResolveAlignedAllocationCalledForUnregisteredPointerThenSystemPointerDataReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    void *systemPtr = reinterpret_cast<void *>(0x1234);
    AlignedAllocationData outData = commandList->resolveAlignedAllocation(device, systemPtr, 0u, nullptr, {});

    EXPECT_EQ(nullptr, outData.svmAllocData);
    EXPECT_EQ(nullptr, outData.alloc);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(systemPtr), outData.alignedAllocationPtr);
    EXPECT_EQ(0u, outData.offset);
    EXPECT_TRUE(outData.needsFlush);
}

HWTEST_F(CommandListCreateTests, givenExplicitAllocationWhenResolveAlignedAllocationCalledThenPointerLookupIsSkippedPointerIsAlignedAndAllocationIsMadeResident) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    constexpr size_t allocationSize = 8 * MemoryConstants::gigaByte;
    constexpr size_t offsetInAllocation = 4 * MemoryConstants::gigaByte + MemoryConstants::cacheLineSize + 1;
    constexpr size_t surfaceBaseAddressAlignment = NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignment();

    NEO::MockGraphicsAllocation explicitAllocation(reinterpret_cast<void *>(0x2000), allocationSize);

    L0::MemAllocInfo allocInfo{};
    allocInfo.explicitAlloc = &explicitAllocation;

    const auto ptr = static_cast<uintptr_t>(explicitAllocation.getGpuAddress() + offsetInAllocation);
    AlignedAllocationData outData = commandList->resolveAlignedAllocation(device, reinterpret_cast<void *>(ptr), MemoryConstants::pageSize, &allocInfo, {});

    EXPECT_EQ(&explicitAllocation, outData.alloc);
    EXPECT_EQ(nullptr, outData.svmAllocData);
    EXPECT_EQ(alignDown(ptr, surfaceBaseAddressAlignment), outData.alignedAllocationPtr);
    EXPECT_EQ(ptr % surfaceBaseAddressAlignment, outData.offset);

    bool foundInResidency = false;
    for (auto *residentAllocation : commandList->commandContainer.getResidencyContainer()) {
        foundInResidency |= (residentAllocation == &explicitAllocation);
    }
    EXPECT_TRUE(foundInResidency);
}

HWTEST_F(CommandListCreateTests, givenSharedSystemAllocationUsedWhenGetRegionOffsetForAppendMemoryCopyBlitRegionCalledThenRetrieveProperOffset) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    size_t cmdListHostPtrSize = MemoryConstants::pageSize;
    void *cmdListHostBuffer = device->getNEODevice()->getMemoryManager()->allocateSystemMemory(cmdListHostPtrSize, cmdListHostPtrSize);
    void *startMemory = cmdListHostBuffer;

    void *ptr = static_cast<void *>(reinterpret_cast<uint8_t *>(startMemory) + 1);
    AlignedAllocationData outData = commandList->resolveAlignedAllocation(device, ptr, cmdListHostPtrSize, nullptr, {.sharedSystemEnabled = true});
    size_t offset = commandList->getRegionOffsetForAppendMemoryCopyBlitRegion(&outData);
    EXPECT_EQ(1u, outData.offset);
    EXPECT_EQ(1u, offset);
    device->getNEODevice()->getMemoryManager()->freeSystemMemory(cmdListHostBuffer);
}

HWTEST_F(CommandListCreateTests, givenCmdListHostPointerUsedWhenGetRegionOffsetForAppendMemoryCopyBlitRegionCalledThenRetrieveProperOffset) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    size_t cmdListHostPtrSize = MemoryConstants::pageSize;
    void *cmdListHostBuffer = device->getNEODevice()->getMemoryManager()->allocateSystemMemory(cmdListHostPtrSize, cmdListHostPtrSize);
    void *startMemory = cmdListHostBuffer;

    AlignedAllocationData outData = commandList->resolveAlignedAllocation(device, startMemory, cmdListHostPtrSize, nullptr, {});
    ASSERT_NE(nullptr, outData.alloc);
    size_t offset = commandList->getRegionOffsetForAppendMemoryCopyBlitRegion(&outData);
    uint64_t ptr = outData.alignedAllocationPtr + outData.offset;
    uint64_t allocPtr = outData.alloc->getGpuAddress();
    EXPECT_EQ(static_cast<size_t>(ptr - allocPtr), offset);
    commandList->removeHostPtrAllocations();
    device->getNEODevice()->getMemoryManager()->freeSystemMemory(cmdListHostBuffer);
}

HWTEST_F(CommandListCreateTests, givenHostAllocInMapWhenPtrIsInMapThenAllocationReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));
    EXPECT_EQ(commandList->getHostPtrMap().size(), 1u);

    auto newBufferPtr = cpuPtr;
    auto newBufferSize = allocSize - 0x20;
    auto newAlloc = commandList->getAllocationFromHostPtrMap(newBufferPtr, newBufferSize, false);
    EXPECT_EQ(newAlloc, &alloc);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenHostAllocInMapWhenPtrIsInMapButWithBiggerSizeThenNullPtrReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));
    EXPECT_EQ(commandList->getHostPtrMap().size(), 1u);

    auto newBufferPtr = cpuPtr;
    auto newBufferSize = allocSize + 0x20;
    auto newAlloc = commandList->getAllocationFromHostPtrMap(newBufferPtr, newBufferSize, false);
    EXPECT_EQ(newAlloc, nullptr);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenHostAllocInMapWhenPtrLowerThanAnyInMapThenNullPtrReturned) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);
    uint64_t gpuAddress = 0x1200;
    const void *cpuPtr = reinterpret_cast<const void *>(gpuAddress);
    size_t allocSize = 0x1000;
    NEO::MockGraphicsAllocation alloc(const_cast<void *>(cpuPtr), gpuAddress, allocSize);
    commandList->hostPtrMap.insert(std::make_pair(cpuPtr, &alloc));
    EXPECT_EQ(commandList->getHostPtrMap().size(), 1u);

    auto newBufferPtr = reinterpret_cast<const void *>(gpuAddress - 0x10);
    auto newBufferSize = allocSize - 0x20;
    auto newAlloc = commandList->getAllocationFromHostPtrMap(newBufferPtr, newBufferSize, false);
    EXPECT_EQ(newAlloc, nullptr);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenCmdListHostPointerUsedWhenResolveAlignedAllocationCalledThenRetrieveProperOffsetAndAddress) {
    auto commandList = std::make_unique<::L0::ult::CommandListCoreFamily<FamilyType::gfxCoreFamily>>();
    commandList->initialize(device, NEO::EngineGroupType::renderCompute, 0u);

    size_t cmdListHostPtrSize = MemoryConstants::pageSize;
    void *cmdListHostBuffer = device->getNEODevice()->getMemoryManager()->allocateSystemMemory(cmdListHostPtrSize, cmdListHostPtrSize);
    void *startMemory = cmdListHostBuffer;
    void *baseAddress = alignDown(startMemory, MemoryConstants::pageSize);
    size_t expectedOffset = ptrDiff(startMemory, baseAddress);

    AlignedAllocationData outData = commandList->resolveAlignedAllocation(device, startMemory, cmdListHostPtrSize, nullptr, {});
    ASSERT_NE(nullptr, outData.alloc);
    auto firstAlloc = outData.alloc;
    auto expectedGpuAddress = static_cast<uintptr_t>(alignDown(outData.alloc->getGpuAddress(), MemoryConstants::pageSize));
    EXPECT_EQ(startMemory, outData.alloc->getUnderlyingBuffer());
    EXPECT_EQ(expectedGpuAddress, outData.alignedAllocationPtr);
    EXPECT_EQ(expectedOffset, outData.offset);

    size_t offset = 0x21u;
    void *offsetMemory = ptrOffset(startMemory, offset);
    expectedOffset = ptrDiff(offsetMemory, baseAddress);
    size_t alignedOffset = offset & EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignmentMask();
    expectedGpuAddress = ptrOffset(expectedGpuAddress, alignedOffset);
    EXPECT_EQ(outData.offset + offset, expectedOffset);

    outData = commandList->resolveAlignedAllocation(device, offsetMemory, 4u, nullptr, {});
    ASSERT_NE(nullptr, outData.alloc);
    EXPECT_EQ(firstAlloc, outData.alloc);
    EXPECT_EQ(startMemory, outData.alloc->getUnderlyingBuffer());
    EXPECT_EQ(expectedGpuAddress, outData.alignedAllocationPtr);
    EXPECT_EQ((expectedOffset & (EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignment() - 1)), outData.offset);

    commandList->removeHostPtrAllocations();
    device->getNEODevice()->getMemoryManager()->freeSystemMemory(cmdListHostBuffer);
}

HWTEST_F(CommandListCreateTests, givenSharedSystemAllocationUsedWhenResolveAlignedAllocationCalledThenRetrieveProperOffsetAndAddress) {
    auto commandList = std::make_unique<::L0::ult::CommandListCoreFamily<FamilyType::gfxCoreFamily>>();
    commandList->initialize(device, NEO::EngineGroupType::renderCompute, 0u);

    size_t cmdListHostPtrSize = MemoryConstants::pageSize;
    void *cmdListHostBuffer = device->getNEODevice()->getMemoryManager()->allocateSystemMemory(cmdListHostPtrSize, cmdListHostPtrSize);
    void *startMemory = cmdListHostBuffer;

    void *ptr = static_cast<void *>(reinterpret_cast<uint8_t *>(startMemory));
    AlignedAllocationData outData = commandList->resolveAlignedAllocation(device, startMemory, cmdListHostPtrSize, nullptr, {.sharedSystemEnabled = true});
    EXPECT_EQ(nullptr, outData.alloc);
    EXPECT_EQ(0u, outData.offset);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(ptr), outData.alignedAllocationPtr + outData.offset);
    EXPECT_TRUE(isAligned(outData.alignedAllocationPtr, NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignment()));

    ptr = static_cast<void *>(reinterpret_cast<uint8_t *>(startMemory) + 1);
    outData = commandList->resolveAlignedAllocation(device, ptr, cmdListHostPtrSize, nullptr, {.sharedSystemEnabled = true});
    EXPECT_EQ(nullptr, outData.alloc);
    EXPECT_NE(0u, outData.offset);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(ptr), outData.alignedAllocationPtr + outData.offset);
    EXPECT_TRUE(isAligned(outData.alignedAllocationPtr, NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignment()));

    ptr = static_cast<void *>(reinterpret_cast<uint8_t *>(startMemory) + 15);
    outData = commandList->resolveAlignedAllocation(device, ptr, cmdListHostPtrSize, nullptr, {.sharedSystemEnabled = true});
    EXPECT_EQ(nullptr, outData.alloc);
    EXPECT_NE(0u, outData.offset);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(ptr), outData.alignedAllocationPtr + outData.offset);
    EXPECT_TRUE(isAligned(outData.alignedAllocationPtr, NEO::EncodeSurfaceState<FamilyType>::getSurfaceBaseAddressAlignment()));
    device->getNEODevice()->getMemoryManager()->freeSystemMemory(cmdListHostBuffer);
}

HWTEST_F(CommandListCreateTests, givenCmdListHostPointerUsedWhenRemoveHostPtrAllocationThenStopDirectSubmissions) {
    const auto &engines = device->getNEODevice()->getMemoryManager()->getRegisteredEngines(device->getRootDeviceIndex());
    for (const auto &engine : engines) {
        auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(engine.commandStreamReceiver);
        ultCsr->callFlushTagUpdate = false;
        ultCsr->directSubmissionAvailable = true;
        ultCsr->callBaseStopDirectSubmission = false;
    }

    auto commandList = std::make_unique<::L0::ult::CommandListCoreFamily<FamilyType::gfxCoreFamily>>();
    commandList->initialize(device, NEO::EngineGroupType::renderCompute, 0u);

    size_t cmdListHostPtrSize = MemoryConstants::pageSize;
    void *cmdListHostBuffer = device->getNEODevice()->getMemoryManager()->allocateSystemMemory(cmdListHostPtrSize, cmdListHostPtrSize);

    AlignedAllocationData outData = commandList->resolveAlignedAllocation(device, cmdListHostBuffer, cmdListHostPtrSize, nullptr, {});
    ASSERT_NE(nullptr, outData.alloc);

    for (const auto &engine : engines) {
        auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(engine.commandStreamReceiver);
        EXPECT_FALSE(ultCsr->stopDirectSubmissionCalled);
        EXPECT_FALSE(ultCsr->flushTagUpdateCalled);
    }

    commandList->removeHostPtrAllocations();

    for (const auto &engine : engines) {
        auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(engine.commandStreamReceiver);
        if (device->getNEODevice()->getRootDeviceEnvironment().getProductHelper().restartDirectSubmissionForHostptrFree()) {
            EXPECT_TRUE(ultCsr->stopDirectSubmissionCalled);
            EXPECT_TRUE(ultCsr->flushTagUpdateCalled);
        } else {
            EXPECT_FALSE(ultCsr->stopDirectSubmissionCalled);
            EXPECT_FALSE(ultCsr->flushTagUpdateCalled);
        }
    }

    device->getNEODevice()->getMemoryManager()->freeSystemMemory(cmdListHostBuffer);
}

HWTEST2_F(CommandListCreateTests,
          givenCommandListWhenMemoryFillHavingDeviceMemoryWithSignalAndNoWaitScopeEventsUsingRenderEngineThenPipeControlWithDcFlushIsFound,
          IsGen12LP) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;

    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, result, false));
    auto &commandContainer = commandList->getCmdContainer();
    commandContainer.slmSizeRef() = 0;

    void *dstBuffer = nullptr;
    ze_device_mem_alloc_desc_t deviceDesc = {};
    result = context->allocDeviceMem(device->toHandle(), &deviceDesc, 16 * MemoryConstants::kiloByte, 4096u, &dstBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event1.get());

    int one = 1;
    size_t usedBefore = commandContainer.getCommandStream()->getUsed();
    result = commandList->appendMemoryFill(dstBuffer, reinterpret_cast<void *>(&one), sizeof(one), 4096u,
                                           events[0], 1, &events[1], copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    size_t usedAfter = commandContainer.getCommandStream()->getUsed();

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(commandContainer.getCommandStream()->getCpuBase(), usedBefore),
        usedAfter - usedBefore));

    auto allPcCommands = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
    uint32_t dcFlushPipeControls = 0;
    for (auto it : allPcCommands) {
        auto cmd = genCmdCast<PIPE_CONTROL *>(*it);
        if (cmd->getDcFlushEnable()) {
            dcFlushPipeControls++;
        }
    }
    EXPECT_EQ(1u, dcFlushPipeControls);

    context->freeMem(dstBuffer);
}

HWTEST2_F(CommandListCreateTests, givenCommandListWhenMemoryFillHavingEventsWithoutHostScopeThenPCDueToWaitEventIsNotAddedAndPCDueToSignalEventIsNotAddedWithDCFlush, IsGen12LP) {
    using PIPE_CONTROL = typename FamilyType::PIPE_CONTROL;

    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, result, false));
    auto &commandContainer = commandList->getCmdContainer();
    commandContainer.slmSizeRef() = 0;

    void *dstBuffer = nullptr;
    ze_host_mem_alloc_desc_t hostDesc = {};
    result = context->allocHostMem(&hostDesc, 16 * MemoryConstants::kiloByte, 4090u, &dstBuffer);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = 0;
    eventDesc.signal = 0;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event1.get());

    int one = 1;
    size_t usedBefore = commandContainer.getCommandStream()->getUsed();
    result = commandList->appendMemoryFill(dstBuffer, reinterpret_cast<void *>(&one), sizeof(one), 4090u,
                                           events[0], 1, &events[1], copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    size_t usedAfter = commandContainer.getCommandStream()->getUsed();

    GenCmdList cmdList;
    ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(
        cmdList,
        ptrOffset(commandContainer.getCommandStream()->getCpuBase(), usedBefore),
        usedAfter - usedBefore));

    auto allPcCommands = findAll<PIPE_CONTROL *>(cmdList.begin(), cmdList.end());
    uint32_t dcFlushPipeControls = 0;
    for (auto it : allPcCommands) {
        auto cmd = genCmdCast<PIPE_CONTROL *>(*it);
        if (cmd->getDcFlushEnable()) {
            dcFlushPipeControls++;
        }
    }
    EXPECT_EQ(0u, dcFlushPipeControls);

    context->freeMem(dstBuffer);
}

HWTEST_F(CommandListCreateTests, givenCommandListWhenMemoryCopyRegionWithSignalAndWaitEventsUsingCopyEngineThenSuccessIsReturned) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::copy, 0u, result, false));

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);
    uint32_t width = 16;
    uint32_t height = 16;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event1.get());

    ze_copy_region_t sr = {0U, 0U, 0U, width, height, 0U};
    ze_copy_region_t dr = {0U, 0U, 0U, width, height, 0U};
    result = commandList->appendMemoryCopyRegion(dstBuffer, &dr, width, 0,
                                                 srcBuffer, &sr, width, 0, events[0], 1, &events[1], copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

HWTEST_F(CommandListCreateTests, givenCommandListWhenMemoryCopyRegionWithSignalAndInvalidWaitHandleUsingCopyEngineThenErrorIsReturned) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::copy, 0u, result, false));

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);
    uint32_t width = 16;
    uint32_t height = 16;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event1.get());

    ze_copy_region_t sr = {0U, 0U, 0U, width, height, 0U};
    ze_copy_region_t dr = {0U, 0U, 0U, width, height, 0U};
    result = commandList->appendMemoryCopyRegion(dstBuffer, &dr, width, 0,
                                                 srcBuffer, &sr, width, 0, events[0], 1, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

HWTEST_F(CommandListCreateTests, givenCommandListWhenMemoryCopyRegionHasEmptyRegionWithSignalAndWaitEventsUsingCopyEngineThenSuccessIsReturned) {
    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::copy, 0u, result, false));

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event1.get());

    // set regions to 0
    ze_copy_region_t sr = {0U, 0U, 0U, 0U, 0U, 0U};
    ze_copy_region_t dr = {0U, 0U, 0U, 0U, 0U, 0U};
    result = commandList->appendMemoryCopyRegion(dstBuffer, &dr, 0, 0,
                                                 srcBuffer, &sr, 0, 0, events[0], 1, &events[1], copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

HWTEST_F(CommandListCreateTests, givenFlushTagUpdateBeforeNextSubmissionWhenImmediateCommandListSubmitsThenTagUpdateIsFlushedOnlyForThatSubmission) {
    const ze_command_queue_desc_t desc = {};
    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::renderCompute, result));
    ASSERT_NE(nullptr, commandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());
    auto ultCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(whiteBoxCmdList->cmdQImmediate->getCsr());
    ultCsr->callFlushTagUpdate = false;

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);
    ze_copy_region_t region = {0U, 0U, 0U, 16U, 16U, 0U};
    for (const bool flushRequested : {false, true, false}) {
        commandList->setFlushTagUpdateBeforeNextSubmission(flushRequested);
        ultCsr->latestFlushedTaskCount = 0;
        ultCsr->flushTagUpdateCalled = false;

        EXPECT_EQ(ZE_RESULT_SUCCESS, commandList->appendMemoryCopyRegion(dstBuffer, &region, 16, 0, srcBuffer, &region, 16, 0, nullptr, 0, nullptr, copyParams));
        EXPECT_EQ(flushRequested, ultCsr->flushTagUpdateCalled);
        EXPECT_FALSE(whiteBoxCmdList->flushTagUpdateBeforeNextSubmission);
    }
}

HWTEST_F(CommandListCreateTests, givenEventWithCacheFlushDeferredToHostSyncWhenImmediateCommandListOnAnotherCsrWaitsOnItThenCacheFlushOfSignalingCsrIsWaitedFor) {
    using MI_SEMAPHORE_WAIT = typename FamilyType::MI_SEMAPHORE_WAIT;
    if (!device->getProductHelper().isDcFlushAllowed()) {
        GTEST_SKIP();
    }

    const ze_command_queue_desc_t desc = {};
    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &desc, true, NEO::EngineGroupType::renderCompute, result));
    ASSERT_NE(nullptr, commandList);
    std::unique_ptr<L0::CommandList> regularCommandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, result, false));
    ASSERT_NE(nullptr, regularCommandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());
    auto waitingCsr = whiteBoxCmdList->cmdQImmediate->getCsr();
    auto signalingCsr = static_cast<NEO::UltCommandStreamReceiver<FamilyType> *>(neoDevice->getDefaultEngine().commandStreamReceiver);
    ASSERT_NE(waitingCsr, signalingCsr);
    signalingCsr->callFlushTagUpdate = false;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ze_event_desc_t eventDesc = {};
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    ASSERT_NE(nullptr, event);
    auto eventHandle = event->toHandle();
    constexpr TaskCountType signalTaskCount = 5;

    struct Case {
        NEO::CommandStreamReceiver *csrForCacheFlush;
        bool deferred;
        bool completed;
        bool hasCleanupTaskCount;
        bool immediate;
        bool expectedTagWait;
    };
    const Case cases[] = {
        {signalingCsr, true, false, true, true, true},
        {signalingCsr, true, true, true, true, true},
        {signalingCsr, false, false, true, true, false},
        {waitingCsr, true, false, true, true, false},
        {signalingCsr, true, false, false, true, false},
        {signalingCsr, true, false, true, false, false},
    };
    for (const auto &testCase : cases) {
        event->resetCompletionStatus();
        if (testCase.completed) {
            event->setIsCompleted();
        }
        event->setCacheFlushDeferredToHostSync(testCase.deferred);
        event->setCsrForCacheFlush(testCase.csrForCacheFlush);
        event->clearCleanupTaskCounts();
        if (testCase.hasCleanupTaskCount) {
            event->setCleanupTaskCount(testCase.csrForCacheFlush, signalTaskCount);
        }
        signalingCsr->taskCount = signalTaskCount;
        signalingCsr->latestFlushedTaskCount = 0;
        signalingCsr->flushTagUpdateCalled = false;

        auto waitingCommandList = testCase.immediate ? commandList.get() : regularCommandList.get();
        auto commandStream = CommandList::whiteboxCast(waitingCommandList)->commandContainer.getCommandStream();
        const auto usedBefore = commandStream->getUsed();
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListAppendWaitOnEvents(waitingCommandList->toHandle(), 1, &eventHandle));

        GenCmdList cmdList;
        ASSERT_TRUE(FamilyType::Parse::parseCommandBuffer(cmdList, ptrOffset(commandStream->getCpuBase(), usedBefore), commandStream->getUsed() - usedBefore));
        const auto tagGpuAddress = signalingCsr->getTagAllocation()->getGpuAddress();
        auto semaphores = findAll<MI_SEMAPHORE_WAIT *>(cmdList.begin(), cmdList.end());
        const bool tagWaitFound = std::any_of(semaphores.begin(), semaphores.end(), [&](auto it) {
            auto semaphore = genCmdCast<MI_SEMAPHORE_WAIT *>(*it);
            return (semaphore->getSemaphoreGraphicsAddress() == tagGpuAddress) && (semaphore->getSemaphoreDataDword() == signalTaskCount);
        });
        EXPECT_EQ(testCase.expectedTagWait, tagWaitFound);
        EXPECT_EQ(testCase.expectedTagWait, signalingCsr->flushTagUpdateCalled);
        if (testCase.expectedTagWait) {
            EXPECT_EQ(1u, semaphores.size());
        } else {
            EXPECT_NE(0u, semaphores.size());
        }
    }
}

HWTEST_F(CommandListCreateTests, givenImmediateCommandListWhenMemoryCopyRegionWithSignalAndWaitEventsUsingRenderEngineThenSuccessIsReturned) {
    const ze_command_queue_desc_t desc = {};
    bool internalEngine = true;

    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &desc,
                                                                               internalEngine,
                                                                               NEO::EngineGroupType::renderCompute,
                                                                               result));
    ASSERT_NE(nullptr, commandList0);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList0.get());

    auto cmdQueue = whiteBoxCmdList->cmdQImmediate;
    EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalEngine().commandStreamReceiver);

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);
    uint32_t width = 16;
    uint32_t height = 16;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event1.get());

    ze_copy_region_t sr = {0U, 0U, 0U, width, height, 0U};
    ze_copy_region_t dr = {0U, 0U, 0U, width, height, 0U};
    result = commandList0->appendMemoryCopyRegion(dstBuffer, &dr, width, 0,
                                                  srcBuffer, &sr, width, 0, events[0], 1, &events[1], copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(CommandListCreateTests, givenImmediateCommandListWhenMemoryCopyRegionWithSignalAndWaitEventsUsingRenderEngineInALoopThenSuccessIsReturned) {
    const ze_command_queue_desc_t desc = {};
    bool internalEngine = true;

    ze_result_t ret = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &desc,
                                                                               internalEngine,
                                                                               NEO::EngineGroupType::renderCompute,
                                                                               ret));
    ASSERT_NE(nullptr, commandList0);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList0.get());

    EXPECT_EQ(whiteBoxCmdList->cmdQImmediate->getCsr(), neoDevice->getInternalEngine().commandStreamReceiver);

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);
    uint32_t width = 16;
    uint32_t height = 16;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, ret));
    EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(getHelper<L0GfxCoreHelper>().createEvent(eventPool.get(), &eventDesc, device, ret));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(getHelper<L0GfxCoreHelper>().createEvent(eventPool.get(), &eventDesc, device, ret));
    events.push_back(event1.get());

    ze_copy_region_t sr = {0U, 0U, 0U, width, height, 0U};
    ze_copy_region_t dr = {0U, 0U, 0U, width, height, 0U};

    for (auto i = 0; i < 8; i++) {
        ret = commandList0->appendMemoryCopyRegion(dstBuffer, &dr, width, 0,
                                                   srcBuffer, &sr, width, 0, events[0], 1, &events[1], copyParams);
        EXPECT_EQ(ZE_RESULT_SUCCESS, ret);
        commandList0->getCmdContainer().getCommandStream()->overrideMaxSize(commandList0->getCmdContainer().getCommandStream()->getUsed());
    }
}

TEST_F(CommandListCreateTests, givenImmediateCommandListWhenGettingPatchPreambleDataThenCorrectValuesAreProvided) {
    const ze_command_queue_desc_t desc = {};

    ze_result_t ret = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                              &desc,
                                                                              false,
                                                                              NEO::EngineGroupType::compute,
                                                                              ret));
    ASSERT_NE(nullptr, commandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());
    auto whiteBoxCmdQueue = static_cast<CommandQueue *>(whiteBoxCmdList->cmdQImmediate);

    uint64_t *hostAddress = nullptr;
    uint64_t counter = 0;
    uint64_t hostNodeGpuAddress = 0;
    NEO::GraphicsAllocation *hostNodeAllocation = nullptr;
    uint64_t deviceNodeGpuAddress = 0;
    NEO::GraphicsAllocation *deviceNodeAllocation = nullptr;

    whiteBoxCmdList->getPatchPreambleFullData(counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    EXPECT_EQ(1u, counter);
    EXPECT_NE(nullptr, hostAddress);
    EXPECT_NE(0u, hostNodeGpuAddress);
    EXPECT_NE(nullptr, hostNodeAllocation);
    EXPECT_NE(0u, deviceNodeGpuAddress);
    EXPECT_NE(nullptr, deviceNodeAllocation);

    hostNodeGpuAddress = 0;
    hostNodeAllocation = nullptr;
    deviceNodeGpuAddress = 0;
    deviceNodeAllocation = nullptr;

    whiteBoxCmdQueue->patchPreambleCounter.getPatchPreambleNodeData(hostNodeAllocation, hostNodeGpuAddress, deviceNodeAllocation, deviceNodeGpuAddress);
    EXPECT_NE(nullptr, hostNodeAllocation);
    EXPECT_NE(0u, hostNodeGpuAddress);
    EXPECT_NE(nullptr, deviceNodeAllocation);
    EXPECT_NE(0u, deviceNodeGpuAddress);

    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeAllocation, hostNodeAllocation);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeGpuAddress, hostNodeGpuAddress);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeCpuAddress, hostAddress);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.deviceNodeAllocation, deviceNodeAllocation);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.deviceNodeGpuAddress, deviceNodeGpuAddress);

    whiteBoxCmdList->getPatchPreambleFullData(counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    EXPECT_EQ(2u, counter);
}

TEST_F(CommandListCreateTests, givenImmediateCommandListOnSemWait32bPreambleCounterWhenGettingPatchPreambleDataAndCounterExceeds32bBoundryThenCorrectOffsetDeviceGpuAddressProvided) {
    const ze_command_queue_desc_t desc = {};

    ze_result_t ret = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                              &desc,
                                                                              false,
                                                                              NEO::EngineGroupType::compute,
                                                                              ret));
    ASSERT_NE(nullptr, commandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());
    auto whiteBoxCmdQueue = static_cast<CommandQueue *>(whiteBoxCmdList->cmdQImmediate);

    whiteBoxCmdQueue->patchPreambleCounter.use32bSemaphore = true;

    uint64_t *hostAddress = nullptr;
    uint64_t counter = 0;
    uint64_t hostNodeGpuAddress = 0;
    NEO::GraphicsAllocation *hostNodeAllocation = nullptr;
    uint64_t deviceNodeGpuAddress = 0;
    NEO::GraphicsAllocation *deviceNodeAllocation = nullptr;
    size_t tagSize = device->getDeviceInOrderCounterAllocator()->getTagSize();
    size_t offset = 0;
    std::vector<uint8_t> zeroBuffer(tagSize / 2);

    constexpr uint64_t overflow32b = static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) + 1;

    whiteBoxCmdList->getPatchPreambleFullData(counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    EXPECT_EQ(1u, counter);
    EXPECT_NE(nullptr, hostAddress);
    EXPECT_NE(0u, hostNodeGpuAddress);
    EXPECT_NE(nullptr, hostNodeAllocation);
    EXPECT_NE(0u, deviceNodeGpuAddress);
    EXPECT_NE(nullptr, deviceNodeAllocation);

    EXPECT_EQ(0u, whiteBoxCmdQueue->patchPreambleCounter.offset);

    EXPECT_NE(0u, whiteBoxCmdQueue->patchPreambleCounter.deviceNodeSize);
    EXPECT_EQ(tagSize, whiteBoxCmdQueue->patchPreambleCounter.deviceNodeSize);

    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeAllocation, hostNodeAllocation);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeGpuAddress, hostNodeGpuAddress);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeCpuAddress, hostAddress);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.deviceNodeAllocation, deviceNodeAllocation);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.deviceNodeGpuAddress, deviceNodeGpuAddress);

    auto baseDeviceNodeGpuAddress = deviceNodeGpuAddress;
    void *devNodeCpuBase = whiteBoxCmdQueue->patchPreambleCounter.deviceCounterNode->getCpuBase();

    hostNodeGpuAddress = 0;
    hostNodeAllocation = nullptr;
    deviceNodeGpuAddress = 0;
    deviceNodeAllocation = nullptr;

    whiteBoxCmdQueue->patchPreambleCounter.counter = 1 * overflow32b - 2;
    uint64_t expectedCounter = overflow32b - 1;
    whiteBoxCmdList->getPatchPreambleFullData(counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);

    // counter is at max, next iteration is overflow
    EXPECT_EQ(expectedCounter, counter);

    hostNodeGpuAddress = 0;
    hostNodeAllocation = nullptr;
    deviceNodeGpuAddress = 0;
    deviceNodeAllocation = nullptr;

    offset = tagSize / 2;
    // next sets non zero lower 32b
    expectedCounter = overflow32b + 1u;

    // simulate node is filled and check it is clean
    memset(ptrOffset(devNodeCpuBase, offset), 0xFF, tagSize / 2);

    whiteBoxCmdList->getPatchPreambleFullData(counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    EXPECT_EQ(expectedCounter, counter);
    EXPECT_NE(nullptr, hostNodeAllocation);
    EXPECT_NE(0u, hostNodeGpuAddress);
    EXPECT_NE(nullptr, deviceNodeAllocation);
    EXPECT_NE(0u, deviceNodeGpuAddress);

    EXPECT_NE(0u, whiteBoxCmdQueue->patchPreambleCounter.offset);
    EXPECT_EQ(offset, whiteBoxCmdQueue->patchPreambleCounter.offset);

    EXPECT_EQ(baseDeviceNodeGpuAddress + offset, deviceNodeGpuAddress);

    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeAllocation, hostNodeAllocation);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeGpuAddress, hostNodeGpuAddress);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.hostNodeCpuAddress, hostAddress);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.deviceNodeAllocation, deviceNodeAllocation);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.deviceNodeGpuAddress + offset, deviceNodeGpuAddress);

    // half node is cleared
    EXPECT_EQ(0, memcmp(zeroBuffer.data(), ptrOffset(devNodeCpuBase, offset), tagSize / 2));

    hostNodeGpuAddress = 0;
    hostNodeAllocation = nullptr;
    deviceNodeGpuAddress = 0;
    deviceNodeAllocation = nullptr;

    // next iteration will reach overflow, but with offset comeback to 0
    whiteBoxCmdQueue->patchPreambleCounter.counter = 2 * overflow32b - 1;
    offset = 0;
    expectedCounter = 2 * overflow32b + 1;

    memset(ptrOffset(devNodeCpuBase, offset), 0xFF, tagSize / 2);

    whiteBoxCmdList->getPatchPreambleFullData(counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    EXPECT_EQ(expectedCounter, counter);
    EXPECT_EQ(offset, whiteBoxCmdQueue->patchPreambleCounter.offset);
    EXPECT_EQ(baseDeviceNodeGpuAddress, deviceNodeGpuAddress);
    EXPECT_EQ(whiteBoxCmdQueue->patchPreambleCounter.deviceNodeGpuAddress, deviceNodeGpuAddress);

    EXPECT_EQ(0, memcmp(zeroBuffer.data(), ptrOffset(devNodeCpuBase, offset), tagSize / 2));
}

HWTEST_F(CommandListCreateTests, givenTbxCsrWhenGettingPatchPreambleDataThenResetCounterNodesAreUploadedToSimulation) {
    auto &ultCsr = neoDevice->getUltCommandStreamReceiver<FamilyType>();
    ultCsr.commandStreamReceiverType = NEO::CommandStreamReceiverType::tbx;
    ultCsr.chunkCopySupported = true;
    auto hostTagSize = device->getHostInOrderCounterAllocator()->getTagSize();
    auto deviceTagSize = device->getDeviceInOrderCounterAllocator()->getTagSize();
    ultCsr.writeMemoryParams.chunkWrites.clear();

    CommandQueuePatchPreambleCounter patchPreambleCounter;
    uint64_t *hostAddress = nullptr;
    uint64_t counter = 0;
    uint64_t hostNodeGpuAddress = 0;
    NEO::GraphicsAllocation *hostNodeAllocation = nullptr;
    uint64_t deviceNodeGpuAddress = 0;
    NEO::GraphicsAllocation *deviceNodeAllocation = nullptr;

    auto getNodeChunk = [](NEO::TagNodeBase &node, NEO::GraphicsAllocation &allocation, size_t chunkOffsetInNode, size_t chunkSize) {
        return NEO::WrittenMemoryChunk{&allocation, ptrDiff(node.getCpuBase(), allocation.getUnderlyingBuffer()) + chunkOffsetInNode, chunkSize};
    };

    patchPreambleCounter.getPatchPreambleFullData(device, counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    ASSERT_EQ(2u, ultCsr.writeMemoryParams.chunkWrites.size());
    EXPECT_EQ(getNodeChunk(*patchPreambleCounter.hostCounterNode, *hostNodeAllocation, 0, hostTagSize), ultCsr.writeMemoryParams.chunkWrites[0]);
    EXPECT_EQ(getNodeChunk(*patchPreambleCounter.deviceCounterNode, *deviceNodeAllocation, 0, deviceTagSize), ultCsr.writeMemoryParams.chunkWrites[1]);

    ultCsr.writeMemoryParams.chunkWrites.clear();
    patchPreambleCounter.getPatchPreambleFullData(device, counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    EXPECT_TRUE(ultCsr.writeMemoryParams.chunkWrites.empty());

    patchPreambleCounter.use32bSemaphore = true;
    patchPreambleCounter.counter = std::numeric_limits<uint32_t>::max();
    patchPreambleCounter.getPatchPreambleFullData(device, counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    ASSERT_EQ(1u, ultCsr.writeMemoryParams.chunkWrites.size());
    EXPECT_EQ(getNodeChunk(*patchPreambleCounter.deviceCounterNode, *deviceNodeAllocation, deviceTagSize / 2, deviceTagSize / 2), ultCsr.writeMemoryParams.chunkWrites[0]);

    ultCsr.commandStreamReceiverType = NEO::CommandStreamReceiverType::hardware;
}

HWTEST_F(CommandListCreateTests, givenHardwareCsrWhenGettingPatchPreambleDataThenResetCounterNodesAreNotUploadedToSimulation) {
    auto &ultCsr = neoDevice->getUltCommandStreamReceiver<FamilyType>();
    ultCsr.chunkCopySupported = true;
    device->getHostInOrderCounterAllocator();
    device->getDeviceInOrderCounterAllocator();
    const auto writeMemoryCallCount = ultCsr.writeMemoryParams.totalCallCount;

    CommandQueuePatchPreambleCounter patchPreambleCounter;
    uint64_t *hostAddress = nullptr;
    uint64_t counter = 0;
    uint64_t hostNodeGpuAddress = 0;
    NEO::GraphicsAllocation *hostNodeAllocation = nullptr;
    uint64_t deviceNodeGpuAddress = 0;
    NEO::GraphicsAllocation *deviceNodeAllocation = nullptr;

    patchPreambleCounter.getPatchPreambleFullData(device, counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);
    patchPreambleCounter.use32bSemaphore = true;
    patchPreambleCounter.counter = std::numeric_limits<uint32_t>::max();
    patchPreambleCounter.getPatchPreambleFullData(device, counter, hostAddress, hostNodeGpuAddress, hostNodeAllocation, deviceNodeGpuAddress, deviceNodeAllocation);

    EXPECT_NE(0u, patchPreambleCounter.offset);
    EXPECT_EQ(writeMemoryCallCount, ultCsr.writeMemoryParams.totalCallCount);
}

HWTEST_F(CommandListCreateTests, givenImmediateCommandListWhenMemoryCopyRegionWithSignalAndWaitEventsUsingCopyEngineThenSuccessIsReturned) {
    const ze_command_queue_desc_t desc = {};
    bool internalEngine = true;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &desc,
                                                                               internalEngine,
                                                                               NEO::EngineGroupType::copy,
                                                                               returnValue));
    ASSERT_NE(nullptr, commandList0);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList0.get());

    auto cmdQueue = whiteBoxCmdList->cmdQImmediate;
    if (neoDevice->getInternalCopyEngine()) {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalCopyEngine()->commandStreamReceiver);
    } else {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalEngine().commandStreamReceiver);
    }

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);
    uint32_t width = 16;
    uint32_t height = 16;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, returnValue));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, returnValue));
    events.push_back(event1.get());

    ze_copy_region_t sr = {0U, 0U, 0U, width, height, 0U};
    ze_copy_region_t dr = {0U, 0U, 0U, width, height, 0U};
    auto result = commandList0->appendMemoryCopyRegion(dstBuffer, &dr, width, 0,
                                                       srcBuffer, &sr, width, 0, events[0], 1, &events[1], copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

struct CommandListCreateWithBcs : public CommandListCreateTests {
    void SetUp() override {
        VariableBackup<HardwareInfo> backupHwInfo(defaultHwInfo.get());
        defaultHwInfo->capabilityTable.blitterOperationsSupported = true;
        {
            auto productHelper = ProductHelper::create(defaultHwInfo->platform.eProductFamily);
            auto defaultBcsIndex = EngineHelpers::getBcsIndex(productHelper->getDefaultCopyEngine());
            if (0u != defaultBcsIndex) {
                defaultHwInfo->featureTable.ftrBcsInfo.set(defaultBcsIndex, true);
            }
        }
        CommandListCreateTests::SetUp();
    }
};
HWTEST2_F(CommandListCreateWithBcs, givenImmediateCommandListWhenCopyRegionFromImageToImageUsingRenderThenSuccessIsReturned, IsAtLeastXeCore) {
    const ze_command_queue_desc_t queueDesc = {};
    bool internalEngine = true;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &queueDesc,
                                                                               internalEngine,
                                                                               NEO::EngineGroupType::copy,
                                                                               returnValue));
    ASSERT_NE(nullptr, commandList0);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList0.get());

    auto cmdQueue = whiteBoxCmdList->cmdQImmediate;
    if (neoDevice->getInternalCopyEngine()) {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalCopyEngine()->commandStreamReceiver);
    } else {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalEngine().commandStreamReceiver);
    }

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;
    auto imageHWSrc = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto imageHWDst = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHWSrc->initialize(device, &desc);
    imageHWDst->initialize(device, &desc);

    ze_image_region_t srcRegion = {4, 4, 4, 2, 2, 2};
    ze_image_region_t dstRegion = {4, 4, 4, 2, 2, 2};
    CmdListMemoryCopyParams copyParams = {};
    returnValue = commandList0->appendImageCopyRegion(imageHWDst->toHandle(), imageHWSrc->toHandle(), &dstRegion, &srcRegion, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
}

HWTEST2_F(CommandListCreateWithBcs, givenImmediateCommandListWhenCopyRegionFromImageToImageUsingCopyWintInvalidRegionArguementsThenErrorIsReturned, IsAtLeastXeCore) {
    const ze_command_queue_desc_t queueDesc = {};
    bool internalEngine = true;

    neoDevice->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.blitterOperationsSupported = true;
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &queueDesc,
                                                                               internalEngine,
                                                                               NEO::EngineGroupType::copy,
                                                                               returnValue));
    ASSERT_NE(nullptr, commandList0);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList0.get());

    auto cmdQueue = whiteBoxCmdList->cmdQImmediate;
    if (neoDevice->getInternalCopyEngine()) {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalCopyEngine()->commandStreamReceiver);
    } else {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalEngine().commandStreamReceiver);
    }

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHWSrc = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto imageHWDst = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHWSrc->initialize(device, &desc);
    imageHWDst->initialize(device, &desc);

    ze_image_region_t srcRegion = {4, 4, 4, 2, 2, 2};
    ze_image_region_t dstRegion = {2, 2, 2, 4, 4, 4};
    CmdListMemoryCopyParams copyParams = {};
    returnValue = commandList0->appendImageCopyRegion(imageHWDst->toHandle(), imageHWSrc->toHandle(), &dstRegion, &srcRegion, nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, returnValue);
}

HWTEST2_F(CommandListCreateWithBcs, givenImmediateCommandListWhenCopyFromImageToImageUsingRenderThenSuccessIsReturned, IsAtLeastXeCore) {
    const ze_command_queue_desc_t queueDesc = {};
    bool internalEngine = true;

    neoDevice->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.blitterOperationsSupported = true;
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &queueDesc,
                                                                               internalEngine,
                                                                               NEO::EngineGroupType::copy,
                                                                               returnValue));
    ASSERT_NE(nullptr, commandList0);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList0.get());

    auto cmdQueue = whiteBoxCmdList->cmdQImmediate;
    if (neoDevice->getInternalCopyEngine()) {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalCopyEngine()->commandStreamReceiver);
    } else {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalEngine().commandStreamReceiver);
    }

    ze_image_desc_t desc = {};
    desc.stype = ZE_STRUCTURE_TYPE_IMAGE_DESC;
    desc.type = ZE_IMAGE_TYPE_3D;
    desc.format.layout = ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8;
    desc.format.type = ZE_IMAGE_FORMAT_TYPE_UINT;
    desc.width = 11;
    desc.height = 13;
    desc.depth = 17;

    desc.format.x = ZE_IMAGE_FORMAT_SWIZZLE_A;
    desc.format.y = ZE_IMAGE_FORMAT_SWIZZLE_0;
    desc.format.z = ZE_IMAGE_FORMAT_SWIZZLE_1;
    desc.format.w = ZE_IMAGE_FORMAT_SWIZZLE_X;

    auto imageHWSrc = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    auto imageHWDst = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    imageHWSrc->initialize(device, &desc);
    imageHWDst->initialize(device, &desc);
    CmdListMemoryCopyParams copyParams = {};
    returnValue = commandList0->appendImageCopy(imageHWDst->toHandle(), imageHWSrc->toHandle(), nullptr, 0, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
}

HWTEST_F(CommandListCreateWithBcs, givenImmediateCommandListWhenMemoryCopyRegionWithSignalAndInvalidWaitHandleUsingCopyEngineThenErrorIsReturned) {
    const ze_command_queue_desc_t desc = {};
    bool internalEngine = true;

    neoDevice->getRootDeviceEnvironment().getMutableHardwareInfo()->capabilityTable.blitterOperationsSupported = true;
    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList0(CommandList::createImmediate(device,
                                                                               &desc,
                                                                               internalEngine,
                                                                               NEO::EngineGroupType::copy,
                                                                               result));
    ASSERT_NE(nullptr, commandList0);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList0.get());

    auto cmdQueue = whiteBoxCmdList->cmdQImmediate;
    if (neoDevice->getInternalCopyEngine()) {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalCopyEngine()->commandStreamReceiver);
    } else {
        EXPECT_EQ(cmdQueue->getCsr(), neoDevice->getInternalEngine().commandStreamReceiver);
    }

    void *srcBuffer = reinterpret_cast<void *>(0x1234);
    void *dstBuffer = reinterpret_cast<void *>(0x2345);
    uint32_t width = 16;
    uint32_t height = 16;

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 2;
    auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, result));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    std::vector<ze_event_handle_t> events;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
    auto event = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event.get());
    eventDesc.index = 1;
    auto event1 = std::unique_ptr<L0::Event>(L0::Event::create<typename FamilyType::TimestampPacketType>(eventPool.get(), &eventDesc, device, result));
    events.push_back(event1.get());

    ze_copy_region_t sr = {0U, 0U, 0U, width, height, 0U};
    ze_copy_region_t dr = {0U, 0U, 0U, width, height, 0U};
    result = commandList0->appendMemoryCopyRegion(dstBuffer, &dr, width, 0,
                                                  srcBuffer, &sr, width, 0, events[0], 1, nullptr, copyParams);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

TEST_F(CommandListCreateTests, whenCreatingImmCmdListWithASyncModeAndAppendSignalEventWithTimestampThenUpdateTaskCountNeededFlagIsDisabled) {
    ze_command_queue_desc_t desc = {};
    desc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::renderCompute, returnValue));
    ASSERT_NE(nullptr, commandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

    EXPECT_EQ(device, commandList->getDevice());
    EXPECT_TRUE(commandList->isImmediateType());
    EXPECT_NE(nullptr, whiteBoxCmdList->cmdQImmediate);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE | ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = 0;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;

    ze_event_handle_t event = nullptr;

    std::unique_ptr<L0::EventPool> eventPool(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_NE(nullptr, eventPool);

    eventPool->createEvent(&eventDesc, &event);

    std::unique_ptr<Event> eventObject(static_cast<Event *>(L0::Event::fromHandle(event)));
    ASSERT_NE(nullptr, eventObject->csrs[0]);
    ASSERT_EQ(device->getNEODevice()->getDefaultEngine().commandStreamReceiver, eventObject->csrs[0]);

    CmdListSignalEventParameters signalEventParameters = {
        .relaxedOrderingDispatch = false,
    };
    commandList->appendSignalEvent(event, signalEventParameters);

    auto result = eventObject->hostSignal(false);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(eventObject->queryStatus(0), ZE_RESULT_SUCCESS);
}

TEST_F(CommandListCreateTests, whenCreatingImmCmdListWithASyncModeAndAppendBarrierThenUpdateTaskCountNeededFlagIsDisabled) {
    ze_command_queue_desc_t desc = {};
    desc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::renderCompute, returnValue));
    ASSERT_NE(nullptr, commandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

    EXPECT_EQ(device, commandList->getDevice());
    EXPECT_TRUE(commandList->isImmediateType());
    EXPECT_NE(nullptr, whiteBoxCmdList->cmdQImmediate);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE | ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;

    ze_event_handle_t event = nullptr;

    std::unique_ptr<L0::EventPool> eventPool(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_NE(nullptr, eventPool);

    eventPool->createEvent(&eventDesc, &event);

    std::unique_ptr<Event> eventObject(static_cast<Event *>(L0::Event::fromHandle(event)));
    ASSERT_NE(nullptr, eventObject->csrs[0]);
    ASSERT_EQ(device->getNEODevice()->getDefaultEngine().commandStreamReceiver, eventObject->csrs[0]);
    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = true,
        .waitForImplicitInOrderDependency = true,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    CmdListSignalEventParameters signalEventParameters = {
        .relaxedOrderingDispatch = false,
    };
    commandList->appendBarrier(event, 0, nullptr, waitEventsParameters, signalEventParameters);

    auto result = eventObject->hostSignal(false);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(eventObject->queryStatus(0), ZE_RESULT_SUCCESS);

    commandList->appendBarrier(event, 0, nullptr, waitEventsParameters, signalEventParameters);
}

TEST_F(CommandListCreateTests, whenCreatingImmCmdListWithASyncModeAndAppendEventResetThenUpdateTaskCountNeededFlagIsDisabled) {
    ze_command_queue_desc_t desc = {};
    desc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::renderCompute, returnValue));
    ASSERT_NE(nullptr, commandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

    EXPECT_EQ(device, commandList->getDevice());
    EXPECT_TRUE(commandList->isImmediateType());
    EXPECT_NE(nullptr, whiteBoxCmdList->cmdQImmediate);

    ze_event_pool_desc_t eventPoolDesc = {};
    eventPoolDesc.count = 1;
    eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE | ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP;

    ze_event_desc_t eventDesc = {};
    eventDesc.index = 0;
    eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
    eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;

    ze_event_handle_t event = nullptr;

    std::unique_ptr<L0::EventPool> eventPool(EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_NE(nullptr, eventPool);

    eventPool->createEvent(&eventDesc, &event);

    std::unique_ptr<Event> eventObject(static_cast<Event *>(L0::Event::fromHandle(event)));
    ASSERT_NE(nullptr, eventObject->csrs[0]);
    ASSERT_EQ(device->getNEODevice()->getDefaultEngine().commandStreamReceiver, eventObject->csrs[0]);

    commandList->appendEventReset(event);

    auto result = eventObject->hostSignal(false);
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(eventObject->queryStatus(0), ZE_RESULT_SUCCESS);
}

TEST_F(CommandListCreateWithBcs, givenQueueDescriptionwhenCreatingImmediateCommandListForCopyEnigneThenItHasImmediateCommandQueueCreated) {
    auto &engineGroups = neoDevice->getRegularEngineGroups();
    for (uint32_t ordinal = 0; ordinal < engineGroups.size(); ordinal++) {
        for (uint32_t index = 0; index < engineGroups[ordinal].engines.size(); index++) {
            ze_command_queue_desc_t desc = {};
            desc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
            desc.ordinal = ordinal;
            desc.index = index;
            ze_result_t returnValue;
            std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::copy, returnValue));
            ASSERT_NE(nullptr, commandList);
            auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

            EXPECT_EQ(device, commandList->getDevice());
            EXPECT_TRUE(commandList->isImmediateType());
            EXPECT_NE(nullptr, whiteBoxCmdList->cmdQImmediate);

            ze_event_pool_desc_t eventPoolDesc = {};
            eventPoolDesc.count = 3;
            eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;

            ze_event_desc_t eventDesc = {};
            eventDesc.signal = ZE_EVENT_SCOPE_FLAG_HOST;
            eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
            auto eventPool = std::unique_ptr<L0::EventPool>(L0::EventPool::create(driverHandle.get(), context, 0, nullptr, &eventPoolDesc, returnValue));
            EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
            auto event = std::unique_ptr<L0::Event>(getHelper<L0GfxCoreHelper>().createEvent(eventPool.get(), &eventDesc, device, returnValue));
            auto event1 = std::unique_ptr<L0::Event>(getHelper<L0GfxCoreHelper>().createEvent(eventPool.get(), &eventDesc, device, returnValue));
            auto event2 = std::unique_ptr<L0::Event>(getHelper<L0GfxCoreHelper>().createEvent(eventPool.get(), &eventDesc, device, returnValue));
            ze_event_handle_t events[] = {event1->toHandle(), event2->toHandle()};

            CmdListWaitEventParameters waitEventsParameters = {
                .outWaitCmds = nullptr,
                .relaxedOrderingAllowed = false,
                .trackDependencies = true,
                .waitForImplicitInOrderDependency = true,
                .skipAddingWaitEventsToResidency = false,
                .dualStreamCopyOffloadOperation = false,
            };
            CmdListSignalEventParameters signalEventParameters = {
                .relaxedOrderingDispatch = false,
            };
            commandList->appendBarrier(nullptr, 0, nullptr, waitEventsParameters, signalEventParameters);
            commandList->appendBarrier(event->toHandle(), 2, events, waitEventsParameters, signalEventParameters);

            auto result = event->hostSignal(false);
            ASSERT_EQ(ZE_RESULT_SUCCESS, result);
            result = event1->hostSignal(false);
            ASSERT_EQ(ZE_RESULT_SUCCESS, result);
            result = event2->hostSignal(false);
            ASSERT_EQ(ZE_RESULT_SUCCESS, result);
        }
    }
}

HWTEST2_F(CommandListCreateWithBcs,
          givenInternalImmediateCommandListCreatedAsLinkedCopyWhenUsingInternalCopyEngineThenSelectCopyTypeCommandList, IsAtLeastXeCore) {
    const ze_command_queue_desc_t queueDesc = {};
    bool internalEngine = true;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device,
                                                                              &queueDesc,
                                                                              internalEngine,
                                                                              NEO::EngineGroupType::linkedCopy,
                                                                              returnValue));
    ASSERT_NE(nullptr, commandList);
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

    auto cmdQueue = whiteBoxCmdList->cmdQImmediate;
    auto internalCopyEngine = neoDevice->getInternalCopyEngine();
    EXPECT_NE(nullptr, internalCopyEngine);
    EXPECT_EQ(cmdQueue->getCsr(), internalCopyEngine->commandStreamReceiver);
    EXPECT_TRUE(commandList->isCopyOnly(false));
}

HWTEST_F(CommandListCreateTests, whenGettingCommandsToPatchThenCorrectValuesAreReturned) {
    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    EXPECT_EQ(&commandList->requiredStreamState, &commandList->getRequiredStreamState());
    EXPECT_EQ(&commandList->finalStreamState, &commandList->getFinalStreamState());
}

HWTEST_F(CommandListCreateTests, givenNonEmptyCommandsToPatchWhenClearCommandsToPatchIsCalledThenCommandsAreCorrectlyCleared) {

    auto pCommandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    EXPECT_TRUE(pCommandList->commandsToPatch.empty());
    EXPECT_NO_THROW(pCommandList->clearCommandsToPatch());
    EXPECT_TRUE(pCommandList->commandsToPatch.empty());

    {
        CommandToPatchOnQueue commandToPatch{
            PatchInvalidPatchType{}};
        pCommandList->commandsToPatch.push_back(commandToPatch);
        EXPECT_ANY_THROW(pCommandList->clearCommandsToPatch());
        pCommandList->commandsToPatch.clear();
    }

    {
        pCommandList->commandsToPatch.push_back(PatchFrontEndState{});
        EXPECT_ANY_THROW(pCommandList->clearCommandsToPatch());
        pCommandList->commandsToPatch.clear();
    }

    if constexpr (FamilyType::isHeaplessRequired() == false) {
        using FrontEndStateCommand = typename FamilyType::FrontEndStateCommand;

        CommandToPatchOnQueue commandToPatch{
            PatchFrontEndState{
                .pCommand = new FrontEndStateCommand,
            }};

        pCommandList->commandsToPatch.push_back(commandToPatch);
        EXPECT_NO_THROW(pCommandList->clearCommandsToPatch());
        EXPECT_TRUE(pCommandList->commandsToPatch.empty());
    }
    {
        pCommandList->commandsToPatch.push_back(PatchDebugPause{});
        EXPECT_ANY_THROW(pCommandList->clearCommandsToPatch());
        pCommandList->commandsToPatch.clear();
    }

    {
        PatchDebugPause p{};
        p.pCommand = reinterpret_cast<void *>(0x1234);
        pCommandList->commandsToPatch.push_back(p);

        EXPECT_NO_THROW(pCommandList->clearCommandsToPatch());
        EXPECT_TRUE(pCommandList->commandsToPatch.empty());
    }

    {
        pCommandList->commandsToPatch.push_back(PatchComputeWalkerImplicitArgsScratch{});
        EXPECT_NO_THROW(pCommandList->clearCommandsToPatch());
        EXPECT_TRUE(pCommandList->commandsToPatch.empty());
    }

    {
        pCommandList->commandsToPatch.push_back(PatchComputeWalkerInlineDataScratch{});
        EXPECT_NO_THROW(pCommandList->clearCommandsToPatch());
        EXPECT_TRUE(pCommandList->commandsToPatch.empty());
    }

    {
        CommandToPatchOnQueue commandToPatch{
            PatchHostFunctionId{}};

        pCommandList->commandsToPatch.push_back(commandToPatch);
        EXPECT_NO_THROW(pCommandList->clearCommandsToPatch());
        EXPECT_TRUE(pCommandList->commandsToPatch.empty());
    }
    {
        CommandToPatchOnQueue commandToPatch{
            PatchHostFunctionWait{}};

        pCommandList->commandsToPatch.push_back(commandToPatch);
        EXPECT_NO_THROW(pCommandList->clearCommandsToPatch());
        EXPECT_TRUE(pCommandList->commandsToPatch.empty());
    }
}

template <NEO::AllocationType allocType>
class MyDeviceMock : public MockDeviceImp {
  public:
    using MockDeviceImp::MockDeviceImp;
    NEO::GraphicsAllocation *allocateMemoryFromHostPtr(const void *buffer, size_t size, bool hostCopyAllowed) override {
        auto alloc = std::make_unique<NEO::MockGraphicsAllocation>(const_cast<void *>(buffer), reinterpret_cast<uintptr_t>(buffer), size);
        alloc->allocationType = allocType;
        return alloc.release();
    }
    const NEO::HardwareInfo &getHwInfo() const override {
        return neoDevice->getHardwareInfo();
    }
};

HWTEST_F(CommandListCreateTests, givenHostPtrAllocWhenInternalMemCreatedThenNewAllocAddedToDeallocationContainer) {
    auto myDevice = std::make_unique<MyDeviceMock<NEO::AllocationType::internalHostMemory>>(device->getNEODevice());
    myDevice->neoDevice = device->getNEODevice();
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(myDevice.get(), NEO::EngineGroupType::copy, 0u);
    auto buffer = std::make_unique<uint8_t>(0x100);

    auto deallocationSize = commandList->commandContainer.getDeallocationContainer().size();
    auto alloc = commandList->getHostPtrAlloc(buffer.get(), 0x80, true, false);
    EXPECT_EQ(deallocationSize + 1, commandList->commandContainer.getDeallocationContainer().size());
    EXPECT_NE(alloc, nullptr);
    driverHandle->getMemoryManager()->freeGraphicsMemory(alloc);
    commandList->commandContainer.getDeallocationContainer().clear();
}

HWTEST_F(CommandListCreateTests, givenHostPtrAllocWhenExternalMemCreatedThenNewAllocAddedToHostPtrMap) {
    auto myDevice = std::make_unique<MyDeviceMock<NEO::AllocationType::externalHostPtr>>(device->getNEODevice());
    myDevice->neoDevice = device->getNEODevice();
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(myDevice.get(), NEO::EngineGroupType::copy, 0u);
    auto buffer = std::make_unique<uint8_t>(0x100);

    auto hostPtrMapSize = commandList->getHostPtrMap().size();
    auto alloc = commandList->getHostPtrAlloc(buffer.get(), 0x100, true, false);
    EXPECT_EQ(hostPtrMapSize + 1, commandList->getHostPtrMap().size());
    EXPECT_NE(alloc, nullptr);
    driverHandle->getMemoryManager()->freeGraphicsMemory(alloc);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateWithBcs, givenHostPtrAllocAndImmediateCmdListWhenExternalMemCreatedThenNewAllocAddedToInternalAllocationStorage) {
    auto myDevice = std::make_unique<MyDeviceMock<NEO::AllocationType::externalHostPtr>>(device->getNEODevice());
    myDevice->neoDevice = device->getNEODevice();
    CommandStreamReceiver *csr = neoDevice->getInternalCopyEngine() ? neoDevice->getInternalCopyEngine()->commandStreamReceiver : neoDevice->getInternalEngine().commandStreamReceiver;
    ze_command_queue_desc_t desc = {};

    auto queue = std::make_unique<Mock<CommandQueue>>(device, csr, &desc);

    auto commandList = std::make_unique<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(myDevice.get(), NEO::EngineGroupType::copy, 0u);
    commandList->cmdListType = CommandList::CommandListType::typeImmediate;

    commandList->cmdQImmediate = queue.get();
    auto buffer = std::make_unique<uint8_t>(0x100);

    EXPECT_TRUE(commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());
    auto alloc = commandList->getHostPtrAlloc(buffer.get(), 0x100, true, false);
    EXPECT_FALSE(commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations().peekIsEmpty());
    EXPECT_EQ(alloc, MockAllocationsList::whiteboxCast(commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations()).peekFront());
    EXPECT_EQ(commandList->getCsr(false)->peekTaskCount(), MockAllocationsList::whiteboxCast(commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations()).peekFront()->getTaskCount(commandList->getCsr(false)->getOsContext().getContextId()));
    EXPECT_EQ(1u, MockAllocationsList::whiteboxCast(commandList->getCsr(false)->getInternalAllocationStorage()->getTemporaryAllocations()).peekFront()->getHostPtrTaskCountAssignment());
}

HWTEST_F(CommandListCreateTests, givenInternalMemWithinDifferentAllocWhenResolveAlignedAllocationCalledThenReturnNewAlloc) {
    auto myDevice = std::make_unique<MyDeviceMock<NEO::AllocationType::internalHostMemory>>(device->getNEODevice());
    myDevice->neoDevice = device->getNEODevice();
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(myDevice.get(), NEO::EngineGroupType::copy, 0u);
    auto buffer = std::make_unique<uint8_t>(0x100);

    auto outData1 = commandList->resolveAlignedAllocation(device, buffer.get(), 0x100, nullptr, {.hostCopyAllowed = true});
    auto outData2 = commandList->resolveAlignedAllocation(device, &buffer.get()[5], 0x1, nullptr, {.hostCopyAllowed = true});
    EXPECT_NE(outData1.alloc, outData2.alloc);
    driverHandle->getMemoryManager()->freeGraphicsMemory(outData1.alloc);
    driverHandle->getMemoryManager()->freeGraphicsMemory(outData2.alloc);
    commandList->commandContainer.getDeallocationContainer().clear();
}
HWTEST_F(CommandListCreateTests, givenExternalMemWithinDifferentAllocWhenResolveAlignedAllocationCalledThenReturnPreviouslyAllocatedMem) {
    auto myDevice = std::make_unique<MyDeviceMock<NEO::AllocationType::externalHostPtr>>(device->getNEODevice());
    myDevice->neoDevice = device->getNEODevice();
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(myDevice.get(), NEO::EngineGroupType::copy, 0u);
    auto buffer = std::make_unique<uint8_t>(0x100);

    auto outData1 = commandList->resolveAlignedAllocation(device, buffer.get(), 0x100, nullptr, {.hostCopyAllowed = true});
    auto outData2 = commandList->resolveAlignedAllocation(device, &buffer.get()[5], 0x1, nullptr, {.hostCopyAllowed = true});
    EXPECT_EQ(outData1.alloc, outData2.alloc);
    driverHandle->getMemoryManager()->freeGraphicsMemory(outData1.alloc);
    commandList->hostPtrMap.clear();
}

HWTEST_F(CommandListCreateTests, givenHostPtrNotAcceptedAsExternalAllocationWhenResolveAlignedAllocationCalledForUnalignedHostPtrThenHostCopyIsUsedFromItsFirstByte) {
    auto commandList = std::make_unique<WhiteBox<::L0::CommandListCoreFamily<FamilyType::gfxCoreFamily>>>();
    commandList->initialize(device, NEO::EngineGroupType::copy, 0u);

    auto memoryManager = static_cast<NEO::MockMemoryManager *>(driverHandle->getMemoryManager());
    memoryManager->isMockHostMemoryManager = true;
    memoryManager->forceFailureInAllocationWithHostPointer = true;

    constexpr size_t copySize = MemoryConstants::pageSize;
    auto hostBuffer = std::make_unique<uint32_t[]>(copySize / sizeof(uint32_t) + 1);
    auto alignedHostPtr = reinterpret_cast<uint8_t *>(hostBuffer.get());
    for (size_t i = 0; i < copySize + sizeof(uint32_t); i++) {
        alignedHostPtr[i] = static_cast<uint8_t>(i + 1);
    }

    for (size_t hostPtrOffset = 1; hostPtrOffset < sizeof(uint32_t); hostPtrOffset++) {
        auto srcPtr = ptrOffset(alignedHostPtr, hostPtrOffset);
        auto outData = commandList->resolveAlignedAllocation(device, srcPtr, copySize, nullptr, {.hostCopyAllowed = true});
        ASSERT_NE(nullptr, outData.alloc);
        EXPECT_EQ(NEO::AllocationType::internalHostMemory, outData.alloc->getAllocationType());
        EXPECT_NE(static_cast<void *>(srcPtr), outData.alloc->getUnderlyingBuffer());
        EXPECT_EQ(0, memcmp(srcPtr, outData.alloc->getUnderlyingBuffer(), copySize));

        EXPECT_EQ(0u, outData.offset);
        EXPECT_EQ(outData.alloc->getGpuAddress(), outData.alignedAllocationPtr + outData.offset);
        EXPECT_EQ(0u, commandList->getRegionOffsetForAppendMemoryCopyBlitRegion(&outData));
    }

    memoryManager->isMockHostMemoryManager = false;
    memoryManager->forceFailureInAllocationWithHostPointer = false;
}

struct FrontEndStateTestingAllowed {
    template <PRODUCT_FAMILY productFamily>
    static constexpr bool isMatched() {
        return IsAtLeastXeCore::isMatched<productFamily>() && !(TestTraits<NEO::ToGfxCoreFamily<productFamily>::get()>::heaplessRequired);
    }
};

using FrontEndPrimaryBatchBufferCommandListTest = Test<FrontEndCommandListFixture<1>>;

HWTEST2_F(FrontEndPrimaryBatchBufferCommandListTest,
          givenFrontEndTrackingIsUsedWhenPropertyDisableEuFusionSupportedThenExpectFrontEndAddedToPatchlist,
          FrontEndStateTestingAllowed) {
    using CFE_STATE = typename FamilyType::CFE_STATE;

    NEO::FrontEndPropertiesSupport fePropertiesSupport = {};
    auto &productHelper = device->getProductHelper();
    productHelper.fillFrontEndPropertiesSupportStructure(fePropertiesSupport, device->getHwInfo());

    EXPECT_TRUE(commandList->frontEndStateTracking);

    auto &cmdStream = *commandList->getCmdContainer().getCommandStream();

    ze_group_count_t groupCount{1, 1, 1};
    CmdListKernelLaunchParams launchParams = {};
    ze_result_t result;
    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &commandsToPatch = commandList->commandsToPatch;
    EXPECT_EQ(0u, commandsToPatch.size());

    mockKernelImmData->kernelDescriptor->kernelAttributes.perThreadScratchSize[0] = 0x40;
    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.requiresDisabledEUFusion = 1;

    size_t usedBefore = cmdStream.getUsed();
    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.disableEuFusion) {
        ASSERT_EQ(1u, commandsToPatch.size());
        CommandToPatchOnQueue &cfePatchVariant = commandsToPatch[0];

        auto *cfePatch = std::get_if<PatchFrontEndState>(&cfePatchVariant);
        ASSERT_NE(nullptr, cfePatch);

        void *expectedDestination = ptrOffset(cmdStream.getCpuBase(), usedBefore);
        EXPECT_EQ(expectedDestination, cfePatch->pDestination);

        auto cfeCmd = genCmdCast<CFE_STATE *>(cfePatch->pCommand);
        ASSERT_NE(nullptr, cfeCmd);
        EXPECT_TRUE(NEO::UnitTestHelperWithHeap<FamilyType>::getDisableFusionStateFromFrontEndCommand(*cfeCmd));
        EXPECT_EQ(0u, cfeCmd->getScratchSpaceBuffer());
    } else {
        EXPECT_EQ(0u, commandsToPatch.size());
    }

    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.disableEuFusion) {
        EXPECT_EQ(1u, commandsToPatch.size());
    } else {
        EXPECT_EQ(0u, commandsToPatch.size());
    }

    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.requiresDisabledEUFusion = 0;

    usedBefore = cmdStream.getUsed();
    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.disableEuFusion) {
        ASSERT_EQ(2u, commandsToPatch.size());
        CommandToPatchOnQueue &cfePatchVariant = commandsToPatch[1];

        auto *cfePatch = std::get_if<PatchFrontEndState>(&cfePatchVariant);
        ASSERT_NE(nullptr, cfePatch);

        void *expectedDestination = ptrOffset(cmdStream.getCpuBase(), usedBefore);
        EXPECT_EQ(expectedDestination, cfePatch->pDestination);

        auto cfeCmd = genCmdCast<CFE_STATE *>(cfePatch->pCommand);
        ASSERT_NE(nullptr, cfeCmd);
        EXPECT_FALSE(NEO::UnitTestHelperWithHeap<FamilyType>::getDisableFusionStateFromFrontEndCommand(*cfeCmd));
        EXPECT_EQ(0u, cfeCmd->getScratchSpaceBuffer());
    }

    mockKernelImmData->kernelDescriptor->kernelAttributes.flags.requiresDisabledEUFusion = 1;

    usedBefore = cmdStream.getUsed();
    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.disableEuFusion) {
        ASSERT_EQ(3u, commandsToPatch.size());
        CommandToPatchOnQueue &cfePatchVariant = commandsToPatch[2];

        auto *cfePatch = std::get_if<PatchFrontEndState>(&cfePatchVariant);
        ASSERT_NE(nullptr, cfePatch);

        void *expectedDestination = ptrOffset(cmdStream.getCpuBase(), usedBefore);
        EXPECT_EQ(expectedDestination, cfePatch->pDestination);

        auto cfeCmd = genCmdCast<CFE_STATE *>(cfePatch->pCommand);
        ASSERT_NE(nullptr, cfeCmd);
        EXPECT_TRUE(NEO::UnitTestHelperWithHeap<FamilyType>::getDisableFusionStateFromFrontEndCommand(*cfeCmd));
        EXPECT_EQ(0u, cfeCmd->getScratchSpaceBuffer());
    } else {
        EXPECT_EQ(0u, commandsToPatch.size());
    }

    result = commandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto commandListHandle = commandList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    result = commandQueue->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.disableEuFusion) {
        ASSERT_EQ(3u, commandsToPatch.size());

        bool disableFusionStates[] = {true, false, true};
        uint32_t disableFusionStatesIdx = 0;

        for (const auto &cfeToPatchVariant : commandsToPatch) {
            auto *cfeToPatch = std::get_if<PatchFrontEndState>(&cfeToPatchVariant);
            ASSERT_NE(nullptr, cfeToPatch);

            auto cfeCmd = genCmdCast<CFE_STATE *>(cfeToPatch->pDestination);
            ASSERT_NE(nullptr, cfeCmd);

            EXPECT_EQ(disableFusionStates[disableFusionStatesIdx++],
                      NEO::UnitTestHelperWithHeap<FamilyType>::getDisableFusionStateFromFrontEndCommand(*cfeCmd));
            EXPECT_NE(0u, cfeCmd->getScratchSpaceBuffer());
        }

        result = commandList->reset();
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, commandsToPatch.size());
    }
}

HWTEST2_F(FrontEndPrimaryBatchBufferCommandListTest,
          givenFrontEndTrackingCmdListIsExecutedWhenPropertyComputeDispatchAllWalkerSupportedThenExpectFrontEndAddedToPatchlist,
          FrontEndStateTestingAllowed) {
    using CFE_STATE = typename FamilyType::CFE_STATE;

    NEO::FrontEndPropertiesSupport fePropertiesSupport = {};
    auto &productHelper = device->getProductHelper();
    productHelper.fillFrontEndPropertiesSupportStructure(fePropertiesSupport, device->getHwInfo());

    mockKernelImmData->kernelDescriptor->kernelAttributes.perThreadScratchSize[0] = 0x40;

    EXPECT_TRUE(commandList->frontEndStateTracking);
    EXPECT_TRUE(commandQueue->frontEndStateTracking);

    ze_group_count_t groupCount{1, 1, 1};
    CmdListKernelLaunchParams launchParams = {};

    ze_result_t result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto &commandsToPatch = commandList->commandsToPatch;
    EXPECT_EQ(0u, commandsToPatch.size());

    CmdListKernelLaunchParams cooperativeParams = {};
    cooperativeParams.isCooperative = true;

    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, cooperativeParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.computeDispatchAllWalker) {
        ASSERT_EQ(1u, commandsToPatch.size());
        auto *cfePatch = std::get_if<PatchFrontEndState>(&commandsToPatch[0]);
        ASSERT_NE(nullptr, cfePatch);

        auto cfeCmd = genCmdCast<CFE_STATE *>(cfePatch->pCommand);
        ASSERT_NE(nullptr, cfeCmd);
        EXPECT_TRUE(NEO::UnitTestHelperWithHeap<FamilyType>::getComputeDispatchAllWalkerFromFrontEndCommand(*cfeCmd));
        EXPECT_EQ(0u, cfeCmd->getScratchSpaceBuffer());
    } else {
        EXPECT_EQ(0u, commandsToPatch.size());
    }

    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, cooperativeParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.computeDispatchAllWalker) {
        EXPECT_EQ(1u, commandsToPatch.size());
    } else {
        EXPECT_EQ(0u, commandsToPatch.size());
    }

    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.computeDispatchAllWalker) {
        ASSERT_EQ(2u, commandsToPatch.size());

        auto *cfePatch = std::get_if<PatchFrontEndState>(&commandsToPatch[1]);
        ASSERT_NE(nullptr, cfePatch);

        auto cfeCmd = genCmdCast<CFE_STATE *>(cfePatch->pCommand);
        ASSERT_NE(nullptr, cfeCmd);
        EXPECT_FALSE(NEO::UnitTestHelperWithHeap<FamilyType>::getComputeDispatchAllWalkerFromFrontEndCommand(*cfeCmd));
        EXPECT_EQ(0u, cfeCmd->getScratchSpaceBuffer());
    } else {
        EXPECT_EQ(0u, commandsToPatch.size());
    }

    result = commandList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, cooperativeParams);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.computeDispatchAllWalker) {
        ASSERT_EQ(3u, commandsToPatch.size());
        auto *cfePatch = std::get_if<PatchFrontEndState>(&commandsToPatch[2]);
        ASSERT_NE(nullptr, cfePatch);

        auto cfeCmd = genCmdCast<CFE_STATE *>(cfePatch->pCommand);
        ASSERT_NE(nullptr, cfeCmd);
        EXPECT_TRUE(NEO::UnitTestHelperWithHeap<FamilyType>::getComputeDispatchAllWalkerFromFrontEndCommand(*cfeCmd));
        EXPECT_EQ(0u, cfeCmd->getScratchSpaceBuffer());
    } else {
        EXPECT_EQ(0u, commandsToPatch.size());
    }

    result = commandList->close();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto commandListHandle = commandList->toHandle();
    CommandListExecutionInternalOptions internalOptions = {};
    internalOptions.performMigration = true;
    result = commandQueue->executeCommandLists(1, &commandListHandle, nullptr, internalOptions);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    if (fePropertiesSupport.computeDispatchAllWalker) {
        ASSERT_EQ(3u, commandsToPatch.size());

        bool computeDispatchAllWalkerStates[] = {true, false, true};
        uint32_t computeDispatchAllWalkerStatesIdx = 0;

        for (const auto &cfeToPatch : commandsToPatch) {
            auto *pCmd = std::get_if<PatchFrontEndState>(&cfeToPatch);
            ASSERT_NE(nullptr, pCmd);

            auto cfeCmd = genCmdCast<CFE_STATE *>(pCmd->pDestination);
            ASSERT_NE(nullptr, cfeCmd);

            EXPECT_EQ(computeDispatchAllWalkerStates[computeDispatchAllWalkerStatesIdx++],
                      NEO::UnitTestHelperWithHeap<FamilyType>::getComputeDispatchAllWalkerFromFrontEndCommand(*cfeCmd));
            EXPECT_NE(0u, cfeCmd->getScratchSpaceBuffer());
        }

        result = commandList->reset();
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(0u, commandsToPatch.size());
    }
}

HWTEST_F(CommandListCreateTests, givenForcePatchPreambleDebugSetToValueWhenCommandListCreatedThenPatchPreambleFlagIsToDebugKey) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceEnableRegularCmdListPatchPreamble.set(0);

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    EXPECT_FALSE(commandList->isPatchPreambleEnabled());

    debugManager.flags.ForceEnableRegularCmdListPatchPreamble.set(1);
    commandList.reset(CommandList::create(device, NEO::EngineGroupType::compute, 0u, returnValue, false));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    EXPECT_TRUE(commandList->isPatchPreambleEnabled());
}

} // namespace ult
} // namespace L0
