/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/built_ins/sip.h"
#include "shared/source/command_container/cmdcontainer.h"
#include "shared/source/command_stream/tag_allocation_layout.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/memory_manager/local_memory_usage.h"
#include "shared/source/memory_manager/memory_banks.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/linux/drm_fabric.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler_bind.h"
#include "shared/source/os_interface/linux/i915.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/linux/mock_drm_allocation.h"
#include "shared/test/common/mocks/linux/mock_drm_command_stream_receiver.h"
#include "shared/test/common/mocks/linux/mock_drm_memory_manager.h"
#include "shared/test/common/mocks/linux/mock_ioctl_helper.h"
#include "shared/test/common/mocks/linux/mock_os_context_linux.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gfx_partition.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_gmm_client_context_base.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"
#include "shared/test/common/mocks/mock_host_ptr_manager.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/mocks/mock_release_helper.h"
#include "shared/test/common/os_interface/linux/drm_memory_manager_fixture.h"
#include "shared/test/common/os_interface/linux/drm_mock_cache_info.h"
#include "shared/test/common/os_interface/linux/drm_mock_memory_info.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "clos_matchers.h"
#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <vector>

namespace NEO {
namespace SysCalls {
extern bool failMmap;
extern bool failMunmap;
} // namespace SysCalls
} // namespace NEO

namespace {
using DrmMemoryManagerTest = Test<DrmMemoryManagerFixture>;
using DrmMemoryManagerWithLocalMemoryTest = Test<DrmMemoryManagerWithLocalMemoryFixture>;
using DrmMemoryManagerWithExplicitExpectationsTest = Test<DrmMemoryManagerFixtureWithoutQuietIoctlExpectation>;
using DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest = Test<DrmMemoryManagerFixtureWithLocalMemoryAndWithoutQuietIoctlExpectation>;
using DrmMemoryManagerUSMHostAllocationTests = Test<DrmMemoryManagerFixture>;

AllocationProperties createAllocationProperties(uint32_t rootDeviceIndex, size_t size, bool forcePin) {
    MockAllocationProperties properties(rootDeviceIndex, size);
    properties.alignment = MemoryConstants::preferredAlignment;
    properties.flags.forcePin = forcePin;
    return properties;
}

enum class KmdIsaFailingStep {
    gemCreateExt,
    mmapOffset,
};

MockedMemoryInfo *installMockedMemoryInfo(DrmMockCustom &drm) {
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {static_cast<uint16_t>(drm.getIoctlHelper()->getDrmParamValue(DrmParam::memoryClassSystem)), 0};
    drm.memoryInfo.reset(new MockedMemoryInfo(regionInfo, drm));
    return static_cast<MockedMemoryInfo *>(drm.getMemoryInfo());
}

void setAnonymousMmapFunctions(TestedDrmMemoryManager &memoryManager) {
    memoryManager.mmapFunction = [](void *addr, size_t len, int prot, int flags, int, off_t) noexcept {
        return NEO::SysCalls::mmap(addr, len, prot, flags | MAP_ANONYMOUS, -1, 0);
    };
    memoryManager.munmapFunction = [](void *addr, size_t len) noexcept {
        return NEO::SysCalls::munmap(addr, len);
    };
}
} // namespace

namespace {
void *capturedHostMmapAddr = nullptr;
size_t capturedHostMmapLen = 0u;
off_t capturedHostMmapOffset = 0;
int capturedHostMmapProt = 0;
int capturedHostMmapFlags = 0;
void *capturingHostMmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset) throw() {
    capturedHostMmapAddr = addr;
    capturedHostMmapLen = len;
    capturedHostMmapOffset = offset;
    capturedHostMmapProt = prot;
    capturedHostMmapFlags = flags;
    return addr;
}
size_t capturedMremapSize = 0u;
void *capturedMremapNewAddress = nullptr;
uint32_t capturedMremapCalls = 0u;
bool failCapturedMremap = false;
void *capturingMremapFixed(void *oldAddress, size_t size, void *newAddress) noexcept {
    capturedMremapSize = size;
    capturedMremapNewAddress = newAddress;
    capturedMremapCalls++;
    return failCapturedMremap ? MAP_FAILED : newAddress;
}
void *capturedNoReplaceAddress = nullptr;
size_t capturedNoReplaceSize = 0u;
uint32_t capturedNoReplaceCalls = 0u;
bool failCapturedNoReplace = false;
void *capturingMmapFixedNoReplace(void *address, size_t size) noexcept {
    capturedNoReplaceAddress = address;
    capturedNoReplaceSize = size;
    capturedNoReplaceCalls++;
    return failCapturedNoReplace ? MAP_FAILED : address;
}
void resetCapturedNoReplace() {
    capturedNoReplaceAddress = nullptr;
    capturedNoReplaceSize = 0u;
    capturedNoReplaceCalls = 0u;
    failCapturedNoReplace = false;
}
void resetCapturedMremap() {
    capturedMremapSize = 0u;
    capturedMremapNewAddress = nullptr;
    capturedMremapCalls = 0u;
    failCapturedMremap = false;
}
template <typename DrmMockT>
void enableMmapWindowRelocation(DrmMockT *drm) {
    auto ioctlHelper = std::make_unique<MockIoctlHelper>(*drm);
    ioctlHelper->isMmapWindowRelocationSupportedResult = true;
    drm->ioctlHelper = std::move(ioctlHelper);
}
} // namespace

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCallingHasPageFaultsEnabledThenReturnCorrectValue) {
    DebugManagerStateRestore dbgState;

    EXPECT_FALSE(memoryManager->hasPageFaultsEnabled(*device));

    for (auto debugFlag : {-1, 0, 1}) {
        debugManager.flags.EnableRecoverablePageFaults.set(debugFlag);
        if (debugFlag == 1) {
            EXPECT_TRUE(memoryManager->hasPageFaultsEnabled(*device));
        } else {
            EXPECT_FALSE(memoryManager->hasPageFaultsEnabled(*device));
        }
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenEnableDirectSubmissionWhenCreateDrmMemoryManagerThenGemCloseWorkerInactive) {
    DebugManagerStateRestore dbgState;
    debugManager.flags.EnableDirectSubmission.set(1);

    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);

    EXPECT_EQ(memoryManager.peekGemCloseWorker(), nullptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCallingGetImportHandleFromNullReservedHandleDataThenFailureIsReturned) {
    int result = memoryManager->getImportHandleFromReservedHandleData(nullptr, rootDeviceIndex);

    EXPECT_EQ(-1, result);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDebugFlagSetWhenUsingMmapFunctionsThenPrintContent) {
    DebugManagerStateRestore dbgState;
    debugManager.flags.PrintMmapAndMunMapCalls.set(1);

    MockDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, *executionEnvironment);

    StreamCapture capture;
    capture.captureStdout();
    size_t len = 2;
    off_t offset = 6;
    void *ptr = reinterpret_cast<void *>(0x1234);
    void *retPtr = memoryManager.mmapFunction(ptr, len, 3, 4, 5, offset);

    std::string output = capture.getCapturedStdout();
    char expected1[256] = {};

    sprintf(expected1, "mmap(%p, %zu, %d, %d, %d, %ld) = %p, errno: %d \n", ptr, len, 3, 4, 5, offset, retPtr, errno);

    EXPECT_NE(std::string::npos, output.find(expected1));

    capture.captureStdout();
    int retVal = memoryManager.munmapFunction(retPtr, len);

    output = capture.getCapturedStdout();
    char expected2[256] = {};

    sprintf(expected2, "munmap(%p, %zu) = %d, errno: %d \n", retPtr, len, retVal, errno);

    EXPECT_NE(std::string::npos, output.find(expected2));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDebugVariableWhenCreatingDrmMemoryManagerThenSetSupportForMultiStorageResources) {
    DebugManagerStateRestore dbgState;

    EXPECT_TRUE(memoryManager->supportsMultiStorageResources);

    {
        debugManager.flags.EnableMultiStorageResources.set(0);
        TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
        EXPECT_FALSE(memoryManager.supportsMultiStorageResources);
    }

    {
        debugManager.flags.EnableMultiStorageResources.set(1);
        TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
        EXPECT_TRUE(memoryManager.supportsMultiStorageResources);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenCheckForKmdMigrationThenCorrectValueIsReturned) {
    DebugManagerStateRestore restorer;
    {
        debugManager.flags.UseKmdMigration.set(1);

        auto retVal = memoryManager->isKmdMigrationAvailable(rootDeviceIndex);

        EXPECT_TRUE(retVal);
    }
    {
        debugManager.flags.UseKmdMigration.set(0);

        auto retVal = memoryManager->isKmdMigrationAvailable(rootDeviceIndex);

        EXPECT_FALSE(retVal);
    }

    this->dontTestIoctlInTearDown = true;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenGraphicsAllocationWhenAddAndRemoveAllocationToHostPtrManagerThenfragmentHasCorrectValues) {
    void *cpuPtr = (void *)0x30000;
    size_t size = 0x1000;

    const uint32_t rootDeviceIndex = 0u;
    DrmAllocation gfxAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, nullptr, cpuPtr, size, static_cast<osHandle>(1u), MemoryPool::memoryNull);
    memoryManager->addAllocationToHostPtrManager(&gfxAllocation);
    auto fragment = memoryManager->getHostPtrManager()->getFragment({gfxAllocation.getUnderlyingBuffer(), rootDeviceIndex});
    EXPECT_NE(fragment, nullptr);
    EXPECT_TRUE(fragment->driverAllocation);
    EXPECT_EQ(fragment->refCount, 1);
    EXPECT_EQ(fragment->refCount, 1);
    EXPECT_EQ(fragment->fragmentCpuPointer, cpuPtr);
    EXPECT_EQ(fragment->fragmentSize, size);
    EXPECT_NE(fragment->osInternalStorage, nullptr);
    EXPECT_EQ(static_cast<OsHandleLinux *>(fragment->osInternalStorage)->bo, gfxAllocation.getBO());
    EXPECT_EQ(nullptr, fragment->residency);

    FragmentStorage fragmentStorage = {};
    fragmentStorage.fragmentCpuPointer = cpuPtr;
    memoryManager->getHostPtrManager()->storeFragment(rootDeviceIndex, fragmentStorage);
    fragment = memoryManager->getHostPtrManager()->getFragment({gfxAllocation.getUnderlyingBuffer(), rootDeviceIndex});
    EXPECT_EQ(fragment->refCount, 2);

    fragment->driverAllocation = false;
    memoryManager->removeAllocationFromHostPtrManager(&gfxAllocation);
    fragment = memoryManager->getHostPtrManager()->getFragment({gfxAllocation.getUnderlyingBuffer(), rootDeviceIndex});
    EXPECT_EQ(fragment->refCount, 2);
    fragment->driverAllocation = true;

    memoryManager->removeAllocationFromHostPtrManager(&gfxAllocation);
    fragment = memoryManager->getHostPtrManager()->getFragment({gfxAllocation.getUnderlyingBuffer(), rootDeviceIndex});
    EXPECT_EQ(fragment->refCount, 1);

    memoryManager->removeAllocationFromHostPtrManager(&gfxAllocation);
    fragment = memoryManager->getHostPtrManager()->getFragment({gfxAllocation.getUnderlyingBuffer(), rootDeviceIndex});
    EXPECT_EQ(fragment, nullptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocatePhysicalDeviceMemoryThenSuccessReturnedAndNoVirtualMemoryAssigned) {
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemCreate = 1;
    mock->ioctlExpected.gemClose = 1;

    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.shareable = true;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocatePhysicalDeviceMemory(allocationData, status);
    EXPECT_EQ(status, MemoryManager::AllocationStatus::Success);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(0u, allocation->getGpuAddress());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenCreatePhysicalGraphicsMemoryFromSharedHandleThenSuccessReturned) {
    mock->ioctlExpected.total = -1;

    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));
    this->mock->outputHandle = 2u;

    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::buffer, false, mockDeviceBitfield);
    properties.flags.isHostInaccessibleAllocation = true;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};

    auto allocation = memoryManager->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation->getMemoryPool());

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenImportedPhysicalDeviceMemoryFreedBeforeItsMappingWhenMappingIsUnmappedThenSharedHandleIsClosedOnceAndUnregistered) {
    mock->ioctlExpected.total = -1;

    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));
    this->mock->outputHandle = 2u;
    const auto sharedHandleKey = std::make_pair(2, rootDeviceIndex);

    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::buffer, false, mockDeviceBitfield);
    properties.flags.isHostInaccessibleAllocation = true;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};

    auto physicalAllocation = memoryManager->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    ASSERT_NE(nullptr, physicalAllocation);
    EXPECT_TRUE(memoryManager->sharedBoHandles.contains(sharedHandleKey));

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation mapping(rootDeviceIndex);
    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mapping, physicalAllocation, gpuRange, MemoryConstants::pageSize, nullptr, 0u));
    auto mappedAllocation = mapping.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);

    const auto gemClosesBeforeRelease = mock->ioctlCnt.gemClose.load();
    memoryManager->freeGraphicsMemory(physicalAllocation);
    EXPECT_EQ(gemClosesBeforeRelease, mock->ioctlCnt.gemClose.load());
    EXPECT_TRUE(memoryManager->sharedBoHandles.contains(sharedHandleKey));

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mapping, mappedAllocation, gpuRange, MemoryConstants::pageSize, osContext, rootDeviceIndex));
    EXPECT_EQ(gemClosesBeforeRelease + 1, mock->ioctlCnt.gemClose.load());
    EXPECT_FALSE(memoryManager->sharedBoHandles.contains(sharedHandleKey));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSameBoHandleRegisteredOnSeveralRootDevicesWhenLookingUpEachSharedHandleThenItsSharedOwnershipIsAcquired) {
    const std::pair<int, uint32_t> registeredHandles[] = {{29, 0u}, {17, 1u}, {17, 2u}, {17, 3u}, {17, 4u}, {17, 5u}, {17, 6u}, {17, 7u}};
    std::vector<BufferObjectHandleWrapper> owners;
    owners.reserve(std::size(registeredHandles));
    for (const auto &[boHandle, handleRootDeviceIndex] : registeredHandles) {
        owners.emplace_back(boHandle, handleRootDeviceIndex);
        memoryManager->sharedBoHandles.insert({std::make_pair(boHandle, handleRootDeviceIndex), owners.back().acquireWeakOwnership()});
    }

    for (const auto &[boHandle, handleRootDeviceIndex] : registeredHandles) {
        auto sharedWrapper = memoryManager->tryToGetBoHandleWrapperWithSharedOwnership(boHandle, handleRootDeviceIndex);
        EXPECT_FALSE(sharedWrapper.canCloseBoHandle());
    }

    memoryManager->sharedBoHandles.clear();
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenUnmappedPhysicalDeviceMemoryMappingWhenSameRangeIsMappedAgainThenMappingAllocationAndItsBufferObjectAreReused) {
    mock->ioctlExpected.total = -1;

    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));
    this->mock->outputHandle = 2u;

    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::buffer, false, mockDeviceBitfield);
    properties.flags.isHostInaccessibleAllocation = true;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};

    auto physicalAllocation = memoryManager->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    ASSERT_NE(nullptr, physicalAllocation);

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation mapping(rootDeviceIndex);
    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mapping, physicalAllocation, gpuRange, MemoryConstants::pageSize, nullptr, 0u));
    auto mappedAllocation = static_cast<DrmAllocation *>(mapping.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    auto mappedBufferObject = mappedAllocation->getBO();

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mapping, mappedAllocation, gpuRange, MemoryConstants::pageSize, osContext, rootDeviceIndex));
    EXPECT_EQ(nullptr, mapping.getGraphicsAllocation(rootDeviceIndex));

    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mapping, physicalAllocation, gpuRange, MemoryConstants::pageSize, nullptr, 0u));
    EXPECT_EQ(mappedAllocation, mapping.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(mappedBufferObject, mappedAllocation->getBO());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mapping, mappedAllocation, gpuRange, MemoryConstants::pageSize, osContext, rootDeviceIndex));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenCreatePhysicalGraphicsMemoryFromSharedHandleForHostAllocationThenMmapOffsetIsRetrieved) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));
    this->mock->outputHandle = 2u;

    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::buffer, false, mockDeviceBitfield);
    properties.flags.isHostInaccessibleAllocation = false;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};

    auto allocation = memoryManager->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenCreatePhysicalGraphicsMemoryFromSharedHandleWhenPrimeFdToHandleFailsThenNullptrReturned) {
    mock->ioctlExpected.primeFdToHandle = 1;
    this->ioctlResExt = {mock->ioctlCnt.total, -1};
    mock->ioctlResExt = &this->ioctlResExt;

    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::buffer, false, mockDeviceBitfield);
    properties.flags.isHostInaccessibleAllocation = true;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};

    auto allocation = memoryManager->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    EXPECT_EQ(nullptr, allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenCreatePhysicalGraphicsMemoryFromSharedHandleForHostAllocationWhenMmapOffsetFailsThenNullptrReturned) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemClose = 1;

    mock->failOnMmapOffset = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));
    this->mock->outputHandle = 2u;

    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::buffer, false, mockDeviceBitfield);
    properties.flags.isHostInaccessibleAllocation = false;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};

    auto allocation = memoryManager->createPhysicalGraphicsMemoryFromSharedHandle(osHandleData, properties);
    EXPECT_EQ(nullptr, allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocatePhysicalHostMemoryWithoutMemoryInfoThenNullptrIsReturned) {
    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.shareable = true;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    EXPECT_EQ(status, MemoryManager::AllocationStatus::Error);
    EXPECT_EQ(nullptr, allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocatePhysicalHostMemoryAndMmapOffsetFailsThenNullptrIsReturned) {
    mock->ioctlExpected.gemCreateExt = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemClose = 1;

    mock->failOnMmapOffset = true;

    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    this->mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    this->mock->memoryInfoQueried = true;

    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.shareable = true;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    EXPECT_EQ(status, MemoryManager::AllocationStatus::Error);
    EXPECT_EQ(nullptr, allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocatePhysicalHostMemoryThenSuccessReturnedAndNoVirtualMemoryAssigned) {
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemCreateExt = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemClose = 1;

    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    this->mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    this->mock->memoryInfoQueried = true;

    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.shareable = true;
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
    EXPECT_EQ(status, MemoryManager::AllocationStatus::Success);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(0u, allocation->getGpuAddress());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocatePhysicalHostMemoryThenSuccessReturnedAndCacheableFlagIsOverridden) {
    mock->ioctlExpected.gemWait = static_cast<uint32_t>(AllocationType::count);
    mock->ioctlExpected.gemCreateExt = static_cast<uint32_t>(AllocationType::count);
    mock->ioctlExpected.gemMmapOffset = static_cast<uint32_t>(AllocationType::count);
    mock->ioctlExpected.gemClose = static_cast<uint32_t>(AllocationType::count);

    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    this->mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    this->mock->memoryInfoQueried = true;

    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.shareable = true;
    auto gmmHelper = memoryManager->getGmmHelper(0);
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();

    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        allocationData.type = static_cast<AllocationType>(i);
        MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
        auto allocation = memoryManager->allocatePhysicalHostMemory(allocationData, status);
        EXPECT_EQ(status, MemoryManager::AllocationStatus::Success);
        EXPECT_NE(nullptr, allocation);
        EXPECT_EQ(0u, allocation->getGpuAddress());

        auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(allocation->getDefaultGmm()->resourceParamsData.data());
        if (productHelper.overrideAllocationCpuCacheable(allocationData)) {
            EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);
        } else {
            auto gmmResourceUsage = CacheSettingsHelper::getGmmUsageType(allocationData.type, allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo());
            auto preferNoCpuAccess = CacheSettingsHelper::preferNoCpuAccess(gmmResourceUsage, gmmHelper->getRootDeviceEnvironment());
            bool cacheable = !preferNoCpuAccess && !CacheSettingsHelper::isUncachedType(gmmResourceUsage);
            EXPECT_EQ(cacheable, gmmResourceParams->Flags.Info.Cacheable);
        }

        memoryManager->freeGraphicsMemory(allocation);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCallingCheckUnexpectedGpuPagedfaultThenAllEnginesWereChecked) {
    mock->ioctlExpected.total = -1; // don't care
    memoryManager->checkUnexpectedGpuPageFault();
    size_t allEnginesSize = 0u;
    for (auto &engineContainer : memoryManager->allRegisteredEngines) {
        allEnginesSize += engineContainer.size();
    }
    ASSERT_NE(0u, allEnginesSize);
    EXPECT_EQ(allEnginesSize, mock->checkResetStatusCalled);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedAtIndex1ThenAddressFromGfxPartitionIsUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(1);
    uint32_t rootDeviceIndexReserved = 0;
    auto gmmHelper = memoryManager->getGmmHelper(1);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    memoryManager->freeGpuAddress(addressRange, 1);

    addressRange = memoryManager->reserveGpuAddress(0ull, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    memoryManager->freeGpuAddress(addressRange, 1);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressIsReservedAndFreedThenAddressFromGfxPartitionIsUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;
    auto gmmHelper = memoryManager->getGmmHelper(0);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);

    EXPECT_LE(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    memoryManager->freeGpuAddress(addressRange, 0);

    addressRange = memoryManager->reserveGpuAddress(0ull, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved);

    EXPECT_LE(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressIsReservedWithStartAddressOnSpecifiedHeapAndFreedThenAddressFromGfxPartitionIsUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 10;
    auto gmmHelper = memoryManager->getGmmHelper(0);

    const auto &gfxPartition = memoryManager->getGfxPartition(rootDeviceIndices[0]);
    HeapIndex heap = HeapIndex::heapStandard64KB;
    auto heapBase = gfxPartition->getHeapBase(heap);
    const uint64_t requiredStartAddress = heapBase;

    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(alignment, MemoryConstants::pageSize64k);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(requiredStartAddress, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(0u, rootDeviceIndexReserved);
    EXPECT_NE(requiredStartAddress, addressRange.address);
    EXPECT_LE(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapStandard64KB), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard64KB), gmmHelper->decanonize(addressRange.address));

    memoryManager->freeGpuAddress(addressRange, 0);

    addressRange = memoryManager->reserveGpuAddressOnHeap(requiredStartAddress, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(0u, rootDeviceIndexReserved);
    EXPECT_NE(requiredStartAddress, addressRange.address);
    EXPECT_LE(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapStandard64KB), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard64KB), gmmHelper->decanonize(addressRange.address));
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDebugVariableToDisableAddressAlignmentAndCallToSelectAlignmentAndHeapWithPow2MemoryThenAlignmentIs2Mb) {
    if (!memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore restorer;
    debugManager.flags.UseHighAlignmentForHeapExtended.set(0);

    auto size = 8 * MemoryConstants::gigaByte;

    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(MemoryConstants::pageSize2M, alignment);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenCalltoSelectAlignmentAndHeapWithPow2MemoryThenAlignmentIsPreviousPow2) {
    if (!memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }

    auto size = Math::nextPowerOfTwo(8 * MemoryConstants::gigaByte);

    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(Math::prevPowerOfTwo(size), alignment);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenCalltoSelectAlignmentAndHeapWithNonPow2SizeThenAlignmentIs2MB) {
    if (!memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }

    auto size = (8 * MemoryConstants::gigaByte) + 5;

    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(MemoryConstants::pageSize2M, alignment);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDebugVariableToDisableAddressAlignmentWhenSelectAlignmentAndHeapNewCustomAlignmentReturned) {
    if (!memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore restorer;
    debugManager.flags.UseHighAlignmentForHeapExtended.set(0);

    auto size = 16 * MemoryConstants::megaByte;

    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_NE(MemoryConstants::pageSize64k, alignment);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenSelectAlignmentAndHeapThen64KbAlignmentReturned) {
    if (!memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }

    auto size = 16 * MemoryConstants::megaByte;

    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_NE(MemoryConstants::pageSize64k, alignment);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedWithTheQuieriedHeapThenSuccessReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;
    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(MemoryConstants::pageSize, &heap);
    auto gfxPartition = memoryManager->getGfxPartition(0);
    if (gfxPartition->getHeapLimit(HeapIndex::heapExtended) > 0) {
        EXPECT_EQ(heap, HeapIndex::heapExtended);
    } else {
        EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    }
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_NE(static_cast<int>(addressRange.address), 0);
    EXPECT_NE(static_cast<int>(addressRange.size), 0);
    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationWithStartAddressIsAttemptedWithTheQuieriedHeapThenSuccessReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;

    HeapIndex heap = HeapIndex::heapStandard;
    auto gfxPartition = memoryManager->getGfxPartition(0);
    EXPECT_NE(gfxPartition->getHeapLimit(heap), 0u);
    auto heapBase = gfxPartition->getHeapBase(heap);
    auto requiredStartAddress = heapBase + 64;

    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard);
    EXPECT_EQ(MemoryConstants::pageSize, alignment);

    auto addressRange = memoryManager->reserveGpuAddressOnHeap(requiredStartAddress, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_NE(static_cast<int>(addressRange.address), 0);
    EXPECT_NE(static_cast<int>(addressRange.size), 0);
    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenSelectAlignmentAndHeapWithInvalidStartAddressOnSpecifiedHeapIsCalledThenHeapAndAlignmentUsedBasedOnSizeIsUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);

    const auto &gfxPartition = memoryManager->getGfxPartition(rootDeviceIndices[0]);

    uint64_t maxHeapLimit = 0;
    for (uint32_t heapIndex = static_cast<uint32_t>(HeapIndex::heapInternalDeviceMemory); heapIndex < static_cast<uint32_t>(HeapIndex::totalHeaps); ++heapIndex) {
        maxHeapLimit = std::max(maxHeapLimit, gfxPartition->getHeapLimit(static_cast<HeapIndex>(heapIndex)));
    }
    const uint64_t requiredStartAddress = maxHeapLimit + 64;

    HeapIndex heap = HeapIndex::heapStandard64KB;
    size_t size = MemoryConstants::pageSize;
    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, size, &heap);
    AlignmentSelector::CandidateAlignment expectedAlignmentBase = memoryManager->alignmentSelector.selectAlignment(size);
    if (gfxPartition->getHeapLimit(HeapIndex::heapExtended) > 0) {
        EXPECT_EQ(heap, HeapIndex::heapExtended);
    } else {
        EXPECT_EQ(heap, expectedAlignmentBase.heap);
    }
    EXPECT_EQ(alignment, expectedAlignmentBase.alignment);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenSelectAlignmentAndHeapCalledWithInvalidAddressThenAlignmentBasedOnSizeReturned) {

    auto gfxPartition = new MockGfxPartition();
    gfxPartition->getHeapIndexAndPageSizeBasedOnAddressCalled = 0u;
    gfxPartition->callBaseGetHeapIndexAndPageSizeBasedOnAddress = false;
    gfxPartition->getHeapIndexAndPageSizeBasedOnAddressReturnTrue = false;

    memoryManager->gfxPartitions[0].reset(gfxPartition);

    HeapIndex heap = HeapIndex::heapStandard;
    uint64_t requiredStartAddress = 1234u;

    auto alignment = memoryManager->selectAlignmentAndHeap(requiredStartAddress, MemoryConstants::pageSize, &heap);
    EXPECT_EQ(1u, gfxPartition->getHeapIndexAndPageSizeBasedOnAddressCalled);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(alignment, MemoryConstants::pageSize64k);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedWithSizeEqualToHalfOfHeapLimitThenSuccessReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    auto gfxPartition = memoryManager->getGfxPartition(0);

    if (!gfxPartition->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }

    gfxPartition->heapInitWithAllocationAlignment(HeapIndex::heapExtended, 0x0, 0x800000000000, MemoryConstants::pageSize);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;

    HeapIndex heap = HeapIndex::heapStandard;
    size_t size = 64 * MemoryConstants::teraByte;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, size, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(size, alignment);
    EXPECT_NE(addressRange.address, 0ull);
    EXPECT_NE(addressRange.size, 0ull);

    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedWithDifferentSizesThenCorrectResultsReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    auto gfxPartition = memoryManager->getGfxPartition(0);

    if (!gfxPartition->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }

    gfxPartition->heapInitWithAllocationAlignment(HeapIndex::heapExtended, 0x0, 0x800200400000, MemoryConstants::pageSize);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;

    HeapIndex heap = HeapIndex::heapStandard;
    size_t size = 128 * MemoryConstants::teraByte;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, size, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(size, alignment);
    EXPECT_NE(addressRange.address, 0ull);
    EXPECT_NE(addressRange.size, 0ull);

    heap = HeapIndex::heapStandard;
    size = 8 * MemoryConstants::gigaByte;
    alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    auto addressRange2 = memoryManager->reserveGpuAddressOnHeap(0ull, size, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(size, alignment);
    EXPECT_EQ(addressRange2.address, 0ull);

    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressIsReservedWithInvalidStartAddressOnSpecifiedHeapAndFreedThenSomeOtherAddressIsUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 10;
    auto gmmHelper = memoryManager->getGmmHelper(0);

    const auto &gfxPartition = memoryManager->getGfxPartition(rootDeviceIndices[0]);
    HeapIndex heap = HeapIndex::heapStandard64KB;
    auto heapLimit = gfxPartition->getHeapLimit(heap);
    const uint64_t requiredStartAddress = heapLimit + 64;
    size_t alignment = MemoryConstants::pageSize64k;

    auto addressRange = memoryManager->reserveGpuAddressOnHeap(requiredStartAddress, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(0u, rootDeviceIndexReserved);
    EXPECT_NE(requiredStartAddress, addressRange.address);
    EXPECT_LE(memoryManager->getGfxPartition(0)->getHeapBase(heap), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(0)->getHeapLimit(heap), gmmHelper->decanonize(addressRange.address));

    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedWithAnInvalidRequiredPtrThenDifferentRangeReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0x1234, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);
    EXPECT_NE(static_cast<int>(addressRange.address), 0x1234);
    EXPECT_NE(static_cast<int>(addressRange.size), 0);
    memoryManager->freeGpuAddress(addressRange, 0);
    addressRange = memoryManager->reserveGpuAddress(0x1234, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved);
    EXPECT_NE(static_cast<int>(addressRange.address), 0x1234);
    EXPECT_NE(static_cast<int>(addressRange.size), 0);
    memoryManager->freeGpuAddress(addressRange, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedWhichFailsThenNullRangeReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;
    // emulate GPU address space exhaust
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);
    memoryManager->getGfxPartition(0)->heapInit(HeapIndex::heapStandard, 0x0, 0x10000);
    size_t invalidSize = (size_t)memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapStandard) + MemoryConstants::pageSize;
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, invalidSize, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);
    EXPECT_EQ(static_cast<int>(addressRange.address), 0);
    addressRange = memoryManager->reserveGpuAddress(0ull, invalidSize, rootDeviceIndices, &rootDeviceIndexReserved);
    EXPECT_EQ(static_cast<int>(addressRange.address), 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenHeapAndAlignmentRequestedWithoutAllExtendedHeapsForRootDevicesThenHeapStandardReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    // emulate GPU address space exhaust
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);
    memoryManager->getGfxPartition(0)->heapInit(HeapIndex::heapExtended, 0x11000, 0x10000);
    memoryManager->getGfxPartition(1)->heapInit(HeapIndex::heapStandard, 0, 0x10000);
    memoryManager->getGfxPartition(1)->heapInit(HeapIndex::heapExtended, 0, 0);
    auto size = MemoryConstants::pageSize64k;

    HeapIndex heap = HeapIndex::heapStandard;
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    EXPECT_EQ(heap, HeapIndex::heapStandard64KB);
    EXPECT_EQ(MemoryConstants::pageSize64k, alignment);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenSmallSizeAndGpuAddressSetWhenGraphicsMemoryIsAllocatedThenAllocationWithSpecifiedGpuAddressInSystemMemoryIsCreated) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    auto osContext = device->getDefaultEngine().osContext;

    MockAllocationProperties properties = {rootDeviceIndex, MemoryConstants::pageSize};
    properties.gpuAddress = 0x2000;
    properties.osContext = osContext;

    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 0; // pinBB not called

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    EXPECT_EQ(0x2000u, allocation->getGpuAddress());

    mock->testIoctls();

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenMemoryManagerWhenAllocateGraphicsMemoryIsCalledThenAllocationSizeIsRegistered) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(true, false, false, *executionEnvironment);
    auto osContext = device->getDefaultEngine().osContext;

    const auto allocationSize = MemoryConstants::pageSize;
    auto allocationProperties = MockAllocationProperties{device->getRootDeviceIndex(), allocationSize};
    allocationProperties.osContext = osContext;
    allocationProperties.allocationType = AllocationType::buffer;
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(device->getRootDeviceIndex()));
    EXPECT_EQ(0u, memoryManager->getUsedSystemMemorySize());
    auto localAllocation = memoryManager->allocateGraphicsMemoryWithProperties(allocationProperties);
    EXPECT_NE(nullptr, localAllocation);
    EXPECT_EQ(localAllocation->getUnderlyingBufferSize(), memoryManager->getUsedLocalMemorySize(device->getRootDeviceIndex()));
    EXPECT_EQ(0u, memoryManager->getUsedSystemMemorySize());

    allocationProperties.allocationType = AllocationType::bufferHostMemory;
    auto systemAllocation = memoryManager->allocateGraphicsMemoryWithProperties(allocationProperties);
    EXPECT_NE(nullptr, systemAllocation);
    EXPECT_EQ(localAllocation->getUnderlyingBufferSize(), memoryManager->getUsedLocalMemorySize(device->getRootDeviceIndex()));
    EXPECT_EQ(systemAllocation->getUnderlyingBufferSize(), memoryManager->getUsedSystemMemorySize());

    memoryManager->freeGraphicsMemory(localAllocation);
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(device->getRootDeviceIndex()));
    EXPECT_EQ(systemAllocation->getUnderlyingBufferSize(), memoryManager->getUsedSystemMemorySize());

    memoryManager->freeGraphicsMemory(systemAllocation);
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(device->getRootDeviceIndex()));
    EXPECT_EQ(0u, memoryManager->getUsedSystemMemorySize());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenInjectedFailuresWhenGraphicsMemoryWithGpuVaIsAllocatedThenNullptrIsReturned) {
    mock->ioctlExpected.total = -1; // don't care

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    auto osContext = device->getDefaultEngine().osContext;

    MockAllocationProperties properties = {rootDeviceIndex, MemoryConstants::pageSize};
    properties.gpuAddress = 0x2000;
    properties.osContext = osContext;

    InjectedFunction method = [&](size_t failureIndex) {
        auto ptr = memoryManager->allocateGraphicsMemoryWithProperties(properties);

        if (MemoryManagement::nonfailingAllocation != failureIndex) {
            EXPECT_EQ(nullptr, ptr);
        } else {
            EXPECT_NE(nullptr, ptr);
            memoryManager->freeGraphicsMemory(ptr);
        }
    };
    injectFailures(method);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenSizeExceedingThresholdAndGpuAddressSetWhenGraphicsMemoryIsAllocatedThenAllocationWithSpecifiedGpuAddressInSystemMemoryIsCreated) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    auto osContext = device->getDefaultEngine().osContext;

    MockAllocationProperties properties = {rootDeviceIndex, memoryManager->pinThreshold + MemoryConstants::pageSize};
    properties.gpuAddress = 0x2000;
    properties.osContext = osContext;

    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 1; // pinBB called

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    EXPECT_EQ(0x2000u, allocation->getGpuAddress());

    mock->testIoctls();

    memoryManager->freeGraphicsMemory(allocation);

    memoryManager->injectPinBB(nullptr, rootDeviceIndex); // pinBB not available

    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 0; // pinBB not called

    properties.gpuAddress = 0x5000;

    allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    EXPECT_EQ(0x5000u, allocation->getGpuAddress());

    mock->testIoctls();

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDisabledForcePinAndSizeExceedingThresholdAndGpuAddressSetWhenGraphicsMemoryIsAllocatedThenBufferIsNotPinned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);
    auto osContext = device->getDefaultEngine().osContext;

    MockAllocationProperties properties = {rootDeviceIndex, memoryManager->pinThreshold + MemoryConstants::pageSize};
    properties.gpuAddress = 0x2000;
    properties.osContext = osContext;

    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 0; // pinBB not called

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    EXPECT_EQ(0x2000u, allocation->getGpuAddress());

    mock->testIoctls();

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenforcePinAllowedWhenMemoryManagerIsCreatedThenPinBbIsCreated) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    EXPECT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDefaultDrmMemoryManagerWhenItIsCreatedThenItIsInitialized) {
    EXPECT_TRUE(memoryManager->isInitialized());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDefaultDrmMemoryManagerWhenItIsCreatedAndGfxPartitionInitIsFailedThenItIsNotInitialized) {
    EXPECT_TRUE(memoryManager->isInitialized());

    auto failedInitGfxPartition = std::make_unique<FailedInitGfxPartition>();
    memoryManager->gfxPartitions[0].reset(failedInitGfxPartition.release());
    memoryManager->initialize(GemCloseWorkerMode::gemCloseWorkerInactive);
    EXPECT_FALSE(memoryManager->isInitialized());

    auto mockGfxPartitionBasic = std::make_unique<MockGfxPartitionBasic>();
    memoryManager->overrideGfxPartition(mockGfxPartitionBasic.release());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenMemoryManagerIsCreatedThenPinBbIsCreated) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    EXPECT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenMemoryManagerIsCreatedWhenInvokingReleaseMemResourcesBasedOnGpuDeviceThenPinBbIsRemoved) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    auto drmMemoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    EXPECT_NE(nullptr, drmMemoryManager->pinBBs[rootDeviceIndex]);
    auto length = drmMemoryManager->pinBBs.size();
    drmMemoryManager->releaseDeviceSpecificMemResources(rootDeviceIndex);
    EXPECT_EQ(length, drmMemoryManager->pinBBs.size());
    EXPECT_EQ(nullptr, drmMemoryManager->pinBBs[rootDeviceIndex]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenMemoryManagerIsCreatedWhenInvokingCreatMemResourcesBasedOnGpuDeviceThenPinBbIsCreated) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemClose = 2;

    auto drmMemoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    auto rootDeviceBufferObjectOld = drmMemoryManager->pinBBs[rootDeviceIndex];
    EXPECT_NE(nullptr, rootDeviceBufferObjectOld);
    auto length = drmMemoryManager->pinBBs.size();
    auto memoryManagerTest = static_cast<MemoryManager *>(drmMemoryManager.get());
    drmMemoryManager->releaseDeviceSpecificMemResources(rootDeviceIndex);
    EXPECT_EQ(length, drmMemoryManager->pinBBs.size());
    EXPECT_EQ(nullptr, drmMemoryManager->pinBBs[rootDeviceIndex]);

    memoryManagerTest->createDeviceSpecificMemResources(rootDeviceIndex);
    EXPECT_EQ(length, drmMemoryManager->pinBBs.size());
    EXPECT_NE(nullptr, drmMemoryManager->pinBBs[rootDeviceIndex]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenNotAllowedForcePinWhenMemoryManagerIsCreatedThenPinBBIsNotCreated) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    false,
                                                                                                    *executionEnvironment));
    EXPECT_EQ(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenIoctlFailsThenPinBbIsNotCreated) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlRes = -1;
    auto memoryManager = new (std::nothrow) TestedDrmMemoryManager(false, true, false, *executionEnvironment);
    EXPECT_EQ(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
    mock->ioctlRes = 0;
    delete memoryManager;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenAskedAndAllowedAndBigAllocationThenPinAfterAllocate) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.execbuffer2 = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::megaByte, true)));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledThenBoIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);
    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, nullptr);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenObtainDmaBufFdIsCalledThenBoIsExportedOnEachCallAndInternalHandleIsNotCached) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 3;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    EXPECT_EQ(1337, this->memoryManager->obtainDmaBufFd(*allocation));
    EXPECT_EQ(static_cast<uint32_t>(allocation->getBO()->peekHandle()), mock->inputHandle);
    EXPECT_EQ(1337, this->memoryManager->obtainDmaBufFd(*allocation));

    uint64_t internalHandle = 0;
    EXPECT_EQ(0, allocation->peekInternalHandle(this->memoryManager, internalHandle, nullptr));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenBufferObjectMappedFromOffsetOrOnlyInPartWhenCheckingPartialObjectMappingThenTrueIsReturned) {
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    EXPECT_FALSE(allocation.isPartialObjectMapping());

    MockBufferObject bo(rootDeviceIndex, mock, 3, 0, MemoryConstants::pageSize64k, 1);
    allocation.bufferObjects[0] = &bo;
    EXPECT_FALSE(allocation.isPartialObjectMapping());

    bo.setVirtualMappingSize(MemoryConstants::pageSize64k);
    EXPECT_FALSE(allocation.isPartialObjectMapping());

    bo.setVirtualMappingSize(MemoryConstants::pageSize);
    EXPECT_TRUE(allocation.isPartialObjectMapping());

    bo.setVirtualMappingSize(0u);
    bo.setPhysicalMemoryOffset(MemoryConstants::pageSize);
    EXPECT_TRUE(allocation.isPartialObjectMapping());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCreateInternalHandleIsCalledThenBoIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);
    uint64_t handle = 0;
    int ret = allocation->createInternalHandle(this->memoryManager, 0u, handle, nullptr);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCreateInternalHandleIsCalledThenClearInternalHandleThenSameHandleisReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 2;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);
    uint64_t handle = 0;
    int ret = allocation->createInternalHandle(this->memoryManager, 0u, handle, nullptr);
    ASSERT_EQ(ret, 0);
    allocation->clearInternalHandle(0u);
    ret = allocation->createInternalHandle(this->memoryManager, 0u, handle, nullptr);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledAndObtainFdFromHandleFailsThenErrorIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);
    memoryManager->failOnObtainFdFromHandle = true;
    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, nullptr);
    ASSERT_EQ(ret, -1);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledWithReservedHandleDataAndObtainReservedHandleDataSucceedsThenSuccessIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    memoryManager->mockObtainReservedHandleData = true;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);
    uint8_t reservedHandleData[32] = {0};
    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, reservedHandleData);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledWithReservedHandleDataThenDmabufFdAndBoHandleArePassedToObtainReservedHandleData) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    memoryManager->mockObtainReservedHandleData = true;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);
    auto expectedBoHandle = static_cast<uint32_t>(allocation->getBO()->peekHandle());

    uint8_t reservedHandleData[32] = {0};
    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, reservedHandleData);
    ASSERT_EQ(ret, 0);
    EXPECT_EQ(1337, memoryManager->obtainReservedHandleDataLastFd);
    EXPECT_EQ(expectedBoHandle, memoryManager->obtainReservedHandleDataLastBoHandle);

    memoryManager->obtainReservedHandleDataLastFd = -1;
    memoryManager->obtainReservedHandleDataLastBoHandle = 0;

    uint64_t cachedHandle = 0;
    ret = allocation->peekInternalHandle(this->memoryManager, cachedHandle, reservedHandleData);
    ASSERT_EQ(ret, 0);
    EXPECT_EQ(1337, memoryManager->obtainReservedHandleDataLastFd);
    EXPECT_EQ(expectedBoHandle, memoryManager->obtainReservedHandleDataLastBoHandle);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledWithReservedHandleDataAndObtainReservedHandleDataFailsThenErrorIsReturnedAndDmabufFdIsClosed) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 2;
    mock->outputFd = 1337;
    memoryManager->mockObtainReservedHandleData = true;
    memoryManager->mockObtainReservedHandleDataResult = -1;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);
    uint8_t reservedHandleData[32] = {0};
    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, reservedHandleData);
    ASSERT_EQ(ret, -1);
    EXPECT_EQ(1, closeCalledCount);
    EXPECT_EQ(1337, closeInputFd);

    closeCalledCount = 0;
    uint64_t retryHandle = 0;
    ret = allocation->peekInternalHandle(this->memoryManager, retryHandle, reservedHandleData);
    ASSERT_EQ(ret, -1);
    EXPECT_EQ(1, closeCalledCount);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledWithHandleInCacheAndReservedHandleDataIsPassedTwoTimesThenObtainingDataIsSuccessFullyReturnedBothTimes) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    memoryManager->mockObtainReservedHandleData = true;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    uint8_t reservedHandleData[32] = {0};
    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, reservedHandleData);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->mockObtainReservedHandleDataResult = 0;

    uint64_t handle2 = 0;
    ret = allocation->peekInternalHandle(this->memoryManager, handle2, reservedHandleData);
    EXPECT_EQ(ret, 0);
    EXPECT_EQ(handle2, static_cast<uint64_t>(1337));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledWithHandleInCacheAndReservedHandleDataNotYetReadThenReservedHandleDataIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, nullptr);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->mockObtainReservedHandleData = true;
    memoryManager->mockObtainReservedHandleDataResult = 0;
    uint8_t reservedHandleData[32] = {0};
    uint64_t handle2 = 0;
    ret = allocation->peekInternalHandle(this->memoryManager, handle2, reservedHandleData);
    EXPECT_EQ(ret, 0);
    EXPECT_EQ(handle2, static_cast<uint64_t>(1337));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleIsCalledWithHandleInCacheAndReservedHandleDataNotYetReadAndObtainFailsThenErrorIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    uint64_t handle = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle, nullptr);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->mockObtainReservedHandleData = true;
    memoryManager->mockObtainReservedHandleDataResult = -1;
    uint8_t reservedHandleData[32] = {0};
    uint64_t handle2 = 0;
    ret = allocation->peekInternalHandle(this->memoryManager, handle2, reservedHandleData);
    EXPECT_EQ(ret, -1);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCallingPeekInternalHandleSeveralTimesThenSameHandleIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    uint64_t expectedFd = 1337;
    mock->outputFd = static_cast<int32_t>(expectedFd);
    mock->incrementOutputFdAfterCall = true;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    EXPECT_EQ(mock->outputFd, static_cast<int32_t>(expectedFd));
    uint64_t handle0 = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handle0, nullptr);
    ASSERT_EQ(ret, 0);
    EXPECT_NE(mock->outputFd, static_cast<int32_t>(expectedFd));

    uint64_t handle1 = 0;
    uint64_t handle2 = 0;

    ret = allocation->peekInternalHandle(this->memoryManager, handle1, nullptr);
    ASSERT_EQ(ret, 0);
    ret = allocation->peekInternalHandle(this->memoryManager, handle2, nullptr);
    ASSERT_EQ(ret, 0);

    ASSERT_EQ(handle0, expectedFd);
    ASSERT_EQ(handle1, expectedFd);
    ASSERT_EQ(handle2, expectedFd);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCallingCreateInternalHandleSeveralTimesThenSameHandleIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    uint64_t expectedFd = 1337;
    mock->outputFd = static_cast<int32_t>(expectedFd);
    mock->incrementOutputFdAfterCall = true;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    EXPECT_EQ(mock->outputFd, static_cast<int32_t>(expectedFd));
    uint64_t handle0 = 0;
    int ret = allocation->createInternalHandle(this->memoryManager, 0u, handle0, nullptr);
    ASSERT_EQ(ret, 0);
    EXPECT_NE(mock->outputFd, static_cast<int32_t>(expectedFd));

    uint64_t handle1 = 0;
    uint64_t handle2 = 0;

    ret = allocation->createInternalHandle(this->memoryManager, 0u, handle1, nullptr);
    ASSERT_EQ(ret, 0);
    ret = allocation->createInternalHandle(this->memoryManager, 0u, handle2, nullptr);
    ASSERT_EQ(ret, 0);

    ASSERT_EQ(handle0, expectedFd);
    ASSERT_EQ(handle1, expectedFd);
    ASSERT_EQ(handle2, expectedFd);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPeekInternalHandleWithHandleIdIsCalledThenBoIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    mock->outputFd = 1337;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    uint64_t handle = 0;
    uint32_t handleId = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handleId, handle, nullptr);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(handle, static_cast<uint64_t>(1337));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCallingPeekInternalHandleWithIdSeveralTimesThenSameHandleIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;
    uint64_t expectedFd = 1337;
    mock->outputFd = static_cast<int32_t>(expectedFd);
    mock->incrementOutputFdAfterCall = true;
    auto allocation = static_cast<DrmAllocation *>(this->memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, 10 * MemoryConstants::pageSize, true)));
    ASSERT_NE(allocation->getBO(), nullptr);

    EXPECT_EQ(mock->outputFd, static_cast<int32_t>(expectedFd));
    uint32_t handleId = 0;
    uint64_t handle0 = 0;
    int ret = allocation->peekInternalHandle(this->memoryManager, handleId, handle0, nullptr);
    ASSERT_EQ(ret, 0);
    EXPECT_NE(mock->outputFd, static_cast<int32_t>(expectedFd));

    uint64_t handle1 = 0;
    uint64_t handle2 = 0;
    ret = allocation->peekInternalHandle(this->memoryManager, handleId, handle1, nullptr);
    ASSERT_EQ(ret, 0);
    ret = allocation->peekInternalHandle(this->memoryManager, handleId, handle2, nullptr);
    ASSERT_EQ(ret, 0);

    ASSERT_EQ(handle0, expectedFd);
    ASSERT_EQ(handle1, expectedFd);
    ASSERT_EQ(handle2, expectedFd);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmContextIdWhenAllocationIsCreatedThenPinWithPassedDrmContextId) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.execbuffer2 = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    auto drmContextId = memoryManager->getDefaultDrmContextId(rootDeviceIndex);
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
    EXPECT_NE(0u, drmContextId);

    auto alloc = memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, memoryManager->pinThreshold, true));
    EXPECT_EQ(drmContextId, mock->execBuffer.getReserved());

    memoryManager->freeGraphicsMemory(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenAskedAndAllowedButSmallAllocationThenDoNotPinAfterAllocate) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    // one page is too small for early pinning
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, MemoryConstants::pageSize, true)));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenNotAskedButAllowedThenDoNotPinAfterAllocate) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemClose = 2;
    mock->ioctlExpected.gemWait = 1;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, MemoryConstants::pageSize, false)));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenAskedButNotAllowedThenDoNotPinAfterAllocate) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, MemoryConstants::pageSize, true)));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
}

// ---- HostPtr
HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenAskedAndAllowedAndBigAllocationHostPtrThenPinAfterAllocate) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemClose = 2;
    mock->ioctlExpected.execbuffer2 = 1;
    mock->ioctlExpected.gemWait = 1;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    allocationData.size = 10 * MemoryConstants::megaByte;
    allocationData.hostPtr = ::alignedMalloc(allocationData.size, 4096);
    allocationData.flags.forcePin = true;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
    ::alignedFree(const_cast<void *>(allocationData.hostPtr));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSmallAllocationHostPtrAllocationWhenForcePinIsTrueThenBufferObjectIsNotPinned) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    // one page is too small for early pinning
    allocationData.size = 4 * MemoryConstants::kiloByte;
    allocationData.hostPtr = ::alignedMalloc(allocationData.size, 4096);
    allocationData.flags.forcePin = true;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);

    ::alignedFree(const_cast<void *>(allocationData.hostPtr));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenNotAskedButAllowedHostPtrThendoNotPinAfterAllocate) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    allocationData.size = 4 * MemoryConstants::kiloByte;
    allocationData.hostPtr = ::alignedMalloc(allocationData.size, 4096);
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);

    ::alignedFree(const_cast<void *>(allocationData.hostPtr));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenAskedButNotAllowedHostPtrThenDoNotPinAfterAllocate) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    allocationData.size = 4 * MemoryConstants::kiloByte;
    allocationData.hostPtr = ::alignedMalloc(allocationData.size, 4096);
    allocationData.flags.forcePin = true;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);

    ::alignedFree(const_cast<void *>(allocationData.hostPtr));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenUnreferenceIsCalledThenCallSucceeds) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;
    BufferObject *bo = memoryManager->allocUserptr(1234, (size_t)1024, AllocationType::externalHostPtr, rootDeviceIndex);
    ASSERT_NE(nullptr, bo);
    memoryManager->unreference(bo, false);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenPrintBOCreateDestroyResultIsSetAndAllocUserptrIsCalledThenBufferObjectIsCreatedAndDebugInformationIsPrinted) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.PrintBOCreateDestroyResult.set(true);

    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    StreamCapture capture;
    capture.captureStdout();
    BufferObject *bo = memoryManager->allocUserptr(0, (size_t)1024, AllocationType::externalHostPtr, rootDeviceIndex);
    ASSERT_NE(nullptr, bo);

    debugManager.flags.PrintBOCreateDestroyResult.set(false);
    std::string output = capture.getCapturedStdout();
    size_t idx = output.find("Created new BO with GEM_USERPTR, handle: BO-");
    size_t expectedValue = 0;
    EXPECT_EQ(expectedValue, idx);

    memoryManager->unreference(bo, false);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNullptrWhenUnreferenceIsCalledThenCallSucceeds) {
    memoryManager->unreference(nullptr, false);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerCreatedWithGemCloseWorkerModeInactiveThenGemCloseWorkerIsNotCreated) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useGemCloseWorker = true;
    DrmMemoryManager drmMemoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, *executionEnvironment);
    EXPECT_EQ(nullptr, drmMemoryManager.peekGemCloseWorker());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocationWhenClosingSharedHandleThenSucceeds) {
    mock->ioctlExpected.total = -1;

    osHandle handle = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});
    TestedDrmMemoryManager::OsHandleData osHandleData{handle};

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(handle, graphicsAllocation->peekSharedHandle());

    memoryManager->closeSharedHandle(graphicsAllocation);
    EXPECT_EQ(Sharing::nonSharedResource, graphicsAllocation->peekSharedHandle());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenPhysicalOffsetAndNoVmBindWhenCreateGraphicsAllocationFromSharedHandleThenOffsetIsFoldedIntoReportedAddress) {
    mock->ioctlExpected.total = -1;
    this->mock->bindAvailable = false;

    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    const uint64_t physicalOffset = MemoryConstants::pageSize;
    this->mock->outputHandle = 2u;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    osHandleData.physicalOffset = physicalOffset;
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    auto bo = static_cast<DrmAllocation *>(graphicsAllocation)->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(physicalOffset, bo->getPhysicalMemoryOffset());

    auto gmmHelper = device->getGmmHelper();
    EXPECT_EQ(gmmHelper->canonize(bo->peekAddress() + physicalOffset), graphicsAllocation->getGpuAddress());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTest, givenUllsLightWhenCreateGraphicsAllocationFromSharedHandleThenAddToResidencyContainer, IsXeLpg) {
    mock->ioctlExpected.total = -1;
    this->dontTestIoctlInTearDown = true;

    osHandle handle = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});
    TestedDrmMemoryManager::OsHandleData osHandleData{handle};

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())[0].osContext->setDirectSubmissionActive();

    auto drmMemoryOperationsHandler = static_cast<DrmMemoryOperationsHandler *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get());
    EXPECT_FALSE(drmMemoryOperationsHandler->obtainAndResetNewResourcesSinceLastRingSubmit());

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(handle, graphicsAllocation->peekSharedHandle());
    EXPECT_EQ(drmMemoryOperationsHandler->isResident(this->device, *graphicsAllocation), MemoryOperationsStatus::success);
    EXPECT_TRUE(drmMemoryOperationsHandler->obtainAndResetNewResourcesSinceLastRingSubmit());

    memoryManager->closeSharedHandle(graphicsAllocation);
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocationWhenClosingInternalHandleThenSucceeds) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    uint64_t handleVal = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(this->memoryManager, 0u, handleVal, nullptr));

    memoryManager->closeInternalHandle(handleVal, 0u, graphicsAllocation);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNoAllocationWhenClosingInternalHandleThenSucceeds) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    uint64_t handleVal = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(this->memoryManager, 0u, handleVal, nullptr));

    memoryManager->closeInternalHandle(handleVal, 0u, nullptr);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocationWhenClosingInternalHandleWithNullReservedDataThenSucceeds) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    uint64_t handleVal = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(this->memoryManager, 0u, handleVal, nullptr));

    memoryManager->closeInternalHandleWithReservedData(handleVal, 0u, graphicsAllocation, nullptr);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNoAllocationWhenClosingInternalHandleWithNullReservedDataThenSucceeds) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    uint64_t handleVal = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(this->memoryManager, 0u, handleVal, nullptr));

    memoryManager->closeInternalHandleWithReservedData(handleVal, 0u, nullptr, nullptr);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNullReservedDataWhenClosingInternalHandleWithReservedDataThenSucceeds) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    uint64_t handleVal = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(this->memoryManager, 0u, handleVal, nullptr));

    memoryManager->closeInternalHandleWithReservedData(handleVal, 0u, graphicsAllocation, nullptr);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenDrmMemoryManagerWhenClosingInternalHandleWithNullReservedDataThenCloseInternalHandleIsCalled) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.handleToPrimeFd = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    uint64_t handleVal = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(0, graphicsAllocation->createInternalHandle(this->memoryManager, 0u, handleVal, nullptr));

    // Test that closeInternalHandleWithReservedData calls closeInternalHandle.
    memoryManager->closeInternalHandleWithReservedData(handleVal, 0u, graphicsAllocation, nullptr);

    // If we get here without errors, the test passed
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenSharedHandleAllocationWithoutImageInfoThenGmmIsCacheable) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    osHandle handle = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::buffer, false, {});
    TestedDrmMemoryManager::OsHandleData osHandleData{handle};

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    auto gmm = graphicsAllocation->getDefaultGmm();
    ASSERT_NE(nullptr, gmm);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenSharedHandleAllocationWithCompressionThenCacheableIsNotOverridden) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    osHandle handle = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::buffer, false, {});
    properties.flags.preferCompressed = true;
    TestedDrmMemoryManager::OsHandleData osHandleData{handle};

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    auto gmm = graphicsAllocation->getDefaultGmm();
    ASSERT_NE(nullptr, gmm);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());

    auto gmmHelper = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmHelper();
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
    auto gmmResourceUsage = CacheSettingsHelper::getGmmUsageType(AllocationType::buffer, false, productHelper, *gmmHelper->getHardwareInfo());
    auto preferNoCpuAccess = CacheSettingsHelper::preferNoCpuAccess(gmmResourceUsage, *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    bool expectedCacheable = !preferNoCpuAccess && !CacheSettingsHelper::isUncachedType(gmmResourceUsage);
    EXPECT_EQ(expectedCacheable, gmmResourceParams->Flags.Info.Cacheable);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenSharedHandleAllocationWithUncacheableFlagThenGmmUsageTypeIsUncachedAndGmmIsCacheable) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    osHandle handle = 1u;
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::buffer, false, {});
    properties.flags.uncacheable = true;
    TestedDrmMemoryManager::OsHandleData osHandleData{handle};

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    auto gmm = graphicsAllocation->getDefaultGmm();
    ASSERT_NE(nullptr, gmm);

    auto gmmHelper = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmHelper();
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
    auto expectedUsageType = CacheSettingsHelper::getGmmUsageType(AllocationType::buffer, true, productHelper, *gmmHelper->getHardwareInfo());
    EXPECT_EQ(expectedUsageType, gmm->getResourceUsageType());
    EXPECT_TRUE(CacheSettingsHelper::isUncachedType(gmm->getResourceUsageType()));

    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_TRUE(gmmResourceParams->Flags.Info.Cacheable);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNullptrDrmAllocationWhenTryingToRegisterItThenRegisterSharedBoHandleAllocationDoesNothing) {
    ASSERT_TRUE(memoryManager->sharedBoHandles.empty());

    memoryManager->registerSharedBoHandleAllocation(nullptr);
    EXPECT_TRUE(memoryManager->sharedBoHandles.empty());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocationWhenTryingToRegisterIpcExportedThenItsBoIsMarkedAsSharedHandleAndHandleIsStored) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    ASSERT_TRUE(memoryManager->sharedBoHandles.empty());

    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize}));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->registerIpcExportedAllocation(alloc);
    EXPECT_FALSE(memoryManager->sharedBoHandles.empty());

    auto &bos = alloc->getBOs();
    for (auto *bo : bos) {
        if (bo) {
            EXPECT_TRUE(bo->isBoHandleShared());
            EXPECT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(bo->getHandle(), rootDeviceIndex)));
        }
    }

    memoryManager->freeGraphicsMemory(alloc);
    EXPECT_TRUE(memoryManager->sharedBoHandles.empty());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenEmptySharedBoHandlesContainerWhenTryingToGetSharedOwnershipOfNonregisteredHandleThenCreateNewWrapper) {
    ASSERT_TRUE(memoryManager->sharedBoHandles.empty());

    const int someNonregisteredHandle{123};
    auto boHandleWrapper = memoryManager->tryToGetBoHandleWrapperWithSharedOwnership(someNonregisteredHandle, rootDeviceIndex);
    EXPECT_EQ(someNonregisteredHandle, boHandleWrapper.getBoHandle());
    EXPECT_TRUE(memoryManager->sharedBoHandles.empty());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenWrapperInBoHandlesContainerWhenTryingToGetSharedOwnershipOfWrappedHandleThenGetSharedOwnership) {
    const int boHandle{27};
    BufferObjectHandleWrapper boHandleWrapper{boHandle, rootDeviceIndex};

    memoryManager->sharedBoHandles.emplace(std::make_pair(boHandle, rootDeviceIndex), boHandleWrapper.acquireWeakOwnership());
    ASSERT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex)));

    {
        auto newBoHandleWrapper = memoryManager->tryToGetBoHandleWrapperWithSharedOwnership(boHandle, rootDeviceIndex);
        EXPECT_EQ(boHandle, newBoHandleWrapper.getBoHandle());
        EXPECT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex)));
        EXPECT_FALSE(newBoHandleWrapper.canCloseBoHandle());
    }

    EXPECT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex)));
    EXPECT_TRUE(boHandleWrapper.canCloseBoHandle());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenWrapperInBoHandlesContainerWhenTryingToGetSharedOwnershipOfWrappedHandleWithDifferentDeviceIndexThenGetNonSharedOwnership) {
    const int boHandle{27};
    BufferObjectHandleWrapper boHandleWrapper{boHandle, rootDeviceIndex};

    memoryManager->sharedBoHandles.emplace(std::make_pair(boHandle, rootDeviceIndex), boHandleWrapper.acquireWeakOwnership());
    ASSERT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex)));

    {
        auto newBoHandleWrapper = memoryManager->tryToGetBoHandleWrapperWithSharedOwnership(boHandle, rootDeviceIndex + 1);
        EXPECT_EQ(boHandle, newBoHandleWrapper.getBoHandle());
        EXPECT_NE(rootDeviceIndex, newBoHandleWrapper.getRootDeviceIndex());
        EXPECT_EQ(0u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex + 1)));
        EXPECT_TRUE(newBoHandleWrapper.canCloseBoHandle());
    }

    EXPECT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex)));
    EXPECT_TRUE(boHandleWrapper.canCloseBoHandle());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenWrapperInBoHandlesContainerWhenTryingToGetSharedOwnershipOfWrappedHandleWithDifferentHandleIndexPairThenGetNonSharedOwnership) {
    const int boHandle{27};
    BufferObjectHandleWrapper boHandleWrapper{boHandle, rootDeviceIndex};

    memoryManager->sharedBoHandles.emplace(std::make_pair(boHandle, rootDeviceIndex), boHandleWrapper.acquireWeakOwnership());
    ASSERT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex)));

    {
        auto newBoHandleWrapper = memoryManager->tryToGetBoHandleWrapperWithSharedOwnership(boHandle + 1, rootDeviceIndex + 1);
        EXPECT_NE(boHandle, newBoHandleWrapper.getBoHandle());
        EXPECT_NE(rootDeviceIndex, newBoHandleWrapper.getRootDeviceIndex());
        EXPECT_EQ(0u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle + 1, rootDeviceIndex + 1)));
        EXPECT_TRUE(newBoHandleWrapper.canCloseBoHandle());
    }

    EXPECT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(boHandle, rootDeviceIndex)));
    EXPECT_TRUE(boHandleWrapper.canCloseBoHandle());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenLowerBoHandleRegisteredOnHigherRootDeviceIndexWhenTryingToGetSharedOwnershipAndEraseThenRegisteredWrapperIsFound) {
    const int higherBoHandle{5};
    const int lowerBoHandle{3};
    BufferObjectHandleWrapper firstBoHandleWrapper{higherBoHandle, rootDeviceIndex};
    BufferObjectHandleWrapper secondBoHandleWrapper{lowerBoHandle, rootDeviceIndex + 1};

    memoryManager->sharedBoHandles.emplace(std::make_pair(higherBoHandle, rootDeviceIndex), firstBoHandleWrapper.acquireWeakOwnership());
    memoryManager->sharedBoHandles.emplace(std::make_pair(lowerBoHandle, rootDeviceIndex + 1), secondBoHandleWrapper.acquireWeakOwnership());
    ASSERT_EQ(2u, memoryManager->sharedBoHandles.size());

    {
        auto newBoHandleWrapper = memoryManager->tryToGetBoHandleWrapperWithSharedOwnership(lowerBoHandle, rootDeviceIndex + 1);
        EXPECT_EQ(lowerBoHandle, newBoHandleWrapper.getBoHandle());
        EXPECT_FALSE(newBoHandleWrapper.canCloseBoHandle());
    }

    memoryManager->eraseSharedBoHandleWrapper(lowerBoHandle, rootDeviceIndex + 1);
    EXPECT_EQ(1u, memoryManager->sharedBoHandles.size());
    EXPECT_EQ(1u, memoryManager->sharedBoHandles.count(std::make_pair(higherBoHandle, rootDeviceIndex)));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenDeviceSharedAllocationWhichRequiresHostMapThenCorrectAlignmentReturned) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemMmapOffset = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    this->mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    this->mock->memoryInfoQueried = true;
    this->mock->queryEngineInfo();
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::gpuTimestampDeviceBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, false, nullptr);
    DrmAllocation *drmAlloc = (DrmAllocation *)graphicsAllocation;

    EXPECT_TRUE(isAligned<MemoryConstants::pageSize64k>(drmAlloc->getMmapPtr()));

    memoryManager->closeSharedHandle(graphicsAllocation);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenDeviceSharedAllocationWhenSetCacheRegionFailsThenNullptrIsReturnedAndBoIsNotShared) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 0;
    mock->ioctlExpected.gemClose = 0;
    mock->ioctlExpected.gemMmapOffset = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    this->mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
    this->mock->memoryInfoQueried = true;
    this->mock->queryEngineInfo();
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::gpuTimestampDeviceBuffer, false, {});
    properties.cacheRegion = std::numeric_limits<uint32_t>::max();

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, false, nullptr);

    EXPECT_EQ(nullptr, graphicsAllocation);
    EXPECT_TRUE(memoryManager->sharingBufferObjects.empty());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenAllocationWhenFreeingThenSucceeds) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize}));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    EXPECT_EQ(Sharing::nonSharedResource, alloc->peekSharedHandle());
    memoryManager->freeGraphicsMemory(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenInjectedFailureWhenAllocatingThenAllocationFails) {
    mock->ioctlExpected.total = -1; // don't care

    InjectedFunction method = [this](size_t failureIndex) {
        auto ptr = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});

        if (MemoryManagement::nonfailingAllocation != failureIndex) {
            EXPECT_EQ(nullptr, ptr);
        } else {
            EXPECT_NE(nullptr, ptr);
            memoryManager->freeGraphicsMemory(ptr);
        }
    };
    injectFailures(method);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenZeroBytesWhenAllocatingThenAllocationIsCreated) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto ptr = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, 0u});
    ASSERT_NE(nullptr, ptr);
    EXPECT_NE(nullptr, ptr->getUnderlyingBuffer());

    memoryManager->freeGraphicsMemory(ptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenThreeBytesWhenAllocatingThenAllocationIsCreated) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto ptr = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});
    ASSERT_NE(nullptr, ptr);
    EXPECT_NE(nullptr, ptr->getUnderlyingBuffer());

    memoryManager->freeGraphicsMemory(ptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenUserptrWhenCreatingAllocationThenFail) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlRes = -1;

    auto ptr = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});
    EXPECT_EQ(nullptr, ptr);
    mock->ioctlRes = 0;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNullPtrWhenFreeingThenSucceeds) {
    memoryManager->freeGraphicsMemory(nullptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenHostPtrWhenCreatingAllocationThenSucceeds) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    void *ptr = ::alignedMalloc(1024, 4096);
    ASSERT_NE(nullptr, ptr);

    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, 1024}, ptr));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getUnderlyingBuffer());
    EXPECT_EQ(ptr, alloc->getUnderlyingBuffer());

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(ptr, reinterpret_cast<void *>(bo->peekAddress()));
    EXPECT_EQ(Sharing::nonSharedResource, alloc->peekSharedHandle());
    memoryManager->freeGraphicsMemory(alloc);
    ::alignedFree(ptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNullHostPtrWhenCreatingAllocationThenSucceeds) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    void *ptr = nullptr;

    allocationData.hostPtr = nullptr;
    allocationData.size = MemoryConstants::pageSize;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_EQ(ptr, alloc->getUnderlyingBuffer());

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(ptr, reinterpret_cast<void *>(bo->peekAddress()));

    memoryManager->freeGraphicsMemory(alloc);
    ::alignedFree(ptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenMisalignedHostPtrWhenCreatingAllocationThenSucceeds) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    void *ptrT = ::alignedMalloc(1024, 4096);
    ASSERT_NE(nullptr, ptrT);

    void *ptr = ptrOffset(ptrT, 128);

    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, 1024}, ptr));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getUnderlyingBuffer());
    EXPECT_EQ(ptr, alloc->getUnderlyingBuffer());

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(ptrT, reinterpret_cast<void *>(bo->peekAddress()));

    memoryManager->freeGraphicsMemory(alloc);
    ::alignedFree(ptrT);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenHostPtrUserptrWhenCreatingAllocationThenFails) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlRes = -1;

    void *ptrT = ::alignedMalloc(1024, 4096);
    ASSERT_NE(nullptr, ptrT);

    auto alloc = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, 1024}, ptrT);
    EXPECT_EQ(nullptr, alloc);

    ::alignedFree(ptrT);
    mock->ioctlRes = 0;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmAllocationWhenHandleFenceCompletionThenCallBufferObjectWait) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.contextDestroy = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, 1024});
    memoryManager->handleFenceCompletion(allocation);
    mock->testIoctls();

    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemWait = 2;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST(DrmMemoryManagerTest2, givenDrmMemoryManagerWhengetSystemSharedMemoryIsCalledThenContextGetParamIsCalled) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(4u);
    for (auto i = 0u; i < 4u; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
        executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(DrmMockCustom::create(*executionEnvironment->rootDeviceEnvironments[0]));
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    for (auto i = 0u; i < 4u; i++) {
        auto mock = executionEnvironment->rootDeviceEnvironments[i]->osInterface->getDriverModel()->as<DrmMockCustom>();

        mock->callBaseQueryGttSize = true;
        mock->getContextParamRetValue = 16 * MemoryConstants::gigaByte;
        mock->ioctlCnt.contextGetParam = 0;
        uint64_t mem = memoryManager->getSystemSharedMemory(i);
        mock->ioctlExpected.contextGetParam = 1;
        EXPECT_EQ(mock->recordedGetContextParam.param, static_cast<__u64>(I915_CONTEXT_PARAM_GTT_SIZE));
        EXPECT_GT(mem, 0u);

        executionEnvironment->rootDeviceEnvironments[i]->osInterface.reset();
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenBitnessWhenGettingMaxApplicationAddressThenCorrectValueIsReturned) {
    uint64_t maxAddr = memoryManager->getMaxApplicationAddress();
    if constexpr (is64bit) {
        EXPECT_EQ(maxAddr, MemoryConstants::max64BitAppAddress);
    } else {
        EXPECT_EQ(maxAddr, MemoryConstants::max32BitAppAddress);
    }
}

TEST(DrmMemoryManagerTest2, WhenGetMinimumSystemSharedMemoryThenCorrectValueIsReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(4u);
    for (auto i = 0u; i < 4u; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
        executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(DrmMockCustom::create(*executionEnvironment->rootDeviceEnvironments[0]));
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    for (auto i = 0u; i < 4u; i++) {
        auto mock = executionEnvironment->rootDeviceEnvironments[i]->osInterface->getDriverModel()->as<DrmMockCustom>();
        mock->callBaseQueryGttSize = true;

        auto hostMemorySize = MemoryConstants::pageSize * SysCalls::sysconfReturn;
        // gpuMemSize < hostMemSize, no memory info
        auto gpuMemorySize = hostMemorySize - 1u;

        mock->ioctlExpected.contextGetParam = 1;
        mock->getContextParamRetValue = gpuMemorySize;

        uint64_t systemSharedMemorySize = memoryManager->getSystemSharedMemory(i);

        EXPECT_EQ(gpuMemorySize, systemSharedMemorySize);
        mock->ioctlExpected.contextDestroy = 0;
        mock->ioctlExpected.contextCreate = 0;
        mock->testIoctls();

        // gpuMemSize > hostMemSize, no memory info
        gpuMemorySize = hostMemorySize + 1u;
        mock->getContextParamRetValue = gpuMemorySize;
        systemSharedMemorySize = memoryManager->getSystemSharedMemory(i);
        mock->ioctlExpected.contextGetParam = 2;
        EXPECT_EQ(hostMemorySize, systemSharedMemorySize);
        mock->testIoctls();

        // gpuMemSize > hostMemSize > systemMemoryRegionSize

        MemoryRegion memoryRegion{};
        memoryRegion.probedSize = hostMemorySize - 2;

        MemoryInfo::RegionContainer regionInfo{};
        regionInfo.push_back(memoryRegion);

        mock->memoryInfo = std::make_unique<MemoryInfo>(regionInfo, *mock);

        gpuMemorySize = hostMemorySize + 1u;
        mock->getContextParamRetValue = gpuMemorySize;
        systemSharedMemorySize = memoryManager->getSystemSharedMemory(i);
        mock->ioctlExpected.contextGetParam = 3;
        EXPECT_EQ(memoryRegion.probedSize, systemSharedMemorySize);
        mock->testIoctls();

        // hostMemSize > systemMemoryRegionSize > gpuMemSize

        gpuMemorySize = hostMemorySize - 3;
        mock->getContextParamRetValue = gpuMemorySize;
        systemSharedMemorySize = memoryManager->getSystemSharedMemory(i);
        mock->ioctlExpected.contextGetParam = 4;
        EXPECT_EQ(gpuMemorySize, systemSharedMemorySize);
        mock->testIoctls();

        executionEnvironment->rootDeviceEnvironments[i]->osInterface.reset();
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenBoWaitFailureThenExpectThrow) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    BufferObject *bo = memoryManager->allocUserptr(0, (size_t)1024, AllocationType::externalHostPtr, rootDeviceIndex);
    ASSERT_NE(nullptr, bo);
    mock->ioctlRes = -EIO;
    EXPECT_THROW(bo->wait(-1), std::exception);
    mock->ioctlRes = 1;

    memoryManager->unreference(bo, false);
    mock->ioctlRes = 0;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, WhenNullOsHandleStorageAskedForPopulationThenFilledPointerIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    OsHandleStorage storage;
    storage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    storage.fragmentStorageData[0].fragmentSize = 1;
    memoryManager->populateOsHandles(storage, rootDeviceIndex);
    EXPECT_NE(nullptr, storage.fragmentStorageData[0].osHandleStorage);
    EXPECT_EQ(nullptr, storage.fragmentStorageData[1].osHandleStorage);
    EXPECT_EQ(nullptr, storage.fragmentStorageData[2].osHandleStorage);
    storage.fragmentStorageData[0].freeTheFragment = true;
    memoryManager->cleanOsHandles(storage, rootDeviceIndex);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledHostMemoryValidationWhenReadOnlyPointerCausesPinningFailWithEfaultThenPopulateOsHandlesReturnsInvalidHostPointerError) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));

    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    OsHandleStorage storage;
    storage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    storage.fragmentStorageData[0].fragmentSize = 1;

    mock->reset();

    DrmMockCustom::IoctlResExt ioctlResExt = {1, -1};
    ioctlResExt.no.push_back(2);
    ioctlResExt.no.push_back(3);
    mock->ioctlResExt = &ioctlResExt;
    mock->errnoValue = EFAULT;
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 3;

    MemoryManager::AllocationStatus result = memoryManager->populateOsHandles(storage, rootDeviceIndex);

    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidHostPointer, result);
    mock->testIoctls();

    EXPECT_NE(nullptr, storage.fragmentStorageData[0].osHandleStorage);
    EXPECT_EQ(nullptr, storage.fragmentStorageData[1].osHandleStorage);
    EXPECT_EQ(nullptr, storage.fragmentStorageData[2].osHandleStorage);

    storage.fragmentStorageData[0].freeTheFragment = true;
    memoryManager->cleanOsHandles(storage, rootDeviceIndex);
    mock->ioctlResExt = &mock->none;
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledHostMemoryValidationWhenReadOnlyPointerCausesPinningFailWithEfaultThenAllocateMemoryForNonSvmHostPtrReturnsNullptr) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));

    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    mock->reset();
    size_t dummySize = 13u;

    DrmMockCustom::IoctlResExt ioctlResExt = {1, -1};
    ioctlResExt.no.push_back(2);
    ioctlResExt.no.push_back(3);
    mock->ioctlResExt = &ioctlResExt;
    mock->errnoValue = EFAULT;
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 3;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = dummySize;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = device->getRootDeviceIndex();

    auto gfxPartition = memoryManager->getGfxPartition(device->getRootDeviceIndex());

    auto allocatedPointer = gfxPartition->heapAllocate(HeapIndex::heapStandard, dummySize);
    gfxPartition->freeGpuAddressRange(allocatedPointer, dummySize);

    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_EQ(nullptr, allocation);
    mock->testIoctls();
    mock->ioctlResExt = &mock->none;

    // make sure that partition is free
    size_t dummySize2 = 13u;
    auto allocatedPointer2 = gfxPartition->heapAllocate(HeapIndex::heapStandard, dummySize2);
    EXPECT_EQ(allocatedPointer2, allocatedPointer);
    gfxPartition->freeGpuAddressRange(allocatedPointer, dummySize2);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledHostMemoryValidationWhenHostPtrDoesntCausePinningFailThenAllocateMemoryForNonSvmHostPtrReturnsAllocation) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));

    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    mock->reset();

    DrmMockCustom::IoctlResExt ioctlResExt = {1, -1};
    ioctlResExt.no.push_back(2);
    ioctlResExt.no.push_back(3);
    mock->ioctlResExt = &ioctlResExt;
    mock->errnoValue = 0;
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 3;

    AllocationData allocationData;
    allocationData.size = 13u;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = device->getRootDeviceIndex();

    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_NE(nullptr, allocation);

    mock->testIoctls();
    mock->ioctlResExt = &mock->none;

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledHostMemoryValidationWhenAllocatingMemoryForNonSvmHostPtrThenAllocatedCorrectly) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));

    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    mock->reset();

    DrmMockCustom::IoctlResExt ioctlResExt = {1, -1};
    ioctlResExt.no.push_back(2);
    ioctlResExt.no.push_back(3);
    mock->ioctlResExt = &ioctlResExt;
    mock->errnoValue = 0;
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 3;

    AllocationData allocationData;
    allocationData.size = 13u;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = device->getRootDeviceIndex();

    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(allocation->getGpuAddress() - allocation->getAllocationOffset(), mock->execBufferBufferObjects.getOffset());

    mock->testIoctls();
    mock->ioctlResExt = &mock->none;

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledHostMemoryValidationWhenPinningFailWithErrorDifferentThanEfaultThenPopulateOsHandlesReturnsError) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    OsHandleStorage storage;
    storage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    storage.fragmentStorageData[0].fragmentSize = 1;

    mock->reset();

    DrmMockCustom::IoctlResExt ioctlResExt = {1, -1};
    ioctlResExt.no.push_back(2);
    ioctlResExt.no.push_back(3);
    mock->ioctlResExt = &ioctlResExt;
    mock->errnoValue = ENOMEM;
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 3;

    MemoryManager::AllocationStatus result = memoryManager->populateOsHandles(storage, rootDeviceIndex);

    EXPECT_EQ(MemoryManager::AllocationStatus::Error, result);
    mock->testIoctls();

    EXPECT_NE(nullptr, storage.fragmentStorageData[0].osHandleStorage);
    EXPECT_EQ(nullptr, storage.fragmentStorageData[1].osHandleStorage);
    EXPECT_EQ(nullptr, storage.fragmentStorageData[2].osHandleStorage);

    EXPECT_TRUE(storage.fragmentStorageData[0].freeTheFragment);
    memoryManager->cleanOsHandles(storage, rootDeviceIndex);
    mock->ioctlResExt = &mock->none;
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenUserptrFailingForSecondNewFragmentWhenPopulatingOsHandlesThenFragmentsCreatedInThatCallAreMarkedToFree) {
    mock->reset();
    DrmMockCustom::IoctlResExt ioctlResExt = {1, -1};
    mock->ioctlResExt = &ioctlResExt;
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    OsHandleStorage handleStorage;
    for (auto fragmentId = 0u; fragmentId < 3u; fragmentId++) {
        handleStorage.fragmentStorageData[fragmentId].cpuPtr = reinterpret_cast<void *>(0x1000 + fragmentId * MemoryConstants::pageSize);
        handleStorage.fragmentStorageData[fragmentId].fragmentSize = MemoryConstants::pageSize;
    }

    EXPECT_EQ(MemoryManager::AllocationStatus::Error, memoryManager->populateOsHandles(handleStorage, rootDeviceIndex));
    mock->ioctlResExt = &mock->none;
    EXPECT_TRUE(handleStorage.fragmentStorageData[0].freeTheFragment);
    EXPECT_TRUE(handleStorage.fragmentStorageData[1].freeTheFragment);
    EXPECT_EQ(nullptr, handleStorage.fragmentStorageData[2].osHandleStorage);
    EXPECT_EQ(0u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());

    memoryManager->cleanOsHandles(handleStorage, rootDeviceIndex);
    mock->testIoctls();
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNoInputsWhenOsHandleIsCreatedThenAllBoHandlesAreInitializedAsNullPtrs) {
    OsHandleLinux boHandle;
    EXPECT_EQ(nullptr, boHandle.bo);

    std::unique_ptr<OsHandleLinux> boHandle2(new OsHandleLinux);
    EXPECT_EQ(nullptr, boHandle2->bo);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenPointerAndSizeWhenAskedToCreateGrahicsAllocationThenGraphicsAllocationIsCreated) {
    OsHandleStorage handleStorage;
    auto ptr = reinterpret_cast<void *>(0x1000);
    auto ptr2 = reinterpret_cast<void *>(0x1001);
    auto size = MemoryConstants::pageSize;

    handleStorage.fragmentStorageData[0].cpuPtr = ptr;
    handleStorage.fragmentStorageData[1].cpuPtr = ptr2;
    handleStorage.fragmentStorageData[2].cpuPtr = nullptr;

    handleStorage.fragmentStorageData[0].fragmentSize = size;
    handleStorage.fragmentStorageData[1].fragmentSize = size * 2;
    handleStorage.fragmentStorageData[2].fragmentSize = size * 3;

    allocationData.size = size;
    allocationData.hostPtr = ptr;
    auto allocation = std::unique_ptr<GraphicsAllocation>(memoryManager->createGraphicsAllocation(handleStorage, allocationData));

    EXPECT_EQ(reinterpret_cast<void *>(allocation->getGpuAddress()), ptr);
    EXPECT_EQ(ptr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());

    EXPECT_EQ(ptr, allocation->fragmentsStorage->fragmentStorageData[0].cpuPtr);
    EXPECT_EQ(ptr2, allocation->fragmentsStorage->fragmentStorageData[1].cpuPtr);
    EXPECT_EQ(nullptr, allocation->fragmentsStorage->fragmentStorageData[2].cpuPtr);

    EXPECT_EQ(size, allocation->fragmentsStorage->fragmentStorageData[0].fragmentSize);
    EXPECT_EQ(size * 2, allocation->fragmentsStorage->fragmentStorageData[1].fragmentSize);
    EXPECT_EQ(size * 3, allocation->fragmentsStorage->fragmentStorageData[2].fragmentSize);

    EXPECT_NE(allocation->fragmentsStorage.get(), &handleStorage);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenMemoryManagerWhenCreatingGraphicsAllocation64kbThenNullPtrIsReturned) {
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    auto allocation = memoryManager->allocateGraphicsMemory64kb(allocationData);
    EXPECT_EQ(nullptr, allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenRequiresStandardHeapThenStandardHeapIsAcquired) {
    const uint32_t rootDeviceIndex = 0;
    size_t bufferSize = 4096u;
    uint64_t range = memoryManager->acquireGpuRange(bufferSize, rootDeviceIndex, HeapIndex::heapStandard);

    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapStandard)), range);
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapStandard)), range);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenRequiresStandard2MBHeapThenStandard2MBHeapIsAcquired) {
    const uint32_t rootDeviceIndex = 0;
    size_t bufferSize = 4096u;
    uint64_t range = memoryManager->acquireGpuRange(bufferSize, rootDeviceIndex, HeapIndex::heapStandard2MB);

    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapStandard2MB)), range);
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapStandard2MB)), range);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenCallingGetExtraDevicePropertiesThenCallIoctlHelper) {
    auto mockIoctlHelper = new MockIoctlHelper(*mock);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    uint32_t moduleId = 0;
    uint16_t serverType = 0;

    EXPECT_EQ(0u, mockIoctlHelper->queryDeviceParamsCalled);

    memoryManager->getExtraDeviceProperties(rootDeviceIndex, &moduleId, &serverType);
    EXPECT_EQ(1u, mockIoctlHelper->queryDeviceParamsCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenShareableEnabledWhenAskedToCreateGraphicsAllocationThenValidAllocationIsReturnedAndStandard64KBHeapIsUsed) {
    mock->ioctlHelper.reset(new MockIoctlHelper(*mock));
    mock->queryMemoryInfo();
    EXPECT_NE(nullptr, mock->getMemoryInfo());
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (debugManager.flags.UseGemCreateExtInAllocateMemoryByKMD.get() == 0 ||
        !productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
        mock->ioctlExpected.gemCreate = 1;
    } else {
        mock->ioctlExpected.gemCreateExt = 1;
    }
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.shareable = true;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_NE(0u, allocation->getGpuAddress());

    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(allocation->getRootDeviceIndex())->getHeapBase(HeapIndex::heapStandard64KB)), allocation->getGpuAddress());
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(allocation->getRootDeviceIndex())->getHeapLimit(HeapIndex::heapStandard64KB)), allocation->getGpuAddress());

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenMemoryManagerWhenAllocateByKmdThenAlignmentIsCorrect) {
    mock->ioctlHelper.reset(new MockIoctlHelper(*mock));
    mock->queryMemoryInfo();

    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (debugManager.flags.UseGemCreateExtInAllocateMemoryByKMD.get() == 0 ||
        !productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
        mock->ioctlExpected.gemCreate = 1;
    } else {
        mock->ioctlExpected.gemCreateExt = 1;
    }
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    allocationData.size = MemoryConstants::pageSize;
    allocationData.alignment = 8 * MemoryConstants::megaByte;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    auto gmm = allocation->getDefaultGmm();
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_EQ(gmmResourceParams->BaseAlignment, allocationData.alignment);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenAllocateMemoryByKMDWhenPreferCompressedThenCompressionEnabled) {
    DebugManagerStateRestore restorer;
    debugManager.flags.RenderCompressedBuffersEnabled.set(true);

    mock->ioctlHelper.reset(new MockIoctlHelper(*mock));
    mock->queryMemoryInfo();
    EXPECT_NE(nullptr, mock->getMemoryInfo());
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (debugManager.flags.UseGemCreateExtInAllocateMemoryByKMD.get() == 0 ||
        !productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
        mock->ioctlExpected.gemCreate = 2;
    } else {
        mock->ioctlExpected.gemCreateExt = 2;
    }
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.preferCompressed = false;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->getDefaultGmm()->isCompressionEnabled());
    memoryManager->freeGraphicsMemory(allocation);

    allocationData.flags.preferCompressed = true;
    allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_TRUE(allocation->getDefaultGmm()->isCompressionEnabled());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenSizeAndAlignmentWhenAskedToCreateGraphicsAllocationThenValidAllocationIsReturnedAndMemoryIsAligned) {
    mock->ioctlHelper.reset(new MockIoctlHelper(*mock));
    mock->queryMemoryInfo();
    EXPECT_NE(nullptr, mock->getMemoryInfo());
    allocationData.size = 1;
    int ioctlCnt = 0;
    size_t alignment = 8 * MemoryConstants::megaByte;

    do {
        alignment >>= 1;
        allocationData.alignment = alignment;
        auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
        EXPECT_NE(nullptr, allocation);
        auto gpuAddr = allocation->getGpuAddress();
        EXPECT_NE(0u, gpuAddr);
        if (alignment != 0) {
            EXPECT_EQ(gpuAddr & (~(alignment - 1)), gpuAddr);
        }
        memoryManager->freeGraphicsMemory(allocation);
        ioctlCnt += 1;
    } while (alignment != 0);
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (debugManager.flags.UseGemCreateExtInAllocateMemoryByKMD.get() == 0 ||
        !productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
        mock->ioctlExpected.gemCreate = ioctlCnt;
    } else {
        mock->ioctlExpected.gemCreateExt = ioctlCnt;
    }
    mock->ioctlExpected.gemWait = ioctlCnt;
    mock->ioctlExpected.gemClose = ioctlCnt;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenMisalignedHostPtrAndMultiplePagesSizeWhenAskedForGraphicsAllocationThenItContainsAllFragmentsWithProperGpuAdrresses) {
    mock->ioctlExpected.gemUserptr = 3;
    mock->ioctlExpected.gemWait = 3;
    mock->ioctlExpected.gemClose = 3;

    auto ptr = reinterpret_cast<void *>(0x1001);
    auto size = MemoryConstants::pageSize * 10;
    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, false, size}, ptr);

    auto hostPtrManager = static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager());

    ASSERT_EQ(3u, hostPtrManager->getFragmentCount());

    auto reqs = MockHostPtrManager::getAllocationRequirements(rootDeviceIndex, ptr, size);

    for (int i = 0; i < maxFragmentsCount; i++) {
        auto osHandle = static_cast<OsHandleLinux *>(graphicsAllocation->fragmentsStorage->fragmentStorageData[i].osHandleStorage);
        ASSERT_NE(nullptr, osHandle->bo);
        EXPECT_EQ(reqs.allocationFragments[i].allocationSize, osHandle->bo->peekSize());
        EXPECT_EQ(reqs.allocationFragments[i].allocationPtr, reinterpret_cast<void *>(osHandle->bo->peekAddress()));
    }
    memoryManager->freeGraphicsMemory(graphicsAllocation);

    EXPECT_EQ(0u, hostPtrManager->getFragmentCount());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMemoryManagerWhenLimitedRangeAllocatorSetThenHeapSizeAndEndAddrCorrectlySetForGivenGpuRange) {
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    uint64_t sizeBig = 4 * MemoryConstants::megaByte + MemoryConstants::pageSize;
    auto gpuAddressLimitedRange = memoryManager->getGfxPartition(rootDeviceIndex)->heapAllocate(HeapIndex::heapStandard, sizeBig);
    EXPECT_LT(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapStandard), gpuAddressLimitedRange);
    EXPECT_GT(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapStandard), gpuAddressLimitedRange + sizeBig);
    EXPECT_EQ(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapMinimalAddress(HeapIndex::heapStandard), gpuAddressLimitedRange);

    auto gpuInternal32BitAlloc = memoryManager->getGfxPartition(rootDeviceIndex)->heapAllocate(HeapIndex::heapInternalDeviceMemory, sizeBig);
    EXPECT_LT(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapInternalDeviceMemory), gpuInternal32BitAlloc);
    EXPECT_GT(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapInternalDeviceMemory), gpuInternal32BitAlloc + sizeBig);
    EXPECT_EQ(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapMinimalAddress(HeapIndex::heapInternalDeviceMemory), gpuInternal32BitAlloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMemoryManagerWhenAskedForAllocationWithAlignmentAndLimitedRangeAllocatorSetAndAcquireGpuRangeFailsThenNullIsReturned) {
    mock->ioctlExpected.gemUserptr = 0;
    mock->ioctlExpected.gemClose = 0;

    AllocationData allocationData;

    // emulate GPU address space exhaust
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);
    memoryManager->getGfxPartition(rootDeviceIndex)->heapInit(HeapIndex::heapStandard, 0x0, 0x10000);

    // set size to something bigger than allowed space
    allocationData.size = 0x20000;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemoryWithAlignment(allocationData));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenLimitedRangeAllocatorWhenAskedForInternal32BitAllocationAndAllocUserptrFailsThenFails) {
    mock->ioctlExpected.gemUserptr = 1;

    this->ioctlResExt = {mock->ioctlCnt.total, -1};
    mock->ioctlResExt = &ioctlResExt;

    auto size = 10u;
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);
    auto allocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, size, nullptr, AllocationType::internalHeap);

    EXPECT_EQ(nullptr, allocation);
    mock->ioctlResExt = &mock->none;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSetForceUserptrAlignmentWhenGetUserptrAlignmentThenForcedValueIsReturned) {
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.ForceUserptrAlignment.set(123456);

    EXPECT_EQ(123456 * MemoryConstants::kiloByte, memoryManager->getUserptrAlignment());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenGetUserptrAlignmentThenDefaultValueIsReturned) {
    EXPECT_EQ(MemoryConstants::allocationAlignment, memoryManager->getUserptrAlignment());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenMemoryManagerWhenAllocateGraphicsMemoryForImageIsCalledThenProperIoctlsAreCalledAndUnmapSizeIsNonZero) {
    mock->ioctlExpected.gemCreate = 1;
    mock->ioctlExpected.gemSetTiling = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D; // tiled
    imgDesc.imageWidth = 512;
    imgDesc.imageHeight = 512;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    imgInfo.size = 4096u;
    imgInfo.rowPitch = 512u;

    AllocationData allocationData;
    allocationData.imgInfo = &imgInfo;
    allocationData.rootDeviceIndex = rootDeviceIndex;

    auto imageGraphicsAllocation = memoryManager->allocateGraphicsMemoryForImage(allocationData);

    ASSERT_NE(nullptr, imageGraphicsAllocation);
    EXPECT_NE(0u, imageGraphicsAllocation->getGpuAddress());
    EXPECT_EQ(nullptr, imageGraphicsAllocation->getUnderlyingBuffer());

    EXPECT_TRUE(imageGraphicsAllocation->getDefaultGmm()->getResourceUsageType() == GMM_RESOURCE_USAGE_TYPE::GMM_RESOURCE_USAGE_OCL_IMAGE);

    EXPECT_EQ(1u, this->mock->createParamsHandle);
    EXPECT_EQ(imgInfo.size, this->mock->createParamsSize);
    auto ioctlHelper = this->mock->getIoctlHelper();
    uint32_t tilingMode = ioctlHelper->getDrmParamValue(DrmParam::tilingY);
    EXPECT_EQ(tilingMode, this->mock->setTilingMode);
    EXPECT_EQ(imgInfo.rowPitch, this->mock->setTilingStride);
    EXPECT_EQ(1u, this->mock->setTilingHandle);

    memoryManager->freeGraphicsMemory(imageGraphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerAndOsHandleWhenCreateIsCalledThenGraphicsAllocationIsReturned) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    EXPECT_NE(nullptr, graphicsAllocation->getUnderlyingBuffer());
    EXPECT_EQ(size, graphicsAllocation->getUnderlyingBufferSize());
    EXPECT_EQ(this->mock->inputFd, (int)osHandleData.handle);
    EXPECT_EQ(this->mock->setTilingHandle, 0u);

    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    auto bo = drmAllocation->getBO();
    EXPECT_EQ(bo->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, bo->peekAddress());
    EXPECT_EQ(1u, bo->getRefCount());
    EXPECT_EQ(size, bo->peekSize());

    EXPECT_EQ(osHandleData.handle, graphicsAllocation->peekSharedHandle());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmMemoryManagerWithLocalMemoryWhenCreateGraphicsAllocationFromSharedHandleIsCalledThenAcquireGpuAddressFromExpectedHeap) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    EXPECT_NE(nullptr, graphicsAllocation->getUnderlyingBuffer());
    EXPECT_EQ(size, graphicsAllocation->getUnderlyingBufferSize());
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, graphicsAllocation->getMemoryPool());
    EXPECT_EQ(this->mock->inputFd, static_cast<int32_t>(osHandleData.handle));

    const bool prefer57bitAddressing = memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended) > 0;
    const auto expectedHeap = prefer57bitAddressing ? HeapIndex::heapExtended : HeapIndex::heapStandard2MB;

    auto gpuAddress = graphicsAllocation->getGpuAddress();
    auto gmmHelper = device->getGmmHelper();

    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(expectedHeap)), gpuAddress);
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(expectedHeap)), gpuAddress);

    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    auto bo = drmAllocation->getBO();
    EXPECT_EQ(this->mock->outputHandle, static_cast<uint32_t>(bo->peekHandle()));
    EXPECT_EQ(gpuAddress, bo->peekAddress());
    EXPECT_EQ(size, bo->peekSize());

    const auto expectedUnmapSize = alignUp(size, memoryManager->getGfxPartition(rootDeviceIndex)->getHeapAllocationAlignment(expectedHeap));
    EXPECT_EQ(expectedUnmapSize, bo->peekUnmapSize());
    EXPECT_EQ(osHandleData.handle, graphicsAllocation->peekSharedHandle());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerAndOsHandleWhenCreateIsCalledAndRootDeviceIndexIsSpecifiedThenGraphicsAllocationIsReturnedWithCorrectRootDeviceIndex) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::sharedBuffer, false, false, 0u);
    ASSERT_TRUE(properties.subDevicesBitfield.none());

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    EXPECT_EQ(rootDeviceIndex, graphicsAllocation->getRootDeviceIndex());
    EXPECT_NE(nullptr, graphicsAllocation->getUnderlyingBuffer());
    EXPECT_EQ(size, graphicsAllocation->getUnderlyingBufferSize());
    EXPECT_EQ(this->mock->inputFd, (int)osHandleData.handle);
    EXPECT_EQ(this->mock->setTilingHandle, 0u);

    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    auto bo = drmAllocation->getBO();
    EXPECT_EQ(bo->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, bo->peekAddress());
    EXPECT_EQ(1u, bo->getRefCount());
    EXPECT_EQ(size, bo->peekSize());

    EXPECT_EQ(osHandleData.handle, graphicsAllocation->peekSharedHandle());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerAndOsHandleWhenAllocationFailsThenReturnNullPtr) {
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};

    InjectedFunction method = [this, &osHandleData](size_t failureIndex) {
        AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, mockDeviceBitfield);

        auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
        if (MemoryManagement::nonfailingAllocation == failureIndex) {
            EXPECT_NE(nullptr, graphicsAllocation);
            memoryManager->freeGraphicsMemory(graphicsAllocation);
        } else {
            EXPECT_EQ(nullptr, graphicsAllocation);
        }
    };

    injectFailures(method);
    mock->reset();
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerAndThreeOsHandlesWhenReuseCreatesAreCalledThenGraphicsAllocationsAreReturned) {
    mock->ioctlExpected.primeFdToHandle = 3;
    mock->ioctlExpected.gemWait = 3;
    mock->ioctlExpected.gemClose = 2;

    osHandle handles[] = {1u, 2u, 3u};
    size_t size = 4096u;
    GraphicsAllocation *graphicsAllocations[3];
    DrmAllocation *drmAllocation;
    BufferObject *bo;
    unsigned int expectedRefCount;

    this->mock->outputHandle = 2u;

    for (unsigned int i = 0; i < 3; ++i) {
        expectedRefCount = i < 2 ? i + 1 : 1;
        if (i == 2) {
            this->mock->outputHandle = 3u;
        }

        AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, mockDeviceBitfield);
        TestedDrmMemoryManager::OsHandleData osHandleData{handles[i]};

        graphicsAllocations[i] = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
        // Clang-tidy false positive WA
        if (graphicsAllocations[i] == nullptr) {
            ASSERT_FALSE(true);
            continue;
        }
        ASSERT_NE(nullptr, graphicsAllocations[i]);

        EXPECT_NE(nullptr, graphicsAllocations[i]->getUnderlyingBuffer());
        EXPECT_EQ(size, graphicsAllocations[i]->getUnderlyingBufferSize());
        EXPECT_EQ(this->mock->inputFd, (int)handles[i]);
        EXPECT_EQ(this->mock->setTilingHandle, 0u);

        drmAllocation = static_cast<DrmAllocation *>(graphicsAllocations[i]);
        bo = drmAllocation->getBO();
        EXPECT_EQ(bo->peekHandle(), (int)this->mock->outputHandle);
        EXPECT_NE(0llu, bo->peekAddress());
        EXPECT_EQ(expectedRefCount, bo->getRefCount());
        EXPECT_EQ(size, bo->peekSize());

        EXPECT_EQ(handles[i], graphicsAllocations[i]->peekSharedHandle());
    }

    for (const auto &it : graphicsAllocations) {
        // Clang-tidy false positive WA
        if (it != nullptr) {
            memoryManager->freeGraphicsMemory(it);
        }
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenLimitedRangeAllocatorWhenBufferFromSharedHandleIsCreatedThenItIsLimitedRangeAllocation) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    SysCalls::lseekCalledCount = 0;

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, mockDeviceBitfield);
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_FALSE(graphicsAllocation->is32BitAllocation());
    auto drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);

    EXPECT_EQ(0llu, drmAllocation->getGpuBaseAddress());
    EXPECT_EQ(1, SysCalls::lseekCalledCount);
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenNon32BitAddressingWhenBufferFromSharedHandleIsCreatedAndDRequireBitnessThenItIsNot32BitAllocation) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    SysCalls::lseekCalledCount = 0;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, mockDeviceBitfield);
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, true, false, true, nullptr);
    auto drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    EXPECT_FALSE(graphicsAllocation->is32BitAllocation());
    EXPECT_EQ(1, SysCalls::lseekCalledCount);
    EXPECT_EQ(0llu, drmAllocation->getGpuBaseAddress());
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSharedHandleWhenAllocationIsCreatedAndIoctlPrimeFdToHandleFailsThenNullPtrIsReturned) {
    mock->ioctlExpected.primeFdToHandle = 1;
    this->ioctlResExt = {mock->ioctlCnt.total, -1};
    mock->ioctlResExt = &this->ioctlResExt;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, mockDeviceBitfield);
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(nullptr, graphicsAllocation);
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenTwoGraphicsAllocationsThatShareTheSameBufferObjectWhenTheyAreMadeResidentThenOnlyOneBoIsPassedToExec) {
    auto testedCsr = static_cast<TestedDrmCommandStreamReceiver<FamilyType> *>(device->getDefaultEngine().commandStreamReceiver);
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemWait = 2;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, mockDeviceBitfield);
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    auto graphicsAllocation2 = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);

    auto currentResidentSize = testedCsr->getResidencyAllocations().size();
    testedCsr->makeResident(*graphicsAllocation);
    testedCsr->makeResident(*graphicsAllocation2);

    EXPECT_EQ(currentResidentSize + 2, testedCsr->getResidencyAllocations().size());
    currentResidentSize = testedCsr->getResidencyAllocations().size();

    testedCsr->processResidency(testedCsr->getResidencyAllocations(), 0u);

    EXPECT_EQ(currentResidentSize - 1, testedCsr->residency.size());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
    memoryManager->freeGraphicsMemory(graphicsAllocation2);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenTwoGraphicsAllocationsThatDoesnShareTheSameBufferObjectWhenTheyAreMadeResidentThenTwoBoIsPassedToExec) {
    auto testedCsr = static_cast<TestedDrmCommandStreamReceiver<FamilyType> *>(device->getDefaultEngine().commandStreamReceiver);
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemClose = 2;
    mock->ioctlExpected.gemWait = 2;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    mock->outputHandle++;
    auto graphicsAllocation2 = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);

    auto currentResidentSize = testedCsr->getResidencyAllocations().size();
    testedCsr->makeResident(*graphicsAllocation);
    testedCsr->makeResident(*graphicsAllocation2);

    EXPECT_EQ(currentResidentSize + 2u, testedCsr->getResidencyAllocations().size());

    testedCsr->processResidency(testedCsr->getResidencyAllocations(), 0u);

    EXPECT_EQ(currentResidentSize + 2u, testedCsr->residency.size());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
    memoryManager->freeGraphicsMemory(graphicsAllocation2);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenLockUnlockIsCalledThenReturnPtr) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemSetDomain = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);

    auto ptr = memoryManager->lockResource(allocation);
    EXPECT_NE(nullptr, ptr);

    memoryManager->unlockResource(allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDeferBackingDecisionFrozenAtCreationWhenIoctlHelperResultChangesBeforeLockThenResidencyFollowsCreationDecision) {
    mock->ioctlExpected.total = -1;
    this->dontTestIoctlInTearDown = true;

    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    mockIoctlHelper->isDeferBackingEnabledForAllocationResult = true;

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.reset(new DrmMemoryOperationsHandlerBind(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex].get(), 0));

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::buffer});
    ASSERT_NE(nullptr, allocation);
    EXPECT_TRUE(static_cast<DrmAllocation *>(allocation)->getBO()->isDeferBackingUsed());

    mockIoctlHelper->isDeferBackingEnabledForAllocationResult = false;

    auto ptr = memoryManager->lockResource(allocation);
    EXPECT_NE(nullptr, ptr);

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(allocation->isAlwaysResident(osContext->getContextId()));

    memoryManager->unlockResource(allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDeferBackingNotUsedAtCreationWhenIoctlHelperResultChangesBeforeLockThenAllocationStaysNonResident) {
    mock->ioctlExpected.total = -1;
    this->dontTestIoctlInTearDown = true;

    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    mockIoctlHelper->isDeferBackingEnabledForAllocationResult = false;

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.reset(new DrmMemoryOperationsHandlerBind(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex].get(), 0));

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::buffer});
    ASSERT_NE(nullptr, allocation);
    EXPECT_FALSE(static_cast<DrmAllocation *>(allocation)->getBO()->isDeferBackingUsed());

    mockIoctlHelper->isDeferBackingEnabledForAllocationResult = true;

    auto ptr = memoryManager->lockResource(allocation);
    EXPECT_NE(nullptr, ptr);

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

    memoryManager->unlockResource(allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

struct MockIoctlHelperDeferBackingForPreemption : public MockIoctlHelper {
    using MockIoctlHelper::MockIoctlHelper;
    bool isDeferBackingEnabledForAllocation(size_t allocationSize, AllocationType allocationType) const override {
        return allocationType == AllocationType::preemption;
    }
};

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenIoctlHelperDefersOnlyPreemptionWhenAllocatingInLocalMemoryThenDeferBackingFollowsAllocationType) {
    mock->ioctlExpected.total = -1;
    this->dontTestIoctlInTearDown = true;

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.ioctlHelper.reset(new MockIoctlHelperDeferBackingForPreemption(*mock));

    auto preemptionAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, true, MemoryConstants::pageSize64k, AllocationType::preemption});
    ASSERT_NE(nullptr, preemptionAllocation);
    EXPECT_EQ(MemoryPool::localMemory, preemptionAllocation->getMemoryPool());
    EXPECT_TRUE(static_cast<DrmAllocation *>(preemptionAllocation)->getBO()->isDeferBackingUsed());

    auto bufferAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, true, MemoryConstants::pageSize64k, AllocationType::buffer});
    ASSERT_NE(nullptr, bufferAllocation);
    EXPECT_EQ(MemoryPool::localMemory, bufferAllocation->getMemoryPool());
    EXPECT_FALSE(static_cast<DrmAllocation *>(bufferAllocation)->getBO()->isDeferBackingUsed());

    memoryManager->freeGraphicsMemory(preemptionAllocation);
    memoryManager->freeGraphicsMemory(bufferAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmMemoryManagerAndResidentNeededbeforeLockWhenLockIsCalledForDebugAllocationsThenVerifyAllocationIsNotResident) {
    mock->ioctlExpected.total = -1;
    this->dontTestIoctlInTearDown = true;

    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    mockIoctlHelper->isDeferBackingEnabledForAllocationResult = true;

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.reset(new DrmMemoryOperationsHandlerBind(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex].get(), 0));

    auto osContext = device->getDefaultEngine().osContext;

    // Test debugContextSaveArea - should NOT be resident
    {
        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::debugContextSaveArea});
        ASSERT_NE(nullptr, allocation);

        auto ptr = memoryManager->lockResource(allocation);
        EXPECT_NE(nullptr, ptr);

        EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

        memoryManager->unlockResource(allocation);
        memoryManager->freeGraphicsMemory(allocation);
    }

    // Test debugSbaTrackingBuffer - should NOT be resident
    {
        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::debugSbaTrackingBuffer});
        ASSERT_NE(nullptr, allocation);

        auto ptr = memoryManager->lockResource(allocation);
        EXPECT_NE(nullptr, ptr);

        EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

        memoryManager->unlockResource(allocation);
        memoryManager->freeGraphicsMemory(allocation);
    }

    // Test debugModuleArea - should NOT be resident
    {
        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::debugModuleArea});
        ASSERT_NE(nullptr, allocation);

        auto ptr = memoryManager->lockResource(allocation);
        EXPECT_NE(nullptr, ptr);

        EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

        memoryManager->unlockResource(allocation);
        memoryManager->freeGraphicsMemory(allocation);
    }

    {
        MockAllocationProperties props{rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::ringBuffer};
        auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(props);
        ASSERT_NE(nullptr, allocation);

        auto ptr = memoryManager->lockResource(allocation);
        EXPECT_NE(nullptr, ptr);

        EXPECT_FALSE(allocation->isAlwaysResident(osContext->getContextId()));

        memoryManager->unlockResource(allocation);
        memoryManager->freeGraphicsMemory(allocation);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenLockUnlockIsCalledOnAllocationWithCpuPtrThenReturnCpuPtrAndSetCpuDomain) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemSetDomain = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});
    ASSERT_NE(nullptr, allocation);
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());

    auto ptr = memoryManager->lockResource(allocation);
    EXPECT_EQ(allocation->getUnderlyingBuffer(), ptr);

    // check DRM_IOCTL_I915_GEM_SET_DOMAIN input params
    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    EXPECT_EQ((uint32_t)drmAllocation->getBO()->peekHandle(), mock->setDomainHandle);
    EXPECT_EQ((uint32_t)I915_GEM_DOMAIN_CPU, mock->setDomainReadDomains);
    EXPECT_EQ(0u, mock->setDomainWriteDomain);

    memoryManager->unlockResource(allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenLockUnlockIsCalledOnAllocationWithoutCpuPtrThenReturnLockedPtrAndSetCpuDomain) {
    mock->ioctlExpected.gemCreate = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemSetDomain = 0;
    mock->ioctlExpected.gemSetTiling = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageWidth = 512;
    imgDesc.imageHeight = 512;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);
    imgInfo.size = 4096u;
    imgInfo.rowPitch = 512u;

    AllocationData allocationData;
    allocationData.imgInfo = &imgInfo;
    allocationData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryForImage(allocationData);

    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(nullptr, allocation->getUnderlyingBuffer());

    auto ptr = memoryManager->lockResource(allocation);
    EXPECT_NE(nullptr, ptr);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    EXPECT_NE(nullptr, drmAllocation->getBO()->peekLockedAddress());

    // check DRM_IOCTL_I915_GEM_MMAP_OFFSET input params
    EXPECT_EQ((uint32_t)drmAllocation->getBO()->peekHandle(), mock->mmapOffsetHandle);
    EXPECT_EQ(0u, mock->mmapOffsetPad);
    auto expectedMmapOffset = static_cast<uint32_t>(I915_MMAP_OFFSET_WC);
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    if (BufferObject::BOType::nonCoherent != drmAllocation->getBO()->peekBOType() &&
        productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
        expectedMmapOffset = static_cast<uint32_t>(I915_MMAP_OFFSET_WB);
    }
    EXPECT_EQ(expectedMmapOffset, mock->mmapOffsetFlags);

    memoryManager->unlockResource(allocation);
    EXPECT_EQ(nullptr, drmAllocation->getBO()->peekLockedAddress());

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenLockUnlockIsCalledOnNullAllocationThenReturnNullPtr) {
    GraphicsAllocation *allocation = nullptr;

    auto ptr = memoryManager->lockResource(allocation);
    EXPECT_EQ(nullptr, ptr);

    memoryManager->unlockResource(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenLockUnlockIsCalledOnAllocationWithoutBufferObjectThenReturnNullPtr) {
    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, nullptr, nullptr, 0, static_cast<osHandle>(0u), MemoryPool::memoryNull);
    EXPECT_EQ(nullptr, drmAllocation.getBO());

    auto ptr = memoryManager->lockResource(&drmAllocation);
    EXPECT_EQ(nullptr, ptr);

    memoryManager->unlockResource(&drmAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenLockUnlockIsCalledButFailsOnIoctlMmapThenReturnNullPtr) {
    mock->ioctlExpected.gemMmapOffset = 1;
    this->ioctlResExt = {mock->ioctlCnt.total, -1};
    mock->ioctlResExt = &ioctlResExt;

    BufferObject bo(rootDeviceIndex, mock, 3, 1, 0, 1);
    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, &bo, nullptr, 0u, static_cast<osHandle>(0u), MemoryPool::memoryNull);
    EXPECT_NE(nullptr, drmAllocation.getBO());

    auto ptr = memoryManager->lockResource(&drmAllocation);
    EXPECT_EQ(nullptr, ptr);

    memoryManager->unlockResource(&drmAllocation);
    mock->ioctlResExt = &mock->none;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenUnlockResourceIsCalledOnAllocationInLocalMemoryThenRedirectToUnlockResourceInLocalMemory) {
    struct DrmMemoryManagerToTestUnlockResource : public DrmMemoryManager {
        using DrmMemoryManager::unlockResourceImpl;
        DrmMemoryManagerToTestUnlockResource(ExecutionEnvironment &executionEnvironment, bool localMemoryEnabled, size_t lockableLocalMemorySize)
            : DrmMemoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment) {
        }
        void unlockBufferObject(BufferObject *bo) override {
            unlockResourceInLocalMemoryImplParam.bo = bo;
            unlockResourceInLocalMemoryImplParam.called = true;
        }
        struct UnlockResourceInLocalMemoryImplParamType {
            BufferObject *bo = nullptr;
            bool called = false;
        } unlockResourceInLocalMemoryImplParam;
    };

    DrmMemoryManagerToTestUnlockResource drmMemoryManager(*executionEnvironment, true, MemoryConstants::pageSize);

    auto drmMock = DrmMockCustom::create(*executionEnvironment->rootDeviceEnvironments[1]);
    auto bo = new BufferObject(rootDeviceIndex, drmMock.get(), 3, 1, 0, 1);
    auto drmAllocation = new DrmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, bo, nullptr, 0u, static_cast<osHandle>(0u), MemoryPool::localMemory);

    drmMemoryManager.unlockResourceImpl(*drmAllocation);
    EXPECT_TRUE(drmMemoryManager.unlockResourceInLocalMemoryImplParam.called);
    EXPECT_EQ(bo, drmMemoryManager.unlockResourceInLocalMemoryImplParam.bo);

    drmMemoryManager.freeGraphicsMemory(drmAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetDomainCpuIsCalledOnAllocationWithoutBufferObjectThenReturnFalse) {
    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, nullptr, nullptr, 0, static_cast<osHandle>(0u), MemoryPool::memoryNull);
    EXPECT_EQ(nullptr, drmAllocation.getBO());

    auto success = memoryManager->setDomainCpu(drmAllocation, false);
    EXPECT_FALSE(success);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetDomainCpuIsCalledButFailsOnIoctlSetDomainThenReturnFalse) {
    mock->ioctlExpected.gemSetDomain = 1;
    this->ioctlResExt = {mock->ioctlCnt.total, -1};
    mock->ioctlResExt = &ioctlResExt;

    auto drmMock = DrmMockCustom::create(*executionEnvironment->rootDeviceEnvironments[0]);
    BufferObject bo(0u, drmMock.get(), 3, 1, 0, 1);
    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, &bo, nullptr, 0u, static_cast<osHandle>(0u), MemoryPool::memoryNull);
    EXPECT_NE(nullptr, drmAllocation.getBO());

    auto success = memoryManager->setDomainCpu(drmAllocation, false);
    EXPECT_FALSE(success);
    mock->ioctlResExt = &mock->none;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetDomainCpuIsCalledOnAllocationThenReturnSetWriteDomain) {
    mock->ioctlExpected.gemSetDomain = 1;

    auto drmMock = DrmMockCustom::create(*executionEnvironment->rootDeviceEnvironments[0]);
    BufferObject bo(rootDeviceIndex, drmMock.get(), 3, 1, 0, 1);
    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, &bo, nullptr, 0u, static_cast<osHandle>(0u), MemoryPool::memoryNull);
    EXPECT_NE(nullptr, drmAllocation.getBO());

    auto success = memoryManager->setDomainCpu(drmAllocation, true);
    EXPECT_TRUE(success);

    // check DRM_IOCTL_I915_GEM_SET_DOMAIN input params
    EXPECT_EQ((uint32_t)drmAllocation.getBO()->peekHandle(), mock->setDomainHandle);
    EXPECT_EQ((uint32_t)I915_GEM_DOMAIN_CPU, mock->setDomainReadDomains);
    EXPECT_EQ((uint32_t)I915_GEM_DOMAIN_CPU, mock->setDomainWriteDomain);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerAndUnifiedAuxCapableAllocationWhenMappingThenReturnFalse) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment->getGmmHelper(), nullptr, 123, 0, GMM_RESOURCE_USAGE_OCL_BUFFER, StorageInfo{}, gmmRequirements);
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, MemoryConstants::pageSize});
    allocation->setDefaultGmm(std::move(gmm));

    auto mockGmmRes = static_cast<MockGmmResourceInfo *>(allocation->getDefaultGmm()->gmmResourceInfo.get());
    mockGmmRes->setUnifiedAuxTranslationCapable();

    EXPECT_FALSE(memoryManager->mapAuxGpuVA(allocation));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSharedAllocationWithSmallerThenRealSizeWhenCreateIsCalledThenRealSizeIsUsed) {
    unsigned int realSize = 64 * MemoryConstants::kiloByte;
    VariableBackup<decltype(SysCalls::lseekReturn)> lseekBackup(&SysCalls::lseekReturn, realSize);
    SysCalls::lseekCalledCount = 0;
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);

    EXPECT_NE(nullptr, graphicsAllocation->getUnderlyingBuffer());
    EXPECT_EQ(realSize, graphicsAllocation->getUnderlyingBufferSize());
    EXPECT_EQ(this->mock->inputFd, (int)osHandleData.handle);

    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    auto bo = drmAllocation->getBO();
    EXPECT_EQ(bo->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, bo->peekAddress());
    EXPECT_EQ(1u, bo->getRefCount());
    EXPECT_EQ(realSize, bo->peekSize());
    EXPECT_EQ(1, SysCalls::lseekCalledCount);
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMemoryManagerWhenAskedForInternalAllocationWithNoPointerThenAllocationFromInternalHeapIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto bufferSize = MemoryConstants::pageSize;
    void *ptr = nullptr;
    auto drmAllocation = static_cast<DrmAllocation *>(memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, bufferSize, ptr, AllocationType::internalHeap));
    ASSERT_NE(nullptr, drmAllocation);

    EXPECT_NE(nullptr, drmAllocation->getUnderlyingBuffer());
    EXPECT_EQ(bufferSize, drmAllocation->getUnderlyingBufferSize());

    EXPECT_TRUE(drmAllocation->is32BitAllocation());

    auto gpuPtr = drmAllocation->getGpuAddress();
    auto gmmHelper = device->getGmmHelper();
    auto heapBase = gmmHelper->canonize(memoryManager->getInternalHeapBaseAddress(drmAllocation->getRootDeviceIndex(), drmAllocation->isAllocatedInLocalMemoryPool()));
    auto heapSize = 4 * MemoryConstants::gigaByte;

    EXPECT_GE(gpuPtr, heapBase);
    EXPECT_LE(gpuPtr, heapBase + heapSize);

    EXPECT_EQ(drmAllocation->getGpuBaseAddress(), heapBase);

    memoryManager->freeGraphicsMemory(drmAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenLimitedRangeAllocatorWhenAskedForInternalAllocationWithNoPointerThenAllocationFromInternalHeapIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    auto bufferSize = MemoryConstants::pageSize;
    void *ptr = nullptr;
    auto drmAllocation = static_cast<DrmAllocation *>(memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, bufferSize, ptr, AllocationType::internalHeap));
    ASSERT_NE(nullptr, drmAllocation);

    EXPECT_NE(nullptr, drmAllocation->getUnderlyingBuffer());
    EXPECT_EQ(bufferSize, drmAllocation->getUnderlyingBufferSize());

    ASSERT_NE(nullptr, drmAllocation->getDriverAllocatedCpuPtr());
    EXPECT_EQ(drmAllocation->getDriverAllocatedCpuPtr(), drmAllocation->getUnderlyingBuffer());

    EXPECT_TRUE(drmAllocation->is32BitAllocation());

    auto gpuPtr = drmAllocation->getGpuAddress();
    auto gmmHelper = device->getGmmHelper();
    auto heapBase = gmmHelper->canonize(memoryManager->getInternalHeapBaseAddress(drmAllocation->getRootDeviceIndex(), drmAllocation->isAllocatedInLocalMemoryPool()));
    auto heapSize = 4 * MemoryConstants::gigaByte;

    EXPECT_GE(gpuPtr, heapBase);
    EXPECT_LE(gpuPtr, heapBase + heapSize);

    EXPECT_EQ(drmAllocation->getGpuBaseAddress(), heapBase);

    memoryManager->freeGraphicsMemory(drmAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenLimitedRangeAllocatorWhenAskedForInternalAllocationWithNoPointerAndHugeBufferSizeThenAllocationFromInternalHeapFailed) {
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    auto bufferSize = 128 * MemoryConstants::megaByte + 4 * MemoryConstants::pageSize;
    void *ptr = nullptr;
    auto drmAllocation = static_cast<DrmAllocation *>(memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, bufferSize, ptr, AllocationType::internalHeap));
    ASSERT_EQ(nullptr, drmAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMemoryManagerWhenAskedForInternalAllocationWithPointerThenAllocationFromInternalHeapIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto bufferSize = MemoryConstants::pageSize;
    void *ptr = reinterpret_cast<void *>(0x100000);
    auto drmAllocation = static_cast<DrmAllocation *>(memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, bufferSize, ptr, AllocationType::internalHeap));
    ASSERT_NE(nullptr, drmAllocation);

    EXPECT_NE(nullptr, drmAllocation->getUnderlyingBuffer());
    EXPECT_EQ(ptr, drmAllocation->getUnderlyingBuffer());
    EXPECT_EQ(bufferSize, drmAllocation->getUnderlyingBufferSize());

    EXPECT_TRUE(drmAllocation->is32BitAllocation());

    auto gpuPtr = drmAllocation->getGpuAddress();
    auto gmmHelper = device->getGmmHelper();
    auto heapBase = gmmHelper->canonize(memoryManager->getInternalHeapBaseAddress(drmAllocation->getRootDeviceIndex(), drmAllocation->isAllocatedInLocalMemoryPool()));
    auto heapSize = 4 * MemoryConstants::gigaByte;

    EXPECT_GE(gpuPtr, heapBase);
    EXPECT_LE(gpuPtr, heapBase + heapSize);

    EXPECT_EQ(drmAllocation->getGpuBaseAddress(), heapBase);

    memoryManager->freeGraphicsMemory(drmAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDebugSbaTrackingBufferTypeWhenAllocateGraphicsMemoryWithPropertiesThenAllocationHasCorrectOsContext) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    MockOsContextLinux osContext(*mock, rootDeviceIndex, 0u, EngineDescriptorHelper::getDefaultDescriptor());

    AllocationProperties properties{rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::debugSbaTrackingBuffer, false, mockDeviceBitfield};
    properties.osContext = &osContext;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));
    ASSERT_NE(nullptr, alloc);
    EXPECT_EQ(&osContext, alloc->getOsContext());
    memoryManager->freeGraphicsMemory(alloc);
}

using DrmMemoryManagerUSMHostAllocationTests = Test<DrmMemoryManagerFixture>;

HWTEST_TEMPLATED_F(DrmMemoryManagerUSMHostAllocationTests, givenCallToAllocateGraphicsMemoryWithAlignmentWithIsHostUsmAllocationSetToFalseThenNewHostPointerIsUsedAndAllocationIsCreatedSuccessfully) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 16 * MemoryConstants::kiloByte;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    auto alloc = memoryManager->allocateGraphicsMemoryWithAlignment(allocationData);
    EXPECT_NE(nullptr, alloc);
    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUSMHostAllocationTests, givenCallToAllocateGraphicsMemoryWithAlignmentWithIsHostUsmAllocationSetToTrueThenGpuAddressIsNotFromGfxPartition) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 16 * MemoryConstants::kiloByte;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.type = AllocationType::svmCpu;
    auto alloc = memoryManager->allocateGraphicsMemoryWithAlignment(allocationData);

    EXPECT_NE(nullptr, alloc);
    EXPECT_EQ(reinterpret_cast<uint64_t>(alloc->getUnderlyingBuffer()), alloc->getGpuAddress());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUSMHostAllocationTests, givenAllocationBackedBySingleBufferObjectThenNumHandlesIsOne) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 16 * MemoryConstants::kiloByte;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    auto alloc = memoryManager->allocateGraphicsMemoryWithAlignment(allocationData);

    ASSERT_NE(nullptr, alloc);
    EXPECT_EQ(1u, alloc->getNumHandles());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUSMHostAllocationTests, givenMmapPtrWhenFreeGraphicsMemoryImplThenPtrIsDeallocated) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    const size_t size = 16 * MemoryConstants::kiloByte;
    AllocationData allocationData;
    allocationData.size = size;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    auto alloc = memoryManager->allocateGraphicsMemoryWithAlignment(allocationData);
    EXPECT_NE(nullptr, alloc);

    auto ptr = memoryManager->mmapFunction(0, size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS, -1, 0);
    static_cast<DrmAllocation *>(alloc)->setMmapPtr(ptr);
    static_cast<DrmAllocation *>(alloc)->setMmapSize(size);

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUSMHostAllocationTests,
                   givenCallToallocateGraphicsMemoryWithAlignmentWithisHostUSMAllocationSetToTrueThenTheExistingHostPointerIsUsedAndAllocationIsCreatedSuccessfully) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;

    size_t allocSize = 16 * MemoryConstants::kiloByte;
    void *hostPtr = alignedMalloc(allocSize, 0);

    allocationData.size = allocSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = hostPtr;
    NEO::GraphicsAllocation *alloc = memoryManager->allocateGraphicsMemory(allocationData);
    EXPECT_NE(nullptr, alloc);
    EXPECT_EQ(hostPtr, alloc->getUnderlyingBuffer());

    memoryManager->freeGraphicsMemoryImpl(alloc);
    alignedFree(hostPtr);
}

namespace {
uint64_t getDefaultUserPtrPatIndex(const Drm &drm, AllocationType allocationType) {
    return drm.getPatIndex(nullptr, allocationType, CacheRegion::defaultRegion, CachePolicy::writeBack, false, true, drm.getIoctlHelper()->isUserptrCoherencyRequired());
}

uint64_t getCachelineMisalignedUserPtrPatIndex(const Drm &drm, AllocationType allocationType) {
    const auto &rootDeviceEnvironment = drm.getRootDeviceEnvironment();
    const auto &releaseHelper = rootDeviceEnvironment.getReleaseHelper();
    const auto usageType = CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(*rootDeviceEnvironment.getHardwareInfo(), releaseHelper);
    if (usageType == GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER) {
        return getDefaultUserPtrPatIndex(drm, allocationType);
    }
    return releaseHelper.overrideSystemMemoryPatIndex(rootDeviceEnvironment.getGmmClientContext()->cachePolicyGetPATIndex(nullptr, usageType, false, true));
}
} // namespace

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDefaultSettingsAndPartiallyCoveredFragmentWhenPopulatingOsHandlesThenDefaultUserPtrPatIndexIsUsed) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    OsHandleStorage storage;
    storage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    storage.fragmentStorageData[0].fragmentSize = MemoryConstants::pageSize;
    storage.fragmentStorageData[0].partiallyCoveredByAllocation = true;
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager->populateOsHandles(storage, rootDeviceIndex));

    auto bo = static_cast<OsHandleLinux *>(storage.fragmentStorageData[0].osHandleStorage)->bo;
    EXPECT_EQ(getDefaultUserPtrPatIndex(memoryManager->getDrm(rootDeviceIndex), AllocationType::externalHostPtr), bo->peekPatIndex());

    memoryManager->getHostPtrManager()->releaseHandleStorage(rootDeviceIndex, storage);
    memoryManager->cleanOsHandles(storage, rootDeviceIndex);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenPatIndexProgrammingSupportedWhenAllocatingUserptrThenPatIndexIsQueriedWithResourceInfoOfCacheableBufferGmm) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->vmBindPatIndexProgrammingSupported = true;

    auto &drm = memoryManager->getDrm(rootDeviceIndex);
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(drm.getRootDeviceEnvironment().getGmmClientContext());
    mockClientContext->passedResourceInfoForGetPatIndexQuery = nullptr;

    BufferObject *bo = memoryManager->allocUserptr(0x1000, MemoryConstants::pageSize, AllocationType::externalHostPtr, rootDeviceIndex);
    ASSERT_NE(nullptr, bo);

    EXPECT_NE(nullptr, mockClientContext->passedResourceInfoForGetPatIndexQuery);
    EXPECT_FALSE(mockClientContext->passedCompressedSettingForGetPatIndexQuery);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
    const auto patIndex = bo->peekPatIndex();
    EXPECT_EQ(getDefaultUserPtrPatIndex(drm, AllocationType::externalHostPtr), patIndex);

    memoryManager->unreference(bo, false);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenUserptrCoherencyRequiredAndUncachedUsageWhenAllocatingUserptrThenPatIndexIsQueriedWithCpuCacheableBufferGmm) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceUncachedGmmUsageType.set(1llu << (static_cast<int64_t>(AllocationType::externalHostPtr) - 1));

    auto ioctlHelper = new MockIoctlHelper(*mock);
    ioctlHelper->isUserptrCoherencyRequiredResult = true;
    mock->ioctlHelper.reset(ioctlHelper);
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->vmBindPatIndexProgrammingSupported = true;

    auto &drm = memoryManager->getDrm(rootDeviceIndex);
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(drm.getRootDeviceEnvironment().getGmmClientContext());
    mockClientContext->passedResourceInfoForGetPatIndexQuery = nullptr;

    BufferObject *bo = memoryManager->allocUserptr(0x1000, MemoryConstants::pageSize, AllocationType::externalHostPtr, rootDeviceIndex);
    ASSERT_NE(nullptr, bo);

    EXPECT_NE(nullptr, mockClientContext->passedResourceInfoForGetPatIndexQuery);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
    const auto patIndex = bo->peekPatIndex();
    EXPECT_EQ(getDefaultUserPtrPatIndex(drm, AllocationType::externalHostPtr), patIndex);

    memoryManager->unreference(bo, false);
}

struct DrmMemoryManagerUsmHostPtrFragmentsFixture : public DrmMemoryManagerFixture {
    template <typename GfxFamily>
    void setUpT() {
        debugManager.flags.EnableUsmHostPtrFragments.set(1);
        DrmMemoryManagerFixture::setUpT<GfxFamily>();
    }

    template <typename GfxFamily>
    void tearDownT() {
        DrmMemoryManagerFixture::tearDownT<GfxFamily>();
    }

    DebugManagerStateRestore restorer;
    void *const hostPtrBase = reinterpret_cast<void *>(0x100000);
};

using DrmMemoryManagerUsmHostPtrFragmentsTests = Test<DrmMemoryManagerUsmHostPtrFragmentsFixture>;

HWTEST_TEMPLATED_F(DrmMemoryManagerUSMHostAllocationTests, givenDefaultSettingsWhenAllocatingUnalignedExternalHostPtrThenSingleBufferObjectStartsAtHostPtrWithoutOffset) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    auto hostPtrBase = reinterpret_cast<void *>(0x100000);
    void *hostPtr = ptrOffset(hostPtrBase, 0x40);

    AllocationData allocationData;
    allocationData.size = 0x100;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = hostPtr;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(0u, alloc->getFragmentCount());
    EXPECT_EQ(castToUint64(hostPtr), bo->peekAddress());
    EXPECT_EQ(MemoryConstants::pageSize, bo->peekSize());
    EXPECT_EQ(0u, alloc->getAllocationOffset());
    EXPECT_EQ(castToUint64(hostPtr), alloc->getGpuAddress());
    EXPECT_EQ(MemoryConstants::pageSize, alloc->getUnderlyingBufferSize());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUnalignedExternalHostPtrWhenAllocatingUsmHostAllocationThenPageAlignedFragmentsBackItAndGpuAddressEqualsHostPtr) {
    mock->ioctlExpected.gemUserptr = 3;
    mock->ioctlExpected.gemWait = 3;
    mock->ioctlExpected.gemClose = 3;

    void *hostPtr = ptrOffset(hostPtrBase, 0x40);

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = hostPtr;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);

    EXPECT_EQ(castToUint64(hostPtr), alloc->getGpuAddress());
    EXPECT_EQ(hostPtr, alloc->getUnderlyingBuffer());
    ASSERT_EQ(3u, alloc->getFragmentCount());
    for (auto fragmentId = 0u; fragmentId < 3u; fragmentId++) {
        const auto &fragment = alloc->fragmentsStorage->fragmentStorageData[fragmentId];
        auto bo = static_cast<OsHandleLinux *>(fragment.osHandleStorage)->bo;
        EXPECT_EQ(ptrOffset(hostPtrBase, fragmentId * MemoryConstants::pageSize), fragment.cpuPtr);
        EXPECT_EQ(MemoryConstants::pageSize, fragment.fragmentSize);
        EXPECT_EQ(castToUint64(fragment.cpuPtr), bo->peekAddress());
    }

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenTwoUsmHostAllocationsInOnePageWhenFirstIsFreedThenSharedFragmentIsReleasedOnlyWithSecond) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 0x100;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto firstAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x800);
    auto secondAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, firstAlloc);
    ASSERT_NE(nullptr, secondAlloc);

    ASSERT_EQ(1u, firstAlloc->getFragmentCount());
    ASSERT_EQ(1u, secondAlloc->getFragmentCount());
    EXPECT_EQ(firstAlloc->fragmentsStorage->fragmentStorageData[0].osHandleStorage, secondAlloc->fragmentsStorage->fragmentStorageData[0].osHandleStorage);

    memoryManager->freeGraphicsMemoryImpl(firstAlloc);
    EXPECT_EQ(0, mock->ioctlCnt.gemClose.load());

    memoryManager->freeGraphicsMemoryImpl(secondAlloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUsmHostAllocationsSharingFragmentWhenCollectingBufferObjectsForTwoSubmissionsThenEachSubmissionGetsEveryFragmentOnce) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    AllocationData allocationData;
    allocationData.size = 0x100;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto firstAlloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    allocationData.size = MemoryConstants::pageSize;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x800);
    auto secondAlloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, firstAlloc);
    ASSERT_NE(nullptr, secondAlloc);
    ASSERT_EQ(1u, firstAlloc->getFragmentCount());
    ASSERT_EQ(2u, secondAlloc->getFragmentCount());
    auto sharedBo = static_cast<OsHandleLinux *>(firstAlloc->fragmentsStorage->fragmentStorageData[0].osHandleStorage)->bo;
    auto secondPageBo = static_cast<OsHandleLinux *>(secondAlloc->fragmentsStorage->fragmentStorageData[1].osHandleStorage)->bo;
    ASSERT_EQ(sharedBo, static_cast<OsHandleLinux *>(secondAlloc->fragmentsStorage->fragmentStorageData[0].osHandleStorage)->bo);

    auto osContext = device->getDefaultEngine().osContext;
    for (auto vmHandleId = 0u; vmHandleId < 2u; vmHandleId++) {
        std::vector<BufferObject *> submissionBos;
        EXPECT_EQ(0, firstAlloc->makeBOsResident(osContext, vmHandleId, &submissionBos, false, false));
        EXPECT_EQ(0, secondAlloc->makeBOsResident(osContext, vmHandleId, &submissionBos, false, false));
        EXPECT_EQ(2u, submissionBos.size());
        EXPECT_EQ(1, std::count(submissionBos.begin(), submissionBos.end(), sharedBo));
        EXPECT_EQ(1, std::count(submissionBos.begin(), submissionBos.end(), secondPageBo));
    }

    memoryManager->freeGraphicsMemoryImpl(firstAlloc);
    memoryManager->freeGraphicsMemoryImpl(secondAlloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUsmHostAllocationWhoseFragmentIsBiggerThanStoredFragmentWhenAllocatingThenAllocationFails) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.hostPtr = ptrOffset(hostPtrBase, MemoryConstants::pageSize);
    auto storedAlloc = memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData);
    ASSERT_NE(nullptr, storedAlloc);
    ASSERT_EQ(1u, storedAlloc->getFragmentCount());

    allocationData.size = 4 * MemoryConstants::pageSize - 0x80;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory(allocationData));
    EXPECT_EQ(1u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());

    memoryManager->freeGraphicsMemoryImpl(storedAlloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenSvmCpuUsmHostAllocationWithUnalignedExternalHostPtrWhenAllocatingThenSingleBufferObjectCoversWholePagesAndAllocationOffsetPointsToHostPtr) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    void *hostPtr = ptrOffset(hostPtrBase, 0x40);

    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.type = AllocationType::svmCpu;
    allocationData.hostPtr = hostPtr;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(0u, alloc->getFragmentCount());
    EXPECT_EQ(2 * MemoryConstants::pageSize, bo->peekSize());
    EXPECT_EQ(0x40u, alloc->getAllocationOffset());
    EXPECT_EQ(bo->peekAddress() + 0x40, alloc->getGpuAddress());
    EXPECT_EQ(hostPtr, alloc->getUnderlyingBuffer());
    EXPECT_EQ(getDefaultUserPtrPatIndex(memoryManager->getDrm(rootDeviceIndex), AllocationType::svmCpu), bo->peekPatIndex());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenSvmCpuUsmHostAllocationWithCachelineMisalignedExternalHostPtrWhenAllocatingThenItsBufferObjectUsesCachelineMisalignedUserPtrPatIndex) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.type = AllocationType::svmCpu;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x41);
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(0x41u, alloc->getAllocationOffset());
    EXPECT_EQ(getCachelineMisalignedUserPtrPatIndex(memoryManager->getDrm(rootDeviceIndex), AllocationType::svmCpu), bo->peekPatIndex());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenPartiallyCoveredFragmentWhenPopulatingOsHandlesThenPatIndexIsQueriedWithResourceInfoOfBufferGmm) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->vmBindPatIndexProgrammingSupported = true;

    for (auto &rootDeviceEnvironment : executionEnvironment->rootDeviceEnvironments) {
        rootDeviceEnvironment->getMutableHardwareInfo()->caps.misalignedUserPtr2WayCoherent = true;
    }
    const auto &rootDeviceEnvironment = memoryManager->getDrm(rootDeviceIndex).getRootDeviceEnvironment();
    const auto usageType = CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(*rootDeviceEnvironment.getHardwareInfo(), rootDeviceEnvironment.getReleaseHelper());
    ASSERT_NE(GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER, usageType);
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment.getGmmClientContext());

    OsHandleStorage storage;
    storage.fragmentStorageData[0].cpuPtr = hostPtrBase;
    storage.fragmentStorageData[0].fragmentSize = MemoryConstants::pageSize;
    storage.fragmentStorageData[0].partiallyCoveredByAllocation = true;
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager->populateOsHandles(storage, rootDeviceIndex));

    EXPECT_NE(nullptr, mockClientContext->passedResourceInfoForGetPatIndexQuery);
    ASSERT_TRUE(mockClientContext->passedUsageTypeForGetPatIndexQuery.has_value());
    EXPECT_EQ(usageType, mockClientContext->passedUsageTypeForGetPatIndexQuery.value());
    EXPECT_FALSE(mockClientContext->passedCompressedSettingForGetPatIndexQuery);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
    auto bo = static_cast<OsHandleLinux *>(storage.fragmentStorageData[0].osHandleStorage)->bo;
    EXPECT_EQ(getCachelineMisalignedUserPtrPatIndex(memoryManager->getDrm(rootDeviceIndex), AllocationType::externalHostPtr), bo->peekPatIndex());

    memoryManager->getHostPtrManager()->releaseHandleStorage(rootDeviceIndex, storage);
    memoryManager->cleanOsHandles(storage, rootDeviceIndex);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUnalignedUsmHostAllocationBackedByFragmentsWhenAllocatingThenOnlyPartiallyCoveredPagesUseCachelineMisalignedUserPtrPatIndex) {
    mock->ioctlExpected.gemUserptr = 3;
    mock->ioctlExpected.gemWait = 3;
    mock->ioctlExpected.gemClose = 3;

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);
    ASSERT_EQ(3u, alloc->getFragmentCount());

    const auto &drm = memoryManager->getDrm(rootDeviceIndex);
    const uint64_t expectedPatIndices[] = {getCachelineMisalignedUserPtrPatIndex(drm, AllocationType::externalHostPtr),
                                           getDefaultUserPtrPatIndex(drm, AllocationType::externalHostPtr),
                                           getCachelineMisalignedUserPtrPatIndex(drm, AllocationType::externalHostPtr)};
    for (auto fragmentId = 0u; fragmentId < 3u; fragmentId++) {
        auto bo = static_cast<OsHandleLinux *>(alloc->fragmentsStorage->fragmentStorageData[fragmentId].osHandleStorage)->bo;
        EXPECT_EQ(expectedPatIndices[fragmentId], bo->peekPatIndex());
    }

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenCachelineAlignedUsmHostAllocationCoveringPartOfPageWhenAllocatingThenItsFragmentUsesCachelineMisalignedUserPtrPatIndex) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::cacheLineSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = hostPtrBase;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);
    ASSERT_EQ(1u, alloc->getFragmentCount());

    auto bo = static_cast<OsHandleLinux *>(alloc->fragmentsStorage->fragmentStorageData[0].osHandleStorage)->bo;
    EXPECT_EQ(getCachelineMisalignedUserPtrPatIndex(memoryManager->getDrm(rootDeviceIndex), AllocationType::externalHostPtr), bo->peekPatIndex());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUsmHostAllocationBackedByFragmentsWhenQueryingInternalHandleThenErrorIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 0x100;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = hostPtrBase;
    auto alloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, alloc);
    ASSERT_EQ(1u, alloc->getFragmentCount());

    uint64_t handle = 0;
    EXPECT_EQ(-1, alloc->peekInternalHandle(memoryManager, handle, nullptr));

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenFourUsmHostAllocationsInOnePageWhenFreedInAnyOrderThenSharedFragmentIsReleasedOnlyWithTheLastOne) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    constexpr size_t offsets[] = {0x40, 0x400, 0x800, 0xc00};

    AllocationData allocationData;
    allocationData.size = 0x100;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    GraphicsAllocation *allocations[4] = {};
    for (auto i = 0u; i < 4u; i++) {
        allocationData.hostPtr = ptrOffset(hostPtrBase, offsets[i]);
        allocations[i] = memoryManager->allocateGraphicsMemory(allocationData);
        ASSERT_NE(nullptr, allocations[i]);
        ASSERT_EQ(1u, allocations[i]->getFragmentCount());
        EXPECT_EQ(allocations[0]->fragmentsStorage->fragmentStorageData[0].osHandleStorage, allocations[i]->fragmentsStorage->fragmentStorageData[0].osHandleStorage);
        EXPECT_EQ(castToUint64(allocationData.hostPtr), allocations[i]->getGpuAddress());
    }

    for (auto i : {1u, 3u, 0u}) {
        memoryManager->freeGraphicsMemoryImpl(allocations[i]);
        EXPECT_EQ(0, mock->ioctlCnt.gemClose.load());
    }
    memoryManager->freeGraphicsMemoryImpl(allocations[2]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUsmHostAllocationBackedByFragmentWhenAllocatingOverlappingRangeInSamePageThenAllocationFailsUntilOverlappedAllocationIsFreed) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 0x100;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto firstAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, firstAlloc);

    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x100);
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory(allocationData));
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x20);
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory(allocationData));

    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x140);
    auto adjacentAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, adjacentAlloc);
    EXPECT_EQ(1u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());

    memoryManager->freeGraphicsMemoryImpl(firstAlloc);
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto reusedRangeAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, reusedRangeAlloc);

    memoryManager->freeGraphicsMemoryImpl(reusedRangeAlloc);
    memoryManager->freeGraphicsMemoryImpl(adjacentAlloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUsmHostAllocationBackedByFragmentsWhenAllocatingOverlappingRangeWithSameFragmentsThenAllocationFails) {
    mock->ioctlExpected.gemUserptr = 3;
    mock->ioctlExpected.gemWait = 3;
    mock->ioctlExpected.gemClose = 3;

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto alloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, alloc);
    ASSERT_EQ(3u, alloc->getFragmentCount());

    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x80);
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory(allocationData));
    EXPECT_EQ(3u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenUsmHostAllocationBackedByFragmentsWhenHandlingFenceCompletionWithoutVmBindThenEveryFragmentIsWaited) {
    mock->ioctlExpected.gemUserptr = 3;
    mock->ioctlExpected.gemWait = 6;
    mock->ioctlExpected.gemClose = 3;
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto alloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, alloc);
    ASSERT_EQ(3u, alloc->getFragmentCount());

    memoryManager->handleFenceCompletion(alloc);
    EXPECT_EQ(3, mock->ioctlCnt.gemWait.load());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenLiveAllocationWhenAllocationReusingItsPageFailsOnAnotherFragmentThenReusedPageIsReleasedTogetherWithLiveAllocation) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 0x40;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = hostPtrBase;
    auto liveAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, liveAlloc);
    ASSERT_EQ(1u, liveAlloc->getFragmentCount());

    DrmMockCustom::IoctlResExt ioctlResExt = {static_cast<int32_t>(mock->ioctlCnt.total.load()), -1};
    mock->ioctlResExt = &ioctlResExt;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    EXPECT_EQ(nullptr, memoryManager->allocateGraphicsMemory(allocationData));
    mock->ioctlResExt = &mock->none;
    EXPECT_EQ(1u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());

    memoryManager->freeGraphicsMemoryImpl(liveAlloc);
    EXPECT_EQ(1, mock->ioctlCnt.gemClose.load());
    EXPECT_EQ(0u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenCacheRegionRequestedForUsmHostAllocationSharingLiveFragmentWhenAllocatingThenFragmentBuffersKeepDefaultCacheRegionAndPatIndex) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    AllocationData allocationData;
    allocationData.size = 0x100;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    auto liveAlloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, liveAlloc);
    auto sharedBo = static_cast<OsHandleLinux *>(liveAlloc->fragmentsStorage->fragmentStorageData[0].osHandleStorage)->bo;
    const auto sharedBoPatIndex = sharedBo->peekPatIndex();

    allocationData.size = MemoryConstants::pageSize;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x800);
    allocationData.cacheRegion = static_cast<uint32_t>(CacheRegion::region1);
    auto alloc = memoryManager->allocateGraphicsMemory(allocationData);
    ASSERT_NE(nullptr, alloc);
    ASSERT_EQ(2u, alloc->getFragmentCount());
    EXPECT_EQ(sharedBo, static_cast<OsHandleLinux *>(alloc->fragmentsStorage->fragmentStorageData[0].osHandleStorage)->bo);
    EXPECT_EQ(sharedBoPatIndex, sharedBo->peekPatIndex());
    for (auto fragmentId = 0u; fragmentId < alloc->getFragmentCount(); fragmentId++) {
        EXPECT_EQ(CacheRegion::defaultRegion, static_cast<OsHandleLinux *>(alloc->fragmentsStorage->fragmentStorageData[fragmentId].osHandleStorage)->bo->peekCacheRegion());
    }

    memoryManager->freeGraphicsMemoryImpl(alloc);
    memoryManager->freeGraphicsMemoryImpl(liveAlloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenPageAlignedExternalHostPtrAndSizeWhenAllocatingUsmHostAllocationThenSingleBufferObjectStartsAtHostPtr) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::pageSize;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.hostPtr = hostPtrBase;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(0u, alloc->getFragmentCount());
    EXPECT_EQ(0u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());
    EXPECT_EQ(castToUint64(hostPtrBase), bo->peekAddress());
    EXPECT_EQ(2 * MemoryConstants::pageSize, bo->peekSize());
    EXPECT_EQ(castToUint64(hostPtrBase), alloc->getGpuAddress());
    EXPECT_EQ(getDefaultUserPtrPatIndex(memoryManager->getDrm(rootDeviceIndex), allocationData.type), bo->peekPatIndex());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerUsmHostPtrFragmentsTests, givenReadOnlyUsmHostAllocationWithPageAlignedExternalHostPtrAndSizeWhenAllocatingThenReadOnlyBufferObjectStartsAtHostPtr) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::bufferHostMemory, false, mockDeviceBitfield);
    properties.flags.isUSMHostAllocation = true;
    properties.flags.readOnly = true;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties, hostPtrBase));
    ASSERT_NE(nullptr, alloc);

    auto bo = alloc->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(0u, alloc->getFragmentCount());
    EXPECT_EQ(castToUint64(hostPtrBase), bo->peekAddress());
    EXPECT_EQ(0u, alloc->getAllocationOffset());
    EXPECT_TRUE(bo->isReadOnlyGpuResource());
    EXPECT_EQ(0u, static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager())->getFragmentCount());

    memoryManager->freeGraphicsMemory(alloc);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenUsmHostPtrFragmentsEnabledAndForcePinWhenAllocatingUnalignedUsmHostAllocationAboveThresholdThenEveryFragmentIsPinned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableUsmHostPtrFragments.set(1);
    mock->ioctlExpected.gemUserptr = 4;
    mock->ioctlExpected.gemClose = 4;
    mock->ioctlExpected.execbuffer2 = 3;
    mock->ioctlExpected.gemWait = 3;

    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    auto hostPtrBase = reinterpret_cast<void *>(0x100000);
    allocationData.size = memoryManager->pinThreshold;
    allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
    allocationData.flags.isUSMHostAllocation = true;
    allocationData.flags.forcePin = true;
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemory(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_EQ(3u, alloc->getFragmentCount());

    memoryManager->freeGraphicsMemoryImpl(alloc);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenUsmHostPtrFragmentsAndHostMemoryValidationEnabledWhenAllocatingUnalignedUsmHostAllocationAboveForcePinThresholdThenFragmentsArePinnedAfterValidationOnlyWithVmBind) {
    class ValidatingPinBufferObject : public BufferObject {
      public:
        ValidatingPinBufferObject(uint32_t rootDeviceIndex, Drm *drm) : BufferObject(rootDeviceIndex, drm, 3, 1, 0, 1) {}

        int validateHostPtr(BufferObject *const boToPin[], size_t numberOfBos, OsContext *osContext, uint32_t vmHandleId, uint32_t drmContextId) override {
            numberOfBosValidated += numberOfBos;
            return 0;
        }
        size_t numberOfBosValidated = 0u;
    };

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableUsmHostPtrFragments.set(1);
    mock->isVmBindAvailableCall.callParent = false;

    for (const bool vmBindAvailable : {false, true}) {
        mock->isVmBindAvailableCall.returnValue = vmBindAvailable;
        auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, true, *executionEnvironment);
        memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
        for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
            engine.osContext->incRefInternal();
        }
        auto pinBB = new ValidatingPinBufferObject(rootDeviceIndex, this->mock);
        memoryManager->injectPinBB(pinBB, rootDeviceIndex);
        memoryManager->emitPinningRequestForBoContainerCallBase = false;

        auto hostPtrBase = reinterpret_cast<void *>(0x100000);
        AllocationData allocationData;
        allocationData.size = memoryManager->pinThreshold;
        allocationData.rootDeviceIndex = rootDeviceIndex;
        allocationData.hostPtr = ptrOffset(hostPtrBase, 0x40);
        allocationData.flags.isUSMHostAllocation = true;
        allocationData.flags.forcePin = true;
        auto alloc = memoryManager->allocateGraphicsMemory(allocationData);
        ASSERT_NE(nullptr, alloc);
        EXPECT_EQ(3u, alloc->getFragmentCount());

        EXPECT_EQ(3u, pinBB->numberOfBosValidated);
        EXPECT_EQ(vmBindAvailable ? 3u : 0u, memoryManager->emitPinningRequestForBoContainerCalled);

        memoryManager->freeGraphicsMemoryImpl(alloc);
    }
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDefaultDrmMemoryManagerWhenAskedForAlignedMallocRestrictionsThenNullPtrIsReturned) {
    EXPECT_EQ(nullptr, memoryManager->getAlignedMallocRestrictions());
}

struct DeferBackingPressureDrmMemoryManager : public DrmMemoryManager {
    using DrmMemoryManager::DrmMemoryManager;
    uint64_t maxLocalMemory = 0u;
    uint32_t getLocalMemorySizeCallCount = 0u;
    uint64_t getLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) override {
        getLocalMemorySizeCallCount++;
        return maxLocalMemory;
    }
    void cacheMaxLocalMemorySize(uint32_t rootDeviceIndex) override {
        this->localMemorySupported[rootDeviceIndex] = true;
        this->cachedMaxLocalMemory[rootDeviceIndex] = this->getLocalMemorySize(rootDeviceIndex, 0u);
    }
    void setUsedLocalMemory(uint32_t rootDeviceIndex, size_t value) {
        this->localMemAllocsSize[rootDeviceIndex] = value;
    }
    bool getSystemMemoryUsageFromProcMeminfo(uint64_t &totalBytes, uint64_t &freeBytes) override {
        totalBytes = totalHostMemory;
        freeBytes = availableHostMemory;
        return meminfoAvailable;
    }
    using DrmMemoryManager::deferBackedLocalMemAllocsSize;
    bool meminfoAvailable = true;
    uint64_t totalHostMemory = 0u;
    uint64_t availableHostMemory = 0u;
};

TEST_F(DrmMemoryManagerBasic, givenThresholdWhenProjectedUsageCrossesThresholdThenDeferBackingDecisionFlips) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.maxLocalMemory = 1000u;
    memoryManager.cacheMaxLocalMemorySize(rootDeviceIndex);

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 700u);
    EXPECT_FALSE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 80));

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 799u);
    EXPECT_FALSE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 80));

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 800u);
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 80));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenAllocationSizeWhenProjectedUsageCrossesThresholdThenDeferBackingIsEnabled) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.maxLocalMemory = 1000u;
    memoryManager.cacheMaxLocalMemorySize(rootDeviceIndex);

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 700u);
    EXPECT_FALSE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 99u, 80));
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 100u, 80));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenThresholdZeroThenDeferBackingAlwaysTriggeredAndAtHundredOnlyAtFull) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.maxLocalMemory = 1000u;
    memoryManager.cacheMaxLocalMemorySize(rootDeviceIndex);

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 0u);
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 0));

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 999u);
    EXPECT_FALSE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 100));
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 1u, 100));

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 1000u);
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 100));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenZeroMaxLocalMemoryWhenCheckingDeferBackingPressureThenReturnsFalse) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.maxLocalMemory = 0u;
    memoryManager.cacheMaxLocalMemorySize(rootDeviceIndex);

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 0u);
    EXPECT_FALSE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 4096u, 50));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenUnspecifiedRootDeviceIndexWhenCheckingDeferBackingPressureThenReturnsFalse) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.maxLocalMemory = 1000u;

    EXPECT_FALSE(memoryManager.isDeferBackingMemoryPressureReached(CommonConstants::unspecifiedDeviceIndex, 0u, 80));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenMaxLocalMemoryCachedAtInitWhenCheckedMultipleTimesThenItIsNotQueriedAgain) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.maxLocalMemory = 1000u;
    memoryManager.cacheMaxLocalMemorySize(rootDeviceIndex);
    EXPECT_EQ(1u, memoryManager.getLocalMemorySizeCallCount);

    memoryManager.setUsedLocalMemory(rootDeviceIndex, 900u);
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 80));
    EXPECT_EQ(1u, memoryManager.getLocalMemorySizeCallCount);

    memoryManager.maxLocalMemory = 5000u;
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 80));
    EXPECT_EQ(1u, memoryManager.getLocalMemorySizeCallCount);

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenPrintDeferBackingLogsEnabledWhenCheckingDeferBackingPressureThenDecisionIsPrinted) {
    DebugManagerStateRestore restorer;
    debugManager.flags.PrintDeferBackingLogs.set(true);

    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.maxLocalMemory = 1000u;
    memoryManager.cacheMaxLocalMemorySize(rootDeviceIndex);
    memoryManager.setUsedLocalMemory(rootDeviceIndex, 900u);

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_TRUE(memoryManager.isDeferBackingMemoryPressureReached(rootDeviceIndex, 0u, 80));
    const std::string output = capture.getCapturedStderr();

    EXPECT_NE(std::string::npos, output.find("[DeferBackingPressure]"));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenHostThresholdWhenProjectedHostUsageCrossesThresholdThenHostPressureIsReached) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.totalHostMemory = 1000u;
    memoryManager.availableHostMemory = 500u;

    EXPECT_FALSE(memoryManager.isDeferBackingHostMemoryPressureReached(99u, 60));
    EXPECT_TRUE(memoryManager.isDeferBackingHostMemoryPressureReached(100u, 60));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenOutstandingDeferBackedLocalMemoryWhenCheckingHostPressureThenItCountsTowardProjectedUsage) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.totalHostMemory = 1000u;
    memoryManager.availableHostMemory = 1000u;

    memoryManager.deferBackedLocalMemAllocsSize = 599u;
    EXPECT_FALSE(memoryManager.isDeferBackingHostMemoryPressureReached(0u, 60));

    memoryManager.deferBackedLocalMemAllocsSize = 600u;
    EXPECT_TRUE(memoryManager.isDeferBackingHostMemoryPressureReached(0u, 60));

    memoryManager.deferBackedLocalMemAllocsSize = 0u;
    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenAvailableHostMemoryAboveTotalWhenCheckingHostPressureThenUsedHostMemoryIsZero) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.totalHostMemory = 1000u;
    memoryManager.availableHostMemory = 2000u;

    EXPECT_FALSE(memoryManager.isDeferBackingHostMemoryPressureReached(599u, 60));
    EXPECT_TRUE(memoryManager.isDeferBackingHostMemoryPressureReached(600u, 60));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenHostMemoryUsageUnknownWhenCheckingHostPressureThenReturnsFalse) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.meminfoAvailable = false;
    memoryManager.totalHostMemory = 1000u;
    EXPECT_FALSE(memoryManager.isDeferBackingHostMemoryPressureReached(1000u, 0));

    memoryManager.meminfoAvailable = true;
    memoryManager.totalHostMemory = 0u;
    EXPECT_FALSE(memoryManager.isDeferBackingHostMemoryPressureReached(1000u, 0));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenPrintDeferBackingLogsEnabledWhenCheckingHostPressureThenDecisionIsPrinted) {
    DebugManagerStateRestore restorer;
    debugManager.flags.PrintDeferBackingLogs.set(true);

    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    memoryManager.totalHostMemory = 1000u;
    memoryManager.availableHostMemory = 1000u;

    StreamCapture capture;
    capture.captureStderr();
    EXPECT_FALSE(memoryManager.isDeferBackingHostMemoryPressureReached(0u, 60));
    EXPECT_TRUE(memoryManager.isDeferBackingHostMemoryPressureReached(600u, 60));
    const std::string output = capture.getCapturedStderr();

    EXPECT_NE(std::string::npos, output.find("[DeferBackingHostPressure]"));
    EXPECT_NE(std::string::npos, output.find("deferBacking=ON"));
    EXPECT_NE(std::string::npos, output.find("deferBacking=off"));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenLocalMemoryAllocationWhenRegisteredAndUnregisteredThenOnlyDeferBackedSizeIsTracked) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    auto drm = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>();

    MockBufferObject deferredBo(rootDeviceIndex, drm, 3, 0, 1000u, 1);
    deferredBo.setDeferBackingUsed(true);
    MockDrmAllocation deferredAllocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    deferredAllocation.bufferObjects[0] = &deferredBo;
    deferredAllocation.setSize(1000u);

    MockBufferObject backedBo(rootDeviceIndex, drm, 3, 0, 500u, 1);
    MockDrmAllocation backedAllocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    backedAllocation.bufferObjects[0] = &backedBo;
    backedAllocation.setSize(500u);

    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager.registerLocalMemAlloc(&deferredAllocation, rootDeviceIndex));
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager.registerLocalMemAlloc(&backedAllocation, rootDeviceIndex));
    EXPECT_EQ(1000u, memoryManager.deferBackedLocalMemAllocsSize);
    EXPECT_EQ(1500u, memoryManager.getUsedLocalMemorySize(rootDeviceIndex));

    memoryManager.unregisterAllocation(&backedAllocation);
    EXPECT_EQ(1000u, memoryManager.deferBackedLocalMemAllocsSize);

    memoryManager.unregisterAllocation(&deferredAllocation);
    EXPECT_EQ(0u, memoryManager.deferBackedLocalMemAllocsSize);
    EXPECT_EQ(0u, memoryManager.getUsedLocalMemorySize(rootDeviceIndex));

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenMultiBankLocalMemoryAllocationWhenRegisteredAndUnregisteredThenSizesOfAllDeferBackedBufferObjectsAreTracked) {
    DeferBackingPressureDrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment);
    auto drm = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>();

    MockBufferObject deferredBo1(rootDeviceIndex, drm, 3, 0, 1000u, 1);
    deferredBo1.setDeferBackingUsed(true);
    MockBufferObject deferredBo2(rootDeviceIndex, drm, 3, 0, 1000u, 1);
    deferredBo2.setDeferBackingUsed(true);
    MockBufferObject backedBo(rootDeviceIndex, drm, 3, 0, 1000u, 1);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects.resize(4);
    allocation.bufferObjects[0] = nullptr;
    allocation.bufferObjects[1] = &deferredBo1;
    allocation.bufferObjects[2] = &deferredBo2;
    allocation.bufferObjects[3] = &backedBo;
    allocation.setSize(1000u);

    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager.registerLocalMemAlloc(&allocation, rootDeviceIndex));
    EXPECT_EQ(2000u, memoryManager.deferBackedLocalMemAllocsSize);

    memoryManager.unregisterAllocation(&allocation);
    EXPECT_EQ(0u, memoryManager.deferBackedLocalMemAllocsSize);

    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenDefaultMemoryManagerWhenItIsCreatedThenAsyncDeleterEnabledIsTrue) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useGemCloseWorker = true;
    DrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, true, executionEnvironment);
    EXPECT_FALSE(memoryManager.isAsyncDeleterEnabled());
    EXPECT_EQ(nullptr, memoryManager.getDeferredDeleter());
    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenDisabledGemCloseWorkerWhenMemoryManagerIsCreatedThenNoGemCloseWorker) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useGemCloseWorker = true;
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.EnableGemCloseWorker.set(0u);

    TestedDrmMemoryManager memoryManager(true, true, true, executionEnvironment);

    EXPECT_EQ(memoryManager.peekGemCloseWorker(), nullptr);
}

TEST_F(DrmMemoryManagerBasic, givenEnabledAsyncDeleterFlagWhenMemoryManagerIsCreatedThenAsyncDeleterEnabledIsFalseAndDeleterIsNullptr) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useGemCloseWorker = true;
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.EnableDeferredDeleter.set(1);
    DrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, true, executionEnvironment);
    EXPECT_FALSE(memoryManager.isAsyncDeleterEnabled());
    EXPECT_EQ(nullptr, memoryManager.getDeferredDeleter());
    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenDisabledAsyncDeleterFlagWhenMemoryManagerIsCreatedThenAsyncDeleterEnabledIsFalseAndDeleterIsNullptr) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useGemCloseWorker = true;
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.EnableDeferredDeleter.set(0);
    DrmMemoryManager memoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, true, executionEnvironment);
    EXPECT_FALSE(memoryManager.isAsyncDeleterEnabled());
    EXPECT_EQ(nullptr, memoryManager.getDeferredDeleter());
    memoryManager.commonCleanup();
}

TEST_F(DrmMemoryManagerBasic, givenDefaultDrmMemoryManagerWhenItIsQueriedForInternalHeapBaseThenInternalHeapBaseIsReturned) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    true,
                                                                                                    true,
                                                                                                    executionEnvironment));
    auto heapBase = memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapInternalDeviceMemory);
    EXPECT_EQ(heapBase, memoryManager->getInternalHeapBaseAddress(rootDeviceIndex, true));
}

TEST_F(DrmMemoryManagerBasic, givenMemoryManagerWithEnabledHostMemoryValidationWhenFeatureIsQueriedThenTrueIsReturned) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    executionEnvironment));
    ASSERT_NE(nullptr, memoryManager.get());
    EXPECT_TRUE(memoryManager->isValidateHostMemoryEnabled());
}

TEST_F(DrmMemoryManagerBasic, givenMemoryManagerWithDisabledHostMemoryValidationWhenFeatureIsQueriedThenFalseIsReturned) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    false,
                                                                                                    executionEnvironment));
    ASSERT_NE(nullptr, memoryManager.get());
    EXPECT_FALSE(memoryManager->isValidateHostMemoryEnabled());
}

TEST_F(DrmMemoryManagerBasic, givenEnabledHostMemoryValidationWhenMemoryManagerIsCreatedThenPinBBIsCreated) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    executionEnvironment));
    ASSERT_NE(nullptr, memoryManager.get());
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
}

TEST_F(DrmMemoryManagerBasic, givenEnabledHostMemoryValidationAndForcePinWhenMemoryManagerIsCreatedThenPinBBIsCreated) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    true,
                                                                                                    true,
                                                                                                    executionEnvironment));
    ASSERT_NE(nullptr, memoryManager.get());
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
}

TEST_F(DrmMemoryManagerBasic, givenMemoryManagerWhenAllocateGraphicsMemoryIsCalledThenMemoryPoolIsSystem4KBPages) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(
        false,
        false,
        true,
        executionEnvironment));

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, MemoryConstants::pageSize, false));
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenMemoryManagerWhenAllocateGraphicsMemoryWithPtrIsCalledThenMemoryPoolIsSystem4KBPages) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    void *ptr = reinterpret_cast<void *>(0x1001);
    auto size = 4096u;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), false, size}, ptr);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::system4KBPages, allocation->getMemoryPool());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenMemoryManagerWhenCreateAllocationFromHandleIsCalledThenMemoryPoolIsSystemCpuInaccessible) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    executionEnvironment));
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
    auto allocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation->getMemoryPool());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenMemoryManagerWhenCreateAllocationFromHandleIsCalledThenAllocationIsNotRegisteredNorUnregistered) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    executionEnvironment));
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});

    auto allocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_NE(nullptr, allocation);
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(0u, memoryManager->registerSysMemAllocCalled);
    EXPECT_EQ(0u, memoryManager->registerLocalMemAllocCalled);
    EXPECT_EQ(0u, memoryManager->unregisterAllocationCalled);
}

struct DrmMemoryManagerFdImportTest : DrmMemoryManagerWithExplicitExpectationsTest {
    static constexpr int callerFd = 7;
    static constexpr int firstDuplicateFd = 20;
    static inline int nextDuplicateFd = firstDuplicateFd;

    static int dupCallerFd(int fd) {
        return (fd == callerFd) ? nextDuplicateFd++ : -1;
    }

    VariableBackup<int (*)(int)> dupBackup{&SysCalls::sysCallsDup, dupCallerFd};
    VariableBackup<int> nextDuplicateFdBackup{&nextDuplicateFd, int{firstDuplicateFd}};
    VariableBackup<int> dupCalledBackup{&SysCalls::dupCalled, 0};
    VariableBackup<uint32_t> closeCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<int> closeArgBackup{&SysCalls::closeFuncArgPassed, 0};
};

TEST_F(DrmMemoryManagerFdImportTest, givenSharedHandleWhenCreatingMultiGraphicsAllocationThenAllocationOwnsDuplicateAndCallerFdIsNotClosed) {
    const std::array<AllocationProperties, 1> properties{MockAllocationProperties{0u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer}};

    auto multiGraphicsAllocation = memoryManager->createMultiGraphicsAllocationFromSharedHandle(MemoryManager::OsHandleData{static_cast<osHandle>(callerFd)}, properties, true);
    ASSERT_NE(nullptr, multiGraphicsAllocation);

    EXPECT_EQ(1, SysCalls::dupCalled);
    EXPECT_EQ(firstDuplicateFd, static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[0u]->osInterface->getDriverModel()->as<Drm>())->inputFd);
    auto graphicsAllocation = multiGraphicsAllocation->getGraphicsAllocation(0u);
    ASSERT_NE(nullptr, graphicsAllocation);
    EXPECT_EQ(static_cast<osHandle>(firstDuplicateFd), graphicsAllocation->peekSharedHandle());
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
    EXPECT_EQ(1, closeCalledCount);
    EXPECT_EQ(firstDuplicateFd, closeInputFd);
}

TEST_F(DrmMemoryManagerFdImportTest, givenPropertiesForEachRootDeviceWhenCreatingMultiGraphicsAllocationThenEachRootDeviceImportsItsOwnDuplicate) {
    const std::array<AllocationProperties, 2> properties{MockAllocationProperties{0u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer},
                                                         MockAllocationProperties{1u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer}};

    auto multiGraphicsAllocation = memoryManager->createMultiGraphicsAllocationFromSharedHandle(MemoryManager::OsHandleData{static_cast<osHandle>(callerFd)}, properties, true);
    ASSERT_NE(nullptr, multiGraphicsAllocation);

    EXPECT_EQ(2, SysCalls::dupCalled);
    for (uint32_t rootDeviceIndex : {0u, 1u}) {
        const int expectedDuplicateFd = firstDuplicateFd + static_cast<int>(rootDeviceIndex);
        EXPECT_EQ(expectedDuplicateFd, static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>())->inputFd);
        auto graphicsAllocation = multiGraphicsAllocation->getGraphicsAllocation(rootDeviceIndex);
        ASSERT_NE(nullptr, graphicsAllocation);
        EXPECT_EQ(rootDeviceIndex, graphicsAllocation->getRootDeviceIndex());
        EXPECT_EQ(static_cast<osHandle>(expectedDuplicateFd), graphicsAllocation->peekSharedHandle());
        memoryManager->freeGraphicsMemory(graphicsAllocation);
        EXPECT_EQ(expectedDuplicateFd, closeInputFd);
    }
    EXPECT_EQ(2, closeCalledCount);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST_F(DrmMemoryManagerFdImportTest, givenUnorderedPropertiesForSubsetOfRootDevicesWhenCreatingMultiGraphicsAllocationThenOnlyThoseRootDevicesImportAndItIsSizedToHighestRootDeviceIndex) {
    const std::array<AllocationProperties, 2> properties{MockAllocationProperties{2u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer},
                                                         MockAllocationProperties{0u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer}};

    auto multiGraphicsAllocation = memoryManager->createMultiGraphicsAllocationFromSharedHandle(MemoryManager::OsHandleData{static_cast<osHandle>(callerFd)}, properties, true);
    ASSERT_NE(nullptr, multiGraphicsAllocation);

    EXPECT_EQ(3u, multiGraphicsAllocation->getGraphicsAllocations().size());
    EXPECT_EQ(nullptr, multiGraphicsAllocation->getGraphicsAllocation(1u));
    EXPECT_EQ(0, static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[1u]->osInterface->getDriverModel()->as<Drm>())->ioctlCnt.primeFdToHandle.load());
    for (uint32_t rootDeviceIndex : {0u, 2u}) {
        auto graphicsAllocation = multiGraphicsAllocation->getGraphicsAllocation(rootDeviceIndex);
        ASSERT_NE(nullptr, graphicsAllocation);
        EXPECT_EQ(rootDeviceIndex, graphicsAllocation->getRootDeviceIndex());
        memoryManager->freeGraphicsMemory(graphicsAllocation);
    }
}

TEST_F(DrmMemoryManagerFdImportTest, givenNoPropertiesWhenCreatingMultiGraphicsAllocationThenNullptrIsReturnedAndCallerFdIsNotDuplicated) {
    EXPECT_EQ(nullptr, memoryManager->createMultiGraphicsAllocationFromSharedHandle(MemoryManager::OsHandleData{static_cast<osHandle>(callerFd)}, {}, true));
    EXPECT_EQ(0, SysCalls::dupCalled);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST_F(DrmMemoryManagerFdImportTest, givenCallerFdThatCannotBeDuplicatedWhenCreatingMultiGraphicsAllocationThenNothingIsImportedOrClosed) {
    VariableBackup<int (*)(int)> failingDup{&SysCalls::sysCallsDup, [](int) { return -1; }};
    const std::array<AllocationProperties, 1> properties{MockAllocationProperties{0u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer}};

    EXPECT_EQ(nullptr, memoryManager->createMultiGraphicsAllocationFromSharedHandle(MemoryManager::OsHandleData{static_cast<osHandle>(callerFd)}, properties, true));
    EXPECT_EQ(0, static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[0u]->osInterface->getDriverModel()->as<Drm>())->ioctlCnt.primeFdToHandle.load());
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST_F(DrmMemoryManagerFdImportTest, givenDuplicateThatCannotBeImportedWhenCreatingMultiGraphicsAllocationThenOnlyDuplicateIsClosed) {
    static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[0u]->osInterface->getDriverModel()->as<Drm>())->failOnPrimeFdToHandle = true;
    const std::array<AllocationProperties, 1> properties{MockAllocationProperties{0u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer}};

    EXPECT_EQ(nullptr, memoryManager->createMultiGraphicsAllocationFromSharedHandle(MemoryManager::OsHandleData{static_cast<osHandle>(callerFd)}, properties, true));
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(firstDuplicateFd, SysCalls::closeFuncArgPassed);
}

TEST_F(DrmMemoryManagerFdImportTest, givenOneRootDeviceFailingToImportWhenCreatingMultiGraphicsAllocationThenCreatedAllocationsAreFreedAndFailedDuplicateIsClosed) {
    static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[1u]->osInterface->getDriverModel()->as<Drm>())->failOnPrimeFdToHandle = true;
    const std::array<AllocationProperties, 2> properties{MockAllocationProperties{0u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer},
                                                         MockAllocationProperties{1u, false, MemoryConstants::pageSize, AllocationType::sharedBuffer}};

    EXPECT_EQ(nullptr, memoryManager->createMultiGraphicsAllocationFromSharedHandle(MemoryManager::OsHandleData{static_cast<osHandle>(callerFd)}, properties, true));
    EXPECT_EQ(1, closeCalledCount);
    EXPECT_EQ(firstDuplicateFd, closeInputFd);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(firstDuplicateFd + 1, SysCalls::closeFuncArgPassed);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDisabledForcePinAndEnabledValidateHostMemoryWhenPinBBAllocationFailsThenUnrecoverableIsCalled) {
    this->mock = static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[0]->osInterface->getDriverModel()->as<Drm>());
    this->mock->reset();
    this->mock->ioctlRes = -1;
    this->mock->ioctlExpected.gemUserptr = 1;
    EXPECT_THROW(
        {
            std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false,
                                                                                             false,
                                                                                             true,
                                                                                             *executionEnvironment));
            EXPECT_NE(nullptr, memoryManager.get());
        },
        std::exception);
    this->mock->ioctlRes = 0;
    this->mock->ioctlExpected.contextDestroy = 0;
    this->mock->testIoctls();
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDisabledForcePinAndEnabledValidateHostMemoryWhenPopulateOsHandlesIsCalledThenHostMemoryIsValidated) {

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager.get());
    ASSERT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);

    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 1; // for pinning - host memory validation

    OsHandleStorage handleStorage;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 4096;
    auto result = memoryManager->populateOsHandles(handleStorage, rootDeviceIndex);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, result);

    mock->testIoctls();

    EXPECT_NE(nullptr, handleStorage.fragmentStorageData[0].osHandleStorage);
    handleStorage.fragmentStorageData[0].freeTheFragment = true;

    memoryManager->cleanOsHandles(handleStorage, rootDeviceIndex);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDisabledForcePinAndEnabledValidateHostMemoryWhenPopulateOsHandlesIsCalledWithFirstFragmentAlreadyAllocatedThenNewBosAreValidated) {

    class PinBufferObject : public BufferObject {
      public:
        PinBufferObject(uint32_t rootDeviceIndex, Drm *drm) : BufferObject(rootDeviceIndex, drm, 3, 1, 0, 1) {
        }

        int validateHostPtr(BufferObject *const boToPin[], size_t numberOfBos, OsContext *osContext, uint32_t vmHandleId, uint32_t drmContextId) override {
            for (size_t i = 0; i < numberOfBos; i++) {
                pinnedBoArray[i] = boToPin[i];
            }
            numberOfBosPinned = numberOfBos;
            return 0;
        }
        BufferObject *pinnedBoArray[5];
        size_t numberOfBosPinned;
    };

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager.get());
    ASSERT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);

    PinBufferObject *pinBB = new PinBufferObject(rootDeviceIndex, this->mock);
    memoryManager->injectPinBB(pinBB, rootDeviceIndex);

    mock->reset();
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.execbuffer2 = 0; // pinning for host memory validation is mocked

    OsHandleStorage handleStorage;
    OsHandleLinux handle1;
    handleStorage.fragmentStorageData[0].osHandleStorage = &handle1;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 4096;

    handleStorage.fragmentStorageData[1].osHandleStorage = nullptr;
    handleStorage.fragmentStorageData[1].cpuPtr = reinterpret_cast<void *>(0x2000);
    handleStorage.fragmentStorageData[1].fragmentSize = 8192;

    handleStorage.fragmentStorageData[2].osHandleStorage = nullptr;
    handleStorage.fragmentStorageData[2].cpuPtr = reinterpret_cast<void *>(0x4000);
    handleStorage.fragmentStorageData[2].fragmentSize = 4096;

    auto result = memoryManager->populateOsHandles(handleStorage, rootDeviceIndex);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, result);

    mock->testIoctls();

    EXPECT_NE(nullptr, handleStorage.fragmentStorageData[0].osHandleStorage);
    EXPECT_NE(nullptr, handleStorage.fragmentStorageData[1].osHandleStorage);
    EXPECT_NE(nullptr, handleStorage.fragmentStorageData[2].osHandleStorage);

    EXPECT_EQ(static_cast<OsHandleLinux *>(handleStorage.fragmentStorageData[1].osHandleStorage)->bo, pinBB->pinnedBoArray[0]);
    EXPECT_EQ(static_cast<OsHandleLinux *>(handleStorage.fragmentStorageData[2].osHandleStorage)->bo, pinBB->pinnedBoArray[1]);

    handleStorage.fragmentStorageData[0].freeTheFragment = false;
    handleStorage.fragmentStorageData[1].freeTheFragment = true;
    handleStorage.fragmentStorageData[2].freeTheFragment = true;

    memoryManager->cleanOsHandles(handleStorage, rootDeviceIndex);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenValidateHostPtrMemoryEnabledWhenHostPtrAllocationIsCreatedWithoutForcingPinThenBufferObjectIsPinned) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, true, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);

    size_t size = 10 * MemoryConstants::megaByte;
    void *ptr = ::alignedMalloc(size, 4096);
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), false, size}, ptr));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
    ::alignedFree(ptr);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledHostMemoryValidationWhenValidHostPointerIsPassedToPopulateThenSuccessIsReturned) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false,
                                                                                                    false,
                                                                                                    true,
                                                                                                    *executionEnvironment));

    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    OsHandleStorage storage;
    storage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    storage.fragmentStorageData[0].fragmentSize = 1;
    auto result = memoryManager->populateOsHandles(storage, rootDeviceIndex);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, result);

    EXPECT_NE(nullptr, storage.fragmentStorageData[0].osHandleStorage);
    storage.fragmentStorageData[0].freeTheFragment = true;
    memoryManager->cleanOsHandles(storage, rootDeviceIndex);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenForcePinAndHostMemoryValidationEnabledWhenSmallAllocationIsCreatedThenBufferObjectIsPinned) {
    mock->ioctlExpected.gemUserptr = 2;  // 1 pinBB, 1 small allocation
    mock->ioctlExpected.execbuffer2 = 1; // pinning
    mock->ioctlExpected.gemWait = 1;     // in freeGraphicsAllocation
    mock->ioctlExpected.gemClose = 2;    // 1 pinBB, 1 small allocation

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, true, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[rootDeviceIndex]);

    // one page is too small for early pinning but pinning is used for host memory validation
    allocationData.size = 4 * MemoryConstants::kiloByte;
    allocationData.hostPtr = ::alignedMalloc(allocationData.size, 4096);
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
    ::alignedFree(const_cast<void *>(allocationData.hostPtr));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenForcePinAndHostMemoryValidationEnabledThenPinnedBufferObjectGpuAddressWithinDeviceGpuAddressSpace) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, true, true, *executionEnvironment));

    auto bo = memoryManager->pinBBs[rootDeviceIndex];

    ASSERT_NE(nullptr, bo);

    EXPECT_LT(bo->peekAddress(), defaultHwInfo->capabilityTable.gpuAddressSpace);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenForcePinAndHostMemoryValidationEnabledThenPinnedBufferObjectWrittenWithMIBBENDAndNOOP) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;

    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, true, true, *executionEnvironment));

    EXPECT_NE(0ul, memoryManager->memoryForPinBBs.size());
    ASSERT_NE(nullptr, memoryManager->memoryForPinBBs[rootDeviceIndex]);

    uint32_t *buffer = reinterpret_cast<uint32_t *>(memoryManager->memoryForPinBBs[rootDeviceIndex]);
    uint32_t bbEnd = 0x05000000;
    EXPECT_EQ(bbEnd, buffer[0]);
    EXPECT_EQ(0ul, buffer[1]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenForcePinAllowedAndNoPinBBInMemoryManagerWhenAllocationWithForcePinFlagTrueIsCreatedThenAllocationIsNotPinned) {
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlRes = -1;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, true, false, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    EXPECT_EQ(nullptr, memoryManager->pinBBs[rootDeviceIndex]);
    mock->ioctlRes = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(createAllocationProperties(rootDeviceIndex, MemoryConstants::pageSize, true));
    EXPECT_NE(nullptr, allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenNullptrOrZeroSizeWhenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledThenAllocationIsNotCreated) {
    allocationData.size = 0;
    allocationData.hostPtr = nullptr;
    EXPECT_FALSE(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    allocationData.size = 100;
    allocationData.hostPtr = nullptr;
    EXPECT_FALSE(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    allocationData.size = 0;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x12345);
    EXPECT_FALSE(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledWithNotAlignedPtrIsPassedThenAllocationIsCreated) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(0x5001u, reinterpret_cast<uint64_t>(allocation->getUnderlyingBuffer()));
    EXPECT_EQ(13u, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(1u, allocation->getAllocationOffset());

    memoryManager->freeGraphicsMemory(allocation);
}
TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledThenCreateBosCalled) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_EQ(memoryManager->createBufferObjectsForNonSvmHostPtrCallCount, 1u);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocatingGreaterThan2GBThenCreateMoreThanOneBo) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = MemoryConstants::gigaByte * 3;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    size_t realAllocationSize = MemoryConstants::gigaByte * 3;
    const void *alignedPtr = alignDown(allocationData.hostPtr, MemoryConstants::pageSize);
    uint64_t gpuVirtualAddress = reinterpret_cast<uint64_t>(alignedPtr);
    uint32_t rootDeviceIndex = 0;
    uint8_t patIndex = 0;
    size_t alignedSize = MemoryConstants::gigaByte * 3;
    auto bos = memoryManager->createBufferObjectsForNonSvmHostPtr(realAllocationSize, alignedPtr, gpuVirtualAddress, allocationData, rootDeviceIndex, patIndex, alignedSize);
    EXPECT_EQ(bos.size(), 2u);
    for (auto &bo : bos) {
        delete bo;
    }
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocatingSmallerThan2GBThenCreateOneBo) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = MemoryConstants::gigaByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    size_t realAllocationSize = allocationData.size;
    const void *alignedPtr = alignDown(allocationData.hostPtr, MemoryConstants::pageSize);
    uint64_t gpuVirtualAddress = reinterpret_cast<uint64_t>(alignedPtr);
    uint32_t rootDeviceIndex = 0;
    uint8_t patIndex = 0;
    size_t alignedSize = allocationData.size;
    auto bos = memoryManager->createBufferObjectsForNonSvmHostPtr(realAllocationSize, alignedPtr, gpuVirtualAddress, allocationData, rootDeviceIndex, patIndex, alignedSize);
    EXPECT_EQ(bos.size(), 1u);
    for (auto &bo : bos) {
        delete bo;
    }
}
TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocatingGreaterThan2GBAndDoNotUseChunkedBosForHugeHostPtrAllocsEnabledThenCreateOneBo) {
    DebugManagerStateRestore dbgState;
    debugManager.flags.DoNotUseChunkedBosForHugeHostPtrAllocs.set(1);
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = MemoryConstants::gigaByte * 3;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    size_t realAllocationSize = MemoryConstants::gigaByte * 3;
    const void *alignedPtr = alignDown(allocationData.hostPtr, MemoryConstants::pageSize);
    uint64_t gpuVirtualAddress = reinterpret_cast<uint64_t>(alignedPtr);
    uint32_t rootDeviceIndex = 0;
    uint8_t patIndex = 0;
    size_t alignedSize = MemoryConstants::gigaByte * 3;
    auto bos = memoryManager->createBufferObjectsForNonSvmHostPtr(realAllocationSize, alignedPtr, gpuVirtualAddress, allocationData, rootDeviceIndex, patIndex, alignedSize);
    EXPECT_EQ(bos.size(), 1u);
    for (auto &bo : bos) {
        delete bo;
    }
}
TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocateGraphicsMemoryForNonSvmHostPtrThenObjectAlignedSizeIsUsedByAllocUserPtrWhenBiggerSizeAllocatedInHeap) {
    AllocationData allocationData;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = 4 * MemoryConstants::megaByte + 16 * MemoryConstants::kiloByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x10000000);
    auto allocation0 = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    allocationData.hostPtr = reinterpret_cast<const void *>(0x20000000);
    auto allocation1 = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    memoryManager->freeGraphicsMemory(allocation0);

    allocationData.size = 4 * MemoryConstants::megaByte + 12 * MemoryConstants::kiloByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x30000000);
    allocation0 = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_EQ(static_cast<uint64_t>(allocation0->getBO()->peekSize()), 4 * MemoryConstants::megaByte + 12 * MemoryConstants::kiloByte);

    memoryManager->freeGraphicsMemory(allocation0);
    memoryManager->freeGraphicsMemory(allocation1);
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWithLimitedRangeWhenAllocateGraphicsMemoryForNonSvmHostPtrThenAcquireGpuRangeCalled) {
    AllocationData allocationData;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    memoryManager->isLimitedRangeCallBase = false;
    memoryManager->isLimitedRangeResult = true;
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = 2 * MemoryConstants::kiloByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x1234);
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_EQ(memoryManager->acquireGpuRangeCalledTimes, 1u);
    EXPECT_EQ(memoryManager->acquireGpuRangeWithCustomAlignmenCalledTimes, 0u);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWithoutLimitedRangeWhenAllocateGraphicsMemoryForNonSvmHostPtrThenAcquireGpuRangeWithCustomRangeCalled) {
    AllocationData allocationData;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    memoryManager->isLimitedRangeCallBase = false;
    memoryManager->isLimitedRangeResult = false;

    allocationData.size = 2 * MemoryConstants::kiloByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x1234);
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_EQ(memoryManager->acquireGpuRangeCalledTimes, 0u);
    EXPECT_EQ(memoryManager->acquireGpuRangeWithCustomAlignmenCalledTimes, 1u);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWithoutLimitedRangeWhenAllocateGraphicsMemoryForNonSvmHostPtrThen2MBAlignmentUsed) {
    AllocationData allocationData;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    memoryManager->isLimitedRangeCallBase = false;
    memoryManager->isLimitedRangeResult = false;

    allocationData.size = 2 * MemoryConstants::kiloByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x1234);
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_EQ(memoryManager->acquireGpuRangeWithCustomAlignmenPassedAlignment, MemoryConstants::pageSize2M);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledButAllocationFailedThenNullPtrReturned) {
    AllocationData allocationData;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    allocationData.size = 64 * MemoryConstants::gigaByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x100000000000);
    EXPECT_FALSE(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));
}

TEST_F(DrmMemoryManagerBasic, givenDrmMemoryManagerWhenAllocateGraphicsMemoryForNonSvmHostPtrFailsThenNullPtrReturnedAndAllocationIsNotRegistered) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);
    MockAllocationProperties properties(0u, 64 * MemoryConstants::gigaByte);

    auto ptr = reinterpret_cast<const void *>(0x100000000000);
    EXPECT_FALSE(memoryManager->allocateGraphicsMemoryInPreferredPool(properties, ptr));
    EXPECT_EQ(memoryManager->getSysMemAllocs().size(), 0u);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenAllocateGraphicsMemoryForNonSvmHostPtrIsCalledWithHostPtrIsPassedAndWhenAllocUserptrFailsThenFails) {
    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    mock->ioctlExpected.gemUserptr = 1;
    this->ioctlResExt = {mock->ioctlCnt.total, -1};
    mock->ioctlResExt = &ioctlResExt;

    allocationData.size = 10;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x1000);
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);

    EXPECT_EQ(nullptr, allocation);
    mock->ioctlResExt = &mock->none;
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenForcePinNotAllowedAndHostMemoryValidationEnabledWhenAllocationIsCreatedThenBufferObjectIsPinnedOnlyOnce) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemWait = 1;

    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::kiloByte;
    allocationData.hostPtr = ::alignedMalloc(allocationData.size, 4096);
    allocationData.flags.forcePin = true;
    allocationData.rootDeviceIndex = device->getRootDeviceIndex();
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
    mock->testIoctls();

    ::alignedFree(const_cast<void *>(allocationData.hostPtr));
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenForcePinNotAllowedAndHostMemoryValidationDisabledWhenAllocationIsCreatedThenBufferObjectIsNotPinned) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, false, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemWait = 1;

    AllocationData allocationData;
    allocationData.size = 10 * MemoryConstants::megaByte; // bigger than threshold
    allocationData.hostPtr = ::alignedMalloc(allocationData.size, 4096);
    allocationData.flags.forcePin = true;
    allocationData.rootDeviceIndex = device->getRootDeviceIndex();
    auto alloc = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    ASSERT_NE(nullptr, alloc);
    EXPECT_NE(nullptr, alloc->getBO());

    memoryManager->freeGraphicsMemory(alloc);
    mock->testIoctls();

    ::alignedFree(const_cast<void *>(allocationData.hostPtr));
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledValidateHostMemoryWhenReadOnlyPointerCausesPinningFailWithEfaultThenPopulateOsHandlesMarksFragmentsToFree) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager.get());
    ASSERT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);

    mock->reset();

    DrmMockCustom::IoctlResExt ioctlResExt = {2, -1};
    ioctlResExt.no.push_back(3);
    ioctlResExt.no.push_back(4);
    mock->ioctlResExt = &ioctlResExt;
    mock->errnoValue = EFAULT;
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.execbuffer2 = 3;

    OsHandleStorage handleStorage;
    OsHandleLinux handle1;
    handleStorage.fragmentStorageData[0].osHandleStorage = &handle1;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 4096;

    handleStorage.fragmentStorageData[1].osHandleStorage = nullptr;
    handleStorage.fragmentStorageData[1].cpuPtr = reinterpret_cast<void *>(0x2000);
    handleStorage.fragmentStorageData[1].fragmentSize = 8192;

    handleStorage.fragmentStorageData[2].osHandleStorage = nullptr;
    handleStorage.fragmentStorageData[2].cpuPtr = reinterpret_cast<void *>(0x4000);
    handleStorage.fragmentStorageData[2].fragmentSize = 4096;

    auto result = memoryManager->populateOsHandles(handleStorage, rootDeviceIndex);
    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidHostPointer, result);

    mock->testIoctls();

    EXPECT_NE(nullptr, handleStorage.fragmentStorageData[0].osHandleStorage);
    EXPECT_NE(nullptr, handleStorage.fragmentStorageData[1].osHandleStorage);
    EXPECT_NE(nullptr, handleStorage.fragmentStorageData[2].osHandleStorage);

    EXPECT_TRUE(handleStorage.fragmentStorageData[1].freeTheFragment);
    EXPECT_TRUE(handleStorage.fragmentStorageData[2].freeTheFragment);

    handleStorage.fragmentStorageData[0].freeTheFragment = false;
    handleStorage.fragmentStorageData[1].freeTheFragment = true;
    handleStorage.fragmentStorageData[2].freeTheFragment = true;

    memoryManager->cleanOsHandles(handleStorage, rootDeviceIndex);
    mock->ioctlResExt = &mock->none;
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledValidateHostMemoryWhenReadOnlyPointerCausesPinningFailWithEfaultThenPopulateOsHandlesDoesNotStoreTheFragments) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);

    mock->reset();

    DrmMockCustom::IoctlResExt ioctlResExt = {2, -1};
    ioctlResExt.no.push_back(3);
    ioctlResExt.no.push_back(4);
    mock->ioctlResExt = &ioctlResExt;
    mock->errnoValue = EFAULT;
    mock->ioctlExpected.gemUserptr = 2;
    mock->ioctlExpected.execbuffer2 = 3;

    OsHandleStorage handleStorage;
    OsHandleLinux handle1;
    handleStorage.fragmentStorageData[0].osHandleStorage = &handle1;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 4096;

    handleStorage.fragmentStorageData[1].osHandleStorage = nullptr;
    handleStorage.fragmentStorageData[1].cpuPtr = reinterpret_cast<void *>(0x2000);
    handleStorage.fragmentStorageData[1].fragmentSize = 8192;

    handleStorage.fragmentStorageData[2].osHandleStorage = nullptr;
    handleStorage.fragmentStorageData[2].cpuPtr = reinterpret_cast<void *>(0x4000);
    handleStorage.fragmentStorageData[2].fragmentSize = 4096;

    auto result = memoryManager->populateOsHandles(handleStorage, rootDeviceIndex);
    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidHostPointer, result);

    mock->testIoctls();

    auto hostPtrManager = static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager());

    EXPECT_EQ(0u, hostPtrManager->getFragmentCount());
    EXPECT_EQ(nullptr, hostPtrManager->getFragment({handleStorage.fragmentStorageData[1].cpuPtr, rootDeviceIndex}));
    EXPECT_EQ(nullptr, hostPtrManager->getFragment({handleStorage.fragmentStorageData[2].cpuPtr, rootDeviceIndex}));

    handleStorage.fragmentStorageData[0].freeTheFragment = false;
    handleStorage.fragmentStorageData[1].freeTheFragment = true;
    handleStorage.fragmentStorageData[2].freeTheFragment = true;

    memoryManager->cleanOsHandles(handleStorage, rootDeviceIndex);
    mock->ioctlResExt = &mock->none;
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenEnabledValidateHostMemoryWhenPopulateOsHandlesSucceedsThenFragmentIsStoredInHostPtrManager) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, true, *executionEnvironment));
    memoryManager->allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager->getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);

    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.execbuffer2 = 1;

    OsHandleStorage handleStorage;
    handleStorage.fragmentStorageData[0].osHandleStorage = nullptr;
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 4096;

    auto result = memoryManager->populateOsHandles(handleStorage, rootDeviceIndex);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, result);

    mock->testIoctls();

    auto hostPtrManager = static_cast<MockHostPtrManager *>(memoryManager->getHostPtrManager());
    EXPECT_EQ(1u, hostPtrManager->getFragmentCount());
    EXPECT_NE(nullptr, hostPtrManager->getFragment({handleStorage.fragmentStorageData[0].cpuPtr, device->getRootDeviceIndex()}));

    handleStorage.fragmentStorageData[0].freeTheFragment = true;
    memoryManager->cleanOsHandles(handleStorage, rootDeviceIndex);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenCleanOsHandlesDeletesHandleDataThenOsHandleStorageIsSetToNullptr) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new TestedDrmMemoryManager(false, false, true, *executionEnvironment));
    ASSERT_NE(nullptr, memoryManager->pinBBs[device->getRootDeviceIndex()]);
    OsHandleStorage handleStorage;
    handleStorage.fragmentStorageData[0].osHandleStorage = new OsHandleLinux();
    handleStorage.fragmentStorageData[0].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[0].fragmentSize = 4096;

    handleStorage.fragmentStorageData[1].osHandleStorage = new OsHandleLinux();
    handleStorage.fragmentStorageData[1].cpuPtr = reinterpret_cast<void *>(0x1000);
    handleStorage.fragmentStorageData[1].fragmentSize = 4096;

    handleStorage.fragmentStorageData[0].freeTheFragment = true;
    handleStorage.fragmentStorageData[1].freeTheFragment = true;

    memoryManager->cleanOsHandles(handleStorage, rootDeviceIndex);

    for (uint32_t i = 0; i < 2; i++) {
        EXPECT_EQ(nullptr, handleStorage.fragmentStorageData[i].osHandleStorage);
    }
}

TEST_F(DrmMemoryManagerBasic, ifLimitedRangeAllocatorAvailableWhenAskedForAllocationThenLimitedRangePointerIsReturned) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(0xFFFFFFFFF);

    size_t size = 100u;
    auto ptr = memoryManager->getGfxPartition(rootDeviceIndex)->heapAllocate(HeapIndex::heapStandard, size);
    auto address64bit = ptrDiff(ptr, memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapStandard));

    EXPECT_LT(address64bit, defaultHwInfo->capabilityTable.gpuAddressSpace);

    EXPECT_LT(0u, address64bit);

    memoryManager->getGfxPartition(rootDeviceIndex)->heapFree(HeapIndex::heapStandard, ptr, size);
}

TEST_F(DrmMemoryManagerBasic, givenSpecificAddressSpaceWhenInitializingMemoryManagerThenSetCorrectHeaps) {
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getMutableHardwareInfo()->capabilityTable.gpuAddressSpace = maxNBitValue(48);
    TestedDrmMemoryManager memoryManager(false, false, false, executionEnvironment);

    auto gfxPartition = memoryManager.getGfxPartition(rootDeviceIndex);
    auto limit = gfxPartition->getHeapLimit(HeapIndex::heapSvm);

    EXPECT_EQ(maxNBitValue(48 - 1), limit);
}

TEST_F(DrmMemoryManagerBasic, givenUnalignedHostPtrWithFlushL3RequiredWhenAllocateGraphicsMemoryThenSetCorrectPatIndex) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(MemoryConstants::max48BitAddress);

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.flushL3 = true;
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(0x5001u, reinterpret_cast<uint64_t>(allocation->getUnderlyingBuffer()));
    EXPECT_EQ(13u, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(1u, allocation->getAllocationOffset());
    const auto &hwInfo = *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    auto &releaseHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getReleaseHelper();

    auto expectedUsage = GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER;
    if (releaseHelper.isAppTransientCoherentPatRequired()) {
        expectedUsage = GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER_CACHELINE_MISALIGNED;
    } else if (hwInfo.caps.misalignedUserPtr2WayCoherent) {
        expectedUsage = GMM_RESOURCE_USAGE_HW_CONTEXT;
    }
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());
    const auto passedUsage = mockClientContext->passedUsageTypeForGetPatIndexQuery;
    ASSERT_TRUE(passedUsage.has_value());
    EXPECT_EQ(expectedUsage, passedUsage.value());
    const auto gmmPatIndex = mockClientContext->cachePolicyGetPATIndex(nullptr, expectedUsage, false, true);
    EXPECT_EQ(releaseHelper.overrideSystemMemoryPatIndex(gmmPatIndex),
              allocation->getBO()->peekPatIndex());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenUnalignedHostPtrWithFlushL3RequiredWhenAllocatingNonSvmHostPtrThenPatIndexIsQueriedWithResourceInfoOfCacheableBufferGmm) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(MemoryConstants::max48BitAddress);
    memoryManager->createBufferObjectsForNonSvmHostPtrCallBase = false;
    static_cast<DrmMock &>(memoryManager->getDrm(rootDeviceIndex)).vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());
    mockClientContext->passedResourceInfoForGetPatIndexQuery = nullptr;

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.flushL3 = true;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    ASSERT_NE(nullptr, allocation);

    EXPECT_NE(nullptr, mockClientContext->passedResourceInfoForGetPatIndexQuery);
    EXPECT_FALSE(mockClientContext->passedCompressedSettingForGetPatIndexQuery);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenPatIndexProgrammingNotSupportedWhenAllocatingNonSvmHostPtrThenPatIndexIsQueriedWithoutResourceInfo) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(MemoryConstants::max48BitAddress);
    memoryManager->createBufferObjectsForNonSvmHostPtrCallBase = false;
    static_cast<DrmMock &>(memoryManager->getDrm(rootDeviceIndex)).vmBindPatIndexProgrammingSupported = false;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());
    mockClientContext->passedResourceInfoForGetPatIndexQuery = reinterpret_cast<GMM_RESOURCE_INFO *>(0x1234);
    const auto queriesBefore = mockClientContext->getPatIndexQueryCalled;

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(queriesBefore + 1u, mockClientContext->getPatIndexQueryCalled);
    EXPECT_EQ(nullptr, mockClientContext->passedResourceInfoForGetPatIndexQuery);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenUnalignedHostPtrWithFlushL3RequiredAndDebugFlagWhenAllocateGraphicsMemoryThenSetCorrectPatIndex) {
    DebugManagerStateRestore restorer;
    debugManager.flags.Disable2WayCoherencyOverride.set(true);
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(MemoryConstants::max48BitAddress);

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.flushL3 = true;
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(0x5001u, reinterpret_cast<uint64_t>(allocation->getUnderlyingBuffer()));
    EXPECT_EQ(13u, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(1u, allocation->getAllocationOffset());
    auto &releaseHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getReleaseHelper();
    EXPECT_EQ(releaseHelper.overrideSystemMemoryPatIndex(MockGmmClientContextBase::MockPatIndex::cached), allocation->getBO()->peekPatIndex());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenUnalignedHostPtrWithFlushL3NotRequiredWhenAllocateGraphicsMemoryThenSetCorrectPatIndex) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(MemoryConstants::max48BitAddress);

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.flushL3 = false;
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));
    EXPECT_NE(nullptr, allocation);

    auto &releaseHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getReleaseHelper();
    EXPECT_EQ(releaseHelper.overrideSystemMemoryPatIndex(MockGmmClientContextBase::MockPatIndex::cached), allocation->getBO()->peekPatIndex());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenAlignedHostPtrWhenAllocateGraphicsMemoryThenSetCorrectPatIndex) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(MemoryConstants::max48BitAddress);

    allocationData.size = MemoryConstants::cacheLineSize;
    allocationData.hostPtr = reinterpret_cast<const void *>(MemoryConstants::pageSize);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.flushL3 = true;
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryConstants::pageSize, reinterpret_cast<uint64_t>(allocation->getUnderlyingBuffer()));
    EXPECT_EQ(MemoryConstants::cacheLineSize, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(0u, allocation->getAllocationOffset());

    auto &releaseHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getReleaseHelper();
    EXPECT_EQ(releaseHelper.overrideSystemMemoryPatIndex(MockGmmClientContextBase::MockPatIndex::cached), allocation->getBO()->peekPatIndex());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenNonSvmHostPtrWhenAllocateGraphicsMemoryThenPatIndexIsObtainedFromGmm) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    memoryManager->forceLimitedRangeAllocator(MemoryConstants::max48BitAddress);

    allocationData.size = 13;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x5001);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.flushL3 = false;
    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData));
    ASSERT_NE(nullptr, allocation);

    auto &releaseHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getReleaseHelper();
    EXPECT_EQ(releaseHelper.overrideSystemMemoryPatIndex(MockGmmClientContextBase::MockPatIndex::cached), allocation->getBO()->peekPatIndex());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenImageOrSharedResourceCopyWhenGraphicsAllocationInDevicePoolIsAllocatedThenNullptrIsReturned) {
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    AllocationType types[] = {AllocationType::image,
                              AllocationType::sharedResourceCopy};

    for (auto type : types) {
        allocData.type = type;
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        EXPECT_EQ(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::RetryInNonDevicePool, status);
    }
}

TEST_F(DrmMemoryManagerBasic, givenLocalMemoryDisabledWhenAllocateInDevicePoolIsCalledThenNullptrAndStatusRetryIsReturned) {
    const bool localMemoryEnabled = false;
    TestedDrmMemoryManager memoryManager(localMemoryEnabled, false, false, executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.useSystemMemory = false;
    allocData.flags.allocateMemory = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager.allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::RetryInNonDevicePool, status);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDebugModuleAreaTypeWhenCreatingAllocationThen32BitDrmAllocationWithFrontWindowGpuVaIsReturned) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    const auto size = MemoryConstants::pageSize64k;

    NEO::AllocationProperties properties{device->getRootDeviceIndex(), true, size,
                                         NEO::AllocationType::debugModuleArea,
                                         false,
                                         device->getDeviceBitfield()};

    auto moduleDebugArea = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_NE(nullptr, moduleDebugArea);
    EXPECT_NE(nullptr, moduleDebugArea->getUnderlyingBuffer());
    EXPECT_GE(moduleDebugArea->getUnderlyingBufferSize(), size);

    auto address64bit = moduleDebugArea->getGpuAddressToPatch();
    EXPECT_LT(address64bit, MemoryConstants::max32BitAddress);
    EXPECT_TRUE(moduleDebugArea->is32BitAllocation());

    HeapIndex heap = HeapAssigner::mapInternalWindowIndex(memoryManager->selectInternalHeap(moduleDebugArea->isAllocatedInLocalMemoryPool()));
    EXPECT_TRUE(heap == HeapIndex::heapInternalDeviceFrontWindow || heap == HeapIndex::heapInternalFrontWindow);

    auto gmmHelper = device->getGmmHelper();
    auto frontWindowBase = gmmHelper->canonize(memoryManager->getGfxPartition(moduleDebugArea->getRootDeviceIndex())->getHeapBase(heap));
    EXPECT_EQ(frontWindowBase, moduleDebugArea->getGpuBaseAddress());
    EXPECT_EQ(frontWindowBase, moduleDebugArea->getGpuAddress());

    auto internalHeapBase = gmmHelper->canonize(memoryManager->getGfxPartition(moduleDebugArea->getRootDeviceIndex())->getHeapBase(memoryManager->selectInternalHeap(moduleDebugArea->isAllocatedInLocalMemoryPool())));
    EXPECT_EQ(internalHeapBase, moduleDebugArea->getGpuBaseAddress());

    memoryManager->freeGraphicsMemory(moduleDebugArea);
}

struct DrmAllocationTests : public ::testing::Test {
    void SetUp() override {
        executionEnvironment = std::make_unique<ExecutionEnvironment>();
        executionEnvironment->prepareRootDeviceEnvironments(1);
        executionEnvironment->rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    }

    std::unique_ptr<ExecutionEnvironment> executionEnvironment;
};

TEST_F(DrmAllocationTests, givenAllocationTypeWhenPassedToDrmAllocationConstructorThenAllocationTypeIsStored) {
    DrmAllocation allocation{0, 1u /*num gmms*/, AllocationType::commandBuffer, nullptr, nullptr, static_cast<size_t>(0), 0u, MemoryPool::memoryNull};
    EXPECT_EQ(AllocationType::commandBuffer, allocation.getAllocationType());

    DrmAllocation allocation2{0, 1u /*num gmms*/, AllocationType::unknown, nullptr, nullptr, 0ULL, static_cast<size_t>(0), MemoryPool::memoryNull};
    EXPECT_EQ(AllocationType::unknown, allocation2.getAllocationType());
}

TEST_F(DrmAllocationTests, givenAllocationWhenGettingBufferObjectForVmHandleThenBankBufferObjectIsReturnedOnlyForNotChunkedMultiBankAllocation) {
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[0]);
    MockBufferObject firstBankBo(0, &drm, 3, 0, 0, 1);
    MockBufferObject secondBankBo(0, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(0u, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &firstBankBo;
    allocation.bufferObjects[1] = &secondBankBo;

    allocation.storageInfo.memoryBanks = 0b1;
    EXPECT_EQ(&firstBankBo, allocation.getBOForVmHandle(1u));

    allocation.storageInfo.memoryBanks = 0b11;
    EXPECT_EQ(&firstBankBo, allocation.getBOForVmHandle(0u));
    EXPECT_EQ(&secondBankBo, allocation.getBOForVmHandle(1u));

    allocation.storageInfo.isChunked = true;
    EXPECT_EQ(&firstBankBo, allocation.getBOForVmHandle(1u));
}

TEST_F(DrmAllocationTests, givenMemoryPoolWhenPassedToDrmAllocationConstructorThenMemoryPoolIsStored) {
    DrmAllocation allocation{0, 1u /*num gmms*/, AllocationType::commandBuffer, nullptr, nullptr, static_cast<size_t>(0), 0u, MemoryPool::system64KBPages};
    EXPECT_EQ(MemoryPool::system64KBPages, allocation.getMemoryPool());

    DrmAllocation allocation2{0, 1u /*num gmms*/, AllocationType::unknown, nullptr, nullptr, 0ULL, static_cast<size_t>(0), MemoryPool::systemCpuInaccessible};
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation2.getMemoryPool());
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, whenReservingAddressRangeThenExpectProperAddressAndReleaseWhenFreeing) {
    constexpr size_t size = 0x1000;
    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{device->getRootDeviceIndex(), size});
    ASSERT_NE(nullptr, allocation);
    void *reserve = memoryManager->reserveCpuAddressRange(size, 0u);
    EXPECT_EQ(nullptr, reserve);
    allocation->setReservedAddressRange(reserve, size);
    EXPECT_EQ(reserve, allocation->getReservedAddressPtr());
    EXPECT_EQ(size, allocation->getReservedAddressSize());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST(DrmMemoryManagerWithExplicitExpectationsTest2, whenObtainFdFromHandleIsCalledThenProperFdHandleIsReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(4u);
    for (auto i = 0u; i < 4u; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
        executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(DrmMockCustom::create(*executionEnvironment->rootDeviceEnvironments[0]));
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);
    for (auto i = 0u; i < 4u; i++) {
        auto mock = executionEnvironment->rootDeviceEnvironments[i]->osInterface->getDriverModel()->as<DrmMockCustom>();

        int boHandle = 3;
        mock->outputFd = 1337;
        mock->ioctlExpected.handleToPrimeFd = 1;
        auto fdHandle = memoryManager->obtainFdFromHandle(boHandle, i);
        EXPECT_EQ(mock->inputHandle, static_cast<uint32_t>(boHandle));
        EXPECT_EQ(mock->inputFlags, DRM_CLOEXEC | DRM_RDWR);
        EXPECT_EQ(1337, fdHandle);
    }
}

TEST(DrmMemoryManagerWithExplicitExpectationsTest2, whenFailingToObtainFdFromHandleThenErrorIsReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(4u);
    for (auto i = 0u; i < 4u; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        executionEnvironment->rootDeviceEnvironments[i]->osInterface = std::make_unique<OSInterface>();
        executionEnvironment->rootDeviceEnvironments[i]->osInterface->setDriverModel(DrmMockCustom::create(*executionEnvironment->rootDeviceEnvironments[0]));
        executionEnvironment->rootDeviceEnvironments[i]->initGmm();
    }
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);
    for (auto i = 0u; i < 4u; i++) {
        auto mock = executionEnvironment->rootDeviceEnvironments[i]->osInterface->getDriverModel()->as<DrmMockCustom>();

        int boHandle = 3;
        mock->outputFd = -1;
        mock->ioctlRes = -1;
        mock->ioctlExpected.handleToPrimeFd = 1;
        auto fdHandle = memoryManager->obtainFdFromHandle(boHandle, i);
        EXPECT_EQ(-1, fdHandle);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSvmCpuAllocationWhenSizeAndAlignmentProvidedThenAllocateMemoryAndReserveGpuVa) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::megaByte;
    allocationData.alignment = 2 * MemoryConstants::megaByte;
    allocationData.type = AllocationType::svmCpu;
    allocationData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithAlignment(allocationData));
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(AllocationType::svmCpu, allocation->getAllocationType());

    EXPECT_EQ(allocationData.size, allocation->getUnderlyingBufferSize());
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(allocation->getUnderlyingBuffer(), allocation->getDriverAllocatedCpuPtr());

    EXPECT_NE(0llu, allocation->getGpuAddress());
    EXPECT_NE(reinterpret_cast<uint64_t>(allocation->getUnderlyingBuffer()), allocation->getGpuAddress());

    auto bo = allocation->getBO();
    ASSERT_NE(nullptr, bo);

    EXPECT_NE(0llu, bo->peekAddress());

    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapStandard)), bo->peekAddress());
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapStandard)), bo->peekAddress());

    EXPECT_EQ(reinterpret_cast<void *>(allocation->getGpuAddress()), alignUp(allocation->getReservedAddressPtr(), allocationData.alignment));
    EXPECT_EQ(alignUp(allocationData.size, allocationData.alignment) + allocationData.alignment, allocation->getReservedAddressSize());

    EXPECT_GT(allocation->getReservedAddressSize(), bo->peekSize());

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSvmCpuAllocationWhenSizeAndAlignmentProvidedButFailsToReserveGpuVaThenNullAllocationIsReturned) {
    mock->ioctlExpected.gemUserptr = 0;
    mock->ioctlExpected.gemWait = 0;
    mock->ioctlExpected.gemClose = 0;

    memoryManager->getGfxPartition(rootDeviceIndex)->heapInit(HeapIndex::heapStandard, 0, 0);

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::megaByte;
    allocationData.alignment = 2 * MemoryConstants::megaByte;
    allocationData.type = AllocationType::svmCpu;
    allocationData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignment(allocationData);
    EXPECT_EQ(nullptr, allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerAndReleaseGpuRangeIsCalledThenGpuAddressIsDecanonized) {
    constexpr size_t reservedCpuAddressRangeSize = is64bit ? (6 * 4 * MemoryConstants::gigaByte) : 0;
    auto hwInfo = defaultHwInfo.get();
    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->init(hwInfo->capabilityTable.gpuAddressSpace, reservedCpuAddressRangeSize, 0, 1, false, 0u, hwInfo->capabilityTable.gpuAddressSpace + 1, nullptr);
    auto size = 2 * MemoryConstants::megaByte;
    auto gpuAddress = mockGfxPartition->heapAllocate(HeapIndex::heapStandard, size);
    auto gmmHelper = device->getGmmHelper();
    auto gpuAddressCanonized = gmmHelper->canonize(gpuAddress);
    EXPECT_LE(gpuAddress, gpuAddressCanonized);

    memoryManager->overrideGfxPartition(mockGfxPartition.release());
    memoryManager->releaseGpuRange(reinterpret_cast<void *>(gpuAddressCanonized), size, 0);

    auto mockGfxPartitionBasic = std::make_unique<MockGfxPartitionBasic>();
    memoryManager->overrideGfxPartition(mockGfxPartitionBasic.release());
}

TEST(DrmMemoryManagerFreeGraphicsMemoryCallSequenceTest, givenDrmMemoryManagerAndFreeGraphicsMemoryIsCalledThenUnreferenceBufferObjectIsCalledFirstWithSynchronousDestroySetToTrue) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    AllocationProperties properties{mockRootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, mockDeviceBitfield};
    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties(properties);
    ASSERT_NE(allocation, nullptr);

    memoryManager.freeGraphicsMemory(allocation);

    EXPECT_EQ(EngineLimits::maxHandleCount, memoryManager.unreferenceCalled);
    for (size_t i = 0; i < EngineLimits::maxHandleCount; ++i) {
        EXPECT_TRUE(memoryManager.unreferenceParamsPassed[i].synchronousDestroy);
    }
    EXPECT_EQ(1u, memoryManager.releaseGpuRangeCalled);
    EXPECT_EQ(1u, memoryManager.alignedFreeWrapperCalled);
}

TEST(DrmMemoryManagerFreeGraphicsMemoryUnreferenceTest,
     givenCallToCreateSharedAllocationWithNoReuseSharedAllocationThenAllocationsSuccedAndAddressesAreDifferent) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    const uint32_t rootDeviceIndex = 0u;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]);
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
    auto allocation = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, allocation);

    auto allocation2 = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, allocation2);

    EXPECT_NE(allocation->getGpuAddress(), allocation2->getGpuAddress());

    memoryManager.freeGraphicsMemory(allocation2);
    memoryManager.freeGraphicsMemory(allocation);
}

TEST(DrmMemoryManagerFreeGraphicsMemoryUnreferenceTest,
     givenPhysicalOffsetWhenCreateGraphicsAllocationFromSharedHandleThenBufferObjectMappingOffsetAndSizeAreSet) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    const uint32_t rootDeviceIndex = 0u;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]);
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    const uint64_t physicalOffset = MemoryConstants::pageSize;
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    osHandleData.physicalOffset = physicalOffset;
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
    auto allocation = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, allocation);

    auto bo = static_cast<DrmAllocation *>(allocation)->getBO();
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(physicalOffset, bo->getPhysicalMemoryOffset());
    EXPECT_EQ(static_cast<size_t>(2 * MemoryConstants::pageSize) - physicalOffset, bo->getVirtualMappingSize());

    memoryManager.freeGraphicsMemory(allocation);
}

TEST(DrmMemoryManagerFreeGraphicsMemoryUnreferenceTest,
     givenReuseSharedAllocationAndPhysicalOffsetWhenCreateGraphicsAllocationFromSharedHandleThenNullptrIsReturned) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    const uint32_t rootDeviceIndex = 0u;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]);
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    osHandleData.physicalOffset = MemoryConstants::pageSize;
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
    auto allocation = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    EXPECT_EQ(nullptr, allocation);
}

TEST(DrmMemoryManagerFreeGraphicsMemoryUnreferenceTest,
     whenPrintBOCreateDestroyResultFlagIsSetAndCallToCreateSharedAllocationThenExpectedMessageIsPrinted) {
    DebugManagerStateRestore stateRestore;

    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    const uint32_t rootDeviceIndex = 0u;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]);
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});

    debugManager.flags.PrintBOCreateDestroyResult.set(true);
    StreamCapture capture;
    capture.captureStdout();
    auto allocation = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, allocation);

    std::stringstream expectedOutput;
    expectedOutput << "Created BO-0 range: ";
    expectedOutput << std::hex << allocation->getGpuAddress();
    expectedOutput << " - ";
    expectedOutput << std::hex << ptrOffset(allocation->getGpuAddress(), MemoryConstants::pageSize);
    expectedOutput << ", size: 4096 from PRIME_FD_TO_HANDLE\nCalling gem close on handle: BO-0\n";

    memoryManager.freeGraphicsMemory(allocation);

    std::string output = capture.getCapturedStdout();

    EXPECT_EQ(expectedOutput.str(), output);
}

struct DrmMemoryManagerWithHostIpcAllocationParamTest : public DrmMemoryManagerFixture, ::testing::TestWithParam<bool> {
    template <typename GfxFamily>
    void setUpT() {
        DrmMemoryManagerFixture::setUpT<GfxFamily>();
    }

    template <typename GfxFamily>
    void tearDownT() {
        DrmMemoryManagerFixture::tearDownT<GfxFamily>();
    }
};

HWTEST_TEMPLATED_P(DrmMemoryManagerWithHostIpcAllocationParamTest,
                   givenIPCBoHandleAndSharedAllocationReuseEnabledWhenAllocationCreatedThenBoHandleSharingIsNotUsed) {
    const bool reuseSharedAllocation = true;

    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->outputHandle = 88u;
    bool isHostIpcAllocation = GetParam();
    AllocationProperties properties(rootDeviceIndex, false, 4096u, AllocationType::sharedBuffer, false, {});

    TestedDrmMemoryManager::OsHandleData osHandleData{11u};
    auto gfxAllocation1 = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, isHostIpcAllocation, reuseSharedAllocation, nullptr);
    DrmAllocation *drmAllocation1 = static_cast<DrmAllocation *>(gfxAllocation1);
    ASSERT_NE(nullptr, drmAllocation1);

    // BoHandle not registered as shared at all
    auto bo1 = drmAllocation1->getBO();
    EXPECT_NE(bo1, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo1->getHandle()), mock->outputHandle);
    EXPECT_FALSE(bo1->isBoHandleShared());
    auto boHandleWrapperIt1 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex));
    EXPECT_EQ(boHandleWrapperIt1, std::end(memoryManager->sharedBoHandles));

    memoryManager->freeGraphicsMemory(gfxAllocation1);
}

HWTEST_TEMPLATED_P(DrmMemoryManagerWithHostIpcAllocationParamTest,
                   givenIPCBoHandleAndSharedAllocationReuseEnabledWhenAllocationCreatedFromMultipleHandlesThenBoHandleSharingIsNotUsed) {
    const bool reuseSharedAllocation = true;

    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->outputHandle = 88u;
    bool isHostIpcAllocation = GetParam();
    AllocationProperties properties(rootDeviceIndex, true, 4096u, AllocationType::sharedBuffer, false, {0b0010});

    std::vector<osHandle> handles = {11u};
    auto gfxAllocation1 = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, isHostIpcAllocation, reuseSharedAllocation, nullptr);
    DrmAllocation *drmAllocation1 = static_cast<DrmAllocation *>(gfxAllocation1);
    ASSERT_NE(nullptr, drmAllocation1);

    // BoHandle not registered as shared at all
    auto bo1 = drmAllocation1->getBO();
    EXPECT_NE(bo1, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo1->getHandle()), mock->outputHandle);
    EXPECT_FALSE(bo1->isBoHandleShared());
    auto boHandleWrapperIt1 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex));
    EXPECT_EQ(boHandleWrapperIt1, std::end(memoryManager->sharedBoHandles));

    memoryManager->freeGraphicsMemory(gfxAllocation1);
}

HWTEST_TEMPLATED_P(DrmMemoryManagerWithHostIpcAllocationParamTest,
                   givenIPCBoHandleAndSharedAllocationReuseDisabledWhenMultipleAllocationsCreatedFromSingleProcessThenBoHandleIsClosedOnlyOnce) {
    const bool reuseSharedAllocation = false;

    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 1;
    mock->outputHandle = 88u;
    bool isHostIpcAllocation = GetParam();
    AllocationProperties properties(rootDeviceIndex, false, 4096u, AllocationType::sharedBuffer, false, {});

    TestedDrmMemoryManager::OsHandleData osHandleData1{11u};
    auto gfxAllocation1 = memoryManager->createGraphicsAllocationFromSharedHandle(&osHandleData1, properties, false, isHostIpcAllocation, reuseSharedAllocation, nullptr);
    DrmAllocation *drmAllocation1 = static_cast<DrmAllocation *>(gfxAllocation1);
    ASSERT_NE(nullptr, drmAllocation1);

    // BoHandle registered as shared but with WEAK ownership - GEM_CLOSE can be called on it
    auto bo1 = drmAllocation1->getBO();
    EXPECT_NE(bo1, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo1->getHandle()), mock->outputHandle);
    EXPECT_TRUE(bo1->isBoHandleShared());
    auto boHandleWrapperIt1 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex));
    EXPECT_NE(boHandleWrapperIt1, std::end(memoryManager->sharedBoHandles));
    EXPECT_TRUE(boHandleWrapperIt1->second.canCloseBoHandle());

    TestedDrmMemoryManager::OsHandleData osHandleData2{12u};
    auto gfxAllocation2 = memoryManager->createGraphicsAllocationFromSharedHandle(&osHandleData2, properties, false, isHostIpcAllocation, false, nullptr);
    DrmAllocation *drmAllocation2 = static_cast<DrmAllocation *>(gfxAllocation2);
    ASSERT_NE(nullptr, drmAllocation2);
    // BoHandle registered as shared with SHARED ownership - GEM_CLOSE cannot be called on it
    auto bo2 = drmAllocation2->getBO();
    EXPECT_NE(bo2, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo2->getHandle()), mock->outputHandle);
    EXPECT_TRUE(bo2->isBoHandleShared());
    auto boHandleWrapperIt2 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex));
    EXPECT_EQ(boHandleWrapperIt2, boHandleWrapperIt1);
    EXPECT_FALSE(boHandleWrapperIt2->second.canCloseBoHandle());

    memoryManager->freeGraphicsMemory(gfxAllocation2);
    // GEM_CLOSE can be called on BoHandle again
    EXPECT_TRUE(boHandleWrapperIt2->second.canCloseBoHandle());
    memoryManager->freeGraphicsMemory(gfxAllocation1);
}

HWTEST_TEMPLATED_P(DrmMemoryManagerWithHostIpcAllocationParamTest,
                   givenIPCBoHandleAndSharedAllocationReuseDisabledWhenMultipleAllocationsCreatedFromDifferentDevicesThenBoHandlesAreClosedSeparately) {
    const bool reuseSharedAllocation = false;

    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->outputHandle = 88u;
    bool isHostIpcAllocation = GetParam();
    AllocationProperties properties(rootDeviceIndex, false, 4096u, AllocationType::sharedBuffer, false, {});

    TestedDrmMemoryManager::OsHandleData osHandleData1{11u};
    auto gfxAllocation1 = memoryManager->createGraphicsAllocationFromSharedHandle(&osHandleData1, properties, false, isHostIpcAllocation, reuseSharedAllocation, nullptr);
    DrmAllocation *drmAllocation1 = static_cast<DrmAllocation *>(gfxAllocation1);
    ASSERT_NE(nullptr, drmAllocation1);

    // BoHandle registered as shared but with WEAK ownership - GEM_CLOSE can be called on it
    auto bo1 = drmAllocation1->getBO();
    EXPECT_NE(bo1, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo1->getHandle()), mock->outputHandle);
    EXPECT_TRUE(bo1->isBoHandleShared());
    auto boHandleWrapperIt1 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex));
    EXPECT_NE(boHandleWrapperIt1, std::end(memoryManager->sharedBoHandles));
    EXPECT_TRUE(boHandleWrapperIt1->second.canCloseBoHandle());

    TestedDrmMemoryManager::OsHandleData osHandleData2{12u};
    // two devices in the system, rootDeviceIndex is set to 1, so set rootDeviceInext to 0
    auto rootDeviceIndex2 = 0;
    auto rootDeviceEnvironment2 = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex2].get();
    auto mock2 = static_cast<DrmMockCustom *>(rootDeviceEnvironment2->osInterface->getDriverModel()->as<Drm>());
    mock2->ioctlExpected.primeFdToHandle = 1;
    mock2->ioctlExpected.gemWait = 1;
    mock2->ioctlExpected.gemClose = 1;
    mock2->outputHandle = 88u;
    AllocationProperties properties2(rootDeviceIndex2, false, 4096u, AllocationType::sharedBuffer, false, {});
    auto gfxAllocation2 = memoryManager->createGraphicsAllocationFromSharedHandle(&osHandleData2, properties2, false, isHostIpcAllocation, false, nullptr);
    DrmAllocation *drmAllocation2 = static_cast<DrmAllocation *>(gfxAllocation2);
    ASSERT_NE(nullptr, drmAllocation2);
    // BoHandle registered as shared with WEAK ownership because it's from different root devices - GEM_CLOSE can be called on it
    auto bo2 = drmAllocation2->getBO();
    EXPECT_NE(bo2, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo2->getHandle()), mock->outputHandle);
    EXPECT_TRUE(bo2->isBoHandleShared());
    auto boHandleWrapperIt2 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex2));
    EXPECT_NE(boHandleWrapperIt2, boHandleWrapperIt1);
    EXPECT_TRUE(boHandleWrapperIt2->second.canCloseBoHandle());

    memoryManager->freeGraphicsMemory(gfxAllocation2);
    memoryManager->freeGraphicsMemory(gfxAllocation1);
    mock2->testIoctls();
    mock2->reset();
}

HWTEST_TEMPLATED_P(DrmMemoryManagerWithHostIpcAllocationParamTest,
                   givenIPCBoHandleAndSharedAllocationReuseDisabledWhenMultipleAllocationsCreatedFromMultipleSharedHandlesFromSingleProcessThenBoHandleIsClosedOnlyOnce) {
    const bool reuseSharedAllocation = false;

    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 1;
    mock->outputHandle = 88u;
    bool isHostIpcAllocation = GetParam();
    AllocationProperties properties(rootDeviceIndex, true, 4096u, AllocationType::sharedBuffer, false, {});

    std::vector<osHandle> handles1 = {11u};
    auto gfxAllocation1 = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles1, properties, false, isHostIpcAllocation, reuseSharedAllocation, nullptr);
    DrmAllocation *drmAllocation1 = static_cast<DrmAllocation *>(gfxAllocation1);
    ASSERT_NE(nullptr, drmAllocation1);

    // BoHandle registered as shared but with WEAK ownership - GEM_CLOSE can be called on it
    auto bo1 = drmAllocation1->getBO();
    EXPECT_NE(bo1, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo1->getHandle()), mock->outputHandle);
    EXPECT_TRUE(bo1->isBoHandleShared());
    auto boHandleWrapperIt1 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex));
    EXPECT_NE(boHandleWrapperIt1, std::end(memoryManager->sharedBoHandles));
    EXPECT_TRUE(boHandleWrapperIt1->second.canCloseBoHandle());

    std::vector<osHandle> handles2 = {12u};
    auto gfxAllocation2 = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles2, properties, false, isHostIpcAllocation, false, nullptr);
    DrmAllocation *drmAllocation2 = static_cast<DrmAllocation *>(gfxAllocation2);
    ASSERT_NE(nullptr, drmAllocation2);
    // BoHandle registered as shared with SHARED ownership - GEM_CLOSE cannot be called on it
    auto bo2 = drmAllocation2->getBO();
    EXPECT_NE(bo2, nullptr);
    EXPECT_EQ(static_cast<uint32_t>(bo2->getHandle()), mock->outputHandle);
    EXPECT_TRUE(bo2->isBoHandleShared());
    auto boHandleWrapperIt2 = memoryManager->sharedBoHandles.find(std::make_pair(mock->outputHandle, rootDeviceIndex));
    EXPECT_EQ(boHandleWrapperIt2, boHandleWrapperIt1);
    EXPECT_FALSE(boHandleWrapperIt2->second.canCloseBoHandle());

    memoryManager->freeGraphicsMemory(gfxAllocation2);
    // GEM_CLOSE can be called on BoHandle again
    EXPECT_TRUE(boHandleWrapperIt2->second.canCloseBoHandle());
    memoryManager->freeGraphicsMemory(gfxAllocation1);
}

INSTANTIATE_TEST_SUITE_P(HostIpcAllocationFlag,
                         DrmMemoryManagerWithHostIpcAllocationParamTest,
                         ::testing::Values(false, true));

struct DrmMemoryManagerMultipleSharedHandlesTest : public ::testing::Test {
    void SetUp() override {
        executionEnvironment = std::make_unique<MockExecutionEnvironment>(defaultHwInfo.get());
        auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
        rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
        drm = DrmMockCustom::create(rootDeviceEnvironment).release();
        rootDeviceEnvironment.osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
        rootDeviceEnvironment.memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
        rootDeviceEnvironment.initGmm();
        memoryManager = new TestedDrmMemoryManager(*executionEnvironment);
        executionEnvironment->memoryManager.reset(memoryManager);
        drm->outputHandle = 2u;
    }

    void installSystemMemoryInfo() {
        std::vector<MemoryRegion> regionInfo(1);
        regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
        drm->memoryInfo.reset(new MemoryInfo(regionInfo, *drm));
        drm->memoryInfoQueried = true;
    }

    const uint32_t rootDeviceIndex = 0u;
    DrmMockCustom *drm = nullptr;
    TestedDrmMemoryManager *memoryManager = nullptr;
    std::unique_ptr<MockExecutionEnvironment> executionEnvironment;
};

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPhysicalOffsetsAndVmBindWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenEachBufferObjectHonorsItsOffset) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    const uint64_t physicalOffset = MemoryConstants::pageSize;
    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {physicalOffset, physicalOffset};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, gfxAllocation);
    auto drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);

    for (uint32_t i = 0; i < handles.size(); i++) {
        auto bo = drmAllocation->getBufferObjectToModify(i);
        ASSERT_NE(nullptr, bo);
        EXPECT_EQ(physicalOffset, bo->getPhysicalMemoryOffset());
        EXPECT_EQ(static_cast<size_t>(2 * MemoryConstants::pageSize) - physicalOffset, bo->getVirtualMappingSize());
    }

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenNullPhysicalOffsetsWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenAllocationIsCreatedWithoutOffsets) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u, 12u};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    EXPECT_TRUE(properties.physicalOffsets.empty());

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, gfxAllocation);
    EXPECT_EQ(0u, static_cast<DrmAllocation *>(gfxAllocation)->getBufferObjectToModify(0)->getPhysicalMemoryOffset());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenEmptyPhysicalOffsetsVectorWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenAllocationIsCreatedWithoutOffsets) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, gfxAllocation);
    EXPECT_EQ(0u, static_cast<DrmAllocation *>(gfxAllocation)->getBufferObjectToModify(0)->getPhysicalMemoryOffset());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenLeadingZeroPhysicalOffsetAndVmBindWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenAnyOffsetAccumulatesAcrossChunks) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u, MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, gfxAllocation);
    auto drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);

    EXPECT_EQ(0u, drmAllocation->getBufferObjectToModify(0)->getPhysicalMemoryOffset());
    EXPECT_EQ(MemoryConstants::pageSize, drmAllocation->getBufferObjectToModify(1)->getPhysicalMemoryOffset());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPhysicalOffsetsAndNoVmBindAndMultipleHandlesWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    drm->bindAvailable = false;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {MemoryConstants::pageSize, MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(0, drm->ioctlCnt.primeFdToHandle);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPhysicalOffsetNotSmallerThanObjectSizeWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(1, drm->ioctlCnt.primeFdToHandle);
    EXPECT_EQ(drm->ioctlCnt.primeFdToHandle.load(), drm->ioctlCnt.gemClose.load());
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenSecondChunkOffsetNotSmallerThanObjectSizeWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenEarlierChunkIsReleased) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u, 4 * MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(2, drm->ioctlCnt.primeFdToHandle);
    EXPECT_EQ(drm->ioctlCnt.primeFdToHandle.load(), drm->ioctlCnt.gemClose.load());
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenReusedBufferObjectAndSecondHandleFailingWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenReusedObjectIsReleasedWithoutSynchronousDestroy) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> firstHandles = {11u};
    AllocationProperties firstProperties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);

    auto firstAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(firstHandles, firstProperties, false, false, true, nullptr);
    ASSERT_NE(nullptr, firstAllocation);
    ASSERT_EQ(1u, memoryManager->peekSharedBosSize());

    memoryManager->unreferenceCalled = 0u;
    memoryManager->unreferenceParamsPassed.clear();
    drm->failOnSecondPrimeFdToHandle = true;

    std::vector<osHandle> handles = {11u, 12u};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    EXPECT_EQ(nullptr, gfxAllocation);
    ASSERT_EQ(1u, memoryManager->unreferenceCalled);
    EXPECT_EQ(static_cast<DrmAllocation *>(firstAllocation)->getBO(), memoryManager->unreferenceParamsPassed[0].bo);
    EXPECT_FALSE(memoryManager->unreferenceParamsPassed[0].synchronousDestroy);
    EXPECT_EQ(1u, memoryManager->peekSharedBosSize());

    memoryManager->freeGraphicsMemory(firstAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenImportedAllocationWhenFreeingGraphicsMemoryThenAllocationIsNotUnregistered) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, gfxAllocation);
    gfxAllocation->setIsImported();

    memoryManager->freeGraphicsMemory(gfxAllocation);

    EXPECT_EQ(0u, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(0u, memoryManager->getUsedLocalMemorySize(rootDeviceIndex));
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenWindowRelocationAndChunkWithoutOffsetWhenCreateHostAllocationFromMultipleSharedHandlesThenChunkIsMappedInPlace) {
    static uint8_t hostRangeBuffer[4 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    enableMmapWindowRelocation(drm);
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    resetCapturedMremap();
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u, MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);

    EXPECT_EQ(1u, capturedMremapCalls);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPatIndexProgrammingSupportedWhenCreateHostAllocationFromMultipleSharedHandlesThenPatIndexIsQueriedWithGmmOfEachBufferObject) {
    drm->vmBindPatIndexProgrammingSupported = true;
    installSystemMemoryInfo();
    constexpr size_t chunkSize = 2 * MemoryConstants::pageSize;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(chunkSize));
    setAnonymousMmapFunctions(*memoryManager);
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());
    mockClientContext->getPatIndexQueryCalled = 0u;

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);

    ASSERT_EQ(handles.size(), gfxAllocation->getNumGmms());
    for (auto handleId = 0u; handleId < gfxAllocation->getNumGmms(); handleId++) {
        auto gmm = gfxAllocation->getGmm(handleId);
        ASSERT_NE(nullptr, gmm);
        EXPECT_FALSE(gmm->isCompressionEnabled());
        EXPECT_EQ(chunkSize, gmm->gmmResourceInfo->getSizeAllocation());
    }
    EXPECT_EQ(handles.size(), mockClientContext->getPatIndexQueryCalled);
    EXPECT_EQ(gfxAllocation->getGmm(1)->gmmResourceInfo->peekGmmResourceInfo(), mockClientContext->passedResourceInfoForGetPatIndexQuery);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenWholeObjectMmapFailingWhenCreateHostAllocationFromMultipleSharedHandlesWithOffsetThenNullptrIsReturned) {
    static uint8_t hostRangeBuffer[4 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    enableMmapWindowRelocation(drm);
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    resetCapturedMremap();
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    memoryManager->mmapFunction = [](void *addr, size_t, int prot, int, int, off_t) noexcept -> void * {
        if ((addr == nullptr) && (prot == (PROT_READ | PROT_WRITE))) {
            return MAP_FAILED;
        }
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    EXPECT_EQ(nullptr, memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false));
    EXPECT_EQ(0u, capturedMremapCalls);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenMremapFailingWhenCreateHostAllocationFromMultipleSharedHandlesWithOffsetThenWholeObjectIsReleasedAndNullptrIsReturned) {
    static uint8_t hostRangeBuffer[4 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    enableMmapWindowRelocation(drm);
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    resetCapturedMremap();
    failCapturedMremap = true;
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    EXPECT_EQ(nullptr, memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false));
    EXPECT_EQ(1u, capturedMremapCalls);

    failCapturedMremap = false;
}

struct RangeChunkCpuMapRecorder {
    struct FileMap {
        int fd;
        off_t offset;
        size_t size;
        void *requestedAddress;
    };
    struct Remap {
        void *oldAddress;
        size_t size;
        void *newAddress;
    };
    static constexpr size_t maxEntries = 8u;
    static inline FileMap fileMaps[maxEntries] = {};
    static inline size_t fileMapCount = 0u;
    static inline Remap remaps[maxEntries] = {};
    static inline size_t remapCount = 0u;
    static inline int failingFd = -1;
    static inline uint8_t reservation[3 * MemoryConstants::pageSize] = {};
    static inline uint8_t temporaryMapping[2 * MemoryConstants::pageSize] = {};

    static void reset() {
        fileMapCount = 0u;
        remapCount = 0u;
        failingFd = -1;
    }

    static void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset) noexcept {
        if (fd < 0) {
            return reservation;
        }
        if (fileMapCount < maxEntries) {
            fileMaps[fileMapCount++] = {fd, offset, len, addr};
        }
        if (fd == failingFd) {
            return MAP_FAILED;
        }
        return addr ? addr : temporaryMapping;
    }

    static void *mremapFixed(void *oldAddress, size_t size, void *newAddress) noexcept {
        if (remapCount < maxEntries) {
            remaps[remapCount++] = {oldAddress, size, newAddress};
        }
        return newAddress;
    }

    static int munmap(void *, size_t) noexcept {
        return 0;
    }
};

template <typename DrmMockT>
void enableDmaBufMmapWithWindowRelocation(DrmMockT *drm) {
    auto ioctlHelper = std::make_unique<MockIoctlHelper>(*drm);
    ioctlHelper->isMmapWindowRelocationSupportedResult = true;
    ioctlHelper->isDmaBufMmapPreferredForImportedHostMemoryResult = true;
    drm->ioctlHelper = std::move(ioctlHelper);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenDmaBufMmapPreferredWhenCreateHostAllocationFromMultipleSharedHandlesThenEachChunkDmaBufIsMappedAtItsOffsetAndMovedIntoTheReservation) {
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    enableDmaBufMmapWithWindowRelocation(drm);
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    RangeChunkCpuMapRecorder::reset();
    memoryManager->mmapFunction = RangeChunkCpuMapRecorder::mmap;
    memoryManager->mremapFixedFunction = RangeChunkCpuMapRecorder::mremapFixed;
    memoryManager->munmapFunction = RangeChunkCpuMapRecorder::munmap;

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u, MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    const auto mmapOffsetCallsBefore = drm->ioctlCnt.gemMmapOffset.load();
    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);
    EXPECT_EQ(mmapOffsetCallsBefore, drm->ioctlCnt.gemMmapOffset.load());

    auto reservationBase = static_cast<void *>(RangeChunkCpuMapRecorder::reservation);
    ASSERT_EQ(2u, RangeChunkCpuMapRecorder::fileMapCount);
    EXPECT_EQ(11, RangeChunkCpuMapRecorder::fileMaps[0].fd);
    EXPECT_EQ(0, RangeChunkCpuMapRecorder::fileMaps[0].offset);
    EXPECT_EQ(2 * MemoryConstants::pageSize, RangeChunkCpuMapRecorder::fileMaps[0].size);
    EXPECT_EQ(nullptr, RangeChunkCpuMapRecorder::fileMaps[0].requestedAddress);
    EXPECT_EQ(12, RangeChunkCpuMapRecorder::fileMaps[1].fd);
    EXPECT_EQ(static_cast<off_t>(MemoryConstants::pageSize), RangeChunkCpuMapRecorder::fileMaps[1].offset);
    EXPECT_EQ(MemoryConstants::pageSize, RangeChunkCpuMapRecorder::fileMaps[1].size);
    EXPECT_EQ(nullptr, RangeChunkCpuMapRecorder::fileMaps[1].requestedAddress);
    ASSERT_EQ(2u, RangeChunkCpuMapRecorder::remapCount);
    EXPECT_EQ(reservationBase, RangeChunkCpuMapRecorder::remaps[0].newAddress);
    EXPECT_EQ(2 * MemoryConstants::pageSize, RangeChunkCpuMapRecorder::remaps[0].size);
    EXPECT_EQ(ptrOffset(reservationBase, 2 * MemoryConstants::pageSize), RangeChunkCpuMapRecorder::remaps[1].newAddress);
    EXPECT_EQ(MemoryConstants::pageSize, RangeChunkCpuMapRecorder::remaps[1].size);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenDmaBufMmapFailingForChunkWithOffsetWhenCreateHostAllocationFromMultipleSharedHandlesThenThatChunkFallsBackToDeviceMmapOffsetWindow) {
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    enableDmaBufMmapWithWindowRelocation(drm);
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    RangeChunkCpuMapRecorder::reset();
    RangeChunkCpuMapRecorder::failingFd = 12;
    memoryManager->mmapFunction = RangeChunkCpuMapRecorder::mmap;
    memoryManager->mremapFixedFunction = RangeChunkCpuMapRecorder::mremapFixed;
    memoryManager->munmapFunction = RangeChunkCpuMapRecorder::munmap;

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u, MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    const auto mmapOffsetCallsBefore = drm->ioctlCnt.gemMmapOffset.load();
    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);
    EXPECT_EQ(mmapOffsetCallsBefore + 1, drm->ioctlCnt.gemMmapOffset.load());

    ASSERT_EQ(3u, RangeChunkCpuMapRecorder::fileMapCount);
    EXPECT_EQ(12, RangeChunkCpuMapRecorder::fileMaps[1].fd);
    EXPECT_EQ(drm->getFileDescriptor(), RangeChunkCpuMapRecorder::fileMaps[2].fd);
    EXPECT_EQ(2 * MemoryConstants::pageSize, RangeChunkCpuMapRecorder::fileMaps[2].size);
    EXPECT_EQ(nullptr, RangeChunkCpuMapRecorder::fileMaps[2].requestedAddress);
    ASSERT_EQ(2u, RangeChunkCpuMapRecorder::remapCount);
    EXPECT_EQ(ptrOffset(static_cast<void *>(RangeChunkCpuMapRecorder::temporaryMapping), MemoryConstants::pageSize), RangeChunkCpuMapRecorder::remaps[1].oldAddress);
    EXPECT_EQ(ptrOffset(static_cast<void *>(RangeChunkCpuMapRecorder::reservation), 2 * MemoryConstants::pageSize), RangeChunkCpuMapRecorder::remaps[1].newAddress);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenDmaBufMmapFailingAndDeviceMmapOffsetRefusedWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    enableDmaBufMmapWithWindowRelocation(drm);
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    RangeChunkCpuMapRecorder::reset();
    RangeChunkCpuMapRecorder::failingFd = 11;
    drm->failOnMmapOffset = true;
    memoryManager->mmapFunction = RangeChunkCpuMapRecorder::mmap;
    memoryManager->mremapFixedFunction = RangeChunkCpuMapRecorder::mremapFixed;
    memoryManager->munmapFunction = RangeChunkCpuMapRecorder::munmap;

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    EXPECT_EQ(nullptr, memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false));
    ASSERT_EQ(1u, RangeChunkCpuMapRecorder::fileMapCount);
    EXPECT_EQ(11, RangeChunkCpuMapRecorder::fileMaps[0].fd);
    EXPECT_EQ(0u, RangeChunkCpuMapRecorder::remapCount);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPhysicalOffsetsAndVmBindWhenCreateHostAllocationFromMultipleSharedHandlesThenAllocationIsCreatedWithPerObjectOffset) {
    static uint8_t hostRangeBuffer[3 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    enableMmapWindowRelocation(drm);
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    const uint64_t physicalOffset = MemoryConstants::pageSize;
    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {physicalOffset, physicalOffset};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);
    auto drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);
    EXPECT_TRUE(drmAllocation->isUsmHostAllocation());
    auto bo0 = drmAllocation->getBufferObjectToModify(0);
    ASSERT_NE(nullptr, bo0);
    EXPECT_EQ(physicalOffset, bo0->getPhysicalMemoryOffset());
    EXPECT_EQ(static_cast<size_t>(2 * MemoryConstants::pageSize) - static_cast<size_t>(physicalOffset), bo0->getVirtualMappingSize());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenRetrieveMmapOffsetFailingWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    static uint8_t hostRangeBuffer[3 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    drm->failOnMmapOffset = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(1, drm->ioctlCnt.primeFdToHandle);
    EXPECT_EQ(drm->ioctlCnt.primeFdToHandle.load(), drm->ioctlCnt.gemClose.load());
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPhysicalOffsetsAndNoVmBindAndMultipleHandlesWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    drm->bindAvailable = false;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {MemoryConstants::pageSize, MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(0, drm->ioctlCnt.primeFdToHandle);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenNoMemoryInfoWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    drm->memoryInfo.reset(nullptr);

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenEmptyHandlesWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    std::vector<osHandle> handles = {};
    std::vector<uint64_t> physicalOffsets = {};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenFewerPhysicalOffsetsThanHandlesWhenCreateHostAllocationFromMultipleSharedHandlesThenRemainingHandlesUseZeroOffset) {
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);
    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenMmapFailingWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));
    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return MAP_FAILED;
    };

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u, 0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenSecondChunkMappingFailsWhenCreateHostAllocationFromMultipleSharedHandlesThenCleanupReleasesFirstChunkWithoutDeadlockAndNullptrIsReturned) {
    static uint8_t hostRangeBuffer[4 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    static uint32_t mappedChunkCalls = 0u;
    mappedChunkCalls = 0u;
    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        if (addr == nullptr) {
            return hostRangeBuffer;
        }
        if (++mappedChunkCalls == 2u) {
            return reinterpret_cast<void *>(~reinterpret_cast<uintptr_t>(addr));
        }
        return addr;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {0u, 0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(2u, mappedChunkCalls);
    EXPECT_EQ(2, drm->ioctlCnt.primeFdToHandle);
    EXPECT_EQ(drm->ioctlCnt.primeFdToHandle.load(), drm->ioctlCnt.gemClose.load());
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPrimeFdToHandleFailingWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    installSystemMemoryInfo();
    drm->failOnPrimeFdToHandle = true;

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenLseekReturningInvalidSizeWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(-1));

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(0, drm->ioctlCnt.primeFdToHandle);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPhysicalOffsetNotSmallerThanObjectSizeWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(MemoryConstants::pageSize));

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {MemoryConstants::pageSize};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    EXPECT_EQ(nullptr, gfxAllocation);
    EXPECT_EQ(0, drm->ioctlCnt.primeFdToHandle);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenNoVmBindAndSingleHandleWithOffsetWhenCreateHostAllocationFromMultipleSharedHandlesThenOffsetIsFoldedIntoReportedBase) {
    static uint8_t hostRangeBuffer[3 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = false;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    const uint64_t physicalOffset = MemoryConstants::pageSize;
    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {physicalOffset};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);
    EXPECT_EQ(reinterpret_cast<uint64_t>(hostRangeBuffer) + physicalOffset, gfxAllocation->getGpuAddress());
    auto bo0 = static_cast<DrmAllocation *>(gfxAllocation)->getBufferObjectToModify(0);
    ASSERT_NE(nullptr, bo0);
    EXPECT_EQ(0u, bo0->getPhysicalMemoryOffset());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenFewerPhysicalOffsetsThanHandlesWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenTrailingHandlesUseZeroOffset) {
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    const uint64_t physicalOffset = MemoryConstants::pageSize;
    std::vector<osHandle> handles = {11u, 12u};
    std::vector<uint64_t> physicalOffsets = {physicalOffset};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, gfxAllocation);
    auto drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);
    EXPECT_EQ(physicalOffset, drmAllocation->getBufferObjectToModify(0)->getPhysicalMemoryOffset());
    EXPECT_EQ(0u, drmAllocation->getBufferObjectToModify(1)->getPhysicalMemoryOffset());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenPrimeFdToHandleFailingAndDebugMessagesEnabledWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    DebugManagerStateRestore restore;
    debugManager.flags.PrintDebugMessages.set(true);
    drm->failOnPrimeFdToHandle = true;

    std::vector<osHandle> handles = {11u};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);

    StreamCapture capture;
    capture.captureStderr();
    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    capture.getCapturedStderr();
    EXPECT_EQ(nullptr, gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenNoVmBindAndSingleHandleWithOffsetWhenCreateGraphicsAllocationFromMultipleSharedHandlesThenOffsetIsFoldedIntoReportedBaseAndKeptOnBufferObject) {
    drm->bindAvailable = false;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    const uint64_t physicalOffset = MemoryConstants::pageSize;
    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {physicalOffset};
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, systemMemoryBitfield);
    properties.physicalOffsets = physicalOffsets;

    auto gfxAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, gfxAllocation);
    auto bo = static_cast<DrmAllocation *>(gfxAllocation)->getBufferObjectToModify(0);
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(physicalOffset, bo->getPhysicalMemoryOffset());
    EXPECT_EQ(static_cast<size_t>(2 * MemoryConstants::pageSize - physicalOffset), bo->getVirtualMappingSize());
    EXPECT_EQ(static_cast<size_t>(2 * MemoryConstants::pageSize), bo->peekUnmapSize());
    EXPECT_TRUE(gfxAllocation->isPartialObjectMapping());

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenNoVmBindAndNoOffsetWhenCreateHostAllocationFromMultipleSharedHandlesThenAllocationIsCreated) {
    static uint8_t hostRangeBuffer[3 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = false;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
    ASSERT_NE(nullptr, gfxAllocation);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST_F(DrmMemoryManagerMultipleSharedHandlesTest, givenReuseSharedAllocationWhenCreateHostAllocationFromMultipleSharedHandlesThenAllocationIsCreated) {
    static uint8_t hostRangeBuffer[3 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    installSystemMemoryInfo();
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    auto gfxAllocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, true);
    ASSERT_NE(nullptr, gfxAllocation);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

TEST(DrmMemoryManagerFreeGraphicsMemoryUnreferenceTest,
     givenCallToCreateSharedAllocationWithReuseSharedAllocationThenAllocationsSuccedAndAddressesAreTheSame) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    const uint32_t rootDeviceIndex = 0u;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]);
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
    auto allocation = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, allocation);

    auto allocation2 = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, allocation2);

    EXPECT_EQ(allocation->getGpuAddress(), allocation2->getGpuAddress());

    memoryManager.freeGraphicsMemory(allocation2);
    memoryManager.freeGraphicsMemory(allocation);
}

TEST(DrmMemoryManagerFreeGraphicsMemoryUnreferenceTest, givenDrmMemoryManagerAndFreeGraphicsMemoryIsCalledForSharedAllocationThenUnreferenceBufferObjectIsCalledWithSynchronousDestroySetToFalse) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    const uint32_t rootDeviceIndex = 0u;
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]);
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    executionEnvironment.rootDeviceEnvironments[0]->initGmm();
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    AllocationProperties properties(rootDeviceIndex, false, MemoryConstants::pageSize, AllocationType::sharedBuffer, false, {});
    auto allocation = memoryManager.createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, allocation);

    memoryManager.freeGraphicsMemory(allocation);

    EXPECT_EQ(1 + EngineLimits::maxHandleCount - 1, memoryManager.unreferenceCalled);
    EXPECT_FALSE(memoryManager.unreferenceParamsPassed[0].synchronousDestroy);
    for (size_t i = 1; i < EngineLimits::maxHandleCount - 1; ++i) {
        EXPECT_TRUE(memoryManager.unreferenceParamsPassed[i].synchronousDestroy);
    }
}

using DrmMemoryManagerHostIpcTrackingTest = DrmMemoryManagerWithLocalMemoryTest;

HWTEST_TEMPLATED_F(DrmMemoryManagerHostIpcTrackingTest, givenRegisteredImportedHostAllocationWhenFreedThenAccountingAndEvictionTrackingAreCleared) {
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemMmapOffset = 2;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);
    SVMAllocsManager svmAllocsManager(memoryManager);
    mock->outputHandle = 100;
    const auto usedMemoryBefore = memoryManager->getUsedSystemMemorySize();
    const auto trackedBefore = memoryManager->getSysMemAllocs().size();

    for (bool importedParameter : {false, true}) {
        SvmAllocationData importedAllocData(rootDeviceIndex);
        GraphicsAllocation *allocation = nullptr;
        auto ptr = memoryManager->importFdHandle(device, &svmAllocsManager, 123, AllocationType::bufferHostMemory,
                                                 true, nullptr, &allocation, importedAllocData, false, false, 0u);
        ASSERT_NE(nullptr, ptr);
        ASSERT_NE(nullptr, allocation);
        EXPECT_TRUE(allocation->getIsImported());
        const auto &trackedAllocations = memoryManager->getSysMemAllocs();
        EXPECT_NE(trackedAllocations.end(), std::find(trackedAllocations.begin(), trackedAllocations.end(), allocation));
        EXPECT_EQ(trackedBefore + 1, trackedAllocations.size());
        EXPECT_EQ(usedMemoryBefore + allocation->getUnderlyingBufferSize(), memoryManager->getUsedSystemMemorySize());

        EXPECT_EQ(nullptr, svmAllocsManager.getSVMAlloc(ptr));
        EXPECT_EQ(InternalMemoryType::hostUnifiedMemory, importedAllocData.memoryType);
        EXPECT_TRUE(importedAllocData.isImportedAllocation);
        memoryManager->freeGraphicsMemory(allocation, importedParameter);

        EXPECT_EQ(trackedBefore, memoryManager->getSysMemAllocs().size());
        EXPECT_EQ(usedMemoryBefore, memoryManager->getUsedSystemMemorySize());
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerHostIpcTrackingTest, givenRegisteredHostAllocationWithoutImportedFlagWhenFreedAsImportedThenAccountingAndEvictionTrackingAreCleared) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, 1);
    properties.useMmapObject = true;
    mock->outputHandle = 100;
    const auto usedMemoryBefore = memoryManager->getUsedSystemMemorySize();
    const auto trackedBefore = memoryManager->getSysMemAllocs().size();
    const auto unregisterBefore = memoryManager->unregisterAllocationCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(123, properties, nullptr, false, true);
    ASSERT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->getIsImported());
    EXPECT_EQ(trackedBefore + 1, memoryManager->getSysMemAllocs().size());
    EXPECT_GT(memoryManager->getUsedSystemMemorySize(), usedMemoryBefore);

    memoryManager->freeGraphicsMemory(allocation, true);

    EXPECT_EQ(unregisterBefore + 1, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(trackedBefore, memoryManager->getSysMemAllocs().size());
    EXPECT_EQ(usedMemoryBefore, memoryManager->getUsedSystemMemorySize());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerHostIpcTrackingTest, givenUnregisteredImportedDeviceAllocationWhenFreedThenAccountingIsUnchanged) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
    mock->outputHandle = 100;
    const auto usedMemoryBefore = memoryManager->getUsedSystemMemorySize();
    const auto trackedBefore = memoryManager->getSysMemAllocs().size();
    const auto unregisterBefore = memoryManager->unregisterAllocationCalled;
    MemoryManager::OsHandleData handleData{123u};
    auto allocation = memoryManager->createGraphicsAllocationFromSharedHandle(handleData, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, allocation);
    allocation->setIsImported();
    allocation->setSharedHandle(Sharing::nonSharedResource);

    memoryManager->freeGraphicsMemory(allocation, true);

    EXPECT_EQ(trackedBefore, memoryManager->getSysMemAllocs().size());
    EXPECT_EQ(usedMemoryBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(unregisterBefore, memoryManager->unregisterAllocationCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerHostIpcTrackingTest, givenConsumeFdTrueAndMappedPtrWhenRegisterSysMemAllocFailsThenNullptrReturnedAndBoUnreferenced) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemClose = 1;

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    int testFd = 123;
    void *testMappedPtr = reinterpret_cast<void *>(0x12345000);

    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;
    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unreferenceBefore = memoryManager->unreferenceCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, testMappedPtr, false, true);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd, SysCalls::closeFuncArgPassed);
    EXPECT_GT(memoryManager->unreferenceCalled, unreferenceBefore);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerHostIpcTrackingTest, givenConsumeFdTrueAndNoBooMmapWhenRegisterSysMemAllocFailsThenNullptrReturnedAndAccountingConsistent) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    int testFd = 123;

    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = false;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;
    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unregisterBefore = memoryManager->unregisterAllocationCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, true);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(unregisterBefore, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(0u, memoryManager->callsToCloseSharedHandle);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerHostIpcTrackingTest, givenNewBoCreationWhenRegisterSysMemAllocFailsThenNullptrReturnedAndAccountingConsistent) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);
    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd = 123;

    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    installMockedMemoryInfo(*mock);

    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unregisterBefore = memoryManager->unregisterAllocationCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, true);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(unregisterBefore, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(0u, memoryManager->callsToCloseSharedHandle);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerHostIpcTrackingTest, givenConsumeFdTrueAndReuseSharedAllocationWhenRegisterSysMemAllocFailsThenNullptrReturnedAndAccountingConsistent) {
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 1;

    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd1 = 123;
    int testFd2 = 456;

    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    installMockedMemoryInfo(*mock);

    auto allocation1 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd1, properties, nullptr, false, false);
    ASSERT_NE(allocation1, nullptr);

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unregisterBefore = memoryManager->unregisterAllocationCalled;

    auto allocation2 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd2, properties, nullptr, true, true);

    EXPECT_EQ(allocation2, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd2, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(unregisterBefore, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(0u, memoryManager->callsToCloseSharedHandle);

    memoryManager->freeGraphicsMemory(allocation1);
}

struct DrmMemoryManagerMultipleSharedHandlesFailureInjectionTest : public MemoryManagementFixture, public ::testing::Test {
    void SetUp() override {
        MemoryManagementFixture::setUp();
        executionEnvironment = std::make_unique<MockExecutionEnvironment>(defaultHwInfo.get());
        auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
        rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
        drm = DrmMockCustom::create(rootDeviceEnvironment).release();
        rootDeviceEnvironment.osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
        rootDeviceEnvironment.memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
        rootDeviceEnvironment.initGmm();
        memoryManager = new TestedDrmMemoryManager(*executionEnvironment);
        executionEnvironment->memoryManager.reset(memoryManager);
        drm->outputHandle = 2u;
        std::vector<MemoryRegion> regionInfo(1);
        regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
        drm->memoryInfo.reset(new MemoryInfo(regionInfo, *drm));
        drm->memoryInfoQueried = true;
    }

    void TearDown() override {
        executionEnvironment.reset();
        MemoryManagementFixture::tearDown();
    }

    const uint32_t rootDeviceIndex = 0u;
    DrmMockCustom *drm = nullptr;
    TestedDrmMemoryManager *memoryManager = nullptr;
    std::unique_ptr<MockExecutionEnvironment> executionEnvironment;
};

TEST_F(DrmMemoryManagerMultipleSharedHandlesFailureInjectionTest, givenBufferObjectAllocationFailingWhenCreateHostAllocationFromMultipleSharedHandlesThenNullptrIsReturned) {
    static uint8_t hostRangeBuffer[3 * MemoryConstants::pageSize] = {};
    drm->bindAvailable = true;
    VariableBackup<off_t> lseekBackup(&SysCalls::lseekReturn, static_cast<off_t>(2 * MemoryConstants::pageSize));

    memoryManager->mmapFunction = [](void *addr, size_t, int, int, int, off_t) noexcept -> void * {
        return addr ? addr : hostRangeBuffer;
    };
    memoryManager->munmapFunction = [](void *, size_t) noexcept -> int { return 0; };

    std::vector<osHandle> handles = {11u};
    std::vector<uint64_t> physicalOffsets = {0u};
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::bufferHostMemory, systemMemoryBitfield);

    InjectedFunction method = [&](size_t failureIndex) {
        auto allocation = memoryManager->createHostAllocationFromMultipleSharedHandles(handles, properties, physicalOffsets, false);
        if (allocation != nullptr) {
            memoryManager->freeGraphicsMemory(allocation);
        }
    };
    injectFailures(method);
}

struct MockIoctlHelperPrelimResourceRegistration : public IoctlHelperPrelim20 {
  public:
    using IoctlHelperPrelim20::classHandles;

    MockIoctlHelperPrelimResourceRegistration(Drm &drm) : IoctlHelperPrelim20(drm) {}

    ADDMETHOD_CONST_NOBASE(isDeferBackingEnabledForAllocation, bool, false, (size_t allocationSize, AllocationType allocationType));
};

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledWhenAllocationTypeShouldBeRegisteredThenBoHasBindExtHandleAdded) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());

    {
        MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
        MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugContextSaveArea, MemoryPool::system4KBPages);
        allocation.bufferObjects[0] = &bo;
        allocation.registerBOBindExtHandle(&drm);
        EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);
        EXPECT_EQ(DrmResourceClass::contextSaveArea, drm.registeredClass);
    }
    drm.registeredClass = DrmResourceClass::maxSize;

    {
        MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
        MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugSbaTrackingBuffer, MemoryPool::system4KBPages);
        allocation.bufferObjects[0] = &bo;
        allocation.registerBOBindExtHandle(&drm);
        EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);
        EXPECT_EQ(DrmResourceClass::sbaTrackingBuffer, drm.registeredClass);
    }
    drm.registeredClass = DrmResourceClass::maxSize;

    {
        MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
        MockDrmAllocation allocation(rootDeviceIndex, AllocationType::kernelIsa, MemoryPool::system4KBPages);
        allocation.bufferObjects[0] = &bo;
        allocation.registerBOBindExtHandle(&drm);
        EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);
        EXPECT_EQ(DrmResourceClass::isa, drm.registeredClass);
    }
    drm.registeredClass = DrmResourceClass::maxSize;

    {
        MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
        MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugModuleArea, MemoryPool::system4KBPages);
        allocation.bufferObjects[0] = &bo;
        allocation.registerBOBindExtHandle(&drm);
        EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);
        EXPECT_EQ(DrmResourceClass::moduleHeapDebugArea, drm.registeredClass);
    }

    drm.registeredClass = DrmResourceClass::maxSize;

    {
        MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
        MockDrmAllocation allocation(rootDeviceIndex, AllocationType::bufferHostMemory, MemoryPool::system4KBPages);
        allocation.bufferObjects[0] = &bo;
        allocation.registerBOBindExtHandle(&drm);
        EXPECT_EQ(0u, bo.bindExtHandles.size());
        EXPECT_EQ(DrmResourceClass::maxSize, drm.registeredClass);
    }
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledWhenAllocationTypeShouldNotBeRegisteredThenNoBindHandleCreated) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    drm.registeredClass = DrmResourceClass::maxSize;
    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());

    {
        MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
        MockDrmAllocation allocation(rootDeviceIndex, AllocationType::kernelIsaInternal, MemoryPool::system4KBPages);
        allocation.bufferObjects[0] = &bo;
        allocation.registerBOBindExtHandle(&drm);
        EXPECT_EQ(0u, bo.bindExtHandles.size());
    }
    EXPECT_EQ(DrmResourceClass::maxSize, drm.registeredClass);
}

TEST_F(DrmAllocationTests, givenResourceRegistrationNotEnabledWhenRegisteringBindExtHandleThenHandleIsNotAddedToBo) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);
    EXPECT_EQ(0u, ioctlHelper->classHandles.size());
    drm.ioctlHelper.reset(ioctlHelper.release());

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugContextSaveArea, MemoryPool::system4KBPages);
    allocation.bufferObjects[0] = &bo;
    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(0u, bo.bindExtHandles.size());
    EXPECT_EQ(DrmResourceClass::maxSize, drm.registeredClass);
}

TEST(DrmMemoryManager, givenTrackedAllocationTypeAndDebuggingDisabledWhenAllocatingThenRegisterBoBindExtHandleIsNotCalled) {
    const uint32_t rootDeviceIndex = 0u;
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->initGmm();
    executionEnvironment->setDebuggingMode(DebuggingMode::disabled);

    auto mockDrm = new DrmMockResources(*executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mockDrm));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    EXPECT_FALSE(mockDrm->resourceRegistrationEnabled());

    mockDrm->registeredDataSize = 0;

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugContextSaveArea, MemoryPool::system4KBPages);

    memoryManager->registerAllocationInOs(&allocation);

    EXPECT_FALSE(allocation.registerBOBindExtHandleCalled);
    EXPECT_EQ(DrmResourceClass::maxSize, mockDrm->registeredClass);
}

TEST(DrmMemoryManager, givenResourceRegistrationEnabledAndAllocTypeToCaptureWhenRegisteringAllocationInOsThenItIsMarkedForCapture) {
    const uint32_t rootDeviceIndex = 0u;
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->setDebuggingMode(DebuggingMode::online);

    auto mockDrm = new DrmMockResources(*executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mockDrm));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    // mock resource registration enabling by storing class handles
    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(*mockDrm);
    ioctlHelper->classHandles.push_back(1);
    mockDrm->ioctlHelper.reset(ioctlHelper.release());

    MockBufferObject bo(rootDeviceIndex, mockDrm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::scratchSurface, MemoryPool::system4KBPages);
    allocation.bufferObjects[0] = &bo;
    memoryManager->registerAllocationInOs(&allocation);

    EXPECT_TRUE(allocation.markedForCapture);

    MockDrmAllocation allocation2(rootDeviceIndex, AllocationType::buffer, MemoryPool::system4KBPages);
    allocation2.bufferObjects[0] = &bo;
    memoryManager->registerAllocationInOs(&allocation2);

    EXPECT_FALSE(allocation2.markedForCapture);
}

TEST(DrmMemoryManager, givenResourceRegistrationEnabledWhenRegisteringAllocationInOsTwiceThenVerifyIdempotentBehavior) {
    const uint32_t rootDeviceIndex = 0u;
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->setDebuggingMode(DebuggingMode::online);

    auto mockDrm = new DrmMockResources(*executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mockDrm));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(*mockDrm);
    ioctlHelper->classHandles.push_back(1);
    mockDrm->ioctlHelper.reset(ioctlHelper.release());

    MockBufferObject bo(rootDeviceIndex, mockDrm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugContextSaveArea, MemoryPool::system4KBPages);
    allocation.bufferObjects[0] = &bo;

    memoryManager->registerAllocationInOs(&allocation);
    auto bindHandlesSize = bo.bindExtHandles.size();
    EXPECT_EQ(1u, bindHandlesSize);

    memoryManager->registerAllocationInOs(&allocation);
    EXPECT_EQ(bindHandlesSize, bo.bindExtHandles.size());
}

TEST(DrmMemoryManager, givenTrackedAllocationTypeWhenAllocatingThenAllocationIsRegistered) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->setDebuggingMode(DebuggingMode::online);

    auto mockDrm = new DrmMockResources(*executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mockDrm));
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(*mockDrm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    mockDrm->ioctlHelper.reset(ioctlHelper.release());

    EXPECT_TRUE(mockDrm->resourceRegistrationEnabled());

    NEO::AllocationProperties properties{0, true, MemoryConstants::pageSize,
                                         NEO::AllocationType::debugSbaTrackingBuffer,
                                         false, 1};

    properties.gpuAddress = 0x20000;
    auto sbaAllocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);
    EXPECT_EQ(DrmResourceClass::sbaTrackingBuffer, mockDrm->registeredClass);

    EXPECT_EQ(sizeof(uint64_t), mockDrm->registeredDataSize);
    uint64_t *data = reinterpret_cast<uint64_t *>(mockDrm->registeredData);
    EXPECT_EQ(properties.gpuAddress, *data);

    memoryManager->freeGraphicsMemory(sbaAllocation);
}

TEST(DrmMemoryManager, givenTrackedAllocationTypeWhenFreeingThenRegisteredHandlesAreUnregistered) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->setDebuggingMode(DebuggingMode::online);

    auto mockDrm = new DrmMockResources(*executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mockDrm));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(*mockDrm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    mockDrm->ioctlHelper.reset(ioctlHelper.release());

    EXPECT_TRUE(mockDrm->resourceRegistrationEnabled());

    NEO::AllocationProperties properties{0, true, MemoryConstants::pageSize,
                                         NEO::AllocationType::debugSbaTrackingBuffer,
                                         false, 1};

    properties.gpuAddress = 0x20000;
    auto sbaAllocation = memoryManager->allocateGraphicsMemoryWithProperties(properties);

    EXPECT_EQ(0u, mockDrm->unregisterCalledCount);

    memoryManager->freeGraphicsMemory(sbaAllocation);

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, mockDrm->unregisteredHandle);
    EXPECT_EQ(1u, mockDrm->unregisterCalledCount);
}

TEST(DrmMemoryManager, givenEnabledResourceRegistrationWhenSshIsAllocatedThenItIsMarkedForCapture) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceRunAloneContext.set(0);
    auto executionEnvironment = new MockExecutionEnvironment();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->setDebuggingMode(DebuggingMode::online);

    auto mockDrm = new DrmMockResources(*executionEnvironment->rootDeviceEnvironments[0]);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(mockDrm));
    executionEnvironment->rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*mockDrm, 0u, false);
    executionEnvironment->memoryManager = std::make_unique<TestedDrmMemoryManager>(false, false, false, *executionEnvironment);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(*mockDrm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    mockDrm->ioctlHelper.reset(ioctlHelper.release());
    EXPECT_TRUE(mockDrm->resourceRegistrationEnabled());

    auto device = std::unique_ptr<MockDevice>(MockDevice::create<MockDevice>(executionEnvironment, 0));

    CommandContainer cmdContainer;
    cmdContainer.initialize(device.get(), nullptr, HeapSize::getDefaultHeapSize(IndirectHeapType::surfaceState), true, false);

    auto *ssh = cmdContainer.getIndirectHeap(NEO::HeapType::surfaceState);
    auto bo = static_cast<DrmAllocation *>(ssh->getGraphicsAllocation())->getBO();

    ASSERT_NE(nullptr, bo);
    EXPECT_TRUE(bo->isMarkedForCapture());
}

TEST(DrmMemoryManager, givenNullBoWhenRegisteringBindExtHandleThenEarlyReturn) {
    const uint32_t rootDeviceIndex = 0u;
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();

    auto mockDrm = std::make_unique<DrmMockResources>(*executionEnvironment->rootDeviceEnvironments[0]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(*mockDrm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    mockDrm->ioctlHelper.reset(ioctlHelper.release());

    EXPECT_TRUE(mockDrm->resourceRegistrationEnabled());

    MockDrmAllocation gfxAllocation(rootDeviceIndex, AllocationType::debugSbaTrackingBuffer, MemoryPool::memoryNull);

    gfxAllocation.registerBOBindExtHandle(mockDrm.get());
    EXPECT_EQ(1u, gfxAllocation.registeredBoBindHandles.size());
    gfxAllocation.freeRegisteredBOBindExtHandles(mockDrm.get());
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledWhenAllocationIsRegisteredThenBosAreMarkedForCaptureAndRequireImmediateBinding) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    // mock resource registration enabling by storing class handles
    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    ioctlHelper->classHandles.push_back(1);
    drm.ioctlHelper.reset(ioctlHelper.release());

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugContextSaveArea, MemoryPool::system4KBPages);
    allocation.bufferObjects[0] = &bo;
    allocation.registerBOBindExtHandle(&drm);

    EXPECT_TRUE(bo.isMarkedForCapture());
    EXPECT_TRUE(bo.isImmediateBindingRequired());
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledAndTileInstancedIsaWhenIsaIsRegisteredThenCookieIsAddedToBoHandle) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());
    drm.registeredClass = DrmResourceClass::maxSize;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::kernelIsa, MemoryPool::localMemory);
    allocation.storageInfo.tileInstanced = true;
    allocation.bufferObjects[0] = &bo;
    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(2u, bo.bindExtHandles.size());

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);
    EXPECT_EQ(drm.currentCookie - 1, bo.bindExtHandles[1]);

    allocation.freeRegisteredBOBindExtHandles(&drm);
    EXPECT_EQ(2u, drm.unregisterCalledCount);
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledAndSingleInstanceIsaWhenIsaIsRegisteredThenCookieIsNotAddedToBoHandle) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());
    drm.registeredClass = DrmResourceClass::maxSize;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::kernelIsa, MemoryPool::system4KBPages);
    allocation.bufferObjects[0] = &bo;
    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(1u, bo.bindExtHandles.size());

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);

    allocation.freeRegisteredBOBindExtHandles(&drm);
    EXPECT_EQ(1u, drm.unregisterCalledCount);
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledWhenIsaIsRegisteredThenDeviceBitfieldIsPassedAsPayload) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());
    drm.registeredClass = DrmResourceClass::maxSize;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::kernelIsa, MemoryPool::localMemory);
    allocation.storageInfo.subDeviceBitfield = 1 << 3;
    allocation.bufferObjects[0] = &bo;
    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(1u, bo.bindExtHandles.size());

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);

    EXPECT_EQ(sizeof(uint32_t), drm.registeredDataSize);
    uint32_t *data = reinterpret_cast<uint32_t *>(drm.registeredData);
    EXPECT_EQ(static_cast<uint32_t>(allocation.storageInfo.subDeviceBitfield.to_ulong()), *data);
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledAndSubDeviceBitfieldSetWhenSbaTrackingBufferIsRegisteredThenDeviceContextIdIsPassedAsPayload) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());
    drm.registeredClass = DrmResourceClass::maxSize;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugSbaTrackingBuffer, MemoryPool::localMemory);
    allocation.storageInfo.tileInstanced = false;
    allocation.storageInfo.subDeviceBitfield = 0b0010;
    allocation.bufferObjects[0] = &bo;

    MockOsContextLinux::contextIdForOfflineDump.store(0u);
    MockOsContextLinux osContext(drm, 0, 0u, EngineDescriptorHelper::getDefaultDescriptor(DeviceBitfield{0b11}));
    allocation.setOsContext(&osContext);

    const auto processId = 0xABCEDF;
    uint64_t offlineDumpContextId = static_cast<uint64_t>(processId) << 32 | static_cast<uint64_t>(1u);

    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(2u, bo.bindExtHandles.size());

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);

    uint64_t *data = reinterpret_cast<uint64_t *>(drm.registeredData);
    EXPECT_EQ(offlineDumpContextId, *data);
    EXPECT_EQ(DrmResourceClass::contextID, drm.registeredClass);

    allocation.freeRegisteredBOBindExtHandles(&drm);
    EXPECT_EQ(2u, drm.unregisterCalledCount);
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledAndSubDeviceBitfieldNotSetWhenSbaTrackingBufferIsRegisteredThenContextIdIsTakenFromDevice0AndPassedAsPayload) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());
    drm.registeredClass = DrmResourceClass::maxSize;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugSbaTrackingBuffer, MemoryPool::localMemory);
    allocation.storageInfo.tileInstanced = false;
    allocation.bufferObjects[0] = &bo;

    MockOsContextLinux::contextIdForOfflineDump.store(3u);
    MockOsContextLinux osContext(drm, 0, 0u, EngineDescriptorHelper::getDefaultDescriptor());
    allocation.setOsContext(&osContext);

    const auto processId = 0xABCEDF;
    uint64_t offlineDumpContextId = static_cast<uint64_t>(processId) << 32 | static_cast<uint64_t>(3u);

    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(2u, bo.bindExtHandles.size());

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);

    uint64_t *data = reinterpret_cast<uint64_t *>(drm.registeredData);
    EXPECT_EQ(offlineDumpContextId, *data);
    EXPECT_EQ(DrmResourceClass::contextID, drm.registeredClass);

    allocation.freeRegisteredBOBindExtHandles(&drm);
    EXPECT_EQ(2u, drm.unregisterCalledCount);
}

TEST_F(DrmAllocationTests, givenTwoBufferObjectsAndTileInstancedSbaAndSubDeviceBitfieldWhenSbaTrackingBufferIsRegisteredThenContextIdIsTakenFromBufferObjectIndexAndPassedAsPayload) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());
    drm.registeredClass = DrmResourceClass::maxSize;

    MockBufferObject bo0(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockBufferObject bo1(rootDeviceIndex, &drm, 3, 0, 0, 1);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugSbaTrackingBuffer, MemoryPool::localMemory);
    allocation.storageInfo.subDeviceBitfield = 0b0011;
    allocation.storageInfo.tileInstanced = true;
    allocation.bufferObjects[0] = &bo0;
    allocation.bufferObjects[1] = &bo1;

    MockOsContextLinux::contextIdForOfflineDump.store(5u);
    MockOsContextLinux osContext(drm, 0, 0u, EngineDescriptorHelper::getDefaultDescriptor(DeviceBitfield{0b0011}));
    allocation.setOsContext(&osContext);

    const auto processId = 0xABCEDF;
    uint64_t offlineDumpContextIdBo1 = static_cast<uint64_t>(processId) << 32 | static_cast<uint64_t>(6u);

    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(2u, bo0.bindExtHandles.size());
    EXPECT_EQ(2u, bo1.bindExtHandles.size());

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo0.bindExtHandles[0]);
    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo1.bindExtHandles[0]);

    uint64_t *dataBo1 = reinterpret_cast<uint64_t *>(drm.registeredData);
    EXPECT_EQ(offlineDumpContextIdBo1, *dataBo1);

    allocation.freeRegisteredBOBindExtHandles(&drm);
    EXPECT_EQ(3u, drm.unregisterCalledCount);
}

TEST_F(DrmAllocationTests, givenResourceRegistrationEnabledWhenSbaTrackingBufferIsRegisteredWithoutOsContextThenHandleIsNotAddedToBO) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    auto ioctlHelper = std::make_unique<MockIoctlHelperPrelimResourceRegistration>(drm);

    for (uint32_t i = 3; i < 3 + static_cast<uint32_t>(DrmResourceClass::maxSize); i++) {
        ioctlHelper->classHandles.push_back(i);
    }
    drm.ioctlHelper.reset(ioctlHelper.release());
    drm.registeredClass = DrmResourceClass::maxSize;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::debugSbaTrackingBuffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;

    allocation.registerBOBindExtHandle(&drm);
    EXPECT_EQ(1u, bo.bindExtHandles.size());

    EXPECT_EQ(DrmMockResources::registerResourceReturnHandle, bo.bindExtHandles[0]);

    allocation.freeRegisteredBOBindExtHandles(&drm);
    EXPECT_EQ(1u, drm.unregisterCalledCount);
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenSetCacheRegionIsCalledForDefaultRegionThenReturnTrue) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_TRUE(allocation.setCacheRegion(&drm, CacheRegion::defaultRegion));
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenCacheInfoIsNotAvailableThenCacheRegionIsNotSet) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_FALSE(allocation.setCacheRegion(&drm, CacheRegion::region1));
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenDefaultCacheInfoIsAvailableThenCacheRegionIsNotSet) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.setupCacheInfo(*defaultHwInfo.get());

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_FALSE(allocation.setCacheRegion(&drm, CacheRegion::region1));
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenCacheRegionIsNotSetThenReturnFalse) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    CacheReservationParameters l2CacheParameters{};
    CacheReservationParameters l3CacheParameters{};
    l3CacheParameters.maxSize = 32 * MemoryConstants::kiloByte;
    l3CacheParameters.maxNumRegions = 2;
    l3CacheParameters.maxNumWays = 32;
    drm.cacheInfo.reset(new MockCacheInfo(*drm.getIoctlHelper(), l2CacheParameters, l3CacheParameters));

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_FALSE(allocation.setCacheAdvice(&drm, 1024, CacheRegion::none, false));
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenCacheRegionIsSetSuccessfullyThenReturnTrue) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.queryAndSetVmBindPatIndexProgrammingSupport();

    CacheReservationParameters l2CacheParameters{};
    CacheReservationParameters l3CacheParameters{};
    l3CacheParameters.maxSize = 32 * MemoryConstants::kiloByte;
    l3CacheParameters.maxNumRegions = 2;
    l3CacheParameters.maxNumWays = 32;
    drm.cacheInfo.reset(new MockCacheInfo(*drm.getIoctlHelper(), l2CacheParameters, l3CacheParameters));

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    const auto &hwInfo = *executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();

    if ((hwInfo.caps.numCacheRegions == 0) &&
        productHelper.isVmBindPatIndexProgrammingSupported()) {
        EXPECT_ANY_THROW(allocation.setCacheAdvice(&drm, 1024, CacheRegion::region1, false));
    } else {
        EXPECT_TRUE(allocation.setCacheAdvice(&drm, 1024, CacheRegion::region1, false));
    }
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenCacheRegionIsSetSuccessfullyThenSetRegionInBufferObject) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.queryAndSetVmBindPatIndexProgrammingSupport();

    CacheReservationParameters l2CacheParameters{};
    CacheReservationParameters l3CacheParameters{};
    l3CacheParameters.maxSize = 32 * MemoryConstants::kiloByte;
    l3CacheParameters.maxNumRegions = 2;
    l3CacheParameters.maxNumWays = 32;
    drm.cacheInfo.reset(new MockCacheInfo(*drm.getIoctlHelper(), l2CacheParameters, l3CacheParameters));

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;

    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    const auto &hwInfo = *executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();

    if ((hwInfo.caps.numCacheRegions == 0) &&
        productHelper.isVmBindPatIndexProgrammingSupported()) {
        EXPECT_ANY_THROW(allocation.setCacheAdvice(&drm, 1024, CacheRegion::region1, false));
    } else {
        EXPECT_TRUE(allocation.setCacheAdvice(&drm, 1024, CacheRegion::region1, false));

        for (auto bo : allocation.bufferObjects) {
            if (bo != nullptr) {
                EXPECT_EQ(CacheRegion::region1, bo->peekCacheRegion());
            }
        }
    }
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenBufferObjectIsCreatedThenApplyDefaultCachePolicy) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;

    for (auto bo : allocation.bufferObjects) {
        if (bo != nullptr) {
            EXPECT_EQ(CachePolicy::writeBack, bo->peekCachePolicy());
        }
    }
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenSetCachePolicyIsCalledThenUpdatePolicyInBufferObject) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;

    allocation.setCachePolicy(CachePolicy::uncached);

    for (auto bo : allocation.bufferObjects) {
        if (bo != nullptr) {
            EXPECT_EQ(CachePolicy::uncached, bo->peekCachePolicy());
        }
    }
}

TEST_F(DrmAllocationTests, givenDrmAllocationWhenSetMemAdviseWithCachePolicyIsCalledThenUpdatePolicyInBufferObject) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;

    EXPECT_EQ(CachePolicy::writeBack, bo.peekCachePolicy());

    MemAdviseFlags memAdviseFlags{};
    EXPECT_TRUE(memAdviseFlags.cachedMemory);

    for (auto cached : {true, false, true}) {
        memAdviseFlags.cachedMemory = cached;

        EXPECT_TRUE(allocation.setMemAdvise(&drm, memAdviseFlags));

        EXPECT_EQ(cached ? CachePolicy::writeBack : CachePolicy::uncached, bo.peekCachePolicy());

        EXPECT_EQ(memAdviseFlags.allFlags, allocation.getMemAdviseFlags().allFlags);
    }
}

TEST_F(DrmAllocationTests, givenForceCoherentTrueWhenUncachedThenCacheableIsForcedTrue) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(1);

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());

    drm.getPatIndex(nullptr, AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::writeBack, false, true, true);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
}

TEST_F(DrmAllocationTests, givenL3FlushAfterPostSyncSupportWhenGettingPatForCoherentUserptrThenSelectUsageAccordingTo2WayCoherencySupport) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(-1);

    const uint32_t rootDeviceIndex = 0u;
    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex];
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->isL3FlushAfterPostSyncSupportedResult = true;
    rootDeviceEnvironment.productHelper = std::move(mockProductHelper);

    auto mockReleaseHelper = std::make_unique<MockReleaseHelper>();
    auto mockReleaseHelperPtr = mockReleaseHelper.get();
    rootDeviceEnvironment.releaseHelper = std::move(mockReleaseHelper);

    DrmMock drm(rootDeviceEnvironment);
    drm.vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment.getGmmClientContext());

    for (const bool is2WayCoherentPatSupported : {false, true}) {
        mockReleaseHelperPtr->isAppTransientCoherentPatRequiredResult = !is2WayCoherentPatSupported;
        mockClientContext->passedUsageTypeForGetPatIndexQuery.reset();

        const auto patIndex = drm.getPatIndex(nullptr, AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::writeBack, false, true, true);

        const auto expectedUsage = is2WayCoherentPatSupported
                                       ? GMM_RESOURCE_USAGE_FINE_GRAINED_COHERENT
                                       : GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER;
        ASSERT_TRUE(mockClientContext->passedUsageTypeForGetPatIndexQuery.has_value());
        EXPECT_EQ(expectedUsage, mockClientContext->passedUsageTypeForGetPatIndexQuery.value());
        EXPECT_EQ(is2WayCoherentPatSupported ? MockGmmClientContextBase::MockPatIndex::twoWayCoherent : MockGmmClientContextBase::MockPatIndex::cached, patIndex);
    }
}

TEST_F(DrmAllocationTests, givenBufferGmmCreatedFromPatIndexInputsWhenGettingPatIndexWithItThenQueryArgumentsAndPatIndexAreSameAsWithoutGmm) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(-1);

    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->isL3FlushAfterPostSyncSupportedResult = true;
    rootDeviceEnvironment.productHelper = std::move(mockProductHelper);
    auto mockReleaseHelper = std::make_unique<MockReleaseHelper>();
    mockReleaseHelper->isAppTransientCoherentPatRequiredResult = false;
    rootDeviceEnvironment.releaseHelper = std::move(mockReleaseHelper);

    DrmMock drm(rootDeviceEnvironment);
    drm.vmBindPatIndexProgrammingSupported = true;
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment.getGmmClientContext());

    for (const auto allocationType : {AllocationType::buffer, AllocationType::bufferHostMemory, AllocationType::externalHostPtr}) {
        for (const auto cachePolicy : {CachePolicy::writeBack, CachePolicy::uncached}) {
            for (const bool isSystemMemory : {false, true}) {
                const auto patIndexWithoutGmm = drm.getPatIndex(nullptr, allocationType, CacheRegion::defaultRegion, cachePolicy, false, isSystemMemory, false);
                ASSERT_TRUE(mockClientContext->passedUsageTypeForGetPatIndexQuery.has_value());
                const auto usageWithoutGmm = mockClientContext->passedUsageTypeForGetPatIndexQuery.value();
                const bool compressedWithoutGmm = mockClientContext->passedCompressedSettingForGetPatIndexQuery;
                const bool cacheableWithoutGmm = mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery;

                auto gmm = drm.createBufferGmm(allocationType, cachePolicy, isSystemMemory, MemoryConstants::pageSize);
                const auto patIndexWithGmm = drm.getPatIndex(gmm.get(), allocationType, CacheRegion::defaultRegion, cachePolicy, false, isSystemMemory, false);

                EXPECT_EQ(gmm->gmmResourceInfo->peekGmmResourceInfo(), mockClientContext->passedResourceInfoForGetPatIndexQuery);
                EXPECT_EQ(usageWithoutGmm, mockClientContext->passedUsageTypeForGetPatIndexQuery.value());
                EXPECT_EQ(compressedWithoutGmm, mockClientContext->passedCompressedSettingForGetPatIndexQuery);
                EXPECT_EQ(cacheableWithoutGmm, mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
                EXPECT_EQ(patIndexWithoutGmm, patIndexWithGmm);
            }
        }
    }
}

TEST_F(DrmAllocationTests, givenPatIndexInputsWhenCreatingBufferGmmThenResourceFlagsFollowPlacementAndAllowCpuAccess) {
    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
    rootDeviceEnvironment.getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    DrmMock drm(rootDeviceEnvironment);
    const auto expectedUsage = CacheSettingsHelper::getGmmUsageType(AllocationType::buffer, false, rootDeviceEnvironment.getProductHelper(), *rootDeviceEnvironment.getHardwareInfo());

    for (const bool isSystemMemory : {false, true}) {
        auto gmm = drm.createBufferGmm(AllocationType::buffer, CachePolicy::writeBack, isSystemMemory, MemoryConstants::pageSize);

        const auto *resourceParams = reinterpret_cast<const GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
        EXPECT_EQ(expectedUsage, static_cast<GmmResourceUsageType>(resourceParams->Usage));
        EXPECT_EQ(isSystemMemory, static_cast<bool>(resourceParams->Flags.Info.NonLocalOnly));
        EXPECT_FALSE(static_cast<bool>(resourceParams->Flags.Info.NotLockable));
        EXPECT_FALSE(gmm->getPreferNoCpuAccess());
        EXPECT_FALSE(gmm->isCompressionEnabled());
    }
}

TEST_F(DrmAllocationTests, givenUsageTypeAndCpuCacheableWhenCreatingBufferGmmThenResourceUsesThemInSystemMemory) {
    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
    rootDeviceEnvironment.getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    DrmMock drm(rootDeviceEnvironment);

    for (const GmmResourceUsageType usageType : {GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER_CACHELINE_MISALIGNED, GMM_RESOURCE_USAGE_HW_CONTEXT}) {
        for (const bool cpuCacheable : {false, true}) {
            auto gmm = drm.createBufferGmm(usageType, cpuCacheable, true, MemoryConstants::pageSize);

            const auto *resourceParams = reinterpret_cast<const GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
            EXPECT_EQ(usageType, static_cast<GmmResourceUsageType>(resourceParams->Usage));
            EXPECT_EQ(cpuCacheable, static_cast<bool>(resourceParams->Flags.Info.Cacheable));
            EXPECT_TRUE(static_cast<bool>(resourceParams->Flags.Info.NonLocalOnly));
            EXPECT_FALSE(gmm->getPreferNoCpuAccess());
            EXPECT_FALSE(gmm->isCompressionEnabled());
        }
    }
}

TEST_F(DrmAllocationTests, givenL3FlushAfterPostSyncSupportAndAppTransientUsageWhenGettingPatForCoherentUserptrThenPreserveAppTransientUsage) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(-1);

    const uint32_t rootDeviceIndex = 0u;
    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex];
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->isL3FlushAfterPostSyncSupportedResult = true;
    rootDeviceEnvironment.productHelper = std::move(mockProductHelper);

    auto mockReleaseHelper = std::make_unique<MockReleaseHelper>();
    mockReleaseHelper->is2WayCoherentPatSupportedResult = true;
    rootDeviceEnvironment.releaseHelper = std::move(mockReleaseHelper);

    DrmMock drm(rootDeviceEnvironment);
    drm.vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment.getGmmClientContext());
    mockClientContext->passedUsageTypeForGetPatIndexQuery.reset();

    const auto patIndex = drm.getPatIndex(nullptr, AllocationType::bufferHostMemory, CacheRegion::defaultRegion, CachePolicy::writeBack, false, true, true);

    ASSERT_TRUE(mockClientContext->passedUsageTypeForGetPatIndexQuery.has_value());
    EXPECT_EQ(GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER, mockClientContext->passedUsageTypeForGetPatIndexQuery.value());
    EXPECT_EQ(MockGmmClientContextBase::MockPatIndex::cached, patIndex);
}

HWTEST2_F(DrmAllocationTests, givenPat19OverrideWhenGettingPatThenOnlyCacheableSystemMemoryIsOverridden, IsAtLeastXe3pCore) {
    DebugManagerStateRestore restorer;
    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
    rootDeviceEnvironment.productHelper = std::make_unique<MockProductHelper>();
    rootDeviceEnvironment.releaseHelper = std::make_unique<MockReleaseHelper>();

    DrmMock drm(rootDeviceEnvironment);
    drm.vmBindPatIndexProgrammingSupported = true;

    GmmRequirements gmmRequirements{};
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment.getGmmHelper(), nullptr, 4096, 0,
                                     GMM_RESOURCE_USAGE_OCL_BUFFER, StorageInfo{}, gmmRequirements);

    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(1);
    static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.Cacheable = true;
    const auto getPatIndex = [&](Gmm *resource, bool isSystemMemory) {
        return drm.getPatIndex(resource, AllocationType::buffer, CacheRegion::defaultRegion,
                               CachePolicy::writeBack, false, isSystemMemory, true);
    };

    EXPECT_EQ(19u, getPatIndex(gmm.get(), true));
    EXPECT_EQ(19u, getPatIndex(nullptr, true));
    EXPECT_EQ(MockGmmClientContextBase::MockPatIndex::cached, getPatIndex(gmm.get(), false));

    static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.Cacheable = false;
    EXPECT_EQ(MockGmmClientContextBase::MockPatIndex::cached, getPatIndex(gmm.get(), true));

    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(0);
    static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.Cacheable = true;
    EXPECT_EQ(MockGmmClientContextBase::MockPatIndex::cached, getPatIndex(gmm.get(), true));
}

TEST_F(DrmAllocationTests, givenForceCoherentFalseWhenUncachedThenCacheableIsNotForced) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(1);

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());

    drm.getPatIndex(nullptr, AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::writeBack, false, true, false);
    EXPECT_FALSE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
}

TEST_F(DrmAllocationTests, givenForceCoherentTrueWithGmmWhenUncachedThenGmmCacheableTakesPrecedence) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(1);

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmHelper(),
                                     nullptr, 4096, 0, GMM_RESOURCE_USAGE_OCL_BUFFER, StorageInfo{}, gmmRequirements);
    static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.Cacheable = 0;

    drm.getPatIndex(gmm.get(), AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::writeBack, false, true, true);
    EXPECT_FALSE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
    ASSERT_TRUE(mockClientContext->passedUsageTypeForGetPatIndexQuery.has_value());
    EXPECT_EQ(gmm->getResourceUsageType(), mockClientContext->passedUsageTypeForGetPatIndexQuery.value());
}

TEST_F(DrmAllocationTests, givenGmmWhenGettingPatIndexThenResourceInfoOfGmmIsPassedToPatIndexQuery) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmHelper(),
                                     nullptr, 4096, 0, GMM_RESOURCE_USAGE_OCL_BUFFER, StorageInfo{}, gmmRequirements);

    const auto queriesBefore = mockClientContext->getPatIndexQueryCalled;
    drm.getPatIndex(gmm.get(), AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false);

    EXPECT_EQ(queriesBefore + 1u, mockClientContext->getPatIndexQueryCalled);
    EXPECT_EQ(gmm->gmmResourceInfo->peekGmmResourceInfo(), mockClientContext->passedResourceInfoForGetPatIndexQuery);
}

TEST_F(DrmAllocationTests, givenGmmAndMemoryPropertiesWhenGettingPatThenPreserveGmmCacheabilityAndSelectCoherentUsageForCacheableSystemMemoryOrForcedCoherencyWithoutGmm) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableOverrideToPat19ForSystemMemory.set(-1);

    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[0];
    auto productHelper = std::make_unique<MockProductHelper>();
    productHelper->isL3FlushAfterPostSyncSupportedResult = true;
    rootDeviceEnvironment.productHelper = std::move(productHelper);

    auto releaseHelper = std::make_unique<MockReleaseHelper>();
    auto releaseHelperPtr = releaseHelper.get();
    rootDeviceEnvironment.releaseHelper = std::move(releaseHelper);

    DrmMock drm(rootDeviceEnvironment);
    drm.vmBindPatIndexProgrammingSupported = true;
    auto clientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment.getGmmClientContext());

    GmmRequirements gmmRequirements{};
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(rootDeviceEnvironment.getGmmHelper(), nullptr, 4096, 0,
                                     GMM_RESOURCE_USAGE_OCL_BUFFER, StorageInfo{}, gmmRequirements);

    for (const bool supports2WayCoherency : {false, true}) {
        releaseHelperPtr->isAppTransientCoherentPatRequiredResult = !supports2WayCoherency;
        for (const bool withGmm : {false, true}) {
            for (const bool gmmCacheable : {false, true}) {
                static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.Cacheable = gmmCacheable;
                for (const bool isSystemMemory : {false, true}) {
                    for (const bool forceCoherent : {false, true}) {
                        clientContext->passedUsageTypeForGetPatIndexQuery.reset();
                        const bool cacheable = !withGmm || gmmCacheable;
                        const bool selectCoherentUsage = (isSystemMemory && cacheable) || (!withGmm && forceCoherent);
                        const auto coherentUsage = supports2WayCoherency ? GMM_RESOURCE_USAGE_FINE_GRAINED_COHERENT : GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER;
                        const auto expectedUsage = selectCoherentUsage ? coherentUsage : GMM_RESOURCE_USAGE_OCL_BUFFER;

                        const auto patIndex = drm.getPatIndex(withGmm ? gmm.get() : nullptr, AllocationType::buffer,
                                                              CacheRegion::defaultRegion, CachePolicy::writeBack, false, isSystemMemory, forceCoherent);

                        ASSERT_TRUE(clientContext->passedUsageTypeForGetPatIndexQuery.has_value());
                        EXPECT_EQ(expectedUsage, clientContext->passedUsageTypeForGetPatIndexQuery.value());
                        EXPECT_EQ(cacheable, clientContext->passedCpuCacheableSettingForGetPatIndexQuery);
                        EXPECT_EQ(selectCoherentUsage && supports2WayCoherency ? MockGmmClientContextBase::MockPatIndex::twoWayCoherent : MockGmmClientContextBase::MockPatIndex::cached, patIndex);
                        EXPECT_EQ(GMM_RESOURCE_USAGE_OCL_BUFFER, gmm->getResourceUsageType());
                        EXPECT_EQ(gmmCacheable, gmm->gmmResourceInfo->isCacheable());
                    }
                }
            }
        }
    }
}

TEST_F(DrmAllocationTests, givenUncachedCachePolicyWhenGettingPatIndexThenUncachedGmmUsageTypeIsSelected) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.vmBindPatIndexProgrammingSupported = true;

    auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());

    drm.getPatIndex(nullptr, AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false);
    EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);

    drm.getPatIndex(nullptr, AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::uncached, false, false, false);
    EXPECT_FALSE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
}

TEST_F(DrmAllocationTests, givenUncachedCachePolicyAndOverridesSetWhenGettingPatIndexThenUncachedOverrideIsUsed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.OverridePatIndexForUncachedTypes.set(3);
    debugManager.flags.OverridePatIndexForCachedTypes.set(1);

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    drm.vmBindPatIndexProgrammingSupported = true;

    EXPECT_EQ(1u, drm.getPatIndex(nullptr, AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false));
    EXPECT_EQ(3u, drm.getPatIndex(nullptr, AllocationType::buffer, CacheRegion::defaultRegion, CachePolicy::uncached, false, false, false));
}

TEST_F(DrmAllocationTests, givenBoWhenMarkingForCaptureThenBosAreMarked) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::scratchSurface, MemoryPool::system4KBPages);
    allocation.markForCapture();

    allocation.bufferObjects[0] = &bo;
    allocation.markForCapture();

    EXPECT_TRUE(bo.isMarkedForCapture());
}

TEST_F(DrmAllocationTests, givenUncachedTypeWhenForceOverridePatIndexForUncachedTypesThenForcedByFlagPatIndexIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(1);
    uint64_t patIndex = 8u;
    debugManager.flags.OverridePatIndexForUncachedTypes.set(static_cast<int32_t>(patIndex));

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_EQ(patIndex, drm.getPatIndex(allocation.getDefaultGmm(), allocation.getAllocationType(), CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false));
}

TEST_F(DrmAllocationTests, givenCachedTypeWhenForceOverridePatIndexForUncachedTypesThenPatIndexIsNotOverrideByFlag) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(0);
    uint64_t patIndex = 8u;
    debugManager.flags.OverridePatIndexForUncachedTypes.set(static_cast<int32_t>(patIndex));

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_NE(patIndex, drm.getPatIndex(allocation.getDefaultGmm(), allocation.getAllocationType(), CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false));
}

TEST_F(DrmAllocationTests, givenUncachedTypeWhenForceOverridePatIndexForCachedTypesThenPatIndexIsNotOverrideByFlag) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(1);
    uint64_t patIndex = 8u;
    debugManager.flags.OverridePatIndexForCachedTypes.set(static_cast<int32_t>(patIndex));

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_NE(patIndex, drm.getPatIndex(allocation.getDefaultGmm(), allocation.getAllocationType(), CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false));
}

TEST_F(DrmAllocationTests, givenCachedTypeWhenForceOverridePatIndexForCachedTypesThenForcedByFlagPatIndexIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAllResourcesUncached.set(0);
    uint64_t patIndex = 8u;
    debugManager.flags.OverridePatIndexForCachedTypes.set(static_cast<int32_t>(patIndex));

    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);

    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);

    EXPECT_EQ(patIndex, drm.getPatIndex(allocation.getDefaultGmm(), allocation.getAllocationType(), CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false));
}

TEST_F(DrmAllocationTests, givenUpstreamDebuggerWhenSetIsaDebugDataHandleCalledThenHandleIsSetAndReturnedCorrectly) {
    const uint32_t rootDeviceIndex = 0u;
    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]);
    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::kernelIsa, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;
    allocation.bufferObjects[1] = nullptr;

    uint32_t isaDebugDataHandle = 0x1234;
    allocation.setIsaDebugDataHandle(isaDebugDataHandle);
    EXPECT_EQ(isaDebugDataHandle, bo.isaDebugDataHandle);

    EXPECT_EQ(isaDebugDataHandle, bo.getIsaDebugDataHandle());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmAllocationWithHostPtrWhenItIsCreatedWithCacheRegionThenSetRegionInBufferObject) {

    const auto &hwInfo = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    if (hwInfo.caps.numCacheRegions == 0) {
        GTEST_SKIP();
    }
    mock->ioctlExpected.total = -1;
    auto drm = static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>());

    CacheReservationParameters l2CacheParameters{};
    CacheReservationParameters l3CacheParameters{};
    l3CacheParameters.maxSize = 32 * MemoryConstants::kiloByte;
    l3CacheParameters.maxNumRegions = 2;
    l3CacheParameters.maxNumWays = 32;
    drm->cacheInfo.reset(new MockCacheInfo(*drm->getIoctlHelper(), l2CacheParameters, l3CacheParameters));

    auto ptr = reinterpret_cast<void *>(0x1000);
    auto size = MemoryConstants::pageSize;

    OsHandleStorage storage;
    storage.fragmentStorageData[0].cpuPtr = ptr;
    storage.fragmentStorageData[0].fragmentSize = 1;
    storage.fragmentCount = 1;

    memoryManager->populateOsHandles(storage, rootDeviceIndex);

    auto allocation = std::make_unique<DrmAllocation>(rootDeviceIndex, 1u /*num gmms*/, AllocationType::bufferHostMemory,
                                                      nullptr, ptr, castToUint64(ptr), size, MemoryPool::system4KBPages);
    allocation->fragmentsStorage = std::make_unique<OsHandleStorage>(storage);

    allocation->setCacheAdvice(drm, 1024, CacheRegion::region1, false);

    for (uint32_t i = 0; i < storage.fragmentCount; i++) {
        auto bo = static_cast<OsHandleLinux *>(allocation->fragmentsStorage->fragmentStorageData[i].osHandleStorage)->bo;
        EXPECT_EQ(CacheRegion::region1, bo->peekCacheRegion());
    }

    storage.fragmentStorageData[0].freeTheFragment = true;
    memoryManager->cleanOsHandles(storage, rootDeviceIndex);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTest, givenDrmAllocationWithHostPtrWhenItIsCreatedWithIncorrectCacheRegionThenReturnNull, IsClosUnsupported) {
    mock->ioctlExpected.total = -1;
    auto drm = static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>());
    drm->setupCacheInfo(*defaultHwInfo.get());

    auto ptr = reinterpret_cast<void *>(0x1000);
    auto size = MemoryConstants::pageSize;

    allocationData.size = size;
    allocationData.hostPtr = ptr;
    allocationData.cacheRegion = 0xFFFF;

    auto allocation = std::unique_ptr<GraphicsAllocation>(memoryManager->allocateGraphicsMemoryWithHostPtr(allocationData));
    EXPECT_EQ(allocation, nullptr);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTest, givenDrmAllocationWithWithAlignmentFromUserptrWhenItIsCreatedWithIncorrectCacheRegionThenReturnNull, IsClosUnsupported) {
    mock->ioctlExpected.total = -1;
    auto drm = static_cast<DrmMockCustom *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>());
    drm->setupCacheInfo(*defaultHwInfo.get());

    auto size = MemoryConstants::pageSize;
    allocationData.size = size;
    allocationData.cacheRegion = 0xFFFF;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->createAllocWithAlignmentFromUserptr(allocationData, size, 0, 0, 0x1000));
    EXPECT_EQ(allocation, nullptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenForcePinAndInvalidCacheRegionWhenAllocatingWithAlignmentFromUserptrThenBoIsNotPinned) {
    mock->ioctlExpected.total = -1;

    auto pinningMemoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    pinningMemoryManager->allRegisteredEngines[rootDeviceIndex] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : pinningMemoryManager->getRegisteredEngines(rootDeviceIndex)) {
        engine.osContext->incRefInternal();
    }
    ASSERT_NE(nullptr, pinningMemoryManager->pinBBs[rootDeviceIndex]);

    allocationData.size = pinningMemoryManager->pinThreshold;
    allocationData.flags.forcePin = true;
    allocationData.cacheRegion = 0xFFFF;

    auto allocation = pinningMemoryManager->createAllocWithAlignmentFromUserptr(allocationData, allocationData.size, MemoryConstants::pageSize, 0, 0x1000);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(0, mock->ioctlCnt.execbuffer2.load());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSvmCpuAllocationWhenAllocatingWithAlignmentFailsThenGpuReservationIsReleased) {
    mock->ioctlExpected.total = -1;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.type = AllocationType::svmCpu;
    allocationData.cacheRegion = 0xFFFF;

    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignment(allocationData);

    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(1u, memoryManager->releaseGpuRangeCalled);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenAffinityMaskDeviceWithBitfieldIndex1SetWhenAllocatingDebugSurfaceThenSingleAllocationWithOneBoIsCreated) {
    NEO::debugManager.flags.CreateMultipleSubDevices.set(2);

    AffinityMaskHelper affinityMask;
    affinityMask.enableGenericSubDevice(1);

    executionEnvironment->rootDeviceEnvironments[0]->deviceAffinityMask = affinityMask;
    AllocationProperties debugSurfaceProperties{0, true, MemoryConstants::pageSize, NEO::AllocationType::debugContextSaveArea, false, false, 0b0010};
    auto debugSurface = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(debugSurfaceProperties));

    EXPECT_NE(nullptr, debugSurface);

    auto mem = debugSurface->getUnderlyingBuffer();
    ASSERT_NE(nullptr, mem);

    EXPECT_EQ(1u, debugSurface->getNumGmms());

    auto &bos = debugSurface->getBOs();
    auto bo = debugSurface->getBO();

    EXPECT_NE(nullptr, bos[0]);
    EXPECT_EQ(nullptr, bos[1]);
    EXPECT_EQ(bos[0], bo);

    EXPECT_EQ(debugSurface->getGpuAddress(), bos[0]->peekAddress());

    auto sipType = SipKernel::getSipKernelType(*device);
    SipKernel::initSipKernel(sipType, *device);

    auto &stateSaveAreaHeader = NEO::SipKernel::getSipKernel(*device, nullptr).getStateSaveAreaHeader();
    mem = ptrOffset(mem, stateSaveAreaHeader.size());
    auto size = debugSurface->getUnderlyingBufferSize() - stateSaveAreaHeader.size();

    EXPECT_TRUE(memoryZeroed(mem, size));

    SipKernel::freeSipKernels(&device->getRootDeviceEnvironmentRef(), device->getMemoryManager());
    memoryManager->freeGraphicsMemory(debugSurface);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenWddmMemoryManagerIsCreatedThenAlignmentSelectorHasExpectedAlignments) {
    std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
        {MemoryConstants::pageSize2M, false, AlignmentSelector::anyWastage, HeapIndex::heapStandard2MB},
        {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::heapStandard64KB},
    };

    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, whenDebugFlagToNotFreeResourcesIsSpecifiedThenFreeIsNotDoingAnything) {
    DebugManagerStateRestore restorer;
    debugManager.flags.DoNotFreeResources.set(true);
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    size_t sizeIn = 1024llu;
    uint64_t gpuAddress = 0x1337llu;
    auto drmAllocation = std::make_unique<DrmAllocation>(0u, 1u /*num gmms*/, AllocationType::buffer, nullptr, nullptr, gpuAddress, sizeIn, MemoryPool::system64KBPages);
    memoryManager.freeGraphicsMemoryImpl(drmAllocation.get());

    EXPECT_EQ(drmAllocation->getNumGmms(), 1u);
    EXPECT_EQ(drmAllocation->getRootDeviceIndex(), 0u);
    EXPECT_EQ(drmAllocation->getBOs().size(), EngineLimits::maxHandleCount);
    EXPECT_EQ(drmAllocation->getAllocationType(), AllocationType::buffer);
    EXPECT_EQ(drmAllocation->getGpuAddress(), gpuAddress);
    EXPECT_EQ(drmAllocation->getUnderlyingBufferSize(), sizeIn);
    EXPECT_EQ(drmAllocation->getMemoryPool(), MemoryPool::system64KBPages);
    EXPECT_EQ(drmAllocation->getUnderlyingBuffer(), nullptr);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given2MbPagesDisabledWhenWddmMemoryManagerIsCreatedThenAlignmentSelectorHasExpectedAlignments) {
    DebugManagerStateRestore restore{};
    debugManager.flags.AlignLocalMemoryVaTo2MB.set(0);

    std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
        {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::heapStandard64KB},
    };

    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenCustomAlignmentWhenWddmMemoryManagerIsCreatedThenAlignmentSelectorHasExpectedAlignments) {
    DebugManagerStateRestore restore{};

    {
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(MemoryConstants::megaByte);
        std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
            {MemoryConstants::pageSize2M, false, AlignmentSelector::anyWastage, HeapIndex::heapStandard2MB},
            {MemoryConstants::megaByte, true, AlignmentSelector::anyWastage, HeapIndex::heapStandard64KB},
            {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::heapStandard64KB},
        };
        TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
        EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
    }

    {
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(2 * MemoryConstants::pageSize2M);
        std::vector<AlignmentSelector::CandidateAlignment> expectedAlignments = {
            {2 * MemoryConstants::pageSize2M, true, AlignmentSelector::anyWastage, HeapIndex::heapStandard2MB},
            {MemoryConstants::pageSize2M, false, AlignmentSelector::anyWastage, HeapIndex::heapStandard2MB},
            {MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::heapStandard64KB},
        };
        TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
        EXPECT_EQ(expectedAlignments, memoryManager.alignmentSelector.peekCandidateAlignments());
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmManagerWithLocalMemoryWhenGettingGlobalMemoryPercentThenValueDependsOnWhetherLocalMemorySizeIsNetOfKmdReservations) {
    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    mock->ioctlHelper.reset(mockIoctlHelper);

    TestedDrmMemoryManager memoryManager(true, false, false, *executionEnvironment);

    mockIoctlHelper->isLocalMemorySizeNetOfKmdReservationsResult = true;
    EXPECT_EQ(0.98, memoryManager.getPercentOfGlobalMemoryAvailable(rootDeviceIndex));

    mockIoctlHelper->isLocalMemorySizeNetOfKmdReservationsResult = false;
    EXPECT_EQ(0.95, memoryManager.getPercentOfGlobalMemoryAvailable(rootDeviceIndex));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmManagerWithoutLocalMemoryWhenGettingGlobalMemoryPercentThenValueDoesNotDependOnWhetherLocalMemorySizeIsNetOfKmdReservations) {
    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    mock->ioctlHelper.reset(mockIoctlHelper);

    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);

    for (bool localMemorySizeNetOfKmdReservations : {true, false}) {
        mockIoctlHelper->isLocalMemorySizeNetOfKmdReservationsResult = localMemorySizeNetOfKmdReservations;
        EXPECT_EQ(0.94, memoryManager.getPercentOfGlobalMemoryAvailable(rootDeviceIndex));
    }
}

struct DrmMemoryManagerToTestLockInLocalMemory : public TestedDrmMemoryManager {
    using TestedDrmMemoryManager::lockResourceImpl;
    DrmMemoryManagerToTestLockInLocalMemory(ExecutionEnvironment &executionEnvironment)
        : TestedDrmMemoryManager(true, false, false, executionEnvironment) {}

    void *lockBufferObject(BufferObject *bo) override {
        lockedLocalMemory.reset(new uint8_t[bo->peekSize()]);
        return lockedLocalMemory.get();
    }
    std::unique_ptr<uint8_t[]> lockedLocalMemory;
};

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmManagerWithLocalMemoryWhenLockResourceIsCalledOnWriteCombinedAllocationThenReturnPtrAlignedTo64Kb) {
    DrmMemoryManagerToTestLockInLocalMemory memoryManager(*executionEnvironment);
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);

    DrmAllocation drmAllocation(0, 1u /*num gmms*/, AllocationType::writeCombined, &bo, nullptr, 0u, 0u, MemoryPool::localMemory);
    EXPECT_EQ(&bo, drmAllocation.getBO());

    auto ptr = memoryManager.lockResourceImpl(drmAllocation);
    EXPECT_NE(nullptr, ptr);
    EXPECT_EQ(ptr, bo.peekLockedAddress());
    EXPECT_TRUE(isAligned<MemoryConstants::pageSize64k>(ptr));

    memoryManager.unlockBufferObject(&bo);
    EXPECT_EQ(nullptr, bo.peekLockedAddress());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWithoutLocalMemoryWhenCopyMemoryToAllocationThenAllocationIsFilledWithCorrectData) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    std::vector<uint8_t> dataToCopy(MemoryConstants::pageSize, 1u);

    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties({rootDeviceIndex, dataToCopy.size(), AllocationType::buffer, device->getDeviceBitfield()});
    ASSERT_NE(nullptr, allocation);

    auto ret = memoryManager.copyMemoryToAllocation(allocation, 0, dataToCopy.data(), dataToCopy.size());
    EXPECT_TRUE(ret);

    EXPECT_EQ(0, memcmp(allocation->getUnderlyingBuffer(), dataToCopy.data(), dataToCopy.size()));

    memoryManager.freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWithoutLocalMemoryAndCpuPtrWhenCopyMemoryToAllocationThenReturnFalse) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    std::vector<uint8_t> dataToCopy(MemoryConstants::pageSize, 1u);

    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties({rootDeviceIndex, dataToCopy.size(), AllocationType::buffer, device->getDeviceBitfield()});
    ASSERT_NE(nullptr, allocation);
    allocation->setCpuPtrAndGpuAddress(nullptr, 0u);
    auto ret = memoryManager.copyMemoryToAllocation(allocation, 0, dataToCopy.data(), dataToCopy.size());
    EXPECT_FALSE(ret);

    memoryManager.freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWithoutLocalMemoryAndCpuPtrWhenMemsetAllocationThenReturnFalse) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties({rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, device->getDeviceBitfield()});
    ASSERT_NE(nullptr, allocation);
    allocation->setCpuPtrAndGpuAddress(nullptr, 0u);
    auto ret = memoryManager.memsetAllocation(allocation, 0, 2, MemoryConstants::pageSize);
    EXPECT_FALSE(ret);

    memoryManager.freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenNullDefaultAllocWhenCreateGraphicsAllocationFromExistingStorageThenDoNotImportHandle) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    mock->ioctlExpected.primeFdToHandle = 0;

    MockAllocationProperties properties(0u, 1u);
    MultiGraphicsAllocation allocation(0u);
    auto alloc = memoryManager.createGraphicsAllocationFromExistingStorage(properties, nullptr, allocation);

    EXPECT_NE(alloc, nullptr);

    memoryManager.freeGraphicsMemory(alloc);
}

TEST(DrmMemoryManagerSimpleTest, givenDrmMemoryManagerWhenAllocateInDevicePoolIsCalledThenNullptrAndStatusRetryIsReturned) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    TestedDrmMemoryManager memoryManager(executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.useSystemMemory = true;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager.allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::RetryInNonDevicePool, status);
}

TEST(DrmMemoryManagerSimpleTest, givenDrmMemoryManagerWhenDeviceHeapIsDepletedThenNullptrReturnedAndStatusIsError) {
    constexpr size_t reservedCpuAddressRangeSize = is64bit ? (6 * 4 * MemoryConstants::gigaByte) : 0;

    auto hwInfo = defaultHwInfo.get();
    auto executionEnvironment = MockExecutionEnvironment{hwInfo};
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);

    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->init(hwInfo->capabilityTable.gpuAddressSpace, reservedCpuAddressRangeSize, 0, 1, false, 0u, hwInfo->capabilityTable.gpuAddressSpace + 1, nullptr);

    auto status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize + mockGfxPartition->heapGetLimit(NEO::HeapIndex::heapInternalDeviceMemory);
    allocData.flags.useSystemMemory = false;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::kernelIsa;

    auto memoryManager = TestedDrmMemoryManager{true, false, false, executionEnvironment};
    memoryManager.overrideGfxPartition(mockGfxPartition.release());
    auto allocation = memoryManager.allocateGraphicsMemoryInDevicePool(allocData, status);

    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST(DrmMemoryManagerSimpleTest, givenDrmMemoryManagerWhenAllocateInLocalDeviceMemoryIsCalledThenNullptrAndStatusRetryIsReturned) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    TestedDrmMemoryManager memoryManager(executionEnvironment);
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.useSystemMemory = true;
    allocData.flags.allocateMemory = true;

    auto allocation = memoryManager.allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST(DrmMemoryManagerSimpleTest, givenDrmMemoryManagerWhenLockResourceIsCalledOnNullBufferObjectThenReturnNullPtr) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    TestedDrmMemoryManager memoryManager(executionEnvironment);
    DrmAllocation drmAllocation(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, nullptr, 0u, 0u, MemoryPool::localMemory);

    auto ptr = memoryManager.lockBufferObject(drmAllocation.getBO());
    EXPECT_EQ(nullptr, ptr);

    memoryManager.unlockBufferObject(drmAllocation.getBO());
}

TEST(DrmMemoryManagerSimpleTest, givenDrmMemoryManagerWhenFreeGraphicsMemoryIsCalledOnAllocationWithNullBufferObjectThenEarlyReturn) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    executionEnvironment.rootDeviceEnvironments[0]->memoryOperationsInterface = DrmMemoryOperationsHandler::create(*drm, 0u, false);
    TestedDrmMemoryManager memoryManager(executionEnvironment);

    auto drmAllocation = new DrmAllocation(0, 1u /*num gmms*/, AllocationType::unknown, nullptr, nullptr, 0u, 0u, MemoryPool::localMemory);
    EXPECT_NE(nullptr, drmAllocation);

    memoryManager.freeGraphicsMemoryImpl(drmAllocation);
}

TEST(DrmMemoryManagerSimpleTest, WhenDrmIsCreatedThenQueryPageFaultSupportIsCalled) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = std::unique_ptr<Drm>(Drm::create(nullptr, *executionEnvironment.rootDeviceEnvironments[0]));

    EXPECT_TRUE(static_cast<DrmMock *>(drm.get())->queryPageFaultSupportCalled);
}

using DrmMemoryManagerWithLocalMemoryTest = Test<DrmMemoryManagerWithLocalMemoryFixture>;

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmMemoryManagerWithoutLocalMemoryWhenPreferCompressedIsSetThenLocalOnlyRequriedDeterminedByReleaseHelper) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);

    AllocationProperties properties{1, true, 4096, AllocationType::unknown, false, 0b10};
    properties.flags.preferCompressed = true;
    auto storageInfo = memoryManager.createStorageInfoFromProperties(properties);

    const auto &hwInfo = *executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo();
    EXPECT_EQ(storageInfo.localOnlyRequired, hwInfo.caps.localOnlyAllowed);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmMemoryManagerWithLocalMemoryWhenLockResourceIsCalledOnAllocationInLocalMemoryThenReturnNullPtr) {
    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unknown, nullptr, nullptr, 0u, 0u, MemoryPool::localMemory);

    auto ptr = memoryManager->lockResource(&drmAllocation);
    EXPECT_EQ(nullptr, ptr);

    memoryManager->unlockResource(&drmAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenSingleLocalMemoryWhenParticularSubdeviceIndicatedThenCorrectBankIsSelected) {
    auto *memoryInfo = static_cast<MockMemoryInfo *>(mock->memoryInfo.get());
    auto &localMemoryRegions = memoryInfo->localMemoryRegions;
    localMemoryRegions.resize(1U);
    localMemoryRegions[0].tilesMask = 0b11;

    AllocationProperties properties{1, true, 4096, AllocationType::buffer, false, {}};
    properties.subDevicesBitfield = 0b10;

    memoryManager->computeStorageInfoMemoryBanksCalled = 0U;
    auto storageInfo = memoryManager->createStorageInfoFromProperties(properties);

    constexpr auto expectedMemoryBanks = 0b01;
    EXPECT_EQ(storageInfo.memoryBanks, expectedMemoryBanks);
    EXPECT_EQ(memoryManager->computeStorageInfoMemoryBanksCalled, 2UL);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenSingleLocalMemoryAndNonTileInstancedAllocationWhenAllTilesIndicatedThenCorrectBankIsSelected) {
    auto *memoryInfo = static_cast<MockMemoryInfo *>(mock->memoryInfo.get());
    auto &localMemoryRegions = memoryInfo->localMemoryRegions;
    localMemoryRegions.resize(1U);
    localMemoryRegions[0].tilesMask = 0b11;

    AllocationProperties properties{1, true, 4096, AllocationType::buffer, false, {}};
    properties.subDevicesBitfield = 0b11;

    memoryManager->computeStorageInfoMemoryBanksCalled = 0U;
    auto storageInfo = memoryManager->createStorageInfoFromProperties(properties);

    constexpr auto expectedMemoryBanks = 0b01;
    EXPECT_EQ(storageInfo.memoryBanks, expectedMemoryBanks);
    EXPECT_EQ(memoryManager->computeStorageInfoMemoryBanksCalled, 2UL);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenSingleLocalMemoryWhenTileInstancedAllocationCreatedThenMemoryBanksSetToAllTilesRegardlessOfSubDevicesIndicatedInProperties) {
    auto *memoryInfo = static_cast<MockMemoryInfo *>(mock->memoryInfo.get());
    auto &localMemoryRegions = memoryInfo->localMemoryRegions;
    debugManager.flags.CreateMultipleSubDevices.set(2);
    localMemoryRegions.resize(1U);
    localMemoryRegions[0].tilesMask = 0b11;

    const auto expectedMemoryBanks = 0b11;
    for (auto subDevicesMask = 1U; subDevicesMask < 4; ++subDevicesMask) {
        AllocationProperties properties{1, 4096, AllocationType::workPartitionSurface, subDevicesMask};

        memoryManager->computeStorageInfoMemoryBanksCalled = 0U;
        auto storageInfo = memoryManager->createStorageInfoFromProperties(properties);

        EXPECT_TRUE(storageInfo.tileInstanced);
        EXPECT_EQ(storageInfo.memoryBanks, expectedMemoryBanks);
        EXPECT_EQ(memoryManager->computeStorageInfoMemoryBanksCalled, 2UL);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenSingleLocalMemoryAndTileInstancedAllocationTypeEvenWhenSubsetOfTilesIndicatedThenCorrectBankIsSelected) {
    auto *memoryInfo = static_cast<MockMemoryInfo *>(mock->memoryInfo.get());
    auto &localMemoryRegions = memoryInfo->localMemoryRegions;
    debugManager.flags.CreateMultipleSubDevices.set(2);

    localMemoryRegions.resize(1U);
    localMemoryRegions[0].tilesMask = 0b11;

    AllocationProperties properties{1, true, 4096, AllocationType::workPartitionSurface, false, 0b10};
    const auto expectedMemoryBanks = 0b11;

    memoryManager->computeStorageInfoMemoryBanksCalled = 0U;
    auto storageInfo = memoryManager->createStorageInfoFromProperties(properties);

    EXPECT_EQ(storageInfo.memoryBanks, expectedMemoryBanks);
    EXPECT_EQ(memoryManager->computeStorageInfoMemoryBanksCalled, 2UL);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenSingleLocalMemoryWhenTileInstancedAllocationCreatedThenItHasCorrectBOs) {
    auto *memoryInfo = static_cast<MockMemoryInfo *>(mock->memoryInfo.get());
    auto &localMemoryRegions = memoryInfo->localMemoryRegions;
    localMemoryRegions.resize(1U);
    localMemoryRegions[0].tilesMask = 0b11;

    const DeviceBitfield subDeviceBitfield{0b11};
    const auto expectedNumHandles{subDeviceBitfield.count()};
    EXPECT_NE(expectedNumHandles, 0UL);

    AllocationProperties properties{1, 4096, AllocationType::workPartitionSurface, subDeviceBitfield};
    auto *allocation{memoryManager->allocateGraphicsMemoryInPreferredPool(properties, nullptr)};
    EXPECT_EQ(allocation->getNumHandles(), expectedNumHandles);

    const auto &bos{static_cast<DrmAllocation *>(allocation)->getBOs()};
    const auto commonBoAddress{bos[0U]->peekAddress()};
    auto numberOfValidBos{0U};
    for (const auto bo : bos) {
        if (bo == nullptr) {
            continue;
        }
        ++numberOfValidBos;
        EXPECT_EQ(bo->peekAddress(), commonBoAddress);
    }
    EXPECT_EQ(numberOfValidBos, expectedNumHandles);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenMultipleLocalMemoryRegionsWhenParticularSubdeviceIndicatedThenItIsSelected) {
    auto *memoryInfo = static_cast<MockMemoryInfo *>(mock->memoryInfo.get());
    auto &localMemoryRegions = memoryInfo->localMemoryRegions;
    constexpr auto leastOccupiedBankBitPosition = 1u;
    debugManager.flags.OverrideLeastOccupiedBank.set(leastOccupiedBankBitPosition);

    localMemoryRegions.resize(2U);
    localMemoryRegions[0].tilesMask = 0b01;
    localMemoryRegions[1].tilesMask = 0b10;

    AllocationProperties properties{1, true, 4096, AllocationType::buffer, false, {}};
    properties.subDevicesBitfield = 0b10;
    const auto expectedMemoryBanks = properties.subDevicesBitfield;

    memoryManager->computeStorageInfoMemoryBanksCalled = 0U;
    auto storageInfo = memoryManager->createStorageInfoFromProperties(properties);

    EXPECT_EQ(storageInfo.memoryBanks, expectedMemoryBanks);
    EXPECT_EQ(memoryManager->computeStorageInfoMemoryBanksCalled, 2UL);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenMultipleLocalMemoryRegionsWhenAllSubdevicesIndicatedThenTheLeastOccuppiedBankIsSelected) {
    auto *memoryInfo = static_cast<MockMemoryInfo *>(mock->memoryInfo.get());
    auto &localMemoryRegions = memoryInfo->localMemoryRegions;
    constexpr auto leastOccupiedBankBitPosition = 1u;
    debugManager.flags.OverrideLeastOccupiedBank.set(leastOccupiedBankBitPosition);

    localMemoryRegions.resize(2U);
    localMemoryRegions[0].tilesMask = 0b01;
    localMemoryRegions[1].tilesMask = 0b10;

    AllocationProperties properties{1, true, 4096, AllocationType::buffer, false, {}};
    properties.subDevicesBitfield = 0b11;

    const auto expectedMemoryBanks = memoryManager->createStorageInfoFromPropertiesGeneric(properties).memoryBanks;

    memoryManager->computeStorageInfoMemoryBanksCalled = 0U;
    auto storageInfo = memoryManager->createStorageInfoFromProperties(properties);

    EXPECT_EQ(storageInfo.memoryBanks, expectedMemoryBanks);
    EXPECT_EQ(memoryManager->computeStorageInfoMemoryBanksCalled, 2UL);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, Given2MBLocalMemAlignmentEnabledWhenAllocatingSvmCpuAllocLargerThan2MBThenAlignStorageSizeTo2MB) {
    auto mockProductHelper = new MockProductHelper;
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper.reset(mockProductHelper);
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;

    ASSERT_TRUE(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper->is2MBLocalMemAlignmentEnabled());

    mock->ioctlExpected.gemCreateExt = 1;
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::megaByte + 512 * MemoryConstants::kiloByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::svmCpu;
    allocationData.makeGPUVaDifferentThanCPUPtr = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;

    const size_t expectedAllocSize = alignUp(allocationData.size, MemoryConstants::pageSize2M);

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithAlignment(allocationData));
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(AllocationType::svmCpu, allocation->getAllocationType());

    EXPECT_EQ(expectedAllocSize, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(expectedAllocSize, allocation->getMmapSize());

    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(allocation->getMmapPtr(), allocation->getUnderlyingBuffer());
    EXPECT_EQ(nullptr, allocation->getDriverAllocatedCpuPtr());

    EXPECT_NE(0llu, allocation->getGpuAddress());
    EXPECT_NE(reinterpret_cast<uint64_t>(allocation->getUnderlyingBuffer()), allocation->getGpuAddress());

    auto bo = allocation->getBO();
    ASSERT_NE(nullptr, bo);

    EXPECT_NE(0llu, bo->peekAddress());

    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapStandard)), bo->peekAddress());
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapStandard)), bo->peekAddress());

    EXPECT_EQ(reinterpret_cast<void *>(allocation->getGpuAddress()), alignUp(allocation->getReservedAddressPtr(), MemoryConstants::pageSize2M));
    EXPECT_EQ(expectedAllocSize + MemoryConstants::pageSize2M, allocation->getReservedAddressSize());
    EXPECT_GT(allocation->getReservedAddressSize(), bo->peekSize());

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenIsaAllocationTypeWhenAllocating32BitWithoutHostPtrThenKmdMappedBoWithNoCompressionHintIsUsedInsteadOfUserptr) {
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.UseGemCreateExtInAllocateMemoryByKMD.set(1);
    debugManager.flags.UseKmdAllocationForIsa.set(1);

    auto memoryInfo = installMockedMemoryInfo(*mock);

    setAnonymousMmapFunctions(*memoryManager);
    mock->reset();
    mock->ioctlExpected.gemMmapOffset = 2;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    constexpr size_t size = MemoryConstants::pageSize;
    const auto hwInfo = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    const auto expectedAllocationSize = alignUp(size + device->getGfxCoreHelper().getPaddingForISAAllocation(), MemoryConstants::pageSize);

    for (auto allocationType : {AllocationType::kernelIsa, AllocationType::kernelIsaInternal}) {
        const auto heapIndex = memoryManager->heapAssigners[rootDeviceIndex]->get32BitHeapIndex(allocationType, false, *hwInfo, false);
        const auto expectedGpuBaseAddress = device->getGmmHelper()->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(heapIndex));
        const auto gemMmapOffsetCount = mock->ioctlCnt.gemMmapOffset.load();
        memoryInfo->receivedGemCreateExtHint = GemCreateExtHint::none;

        auto allocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, size, nullptr, allocationType);

        ASSERT_NE(nullptr, allocation);
        // KMD backed ISA has to skip the CCS metadata and its blitter based clear
        EXPECT_EQ(GemCreateExtHint::noCompression, memoryInfo->receivedGemCreateExtHint);
        EXPECT_EQ(0, mock->ioctlCnt.gemCreate.load());
        EXPECT_EQ(0, mock->ioctlCnt.gemUserptr.load());
        EXPECT_EQ(gemMmapOffsetCount + 1, mock->ioctlCnt.gemMmapOffset.load());
        EXPECT_EQ(0u, allocation->getBO()->getUserptr());
        EXPECT_TRUE(allocation->is32BitAllocation());
        EXPECT_EQ(MemoryPool::system4KBPagesWith32BitGpuAddressing, allocation->getMemoryPool());
        EXPECT_EQ(expectedGpuBaseAddress, allocation->getGpuBaseAddress());
        // the ISA is uploaded by the CPU through the persistent mmap, so it has to stay cacheable and coherent
        ASSERT_NE(nullptr, allocation->getDefaultGmm());
        EXPECT_EQ(GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER, allocation->getDefaultGmm()->getResourceUsageType());
        EXPECT_FALSE(allocation->getDefaultGmm()->isCompressionEnabled());
        EXPECT_TRUE(allocation->getDefaultGmm()->gmmResourceInfo->isCacheable());
        EXPECT_TRUE(allocation->isAllocationLockable());
        const auto isCoherent = device->getProductHelper().isCoherentAllocation(allocation->getBO()->peekPatIndex());
        EXPECT_FALSE(isCoherent.has_value() && !isCoherent.value());
        EXPECT_EQ(allocation->getUnderlyingBuffer(), allocation->getMmapPtr());
        EXPECT_EQ(nullptr, allocation->getDriverAllocatedCpuPtr());
        EXPECT_EQ(expectedAllocationSize, allocation->getUnderlyingBufferSize());
        EXPECT_EQ(expectedAllocationSize, allocation->getMmapSize());
        EXPECT_EQ(expectedAllocationSize, allocation->getBO()->peekSize());
        EXPECT_GE(allocation->getReservedAddressSize(), expectedAllocationSize);
        std::array<uint8_t, 16> sourceData{};
        sourceData.fill(0xab);
        EXPECT_TRUE(memoryManager->copyMemoryToAllocation(allocation, 0, sourceData.data(), sourceData.size()));
        EXPECT_EQ(0, std::memcmp(sourceData.data(), allocation->getUnderlyingBuffer(), sourceData.size()));
        memoryManager->freeGraphicsMemory(allocation);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKmdAllocationForIsaDisabledWhenAllocatingIsaThenUserptrIsUsed) {
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.UseKmdAllocationForIsa.set(0);
    mock->reset();
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    auto allocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, MemoryConstants::pageSize, nullptr, AllocationType::kernelIsa);

    ASSERT_NE(nullptr, allocation);
    EXPECT_NE(0u, allocation->getBO()->getUserptr());
    EXPECT_NE(nullptr, allocation->getDriverAllocatedCpuPtr());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKernelIsaInternalWhenAllocatingFromForcedLargerReservedRangeThenBackingSizeRemainsRequestedSize) {
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.UseKmdAllocationForIsa.set(1);

    struct ReservedSizeGfxPartition : public MockGfxPartition {
        uint64_t heapAllocate(HeapIndex heapIndex, size_t &size) override {
            lastHeapIndex = heapIndex;
            requestedAllocationSize = size;
            size = forcedReservedSize;
            return forcedGpuVa;
        }

        void freeGpuAddressRange(uint64_t gpuAddress, size_t size) override {
            freeGpuAddressRangeCalled++;
            freedGpuAddress = gpuAddress;
            freedSize = size;
        }

        size_t forcedReservedSize = 0;
        size_t requestedAllocationSize = 0;
        uint64_t forcedGpuVa = 0x200000;
        uint64_t freedGpuAddress = 0;
        size_t freedSize = 0;
        uint32_t freeGpuAddressRangeCalled = 0u;
        HeapIndex lastHeapIndex = HeapIndex::totalHeaps;
    };

    installMockedMemoryInfo(*mock);
    setAnonymousMmapFunctions(*memoryManager);
    mock->reset();
    mock->ioctlExpected.gemMmapOffset = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    constexpr size_t isaSize = MemoryConstants::pageSize;
    const auto hwInfo = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    const auto backingSize = alignUp(isaSize + device->getGfxCoreHelper().getPaddingForISAAllocation(), MemoryConstants::pageSize);
    const auto reservedSize = backingSize + MemoryConstants::pageSize;
    const auto heapIndex = memoryManager->heapAssigners[rootDeviceIndex]->get32BitHeapIndex(AllocationType::kernelIsaInternal, false, *hwInfo, false);

    auto gfxPartition = std::make_unique<ReservedSizeGfxPartition>();
    gfxPartition->forcedReservedSize = reservedSize;
    gfxPartition->initHeap(heapIndex, gfxPartition->forcedGpuVa, 0x100000, MemoryConstants::pageSize);
    auto gfxPartitionPtr = gfxPartition.get();
    NonCopyableVariableBackup<std::unique_ptr<GfxPartition>> gfxPartitionBackup(&memoryManager->gfxPartitions[rootDeviceIndex], std::move(gfxPartition));

    auto allocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, isaSize, nullptr, AllocationType::kernelIsaInternal);

    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(heapIndex, gfxPartitionPtr->lastHeapIndex);
    EXPECT_EQ(backingSize, gfxPartitionPtr->requestedAllocationSize);
    EXPECT_EQ(0, mock->ioctlCnt.gemCreate.load());
    EXPECT_EQ(0, mock->ioctlCnt.gemUserptr.load());
    EXPECT_EQ(1, mock->ioctlCnt.gemMmapOffset.load());
    EXPECT_EQ(nullptr, allocation->getDriverAllocatedCpuPtr());
    EXPECT_EQ(backingSize, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(backingSize, allocation->getMmapSize());
    EXPECT_EQ(backingSize, allocation->getBO()->peekSize());
    EXPECT_EQ(0u, allocation->getBO()->getUserptr());
    EXPECT_EQ(reservedSize, allocation->getReservedAddressSize());
    EXPECT_GT(allocation->getReservedAddressSize(), allocation->getUnderlyingBufferSize());
    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(1u, gfxPartitionPtr->freeGpuAddressRangeCalled);
    EXPECT_EQ(gfxPartitionPtr->forcedGpuVa, gfxPartitionPtr->freedGpuAddress);
    EXPECT_EQ(reservedSize, gfxPartitionPtr->freedSize);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKmdMappedIsaFailingWhenAllocating32BitIsaThenGpuRangeIsReleasedAndUserptrIsUsedInstead) {
    DebugManagerStateRestore dbgStateRestore;
    debugManager.flags.UseKmdAllocationForIsa.set(1);

    struct FreeTrackingGfxPartition : public MockGfxPartition {
        FreeTrackingGfxPartition() {
            callHeapAllocate = false;
        }

        void heapFree(HeapIndex, uint64_t, size_t size) override {
            heapFreeCalled++;
            freedSize = size;
        }

        size_t freedSize = 0;
        uint32_t heapFreeCalled = 0u;
    };

    auto memoryInfo = installMockedMemoryInfo(*mock);
    setAnonymousMmapFunctions(*memoryManager);

    // the KMD backed ISA is an optimization over userptr, so a failure at any of its steps has to
    // leave a working userptr allocation behind instead of failing the whole allocation
    for (const auto failingStep : {KmdIsaFailingStep::gemCreateExt, KmdIsaFailingStep::mmapOffset}) {
        auto gfxPartition = std::make_unique<FreeTrackingGfxPartition>();
        auto gfxPartitionPtr = gfxPartition.get();
        NonCopyableVariableBackup<std::unique_ptr<GfxPartition>> gfxPartitionBackup(&memoryManager->gfxPartitions[rootDeviceIndex], std::move(gfxPartition));

        memoryInfo->failOnCreateGemExtWithSingleRegion = (failingStep == KmdIsaFailingStep::gemCreateExt);
        VariableBackup<bool> failOnMmapOffsetBackup(&mock->failOnMmapOffset, failingStep == KmdIsaFailingStep::mmapOffset);
        mock->reset();

        auto allocation = memoryManager->allocate32BitGraphicsMemory(rootDeviceIndex, MemoryConstants::pageSize, nullptr, AllocationType::kernelIsaInternal);

        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(1u, gfxPartitionPtr->heapFreeCalled);
        EXPECT_EQ(allocation->getUnderlyingBufferSize(), gfxPartitionPtr->freedSize);
        EXPECT_EQ(1, mock->ioctlCnt.gemUserptr.load());
        EXPECT_NE(0u, allocation->getBO()->getUserptr());
        EXPECT_NE(nullptr, allocation->getDriverAllocatedCpuPtr());
        EXPECT_EQ(nullptr, allocation->getMmapPtr());
        EXPECT_TRUE(allocation->is32BitAllocation());
        EXPECT_EQ(MemoryPool::system4KBPagesWith32BitGpuAddressing, allocation->getMemoryPool());
        std::array<uint8_t, 16> sourceData{};
        sourceData.fill(0xcd);
        EXPECT_TRUE(memoryManager->copyMemoryToAllocation(allocation, 0, sourceData.data(), sourceData.size()));
        EXPECT_EQ(0, std::memcmp(sourceData.data(), allocation->getUnderlyingBuffer(), sourceData.size()));
        memoryManager->freeGraphicsMemory(allocation);
    }
    mock->reset();
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenCopyMemoryToAllocationThenAllocationIsFilledWithCorrectData) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    std::vector<uint8_t> dataToCopy(MemoryConstants::pageSize, 1u);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties({rootDeviceIndex, dataToCopy.size(), AllocationType::buffer, device->getDeviceBitfield()});
    ASSERT_NE(nullptr, allocation);

    auto ret = memoryManager->copyMemoryToAllocation(allocation, 0, dataToCopy.data(), dataToCopy.size());
    EXPECT_TRUE(ret);

    EXPECT_EQ(0, memcmp(allocation->getUnderlyingBuffer(), dataToCopy.data(), dataToCopy.size()));

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenFreeingImportedMemoryThenCloseSharedHandleIsNotCalled) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    std::vector<uint8_t> dataToCopy(MemoryConstants::pageSize, 1u);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties({rootDeviceIndex, dataToCopy.size(), AllocationType::buffer, device->getDeviceBitfield()});
    ASSERT_NE(nullptr, allocation);

    memoryManager->freeGraphicsMemory(allocation, true);

    EXPECT_EQ(memoryManager->callsToCloseSharedHandle, 0u);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenFreeingNonImportedMemoryThenCloseSharedHandleIsCalled) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    std::vector<uint8_t> dataToCopy(MemoryConstants::pageSize, 1u);

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties({rootDeviceIndex, dataToCopy.size(), AllocationType::buffer, device->getDeviceBitfield()});
    ASSERT_NE(nullptr, allocation);

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(memoryManager->callsToCloseSharedHandle, 1u);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenGetLocalMemoryIsCalledThenSizeOfLocalMemoryIsReturned) {
    EXPECT_EQ(0 * MemoryConstants::gigaByte, memoryManager->getLocalMemorySize(rootDeviceIndex, 0xF));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetMemAdviseIsCalledThenUpdateCachePolicyInBufferObject) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);

    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unifiedSharedMemory, &bo, nullptr, 0u, 0u, MemoryPool::localMemory);
    EXPECT_EQ(&bo, drmAllocation.getBO());

    for (auto isCached : {false, true}) {
        MemAdviseFlags flags{};
        flags.cachedMemory = isCached;

        EXPECT_TRUE(memoryManager.setMemAdvise(&drmAllocation, flags, rootDeviceIndex));
        EXPECT_EQ(isCached ? CachePolicy::writeBack : CachePolicy::uncached, bo.peekCachePolicy());
    }
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetSharedSystemMemAdviseIsCalledThenAdviceSentToIoctlHelper, IsBMG) {

    TestedDrmMemoryManager memoryManager(*executionEnvironment);

    auto device0 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));
    auto device1 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 1u));

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        bool setVmSharedSystemMemAdvise(uint64_t handle, const size_t size, const uint32_t attribute, const uint64_t param, const StackVec<uint32_t, 2> &vmIds, uint32_t numSubDevices) override {
            setVmSharedSystemMemAdviseCalled++;
            numSubDevicesCalled = numSubDevices;
            return true;
        }
        uint32_t setVmSharedSystemMemAdviseCalled = 0;
        uint32_t numSubDevicesCalled = 0;
    };

    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    std::vector<MemoryRegion> regionInfo{
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 0}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 1}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 2}, 1024, 0}};

    auto &drm0 = static_cast<DrmMockCustom &>(memoryManager.getDrm(device0->getRootDeviceIndex()));
    auto &drm1 = static_cast<DrmMockCustom &>(memoryManager.getDrm(device1->getRootDeviceIndex()));

    drm0.memoryInfo.reset(new MemoryInfo(regionInfo, drm0));
    drm1.memoryInfo.reset(new MemoryInfo(regionInfo, drm1));
    drm0.ioctlHelper.reset(mockIoctlHelper);
    drm0.ioctlExpected.total = -1;
    drm1.ioctlExpected.total = -1;

    MemAdvise memAdviseOp = MemAdvise::setPreferredLocation;
    EXPECT_TRUE(memoryManager.setSharedSystemMemAdvise(nullptr, 0u, memAdviseOp, *device0.get(), *device1.get()));
    EXPECT_EQ(1u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(1u, mockIoctlHelper->numSubDevicesCalled);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetSharedSystemMemAdviseIsCalledThenAdviceSentToIoctlHelper, IsPVC) {

    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleSubDevices.set(2);

    TestedDrmMemoryManager memoryManager(*executionEnvironment);

    auto device0 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));
    auto device1 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 1u));

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        bool setVmSharedSystemMemAdvise(uint64_t handle, const size_t size, const uint32_t attribute, const uint64_t param, const StackVec<uint32_t, 2> &vmIds, uint32_t numSubDevices) override {
            setVmSharedSystemMemAdviseCalled++;
            numSubDevicesCalled = numSubDevices;
            return true;
        }
        uint32_t setVmSharedSystemMemAdviseCalled = 0;
        uint32_t numSubDevicesCalled = 0;
    };

    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    std::vector<MemoryRegion> regionInfo{
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 0}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 1}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 2}, 1024, 0}};

    auto &drm0 = static_cast<DrmMockCustom &>(memoryManager.getDrm(device0->getRootDeviceIndex()));
    auto &drm1 = static_cast<DrmMockCustom &>(memoryManager.getDrm(device1->getRootDeviceIndex()));

    drm0.memoryInfo.reset(new MemoryInfo(regionInfo, drm0));
    drm1.memoryInfo.reset(new MemoryInfo(regionInfo, drm1));
    drm0.ioctlHelper.reset(mockIoctlHelper);
    drm0.ioctlExpected.total = -1;
    drm1.ioctlExpected.total = -1;

    MemAdvise memAdviseOp = MemAdvise::setPreferredLocation;
    EXPECT_TRUE(memoryManager.setSharedSystemMemAdvise(nullptr, 0u, memAdviseOp, *device0.get(), *device1.get()));
    EXPECT_EQ(1u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(2u, mockIoctlHelper->numSubDevicesCalled);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetSharedSystemMemAdviseIsCalledWithIncorrectNumberSubdevicesThenAdviceNotSentToIoctlHelper, IsPVC) {

    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleSubDevices.set(4);

    TestedDrmMemoryManager memoryManager(*executionEnvironment);

    auto device0 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 0u));
    auto device1 = std::unique_ptr<MockDevice>(Device::create<MockDevice>(executionEnvironment, 1u));

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        bool setVmSharedSystemMemAdvise(uint64_t handle, const size_t size, const uint32_t attribute, const uint64_t param, const StackVec<uint32_t, 2> &vmIds, uint32_t numSubDevices) override {
            setVmSharedSystemMemAdviseCalled++;
            numSubDevicesCalled = numSubDevices;
            return true;
        }
        uint32_t setVmSharedSystemMemAdviseCalled = 0;
        uint32_t numSubDevicesCalled = 0;
    };

    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    std::vector<MemoryRegion> regionInfo{
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 0}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 1}, 1024, 0},
        {{drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, 2}, 1024, 0}};

    auto &drm0 = static_cast<DrmMockCustom &>(memoryManager.getDrm(device0->getRootDeviceIndex()));
    auto &drm1 = static_cast<DrmMockCustom &>(memoryManager.getDrm(device1->getRootDeviceIndex()));

    drm0.memoryInfo.reset(new MemoryInfo(regionInfo, drm0));
    drm1.memoryInfo.reset(new MemoryInfo(regionInfo, drm1));
    drm0.ioctlHelper.reset(mockIoctlHelper);
    drm0.ioctlExpected.total = -1;
    drm1.ioctlExpected.total = -1;

    MemAdvise memAdviseOp = MemAdvise::setPreferredLocation;
    EXPECT_FALSE(memoryManager.setSharedSystemMemAdvise(nullptr, 0u, memAdviseOp, *device0.get(), *device1.get()));
    EXPECT_EQ(0u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetSharedSystemAtomicAccessIsCalledForSingleDeviceThenAdviceSentToIoctlHelper) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        bool setVmSharedSystemMemAdvise(uint64_t handle, const size_t size, const uint32_t attribute, const uint64_t param, const StackVec<uint32_t, 2> &vmIds, uint32_t numSubDevices) override {
            setVmSharedSystemMemAdviseCalled++;
            numSubDevicesCalled = numSubDevices;
            return true;
        }
        uint32_t setVmSharedSystemMemAdviseCalled = 0;
        uint32_t numSubDevicesCalled = 0;
    };

    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager.getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    auto subDeviceIds = NEO::SubDeviceIdsVec{0};
    AtomicAccessMode mode = AtomicAccessMode::device;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(1u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(1u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::system;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(2u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(1u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::host;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(3u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(1u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::none;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(4u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(1u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::invalid;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(5u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(1u, mockIoctlHelper->numSubDevicesCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetSharedSystemAtomicAccessIsCalledForTwoSubdevicesThenAdviceSentToIoctlHelper) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        bool setVmSharedSystemMemAdvise(uint64_t handle, const size_t size, const uint32_t attribute, const uint64_t param, const StackVec<uint32_t, 2> &vmIds, uint32_t numSubDevices) override {
            setVmSharedSystemMemAdviseCalled++;
            numSubDevicesCalled = numSubDevices;
            return true;
        }
        uint32_t setVmSharedSystemMemAdviseCalled = 0;
        uint32_t numSubDevicesCalled = 0;
    };

    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager.getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    auto subDeviceIds = NEO::SubDeviceIdsVec{0, 1};
    AtomicAccessMode mode = AtomicAccessMode::device;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(1u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(2u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::system;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(2u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(2u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::host;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(3u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(2u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::none;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(4u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(2u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::invalid;
    EXPECT_TRUE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(5u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(2u, mockIoctlHelper->numSubDevicesCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetSharedSystemAtomicAccessIsCalledForIncorrectNumberSubdevicesThenAdviceNotSentToIoctlHelper) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        bool setVmSharedSystemMemAdvise(uint64_t handle, const size_t size, const uint32_t attribute, const uint64_t param, const StackVec<uint32_t, 2> &vmIds, uint32_t numSubDevices) override {
            setVmSharedSystemMemAdviseCalled++;
            numSubDevicesCalled = numSubDevices;
            return true;
        }
        uint32_t setVmSharedSystemMemAdviseCalled = 0;
        uint32_t numSubDevicesCalled = 0;
    };

    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager.getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    auto subDeviceIds = NEO::SubDeviceIdsVec{0, 1, 2, 3};
    AtomicAccessMode mode = AtomicAccessMode::device;
    EXPECT_FALSE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(0u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(0u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::system;
    EXPECT_FALSE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(0u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(0u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::host;
    EXPECT_FALSE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(0u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(0u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::none;
    EXPECT_FALSE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(0u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(0u, mockIoctlHelper->numSubDevicesCalled);

    mode = AtomicAccessMode::invalid;
    EXPECT_FALSE(memoryManager.setSharedSystemAtomicAccess(nullptr, 0u, mode, subDeviceIds, 0u));
    EXPECT_EQ(0u, mockIoctlHelper->setVmSharedSystemMemAdviseCalled);
    EXPECT_EQ(0u, mockIoctlHelper->numSubDevicesCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenGetSharedSystemAtomicAccessIsCalledThenAdviceReturnedToIoctlHelper) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        AtomicAccessMode getVmSharedSystemAtomicAttribute(uint64_t handle, const size_t size, uint32_t vmIds) override {
            getVmSharedSystemAtomicAttributeCalled++;
            return mode;
        }
        uint32_t getVmSharedSystemAtomicAttributeCalled = 0;
        AtomicAccessMode mode = AtomicAccessMode::none;
    };

    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager.getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    auto subDeviceIds = NEO::SubDeviceIdsVec{0};
    EXPECT_EQ(AtomicAccessMode::none, memoryManager.getSharedSystemAtomicAccess(nullptr, 0u, subDeviceIds, 0u));
    EXPECT_EQ(1u, mockIoctlHelper->getVmSharedSystemAtomicAttributeCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetAtomicAccessIsCalledThenTrueReturned) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);

    DrmAllocation drmAllocation(rootDeviceIndex, 1u /*num gmms*/, AllocationType::unifiedSharedMemory, &bo, nullptr, 0u, 0u, MemoryPool::localMemory);
    EXPECT_EQ(&bo, drmAllocation.getBO());

    size_t size = 16;
    AtomicAccessMode mode = AtomicAccessMode::none;
    EXPECT_TRUE(memoryManager.setAtomicAccess(&drmAllocation, size, mode, rootDeviceIndex));

    mode = AtomicAccessMode::device;
    EXPECT_TRUE(memoryManager.setAtomicAccess(&drmAllocation, size, mode, rootDeviceIndex));

    mode = AtomicAccessMode::system;
    EXPECT_TRUE(memoryManager.setAtomicAccess(&drmAllocation, size, mode, rootDeviceIndex));

    mode = AtomicAccessMode::host;
    EXPECT_TRUE(memoryManager.setAtomicAccess(&drmAllocation, size, mode, rootDeviceIndex));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKmdMigratedSharedAllocationWithMultipleBOsWhenSetMemPrefetchIsCalledWithSubDevicesThenPrefetchBOsToTheseSubDevices) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    SubDeviceIdsVec subDeviceIds{0, 1};
    BufferObject bo0(rootDeviceIndex, mock, 3, 1, 1024, 0);
    BufferObject bo1(rootDeviceIndex, mock, 3, 2, 1024, 0);
    BufferObjects bos{&bo0, &bo1};

    MockDrmAllocation drmAllocation(AllocationType::unifiedSharedMemory, MemoryPool::localMemory, bos);
    drmAllocation.storageInfo.memoryBanks = 0x3;
    drmAllocation.setNumHandles(2);

    memoryManager.allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager.getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    EXPECT_TRUE(memoryManager.setMemPrefetch(&drmAllocation, subDeviceIds, rootDeviceIndex));

    EXPECT_TRUE(drmAllocation.bindBOsCalled);
    EXPECT_TRUE(drmAllocation.prefetchBOCalled);

    ASSERT_EQ(4u, drmAllocation.vmHandleIdsReceived.size());
    ASSERT_EQ(4u, drmAllocation.subDeviceIdsReceived.size());

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[0]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[0]);

    EXPECT_EQ(1u, drmAllocation.vmHandleIdsReceived[1]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[1]);

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[2]);
    EXPECT_EQ(1u, drmAllocation.subDeviceIdsReceived[2]);

    EXPECT_EQ(1u, drmAllocation.vmHandleIdsReceived[3]);
    EXPECT_EQ(1u, drmAllocation.subDeviceIdsReceived[3]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKmdMigratedSharedAllocationWithMultipleBOsWhenSetMemPrefetchIsCalledWithASubDeviceThenPrefetchBOsToTheSubDevices) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    SubDeviceIdsVec subDeviceIds{0};
    BufferObject bo0(rootDeviceIndex, mock, 3, 1, 1024, 0);
    BufferObject bo1(rootDeviceIndex, mock, 3, 2, 1024, 0);
    BufferObjects bos{&bo0, &bo1};

    MockDrmAllocation drmAllocation(AllocationType::unifiedSharedMemory, MemoryPool::localMemory, bos);
    drmAllocation.storageInfo.memoryBanks = 0x3;
    drmAllocation.setNumHandles(2);

    memoryManager.allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager.getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    EXPECT_TRUE(memoryManager.setMemPrefetch(&drmAllocation, subDeviceIds, rootDeviceIndex));

    EXPECT_TRUE(drmAllocation.bindBOsCalled);
    EXPECT_TRUE(drmAllocation.prefetchBOCalled);

    ASSERT_EQ(2u, drmAllocation.vmHandleIdsReceived.size());
    ASSERT_EQ(2u, drmAllocation.subDeviceIdsReceived.size());

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[0]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[0]);

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[1]);
    EXPECT_EQ(1u, drmAllocation.subDeviceIdsReceived[1]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKMDSupportForCrossTileMigrationPolicyAndKmdMigratedSharedAllocationWithMultipleBOsWhenSetMemPrefetchIsCalledWithASubDeviceThenPrefetchBOsToThisSubDevice) {
    DebugManagerStateRestore restore;
    debugManager.flags.KMDSupportForCrossTileMigrationPolicy.set(1);

    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    SubDeviceIdsVec subDeviceIds{0};
    BufferObject bo0(rootDeviceIndex, mock, 3, 1, 1024, 0);
    BufferObject bo1(rootDeviceIndex, mock, 3, 2, 1024, 0);
    BufferObjects bos{&bo0, &bo1};

    MockDrmAllocation drmAllocation(AllocationType::unifiedSharedMemory, MemoryPool::localMemory, bos);
    drmAllocation.storageInfo.memoryBanks = 0x3;
    drmAllocation.setNumHandles(2);

    memoryManager.allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager.getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    EXPECT_TRUE(memoryManager.setMemPrefetch(&drmAllocation, subDeviceIds, rootDeviceIndex));

    EXPECT_TRUE(drmAllocation.bindBOsCalled);
    EXPECT_TRUE(drmAllocation.prefetchBOCalled);

    ASSERT_EQ(2u, drmAllocation.vmHandleIdsReceived.size());
    ASSERT_EQ(2u, drmAllocation.subDeviceIdsReceived.size());

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[0]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[0]);

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[1]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[1]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKMDSupportForCrossTileMigrationPolicyAndKmdMigratedSharedAllocationWithMultipleBOsWhenSetMemPrefetchIsCalledWithSubDevicesThenPrefetchBOsToTheseSubDevices) {
    DebugManagerStateRestore restore;
    debugManager.flags.KMDSupportForCrossTileMigrationPolicy.set(1);

    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    SubDeviceIdsVec subDeviceIds{0, 1};
    BufferObject bo0(rootDeviceIndex, mock, 3, 1, 1024, 0);
    BufferObject bo1(rootDeviceIndex, mock, 3, 2, 1024, 0);
    BufferObjects bos{&bo0, &bo1};

    MockDrmAllocation drmAllocation(AllocationType::unifiedSharedMemory, MemoryPool::localMemory, bos);
    drmAllocation.storageInfo.memoryBanks = 0x3;
    drmAllocation.setNumHandles(2);

    memoryManager.allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager.getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    EXPECT_TRUE(memoryManager.setMemPrefetch(&drmAllocation, subDeviceIds, rootDeviceIndex));

    EXPECT_TRUE(drmAllocation.bindBOsCalled);
    EXPECT_TRUE(drmAllocation.prefetchBOCalled);

    ASSERT_EQ(4u, drmAllocation.vmHandleIdsReceived.size());
    ASSERT_EQ(4u, drmAllocation.subDeviceIdsReceived.size());

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[0]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[0]);

    EXPECT_EQ(1u, drmAllocation.vmHandleIdsReceived[1]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[1]);

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[2]);
    EXPECT_EQ(1u, drmAllocation.subDeviceIdsReceived[2]);

    EXPECT_EQ(1u, drmAllocation.vmHandleIdsReceived[3]);
    EXPECT_EQ(1u, drmAllocation.subDeviceIdsReceived[3]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenKmdMigratedSharedAllocationWithSingleBOWhenSetMemPrefetchIsCalledWithASubDeviceThenPrefetchBOToThisSubdevice) {
    const uint32_t rootDeviceIndex = this->device->getRootDeviceIndex();
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    SubDeviceIdsVec subDeviceIds{0};
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);

    MockDrmAllocation drmAllocation(rootDeviceIndex, AllocationType::unifiedSharedMemory, MemoryPool::localMemory);
    drmAllocation.bufferObjects[0] = &bo;
    drmAllocation.setNumHandles(1);

    memoryManager.allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager.getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    EXPECT_TRUE(memoryManager.setMemPrefetch(&drmAllocation, subDeviceIds, rootDeviceIndex));

    EXPECT_TRUE(drmAllocation.bindBOsCalled);
    EXPECT_TRUE(drmAllocation.prefetchBOCalled);

    ASSERT_EQ(1u, drmAllocation.vmHandleIdsReceived.size());
    ASSERT_EQ(1u, drmAllocation.subDeviceIdsReceived.size());

    EXPECT_EQ(0u, drmAllocation.vmHandleIdsReceived[0]);
    EXPECT_EQ(0u, drmAllocation.subDeviceIdsReceived[0]);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmMemoryManagerWhenSetMemPrefetchFailsToBindBufferObjectThenReturnFalse) {
    TestedDrmMemoryManager memoryManager(false, false, false, *executionEnvironment);
    SubDeviceIdsVec subDeviceIds{0};
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);

    MockDrmAllocation drmAllocation(rootDeviceIndex, AllocationType::unifiedSharedMemory, MemoryPool::localMemory);
    drmAllocation.bufferObjects[0] = &bo;

    memoryManager.allRegisteredEngines[this->device->getRootDeviceIndex()] = EngineControlContainer{this->device->allEngines};
    for (auto &engine : memoryManager.getRegisteredEngines(this->device->getRootDeviceIndex())) {
        engine.osContext->incRefInternal();
    }

    drmAllocation.bindBOsRetValue = -1;

    EXPECT_FALSE(memoryManager.setMemPrefetch(&drmAllocation, subDeviceIds, rootDeviceIndex));

    EXPECT_TRUE(drmAllocation.bindBOsCalled);
    EXPECT_FALSE(drmAllocation.prefetchBOCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenPrefetchSharedSystemAllocIsCalledThenReturnTrue) {

    uint8_t data{};

    auto subDeviceIds = NEO::SubDeviceIdsVec{0};
    EXPECT_TRUE(memoryManager->prefetchSharedSystemAlloc(&data, sizeof(data), subDeviceIds, mockRootDeviceIndex));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenPrefetchSharedSystemAllocIsCalledThenReturnFalse) {

    class MyMockIoctlHelper : public MockIoctlHelper {
        using MockIoctlHelper::MockIoctlHelper;

      public:
        bool setVmSharedSystemMemPrefetch(uint64_t start, uint64_t length, uint32_t region, uint32_t vmId) override {
            setVmSharedSystemMemPrefetchCalled++;
            return false;
        }
        uint32_t setVmSharedSystemMemPrefetchCalled = 0;
    };
    auto mockIoctlHelper = new MyMockIoctlHelper(*mock);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    uint8_t data{};

    auto subDeviceIds = NEO::SubDeviceIdsVec{0};
    EXPECT_FALSE(memoryManager->prefetchSharedSystemAlloc(&data, sizeof(data), subDeviceIds, mockRootDeviceIndex));
    EXPECT_EQ(1u, mockIoctlHelper->setVmSharedSystemMemPrefetchCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenPageFaultIsUnSupportedWhenCallingBindBoOnBufferAllocationThenAllocationShouldNotPageFaultAndExplicitResidencyIsNotRequired) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->initializeMemoryManager();

    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[0]);
    EXPECT_FALSE(drm.pageFaultSupported);

    OsContextLinux osContext(drm, 0, 0u, EngineDescriptorHelper::getDefaultDescriptor());
    osContext.ensureContextInitialized();
    uint32_t vmHandleId = 0;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;

    std::vector<BufferObject *> bufferObjects;
    allocation.bindBO(&bo, &osContext, vmHandleId, &bufferObjects, true, false);

    EXPECT_FALSE(allocation.shouldAllocationPageFault(&drm));
    EXPECT_FALSE(bo.isExplicitResidencyRequired());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenPageFaultIsSupportedAndKmdMigrationEnabledForBuffersWhenCallingBindBoOnBufferAllocationThenAllocationShouldPageFaultAndExplicitResidencyIsNotRequired) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableRecoverablePageFaults.set(true);

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->initializeMemoryManager();

    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[0]);
    EXPECT_FALSE(drm.pageFaultSupported);

    OsContextLinux osContext(drm, 0, 0u, EngineDescriptorHelper::getDefaultDescriptor());
    osContext.ensureContextInitialized();
    uint32_t vmHandleId = 0;

    MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    allocation.bufferObjects[0] = &bo;

    for (auto useKmdMigrationForBuffers : {-1, 0, 1}) {
        debugManager.flags.UseKmdMigrationForBuffers.set(useKmdMigrationForBuffers);

        std::vector<BufferObject *> bufferObjects;
        allocation.bindBO(&bo, &osContext, vmHandleId, &bufferObjects, true, false);

        if (useKmdMigrationForBuffers > 0) {
            EXPECT_TRUE(allocation.shouldAllocationPageFault(&drm));
            EXPECT_FALSE(bo.isExplicitResidencyRequired());
        } else {
            EXPECT_FALSE(allocation.shouldAllocationPageFault(&drm));
            EXPECT_TRUE(bo.isExplicitResidencyRequired());
        }
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenPageFaultIsSupportedWhenCallingBindBoOnAllocationThatShouldPageFaultThenExplicitResidencyIsNotRequired) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->rootDeviceEnvironments[0]->initGmm();
    executionEnvironment->initializeMemoryManager();

    DrmMock drm(*executionEnvironment->rootDeviceEnvironments[0]);
    drm.pageFaultSupported = true;

    OsContextLinux osContext(drm, 0, 0u, EngineDescriptorHelper::getDefaultDescriptor());
    osContext.ensureContextInitialized();
    uint32_t vmHandleId = 0;

    struct MockDrmAllocationToTestPageFault : MockDrmAllocation {
        MockDrmAllocationToTestPageFault() : MockDrmAllocation(0u, AllocationType::buffer, MemoryPool::localMemory) {};
        bool shouldAllocationPageFault(const Drm *drm) override {
            return shouldPageFault;
        }
        bool shouldPageFault = false;
    };

    for (auto shouldAllocationPageFault : {false, true}) {
        MockBufferObject bo(rootDeviceIndex, &drm, 3, 0, 0, 1);
        MockDrmAllocationToTestPageFault allocation;
        allocation.bufferObjects[0] = &bo;
        allocation.shouldPageFault = shouldAllocationPageFault;

        std::vector<BufferObject *> bufferObjects;
        allocation.bindBO(&bo, &osContext, vmHandleId, &bufferObjects, true, false);

        EXPECT_EQ(shouldAllocationPageFault, allocation.shouldAllocationPageFault(&drm));
        EXPECT_EQ(!shouldAllocationPageFault, bo.isExplicitResidencyRequired());
    }
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenGetSizeOfChunkFor2ChunksThenActualValueReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.NumberOfBOChunks.set(2);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = MemoryConstants::megaByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenGetSizeOfChunkFor3ChunksThenCorrectedValueReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.NumberOfBOChunks.set(3);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = MemoryConstants::megaByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenGetSizeOfChunkFor6ChunksThenCorrectedValueReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.NumberOfBOChunks.set(6);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = 512 * MemoryConstants::kiloByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenGetSizeOfChunkForUnevenChunksThenCorrectedValueReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.NumberOfBOChunks.set(2);
    size_t allocSize = 2 * MemoryConstants::megaByte + 64 * MemoryConstants::kiloByte;
    size_t expectedSize = 704 * MemoryConstants::kiloByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenGetSizeOfChunkFor1ChunkThenDefaultMinimumChunkSizeReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.NumberOfBOChunks.set(1);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = 64 * MemoryConstants::kiloByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenGetSizeOfChunkForTooManyChunksThenDefaultMinimumChunkSizeReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.NumberOfBOChunks.set(10000);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = 64 * MemoryConstants::kiloByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenSetChunkSizeThenSameSizeReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetBOChunkingSize.set(64 * MemoryConstants::kiloByte);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = 64 * MemoryConstants::kiloByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenSetChunkSizeThenCorrectedSizeReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetBOChunkingSize.set(100000);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = 64 * MemoryConstants::kiloByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenSetChunkSizeTooLargeThenCorrectedSizeReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetBOChunkingSize.set(4000000);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = MemoryConstants::megaByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenSetChunkSizeTooSmallThenCorrectedSizeReturned) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetBOChunkingSize.set(4000);
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t expectedSize = 64 * MemoryConstants::kiloByte;
    size_t chunkSize = memoryManager->getSizeOfChunk(allocSize);
    EXPECT_EQ(expectedSize, chunkSize);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCheckAllocationForChunkingReturnTrue) {
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t minSize = 2 * MemoryConstants::megaByte;
    bool subDeviceEnabled = true;
    bool debugDisabled = true;
    bool modeEnabled = true;
    bool bufferEnabled = true;
    EXPECT_TRUE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
    minSize = MemoryConstants::megaByte;
    EXPECT_TRUE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCheckAllocationForChunkingWithImproperAllocSizeReturnFalse) {
    size_t allocSize = 2098000;
    size_t minSize = 2 * MemoryConstants::megaByte;
    bool subDeviceEnabled = true;
    bool debugDisabled = true;
    bool modeEnabled = true;
    bool bufferEnabled = true;
    EXPECT_FALSE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCheckAllocationForChunkingWithUnevenNumberChunksReturnsFalse) {
    size_t allocSize = 2 * MemoryConstants::megaByte + 64 * MemoryConstants::kiloByte;
    size_t minSize = 2 * MemoryConstants::megaByte;
    bool subDeviceEnabled = true;
    bool debugDisabled = true;
    bool modeEnabled = true;
    bool bufferEnabled = true;
    EXPECT_FALSE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCheckAllocationForChunkingWithAllocationLessThanMinSizeReturnsFalse) {
    size_t allocSize = 100000;
    size_t minSize = 2 * MemoryConstants::megaByte;
    bool subDeviceEnabled = true;
    bool debugDisabled = true;
    bool modeEnabled = true;
    bool bufferEnabled = true;
    EXPECT_FALSE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCheckAllocationForChunkingWithBooleanInputFalseReturnsFalse) {
    size_t allocSize = 2 * MemoryConstants::megaByte;
    size_t minSize = 2 * MemoryConstants::megaByte;
    bool subDeviceEnabled = true;
    bool debugDisabled = true;
    bool modeEnabled = true;
    bool bufferEnabled = true;
    EXPECT_TRUE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
    subDeviceEnabled = false;
    EXPECT_FALSE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
    subDeviceEnabled = true;
    debugDisabled = false;
    EXPECT_FALSE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
    debugDisabled = true;
    modeEnabled = false;
    EXPECT_FALSE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
    modeEnabled = true;
    bufferEnabled = false;
    EXPECT_FALSE(memoryManager->checkAllocationForChunking(allocSize, minSize, subDeviceEnabled, debugDisabled, modeEnabled, bufferEnabled));
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCreateBufferObjectInMemoryRegionIsCalledWithoutMemoryInfoThenNullBufferObjectIsReturned) {
    mock->memoryInfo.reset(nullptr);

    auto gpuAddress = 0x1234u;
    auto size = MemoryConstants::pageSize;

    auto bo = std::unique_ptr<BufferObject>(memoryManager->createBufferObjectInMemoryRegion(rootDeviceIndex, nullptr, AllocationType::buffer, gpuAddress, size, MemoryBanks::mainBank, 1, -1, false, false, false));
    EXPECT_EQ(nullptr, bo);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCreateBufferObjectInMemoryRegionIsCalledWithZeroSizeThenNullBufferObjectIsReturned) {
    auto gpuAddress = 0x1234u;
    auto size = 0u;

    auto bo = std::unique_ptr<BufferObject>(memoryManager->createBufferObjectInMemoryRegion(rootDeviceIndex, nullptr, AllocationType::buffer, gpuAddress, size, MemoryBanks::mainBank, 1, -1, false, false, false));
    EXPECT_EQ(nullptr, bo);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUseKmdMigrationForBuffersWhenGraphicsAllocationInDevicePoolIsAllocatedForBufferWithSeveralMemoryBanksThenCreateGemObjectWithMultipleRegions) {
    debugManager.flags.UseKmdMigrationForBuffers.set(1);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(allocData.storageInfo.memoryBanks, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->banks);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUseKmdMigrationForBuffersWhenGraphicsAllocationInPhysicalLocalMemoryIsAllocatedForBufferWithSeveralMemoryBanksThenCreateGemObjectWithMultipleRegions) {
    debugManager.flags.UseKmdMigrationForBuffers.set(1);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(0u, allocation->getGpuAddress());

    EXPECT_EQ(allocData.storageInfo.memoryBanks, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->banks);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUAllocationInPhysicalLocalMemoryIsAllocatedWithNoCacheRegionThenFailureReturned) {
    debugManager.flags.UseKmdMigrationForBuffers.set(1);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;
    allocData.cacheRegion = 0xFFFF;

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(0));
    drm.cacheInfo.reset(nullptr);

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMemoryAllocationWithNoSetPairAndOneHandleAndCommandBufferTypeThenNoPairHandleIsPassed) {
    VariableBackup<bool> backupSetPairCallParent{&mock->getSetPairAvailableCall.callParent, false};
    VariableBackup<bool> backupSetPairReturnValue{&mock->getSetPairAvailableCall.returnValue, true};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::commandBuffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b01;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(-1, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->pairHandlePassed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalLocalMemoryAllocationThenSuccessAndNoVirtualMemoryAssigned) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::commandBuffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b01;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(0u, allocation->getGpuAddress());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMemoryAllocationWithSetPairAndOneHandleThenThenNoPairHandleIsPassed) {
    VariableBackup<bool> backupSetPairCallParent{&mock->getSetPairAvailableCall.callParent, false};
    VariableBackup<bool> backupSetPairReturnValue{&mock->getSetPairAvailableCall.returnValue, true};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b01;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(-1, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->pairHandlePassed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMemoryAllocationWithSetPairAndTwoHandlesThenPairHandleIsPassed) {
    VariableBackup<bool> backupSetPairCallParent{&mock->getSetPairAvailableCall.callParent, false};
    VariableBackup<bool> backupSetPairReturnValue{&mock->getSetPairAvailableCall.returnValue, true};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_NE(-1, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->pairHandlePassed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenMemoryAllocationWithLessThanChunkingSizeAllowedThenChunkingIsNotUsed) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::chunkThreshold / 4;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(false, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->isChunkedUsed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenMemoryAllocationWithMoreThanChunkingSizeAllowedThenChunkingIsUsed) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x3};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;
    allocData.storageInfo.subDeviceBitfield = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(true, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->isChunkedUsed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenDeviceMemoryAllocationWithChunkingModeSetToSharedThenNoChunkingIsNotUsed) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x1};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->storageInfo.isChunked);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenDeviceMemoryAllocationWithChunkingModeSetToDeviceAndOnlyOneTileThenChunkingIsNotUsed) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x2};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;
    allocData.storageInfo.subDeviceBitfield = 0b01;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->storageInfo.isChunked);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenDeviceMemoryAllocationWithChunkingModeSetToDeviceThenChunkingIsUsed) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x2};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;
    allocData.storageInfo.subDeviceBitfield = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_TRUE(allocation->storageInfo.isChunked);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenDeviceMemoryAllocationWithChunkingModeSetToDeviceAndChunkingSizeNotAlignedThenChunkingIsNotUsed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.NumberOfBOChunks.set(64);

    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x2};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->storageInfo.isChunked);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenDeviceMemoryAllocationWithChunkingModeSetToDeviceAndSizeLessThanMinimalThenChunkingIsNotUsed) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x2};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_FALSE(allocation->storageInfo.isChunked);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenMemoryAllocationWithMoreThanChunkingSizeAllowedWithDebuggingEnabledThenChunkingIsNotUsed) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x3};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    executionEnvironment->setDebuggingMode(DebuggingMode::offline);

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(false, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->isChunkedUsed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest,
       givenMemoryAllocationWithMoreThanChunkingSizeAllowedAndFailGemCreateExtThenNullptrIsReturned) {
    VariableBackup<bool> backupChunkingCallParent{&mock->getChunkingAvailableCall.callParent, false};
    VariableBackup<bool> backupChunkingReturnValue{&mock->getChunkingAvailableCall.returnValue, true};
    VariableBackup<bool> backupChunkingModeCallParent{&mock->getChunkingModeCall.callParent, false};
    VariableBackup<uint32_t> backupChunkingModeReturnValue{&mock->getChunkingModeCall.returnValue, 0x3};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;
    allocData.storageInfo.subDeviceBitfield = 0b11;
    static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->failOnCreateGemExtWithMultipleRegions = true;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMemoryAllocationWithNoSetPairAndTwoHandlesThenPairHandleIsPassed) {
    VariableBackup<bool> backupSetPairCallParent{&mock->getSetPairAvailableCall.callParent, false};
    VariableBackup<bool> backupSetPairReturnValue{&mock->getSetPairAvailableCall.returnValue, false};

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.memoryBanks = 0b11;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_EQ(-1, static_cast<MockedMemoryInfo *>(mock->getMemoryInfo())->pairHandlePassed);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUseSystemMemoryFlagWhenGraphicsAllocationInDevicePoolIsAllocatedThenNullptrIsReturned) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.useSystemMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::RetryInNonDevicePool, status);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenSvmGpuAllocationWhenHostPtrProvidedThenUseHostPtrAsGpuVa) {
    size_t size = 2 * MemoryConstants::megaByte;
    AllocationProperties properties{rootDeviceIndex, false, size, AllocationType::svmGpu, false, mockDeviceBitfield};
    properties.alignment = size;
    void *svmPtr = reinterpret_cast<void *>(2 * size);

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties, svmPtr));
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(size, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(nullptr, allocation->getDriverAllocatedCpuPtr());

    EXPECT_EQ(svmPtr, reinterpret_cast<void *>(allocation->getGpuAddress()));

    EXPECT_EQ(0u, allocation->getReservedAddressSize());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenAllowed32BitWhen32BitIsNotForcedThenGraphicsAllocationInDevicePoolReturnsLocalMemoryAllocation) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allow32Bit = true;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenAllocationWithKernelIsaWhenAllocatingInDevicePoolOnAllMemoryBanksThenCreateFourBufferObjectsWithSameGpuVirtualAddressAndSize) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 3 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.storageInfo.memoryBanks = maxNBitValue(MemoryBanks::getBankForLocalMemory(3));
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    AllocationType isaTypes[] = {AllocationType::kernelIsa, AllocationType::kernelIsaInternal};
    for (uint32_t i = 0; i < 2; i++) {
        allocData.type = isaTypes[i];
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
        EXPECT_NE(0u, allocation->getGpuAddress());
        EXPECT_EQ(EngineLimits::maxHandleCount, allocation->getNumGmms());

        auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
        auto alignmentSize = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
        auto expectedSize = alignUp(allocData.size, alignmentSize);

        auto drmAllocation = static_cast<DrmAllocation *>(allocation);
        auto &bos = drmAllocation->getBOs();
        auto boAddress = drmAllocation->getGpuAddress();
        for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
            auto bo = bos[handleId];
            ASSERT_NE(nullptr, bo);
            auto boSize = allocation->getGmm(handleId)->gmmResourceInfo->getSizeAllocation();
            EXPECT_EQ(boAddress, bo->peekAddress());
            EXPECT_EQ(boSize, bo->peekSize());
            EXPECT_EQ(expectedSize, boSize);
        }

        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenAllocationWithLargeBufferWhenAllocatingInLocalPhysicalMemoryOnAllMemoryBanksThenCreateFourBufferObjectsWithContiguousGpuVirtualAddressesAndPartialSizes) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    uint64_t gpuAddress = 0x1234;
    allocData.allFlags = 0;
    allocData.size = 18 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = maxNBitValue(MemoryBanks::getBankForLocalMemory(3));
    allocData.storageInfo.multiStorage = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_EQ(0u, allocation->getGpuAddress());
    EXPECT_EQ(EngineLimits::maxHandleCount, allocation->getNumGmms());
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, 0u));
    EXPECT_EQ(0u, allocation->getGpuAddress());

    auto gmmHelper = device->getGmmHelper();
    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_EQ(gmmHelper->canonize(gpuAddress), mappedAllocation->getGpuAddress());

    auto &bos = mappedAllocation->getBOs();
    auto boAddress = gpuAddress;
    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        auto bo = bos[handleId];
        ASSERT_NE(nullptr, bo);
        auto boSize = allocation->getGmm(handleId)->gmmResourceInfo->getSizeAllocation();
        EXPECT_EQ(boAddress, bo->peekAddress());
        EXPECT_EQ(boSize, bo->peekSize());
        EXPECT_EQ(boSize, handleId == 0 || handleId == 1 ? 5 * MemoryConstants::pageSize64k : 4 * MemoryConstants::pageSize64k);
        boAddress += boSize;
    }
    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuAddress, allocData.size, osContext, rootDeviceIndex));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(0u, allocation->getGpuAddress());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenAllocationWithKernelIsaWhenAllocationInLocalPhysicalMemoryAndDeviceBitfieldWithHolesThenCorrectAllocationCreated) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::kernelIsa;
    allocData.storageInfo.memoryBanks = 0b1011;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto kernelIsaAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));

    EXPECT_NE(nullptr, kernelIsaAllocation);

    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, kernelIsaAllocation, gpuAddress, allocData.size, nullptr, 0u));

    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    auto gpuAddressReserved = mappedAllocation->getGpuAddress();
    auto &bos = mappedAllocation->getBOs();

    EXPECT_NE(nullptr, bos[0]);
    EXPECT_EQ(gpuAddressReserved, bos[0]->peekAddress());
    EXPECT_NE(nullptr, bos[1]);
    EXPECT_EQ(gpuAddressReserved, bos[1]->peekAddress());

    EXPECT_EQ(nullptr, bos[2]);

    EXPECT_NE(nullptr, bos[3]);
    EXPECT_EQ(gpuAddressReserved, bos[3]->peekAddress());

    auto &storageInfo = mappedAllocation->storageInfo;
    EXPECT_EQ(0b1011u, storageInfo.memoryBanks.to_ulong());

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuAddress, allocData.size, osContext, rootDeviceIndex));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    memoryManager->freeGraphicsMemory(kernelIsaAllocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenVmBindAvailabilityWhenQueryingSupportsPhysicalDeviceMemoryMultiMappingThenAvailabilityIsReturned) {
    mock->isVmBindAvailableCall.callParent = false;

    mock->isVmBindAvailableCall.returnValue = true;
    EXPECT_TRUE(memoryManager->supportsPhysicalDeviceMemoryMultiMapping(rootDeviceIndex));

    mock->isVmBindAvailableCall.returnValue = false;
    EXPECT_FALSE(memoryManager->supportsPhysicalDeviceMemoryMultiMapping(rootDeviceIndex));
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalDeviceMemoryWhenMappedToTwoVirtualAddressesThenBothMappingsCoexistAndShareThePhysicalHandle) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 8 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    auto physicalBo = allocation->getBOs()[0];
    ASSERT_NE(nullptr, physicalBo);
    auto physicalHandle = physicalBo->peekHandle();
    auto baseAddress = physicalBo->peekAddress();
    auto gmmHelper = device->getGmmHelper();

    uint64_t gpuAddress0 = 0x100000;
    uint64_t gpuAddress1 = 0x200000;

    MultiGraphicsAllocation mappingA(rootDeviceIndex);
    MultiGraphicsAllocation mappingB(rootDeviceIndex);

    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingA, allocation, gpuAddress0, allocData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingB, allocation, gpuAddress1, allocData.size, nullptr, 0u));

    auto mappedA = static_cast<DrmAllocation *>(mappingA.getGraphicsAllocation(rootDeviceIndex));
    auto mappedB = static_cast<DrmAllocation *>(mappingB.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedA);
    ASSERT_NE(nullptr, mappedB);
    EXPECT_NE(mappedA, mappedB);
    EXPECT_NE(mappedA, static_cast<DrmAllocation *>(allocation));

    auto boA = mappedA->getBOs()[0];
    auto boB = mappedB->getBOs()[0];
    ASSERT_NE(nullptr, boA);
    ASSERT_NE(nullptr, boB);
    EXPECT_NE(boA, boB);

    EXPECT_EQ(gmmHelper->canonize(gpuAddress0 + baseAddress), boA->peekAddress());
    EXPECT_EQ(gmmHelper->canonize(gpuAddress1 + baseAddress), boB->peekAddress());
    EXPECT_EQ(physicalHandle, boA->peekHandle());
    EXPECT_EQ(physicalHandle, boB->peekHandle());

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingA, mappedA, gpuAddress0, allocData.size, osContext, rootDeviceIndex));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingB, mappedB, gpuAddress1, allocData.size, osContext, rootDeviceIndex));
    EXPECT_EQ(nullptr, mappingA.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(nullptr, mappingB.getGraphicsAllocation(rootDeviceIndex));

    EXPECT_EQ(baseAddress, physicalBo->peekAddress());
    EXPECT_EQ(physicalHandle, physicalBo->peekHandle());

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalDeviceMemoryMappingWhenUnmappedThenParkedBufferObjectIsMovedOffTheVirtualAddressUntilMappedAgain) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    const auto baseAddress = allocation->getBOs()[0]->peekAddress();
    const uint64_t gpuRange = 0x100000;
    auto osContext = device->getDefaultEngine().osContext;

    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocData.size, nullptr, 0u));
    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    auto mappingBo = mappedAllocation->getBOs()[0];
    EXPECT_EQ(device->getGmmHelper()->canonize(gpuRange + baseAddress), mappingBo->peekAddress());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocData.size, osContext, rootDeviceIndex));
    EXPECT_EQ(baseAddress, mappingBo->peekAddress());
    EXPECT_EQ(0u, mappingBo->getVirtualMappingSize());

    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocData.size, nullptr, 0u));
    EXPECT_EQ(mappedAllocation, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(device->getGmmHelper()->canonize(gpuRange + baseAddress), mappingBo->peekAddress());
    EXPECT_EQ(allocData.size, mappingBo->getVirtualMappingSize());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocData.size, osContext, rootDeviceIndex));
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUnmappedPhysicalDeviceMemoryWhenMappedAtAnotherVirtualAddressThenParkedMappingIsPlacedThereWithAndWithoutVmBind) {
    mock->isVmBindAvailableCall.callParent = false;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    const size_t secondMappingSize = allocData.size / 2;
    auto osContext = device->getDefaultEngine().osContext;
    auto gmmHelper = device->getGmmHelper();

    for (const bool vmBindAvailable : {false, true}) {
        mock->isVmBindAvailableCall.returnValue = vmBindAvailable;
        auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
        ASSERT_NE(nullptr, allocation);
        const auto baseAddress = allocation->getBOs()[0]->peekAddress();

        MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
        ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, firstGpuRange, allocData.size, nullptr, 0u));
        auto firstMapping = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
        ASSERT_NE(nullptr, firstMapping);
        EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, firstMapping, firstGpuRange, allocData.size, osContext, rootDeviceIndex));

        ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, secondGpuRange, secondMappingSize, nullptr, 0u));
        auto secondMapping = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
        ASSERT_NE(nullptr, secondMapping);
        EXPECT_EQ(firstMapping, secondMapping);
        EXPECT_EQ(0u, allocation->getPhysicalMappingsInfo().parkedMappings.size());
        EXPECT_EQ(gmmHelper->canonize(secondGpuRange), secondMapping->getGpuAddress());
        EXPECT_EQ(secondMappingSize, secondMapping->getUnderlyingBufferSize());
        EXPECT_EQ(gmmHelper->canonize(secondGpuRange + baseAddress), secondMapping->getBOs()[0]->peekAddress());

        EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, secondMapping, secondGpuRange, secondMappingSize, osContext, rootDeviceIndex));
        memoryManager->freeGraphicsMemory(allocation);
    }
    mock->isVmBindAvailableCall.callParent = true;
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenRegisterSysMemAllocFailingWhenMappingParkedMappingAtAnotherVirtualAddressThenMappingStaysParkedOffTheVirtualAddressWithAndWithoutVmBind) {
    mock->isVmBindAvailableCall.callParent = false;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    auto osContext = device->getDefaultEngine().osContext;

    for (const bool vmBindAvailable : {false, true}) {
        mock->isVmBindAvailableCall.returnValue = vmBindAvailable;
        auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalDeviceMemory(allocData, status));
        ASSERT_NE(nullptr, allocation);
        const auto baseAddress = allocation->getBOs()[0]->peekAddress();

        MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
        ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, firstGpuRange, allocData.size, nullptr, 0u));
        auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
        ASSERT_NE(nullptr, mappedAllocation);
        EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, firstGpuRange, allocData.size, osContext, rootDeviceIndex));

        memoryManager->failRegisterSysMemAlloc = true;
        EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, secondGpuRange, allocData.size, nullptr, 0u));
        EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
        EXPECT_EQ(0u, allocation->getPhysicalMappingsInfo().liveMappingsCount);
        ASSERT_EQ(1u, allocation->getPhysicalMappingsInfo().parkedMappings.size());
        EXPECT_EQ(mappedAllocation, allocation->getPhysicalMappingsInfo().parkedMappings[0].mappedAllocation);
        EXPECT_EQ(secondGpuRange, allocation->getPhysicalMappingsInfo().parkedMappings[0].gpuRange);
        EXPECT_EQ(baseAddress, mappedAllocation->getBOs()[0]->peekAddress());
        EXPECT_EQ(0u, mappedAllocation->getBOs()[0]->getVirtualMappingSize());

        memoryManager->failRegisterSysMemAlloc = false;
        memoryManager->freeGraphicsMemory(allocation);
    }
    mock->isVmBindAvailableCall.callParent = true;
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenSeveralParkedPhysicalDeviceMemoryMappingsWhenMappingTheRangeOfOneAndThenANewRangeThenMatchingOneIsReusedFirstAndRemainingOneIsPlacedAtNewRange) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    const auto baseAddress = allocation->getBOs()[0]->peekAddress();
    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x200000;
    const uint64_t thirdGpuRange = 0x300000;
    auto osContext = device->getDefaultEngine().osContext;
    auto gmmHelper = device->getGmmHelper();

    MultiGraphicsAllocation firstMultiGraphicsAllocation(rootDeviceIndex);
    MultiGraphicsAllocation secondMultiGraphicsAllocation(rootDeviceIndex);
    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(firstMultiGraphicsAllocation, allocation, firstGpuRange, allocData.size, nullptr, 0u));
    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMultiGraphicsAllocation, allocation, secondGpuRange, allocData.size, nullptr, 0u));
    auto firstMapping = static_cast<DrmAllocation *>(firstMultiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    auto secondMapping = static_cast<DrmAllocation *>(secondMultiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, firstMapping);
    ASSERT_NE(nullptr, secondMapping);
    ASSERT_NE(firstMapping, secondMapping);
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(firstMultiGraphicsAllocation, firstMapping, firstGpuRange, allocData.size, osContext, rootDeviceIndex));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMultiGraphicsAllocation, secondMapping, secondGpuRange, allocData.size, osContext, rootDeviceIndex));
    const auto &parkedMappings = allocation->getPhysicalMappingsInfo().parkedMappings;
    ASSERT_EQ(2u, parkedMappings.size());

    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(secondMultiGraphicsAllocation, allocation, secondGpuRange, allocData.size, nullptr, 0u));
    EXPECT_EQ(secondMapping, secondMultiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(gmmHelper->canonize(secondGpuRange + baseAddress), secondMapping->getBOs()[0]->peekAddress());
    ASSERT_EQ(1u, parkedMappings.size());
    EXPECT_EQ(firstMapping, parkedMappings[0].mappedAllocation);
    EXPECT_EQ(firstGpuRange, parkedMappings[0].gpuRange);

    MultiGraphicsAllocation thirdMultiGraphicsAllocation(rootDeviceIndex);
    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(thirdMultiGraphicsAllocation, allocation, thirdGpuRange, allocData.size, nullptr, 0u));
    EXPECT_EQ(firstMapping, thirdMultiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(gmmHelper->canonize(thirdGpuRange), firstMapping->getGpuAddress());
    EXPECT_EQ(gmmHelper->canonize(thirdGpuRange + baseAddress), firstMapping->getBOs()[0]->peekAddress());
    EXPECT_EQ(gmmHelper->canonize(secondGpuRange + baseAddress), secondMapping->getBOs()[0]->peekAddress());
    EXPECT_TRUE(parkedMappings.empty());
    EXPECT_EQ(2u, allocation->getPhysicalMappingsInfo().liveMappingsCount);

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(secondMultiGraphicsAllocation, secondMapping, secondGpuRange, allocData.size, osContext, rootDeviceIndex));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(thirdMultiGraphicsAllocation, firstMapping, thirdGpuRange, allocData.size, osContext, rootDeviceIndex));
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalDeviceMemoryRepeatedlyMappedAndUnmappedAtNewVirtualAddressesThenOneMappingAndItsBufferObjectAreReusedWithAndWithoutVmBind) {
    mock->isVmBindAvailableCall.callParent = false;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    auto osContext = device->getDefaultEngine().osContext;
    auto gmmHelper = device->getGmmHelper();

    for (const bool vmBindAvailable : {false, true}) {
        mock->isVmBindAvailableCall.returnValue = vmBindAvailable;
        auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
        ASSERT_NE(nullptr, allocation);
        const auto baseAddress = allocation->getBOs()[0]->peekAddress();

        DrmAllocation *mapping = nullptr;
        BufferObject *mappingBo = nullptr;
        MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
        for (const uint64_t gpuRange : {0x100000ull, 0x200000ull, 0x300000ull, 0x400000ull}) {
            ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocData.size, nullptr, 0u));
            auto currentMapping = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
            ASSERT_NE(nullptr, currentMapping);
            if (mapping == nullptr) {
                mapping = currentMapping;
                mappingBo = currentMapping->getBOs()[0];
            }
            EXPECT_EQ(mapping, currentMapping);
            EXPECT_EQ(mappingBo, currentMapping->getBOs()[0]);
            EXPECT_EQ(gmmHelper->canonize(gpuRange), currentMapping->getGpuAddress());
            EXPECT_EQ(gmmHelper->canonize(gpuRange + baseAddress), mappingBo->peekAddress());
            EXPECT_TRUE(allocation->getPhysicalMappingsInfo().parkedMappings.empty());

            EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, currentMapping, gpuRange, allocData.size, osContext, rootDeviceIndex));
            ASSERT_EQ(1u, allocation->getPhysicalMappingsInfo().parkedMappings.size());
            EXPECT_EQ(gpuRange, allocation->getPhysicalMappingsInfo().parkedMappings[0].gpuRange);
        }
        memoryManager->freeGraphicsMemory(allocation);
    }
    mock->isVmBindAvailableCall.callParent = true;
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUnmappedPhysicalDeviceMemoryWhenMappedAtAnotherVirtualAddressWithOffsetThenReusedBufferObjectCarriesNewOffsetAndSizeUntilUnmapped) {
    mock->isVmBindAvailableCall.callParent = false;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 8 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    const uint64_t firstGpuRange = 0x100000;
    const uint64_t secondGpuRange = 0x400000;
    const size_t secondMappingSize = 2 * MemoryConstants::pageSize64k;
    const size_t secondOffset = 2 * MemoryConstants::pageSize;
    auto osContext = device->getDefaultEngine().osContext;
    auto gmmHelper = device->getGmmHelper();

    for (const bool vmBindAvailable : {false, true}) {
        mock->isVmBindAvailableCall.returnValue = vmBindAvailable;
        auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
        ASSERT_NE(nullptr, allocation);
        auto physicalBo = allocation->getBOs()[0];
        const auto baseAddress = physicalBo->peekAddress();

        MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
        ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, firstGpuRange, allocData.size, nullptr, 0u));
        auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
        ASSERT_NE(nullptr, mappedAllocation);
        auto mappingBo = mappedAllocation->getBOs()[0];
        EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, firstGpuRange, allocData.size, osContext, rootDeviceIndex));

        ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, secondGpuRange, secondMappingSize, nullptr, secondOffset));
        EXPECT_EQ(mappedAllocation, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
        EXPECT_EQ(mappingBo, mappedAllocation->getBOs()[0]);
        const auto expectedBoAddress = vmBindAvailable ? secondGpuRange + baseAddress : secondGpuRange + baseAddress - secondOffset;
        EXPECT_EQ(gmmHelper->canonize(expectedBoAddress), mappingBo->peekAddress());
        EXPECT_EQ(secondOffset, mappingBo->getPhysicalMemoryOffset());
        EXPECT_EQ(secondMappingSize, mappingBo->getVirtualMappingSize());
        EXPECT_EQ(gmmHelper->canonize(secondGpuRange), mappedAllocation->getGpuAddress());
        EXPECT_EQ(secondMappingSize, mappedAllocation->getUnderlyingBufferSize());
        EXPECT_EQ(baseAddress, physicalBo->peekAddress());
        EXPECT_EQ(0u, physicalBo->getPhysicalMemoryOffset());
        EXPECT_EQ(0u, physicalBo->getVirtualMappingSize());

        EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, secondGpuRange, secondMappingSize, osContext, rootDeviceIndex));
        EXPECT_EQ(baseAddress, mappingBo->peekAddress());
        EXPECT_EQ(0u, mappingBo->getPhysicalMemoryOffset());
        EXPECT_EQ(0u, mappingBo->getVirtualMappingSize());
        memoryManager->freeGraphicsMemory(allocation);
    }
    mock->isVmBindAvailableCall.callParent = true;
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalDeviceMemoryMappedToVirtualAddressesThenMappingsAreNotCountedInUsedLocalMemory) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 8 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    auto usedBeforeMap = memoryManager->getUsedLocalMemorySize(rootDeviceIndex);

    MultiGraphicsAllocation mappingA(rootDeviceIndex);
    MultiGraphicsAllocation mappingB(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingA, allocation, 0x100000, allocData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingB, allocation, 0x200000, allocData.size, nullptr, 0u));

    EXPECT_EQ(usedBeforeMap, memoryManager->getUsedLocalMemorySize(rootDeviceIndex));

    auto mappedA = static_cast<DrmAllocation *>(mappingA.getGraphicsAllocation(rootDeviceIndex));
    auto mappedB = static_cast<DrmAllocation *>(mappingB.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_TRUE(mappedA->isSharedPhysicalMemoryMapping());
    EXPECT_TRUE(mappedB->isSharedPhysicalMemoryMapping());

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingA, mappedA, 0x100000, allocData.size, osContext, rootDeviceIndex));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingB, mappedB, 0x200000, allocData.size, osContext, rootDeviceIndex));

    EXPECT_EQ(usedBeforeMap, memoryManager->getUsedLocalMemorySize(rootDeviceIndex));

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalDeviceMemoryMappedToVirtualAddressesWhenMappingsAreUnmappedThenMemoryBankUsageIsUnchanged) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    AllocationProperties properties(rootDeviceIndex, true, 8 * MemoryConstants::pageSize64k, AllocationType::buffer, false, false, 0b0001);
    properties.flags.isHostInaccessibleAllocation = true;
    auto allocation = memoryManager->allocatePhysicalGraphicsMemory(properties);
    ASSERT_NE(nullptr, allocation);

    auto bankSelector = memoryManager->getLocalMemoryUsageBankSelector(AllocationType::buffer, rootDeviceIndex);
    const auto usedOnBankBeforeMap = bankSelector->getOccupiedMemorySizeForBank(0u);
    EXPECT_NE(0u, usedOnBankBeforeMap);

    MultiGraphicsAllocation mappingA(rootDeviceIndex);
    MultiGraphicsAllocation mappingB(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingA, allocation, 0x100000, properties.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingB, allocation, 0x200000, properties.size, nullptr, 0u));
    auto mappedA = mappingA.getGraphicsAllocation(rootDeviceIndex);
    auto mappedB = mappingB.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedA);
    ASSERT_NE(nullptr, mappedB);

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingA, mappedA, 0x100000, properties.size, osContext, rootDeviceIndex));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingB, mappedB, 0x200000, properties.size, osContext, rootDeviceIndex));
    EXPECT_EQ(usedOnBankBeforeMap, bankSelector->getOccupiedMemorySizeForBank(0u));

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMappedPhysicalDeviceMemoryWhenPhysicalAllocationIsFreedFirstThenMemoryBankUsageIsReleasedOnceWithTheLastMapping) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    auto bankSelector = memoryManager->getLocalMemoryUsageBankSelector(AllocationType::buffer, rootDeviceIndex);
    const auto usedOnBankBeforeAllocation = bankSelector->getOccupiedMemorySizeForBank(0u);

    AllocationProperties properties(rootDeviceIndex, true, 8 * MemoryConstants::pageSize64k, AllocationType::buffer, false, false, 0b0001);
    properties.flags.isHostInaccessibleAllocation = true;
    auto allocation = memoryManager->allocatePhysicalGraphicsMemory(properties);
    ASSERT_NE(nullptr, allocation);
    const auto usedOnBankWithAllocation = bankSelector->getOccupiedMemorySizeForBank(0u);
    EXPECT_LT(usedOnBankBeforeAllocation, usedOnBankWithAllocation);

    MultiGraphicsAllocation mappingA(rootDeviceIndex);
    MultiGraphicsAllocation mappingB(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingA, allocation, 0x100000, properties.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingB, allocation, 0x200000, properties.size, nullptr, 0u));
    auto mappedA = mappingA.getGraphicsAllocation(rootDeviceIndex);
    auto mappedB = mappingB.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedA);
    ASSERT_NE(nullptr, mappedB);

    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(usedOnBankWithAllocation, bankSelector->getOccupiedMemorySizeForBank(0u));

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingA, mappedA, 0x100000, properties.size, osContext, rootDeviceIndex));
    EXPECT_EQ(usedOnBankWithAllocation, bankSelector->getOccupiedMemorySizeForBank(0u));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingB, mappedB, 0x200000, properties.size, osContext, rootDeviceIndex));
    EXPECT_EQ(usedOnBankBeforeAllocation, bankSelector->getOccupiedMemorySizeForBank(0u));

    mock->isVmBindAvailableCall.callParent = true;
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMappedPhysicalDeviceMemoryWhenPhysicalAllocationIsFreedFirstThenMappingKeepsPhysicalGmmAndPhysicalIsReleasedWithTheLastMapping) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    AllocationProperties properties(rootDeviceIndex, true, 8 * MemoryConstants::pageSize64k, AllocationType::buffer, false, false, 0b0001);
    properties.flags.isHostInaccessibleAllocation = true;
    auto allocation = memoryManager->allocatePhysicalGraphicsMemory(properties);
    ASSERT_NE(nullptr, allocation);
    auto physicalGmm = allocation->getDefaultGmm();
    ASSERT_NE(nullptr, physicalGmm);
    const auto physicalSize = allocation->getUnderlyingBufferSize();
    const auto usedWithPhysical = memoryManager->getUsedLocalMemorySize(rootDeviceIndex);

    MultiGraphicsAllocation mappingA(rootDeviceIndex);
    MultiGraphicsAllocation mappingB(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingA, allocation, 0x100000, properties.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingB, allocation, 0x200000, properties.size, nullptr, 0u));
    auto mappedA = mappingA.getGraphicsAllocation(rootDeviceIndex);
    auto mappedB = mappingB.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedA);
    ASSERT_NE(nullptr, mappedB);
    EXPECT_EQ(allocation->getNumGmms(), mappedA->getNumGmms());
    EXPECT_EQ(physicalGmm, mappedA->getDefaultGmm());
    EXPECT_EQ(physicalGmm, mappedB->getDefaultGmm());
    EXPECT_EQ(physicalGmm->isCompressionEnabled(), mappedB->isCompressionEnabled());

    memoryManager->freeGraphicsMemory(allocation);
    EXPECT_EQ(usedWithPhysical, memoryManager->getUsedLocalMemorySize(rootDeviceIndex));

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingA, mappedA, 0x100000, properties.size, osContext, rootDeviceIndex));
    EXPECT_EQ(usedWithPhysical, memoryManager->getUsedLocalMemorySize(rootDeviceIndex));
    EXPECT_EQ(physicalGmm, mappedB->getDefaultGmm());

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingB, mappedB, 0x200000, properties.size, osContext, rootDeviceIndex));
    EXPECT_EQ(usedWithPhysical - physicalSize, memoryManager->getUsedLocalMemorySize(rootDeviceIndex));

    mock->isVmBindAvailableCall.callParent = true;
}

struct DrmMemoryManagerReleasingPhysicalDuringMappingTeardown : public TestedDrmMemoryManager {
    using TestedDrmMemoryManager::freeGraphicsMemoryImpl;
    DrmMemoryManagerReleasingPhysicalDuringMappingTeardown(ExecutionEnvironment &executionEnvironment)
        : TestedDrmMemoryManager(true, false, false, executionEnvironment) {}

    void unregisterAllocation(GraphicsAllocation *allocation) override {
        if (allocation == mappingToTearDown && !physicalReleaseRequestedDuringTeardown) {
            physicalReleaseRequestedDuringTeardown = true;
            physicalReleaseDeferredDuringTeardown = deferReleaseOfMappedPhysicalMemory(*physicalAllocation);
        }
        TestedDrmMemoryManager::unregisterAllocation(allocation);
    }

    void freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation, bool isImported) override {
        if (gfxAllocation == physicalAllocation) {
            physicalAllocationReleased = true;
        }
        TestedDrmMemoryManager::freeGraphicsMemoryImpl(gfxAllocation, isImported);
    }

    GraphicsAllocation *mappingToTearDown = nullptr;
    GraphicsAllocation *physicalAllocation = nullptr;
    bool physicalReleaseRequestedDuringTeardown = false;
    bool physicalReleaseDeferredDuringTeardown = false;
    bool physicalAllocationReleased = false;
};

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenLastMappingBeingTornDownWhenPhysicalAllocationIsReleasedConcurrentlyThenReleaseIsDeferredUntilMappingIsFreed) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    DrmMemoryManagerReleasingPhysicalDuringMappingTeardown testedMemoryManager(*executionEnvironment);
    AllocationProperties properties(rootDeviceIndex, true, MemoryConstants::pageSize64k, AllocationType::buffer, false, false, 0b0001);
    properties.flags.isHostInaccessibleAllocation = true;
    auto allocation = testedMemoryManager.allocatePhysicalGraphicsMemory(properties);
    ASSERT_NE(nullptr, allocation);

    MultiGraphicsAllocation mapping(rootDeviceIndex);
    EXPECT_TRUE(testedMemoryManager.mapPhysicalDeviceMemoryToVirtualMemory(mapping, allocation, 0x100000, properties.size, nullptr, 0u));
    auto mappedAllocation = mapping.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);
    testedMemoryManager.mappingToTearDown = mappedAllocation;
    testedMemoryManager.physicalAllocation = allocation;

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(testedMemoryManager.unMapPhysicalDeviceMemoryFromVirtualMemory(mapping, mappedAllocation, 0x100000, properties.size, osContext, rootDeviceIndex));
    EXPECT_TRUE(testedMemoryManager.physicalReleaseDeferredDuringTeardown);
    EXPECT_TRUE(testedMemoryManager.physicalAllocationReleased);

    if (!testedMemoryManager.physicalAllocationReleased) {
        testedMemoryManager.freeGraphicsMemory(allocation);
    }
    mock->isVmBindAvailableCall.callParent = true;
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenNonVmBindSystemWhenPhysicalDeviceMemoryMappedToMultipleVirtualAddressesThenMappingsShareThePhysicalHandle) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);

    auto physicalHandle = allocation->getBOs()[0]->peekHandle();

    MultiGraphicsAllocation mappingA(rootDeviceIndex);
    MultiGraphicsAllocation mappingB(rootDeviceIndex);

    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingA, allocation, 0x100000, allocData.size, nullptr, 0u));
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(mappingB, allocation, 0x200000, allocData.size, nullptr, 0u));

    auto mappedA = static_cast<DrmAllocation *>(mappingA.getGraphicsAllocation(rootDeviceIndex));
    auto mappedB = static_cast<DrmAllocation *>(mappingB.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedA);
    ASSERT_NE(nullptr, mappedB);
    EXPECT_NE(mappedA, mappedB);
    EXPECT_EQ(physicalHandle, mappedA->getBOs()[0]->peekHandle());
    EXPECT_EQ(physicalHandle, mappedB->getBOs()[0]->peekHandle());

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingA, mappedA, 0x100000, allocData.size, osContext, rootDeviceIndex));
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(mappingB, mappedB, 0x200000, allocData.size, osContext, rootDeviceIndex));

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMappedPhysicalDeviceMemoryWhenUnMappedThenPhysicalAllocationIsLeftUntouched) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    uint64_t gpuAddress = 0x1234;
    allocData.allFlags = 0;
    allocData.size = 18 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = maxNBitValue(MemoryBanks::getBankForLocalMemory(3));
    allocData.storageInfo.multiStorage = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_EQ(0u, allocation->getGpuAddress());
    EXPECT_EQ(EngineLimits::maxHandleCount, allocation->getNumGmms());

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto &physicalBos = drmAllocation->getBOs();
    std::array<uint64_t, EngineLimits::maxHandleCount> physicalBoAddresses{};
    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        ASSERT_NE(nullptr, physicalBos[handleId]);
        physicalBoAddresses[handleId] = physicalBos[handleId]->peekAddress();
    }

    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, 0u));

    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    EXPECT_NE(mappedAllocation, allocation);

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuAddress, allocData.size, osContext, rootDeviceIndex));

    EXPECT_EQ(0u, allocation->getGpuAddress());
    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        auto bo = physicalBos[handleId];
        ASSERT_NE(nullptr, bo);
        EXPECT_EQ(physicalBoAddresses[handleId], bo->peekAddress());
        EXPECT_EQ(0u, bo->getPhysicalMemoryOffset());
        EXPECT_EQ(0u, bo->getVirtualMappingSize());
    }
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenVmBindAvailableWhenMappingPhysicalDeviceMemoryWithOffsetThenBufferObjectIsPlacedAtReservedRangeAndOffsetIsCarriedByBind) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 8 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    uint64_t gpuAddress = 0x100000;
    size_t offset = 2 * MemoryConstants::pageSize;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    auto physicalBo = allocation->getBOs()[0];
    ASSERT_NE(nullptr, physicalBo);
    auto baseAddress = physicalBo->peekAddress();
    auto gmmHelper = device->getGmmHelper();

    MultiGraphicsAllocation multiGraphicsAllocation(allocation->getRootDeviceIndex());
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, offset));

    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(allocation->getRootDeviceIndex()));
    ASSERT_NE(nullptr, mappedAllocation);
    auto bo = mappedAllocation->getBOs()[0];
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(gmmHelper->canonize(gpuAddress + baseAddress), bo->peekAddress());
    EXPECT_EQ(offset, bo->getPhysicalMemoryOffset());
    EXPECT_EQ(allocData.size, bo->getVirtualMappingSize());
    EXPECT_EQ(baseAddress, physicalBo->peekAddress());
    EXPECT_EQ(0u, physicalBo->getPhysicalMemoryOffset());
    EXPECT_EQ(0u, physicalBo->getVirtualMappingSize());

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuAddress, allocData.size, osContext, allocation->getRootDeviceIndex()));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(allocation->getRootDeviceIndex()));

    EXPECT_EQ(baseAddress, physicalBo->peekAddress());
    EXPECT_EQ(0u, physicalBo->getPhysicalMemoryOffset());
    EXPECT_EQ(0u, physicalBo->getVirtualMappingSize());

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenVmBindUnavailableWhenMappingPhysicalDeviceMemoryWithOffsetThenOffsetIsFoldedIntoBufferObjectAddressAndRestoredOnUnmap) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 8 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    uint64_t gpuAddress = 0x100000;
    size_t offset = 2 * MemoryConstants::pageSize;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    auto physicalBo = allocation->getBOs()[0];
    ASSERT_NE(nullptr, physicalBo);
    auto baseAddress = physicalBo->peekAddress();
    auto gmmHelper = device->getGmmHelper();

    MultiGraphicsAllocation multiGraphicsAllocation(allocation->getRootDeviceIndex());
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, offset));

    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(allocation->getRootDeviceIndex()));
    ASSERT_NE(nullptr, mappedAllocation);
    auto bo = mappedAllocation->getBOs()[0];
    ASSERT_NE(nullptr, bo);
    EXPECT_EQ(gmmHelper->canonize(gpuAddress + baseAddress - offset), bo->peekAddress());
    EXPECT_EQ(offset, bo->getPhysicalMemoryOffset());
    EXPECT_EQ(allocData.size, bo->getVirtualMappingSize());
    EXPECT_EQ(baseAddress, physicalBo->peekAddress());
    EXPECT_EQ(0u, physicalBo->getPhysicalMemoryOffset());
    EXPECT_EQ(0u, physicalBo->getVirtualMappingSize());

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuAddress, allocData.size, osContext, allocation->getRootDeviceIndex()));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(allocation->getRootDeviceIndex()));

    EXPECT_EQ(baseAddress, physicalBo->peekAddress());
    EXPECT_EQ(0u, physicalBo->getPhysicalMemoryOffset());
    EXPECT_EQ(0u, physicalBo->getVirtualMappingSize());

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMultiTilePhysicalDeviceMemoryWhenMappingWithNonZeroOffsetThenMappingIsRejected) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 18 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = maxNBitValue(MemoryBanks::getBankForLocalMemory(3));
    allocData.storageInfo.multiStorage = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    uint64_t gpuAddress = 0x100000;
    size_t offset = 2 * MemoryConstants::pageSize;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(EngineLimits::maxHandleCount, allocation->getNumGmms());

    auto &bos = allocation->getBOs();
    std::array<uint64_t, EngineLimits::maxHandleCount> baseAddresses{};
    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        ASSERT_NE(nullptr, bos[handleId]);
        baseAddresses[handleId] = bos[handleId]->peekAddress();
    }

    // The chunked multi-BO path has no per-bind offset, so a non-zero offset cannot be
    // honored - the map must fail rather than silently bind each chunk at offset 0.
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, offset));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        auto bo = bos[handleId];
        EXPECT_EQ(baseAddresses[handleId], bo->peekAddress());
        EXPECT_EQ(0u, bo->getPhysicalMemoryOffset());
        EXPECT_EQ(0u, bo->getVirtualMappingSize());
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenVmBindAvailableWhenMappingMultiTilePhysicalDeviceMemoryAtOffsetZeroThenEachChunkKeepsItsOwnSizeForBinding) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 18 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = maxNBitValue(MemoryBanks::getBankForLocalMemory(3));
    allocData.storageInfo.multiStorage = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    uint64_t gpuAddress = 0x100000;

    auto allocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalLocalDeviceMemory(allocData, status));
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(EngineLimits::maxHandleCount, allocation->getNumGmms());

    auto &bos = allocation->getBOs();
    auto gmmHelper = device->getGmmHelper();
    std::array<uint64_t, EngineLimits::maxHandleCount> baseAddresses{};
    std::array<size_t, EngineLimits::maxHandleCount> chunkSizes{};
    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        ASSERT_NE(nullptr, bos[handleId]);
        baseAddresses[handleId] = bos[handleId]->peekAddress();
        chunkSizes[handleId] = bos[handleId]->peekSize();
    }

    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, 0u));

    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    auto &mappedBos = mappedAllocation->getBOs();
    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        auto bo = mappedBos[handleId];
        ASSERT_NE(nullptr, bo);
        EXPECT_EQ(gmmHelper->canonize(gpuAddress + baseAddresses[handleId]), bo->peekAddress());
        EXPECT_EQ(0u, bo->getPhysicalMemoryOffset());
        // virtualMappingSize must stay 0 so changeBufferObjectBinding binds each chunk at
        // its own peekSize() rather than the full allocation size (which would overlap).
        EXPECT_EQ(0u, bo->getVirtualMappingSize());
        EXPECT_EQ(chunkSizes[handleId], bo->peekSize());
    }

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuAddress, allocData.size, osContext, allocation->getRootDeviceIndex()));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    for (auto handleId = 0u; handleId < EngineLimits::maxHandleCount; handleId++) {
        auto bo = bos[handleId];
        EXPECT_EQ(baseAddresses[handleId], bo->peekAddress());
        EXPECT_EQ(0u, bo->getPhysicalMemoryOffset());
        EXPECT_EQ(0u, bo->getVirtualMappingSize());
    }

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalDeviceMemoryWhenRegisterSysMemAllocFailsThenMappingReturnsFalse) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocatePhysicalDeviceMemory(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation->getMemoryPool());

    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);

    uint64_t gpuAddress = 0x100000;
    memoryManager->failRegisterSysMemAlloc = true;
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, 0u));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    EXPECT_EQ(0u, allocation->getGpuAddress());

    memoryManager->failRegisterSysMemAlloc = false;
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUnmappedPhysicalDeviceMemoryMappingWhenRegisterSysMemAllocFailsOnMappingSameRangeAgainThenMappingStaysParkedAndMappingReturnsFalse) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocatePhysicalDeviceMemory(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation->getMemoryPool());

    const uint64_t gpuRange = 0x100000;
    MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
    ASSERT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocData.size, nullptr, 0u));
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation);
    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocData.size, osContext, rootDeviceIndex));

    memoryManager->failRegisterSysMemAlloc = true;
    EXPECT_FALSE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocData.size, nullptr, 0u));
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    EXPECT_EQ(0u, allocation->getPhysicalMappingsInfo().liveMappingsCount);
    ASSERT_EQ(1u, allocation->getPhysicalMappingsInfo().parkedMappings.size());
    EXPECT_EQ(mappedAllocation, allocation->getPhysicalMappingsInfo().parkedMappings[0].mappedAllocation);

    memoryManager->failRegisterSysMemAlloc = false;
    EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuRange, allocData.size, nullptr, 0u));
    EXPECT_EQ(mappedAllocation, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuRange, allocData.size, osContext, rootDeviceIndex));
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPhysicalDeviceMemoryWhenMappedAndUnmappedThenUsedSystemMemorySizeIsNotAccounted) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = 0b0001;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocatePhysicalDeviceMemory(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::systemCpuInaccessible, allocation->getMemoryPool());

    const auto usedSystemMemorySizeBefore = memoryManager->getUsedSystemMemorySize();
    uint64_t gpuAddress = 0x100000;
    auto osContext = device->getDefaultEngine().osContext;

    for (uint32_t i = 0; i < 4u; i++) {
        MultiGraphicsAllocation multiGraphicsAllocation(rootDeviceIndex);
        EXPECT_TRUE(memoryManager->mapPhysicalDeviceMemoryToVirtualMemory(multiGraphicsAllocation, allocation, gpuAddress, allocData.size, nullptr, 0u));
        auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex);
        ASSERT_NE(nullptr, mappedAllocation);
        EXPECT_EQ(usedSystemMemorySizeBefore, memoryManager->getUsedSystemMemorySize());

        EXPECT_TRUE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(multiGraphicsAllocation, mappedAllocation, gpuAddress, allocData.size, osContext, rootDeviceIndex));
        EXPECT_EQ(usedSystemMemorySizeBefore, memoryManager->getUsedSystemMemorySize());
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenAllocationWithLargeBufferWhenAllocatingInDevicePoolOnAllMemoryBanksThenCreateFourBufferObjectsWithContiguousGpuVirtualAddressesAndPartialSizes) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 18 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = maxNBitValue(MemoryBanks::getBankForLocalMemory(3));
    allocData.storageInfo.multiStorage = true;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.colouringPolicy = ColouringPolicy::chunkSizeBased;
    allocData.storageInfo.colouringGranularity = 256 * MemoryConstants::kiloByte;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_NE(0u, allocation->getGpuAddress());
    EXPECT_EQ(allocation->storageInfo.colouringPolicy, ColouringPolicy::chunkSizeBased);
    EXPECT_EQ(allocation->storageInfo.colouringGranularity, 256 * MemoryConstants::kiloByte);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto numHandles = allocation->getNumGmms();
    EXPECT_EQ(numHandles, drmAllocation->getBOs().size());

    auto &bos = drmAllocation->getBOs();
    auto boAddress = drmAllocation->getGpuAddress();
    for (auto handleId = 0u; handleId < numHandles; handleId++) {
        auto bo = bos[handleId];
        ASSERT_NE(nullptr, bo);
        EXPECT_EQ(boAddress, bo->peekAddress());
        boAddress += bo->peekSize();
    }
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenMultipleHandlesUpdateSubAllocationInformation) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 18 * MemoryConstants::pageSize64k;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.storageInfo.memoryBanks = maxNBitValue(MemoryBanks::getBankForLocalMemory(3));
    allocData.storageInfo.multiStorage = true;
    allocData.rootDeviceIndex = rootDeviceIndex;
    allocData.storageInfo.colouringPolicy = ColouringPolicy::chunkSizeBased;
    allocData.storageInfo.colouringGranularity = 256 * MemoryConstants::kiloByte;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_NE(0u, allocation->getGpuAddress());
    EXPECT_EQ(allocation->storageInfo.colouringPolicy, ColouringPolicy::chunkSizeBased);
    EXPECT_EQ(allocation->storageInfo.colouringGranularity, 256 * MemoryConstants::kiloByte);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto numHandles = allocation->getNumGmms();
    EXPECT_EQ(numHandles, drmAllocation->getBOs().size());

    auto &bos = drmAllocation->getBOs();
    for (auto handleId = 0u; handleId < numHandles; handleId++) {
        auto bo = bos[handleId];
        ASSERT_NE(nullptr, bo);
        EXPECT_EQ(allocation->getHandleAddressBase(handleId), bo->peekAddress());
        EXPECT_EQ(allocation->getHandleSize(handleId), bo->peekSize());
    }
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenAllocationWithKernelIsaWhenAllocationInDevicePoolAndDeviceBitfieldWithHolesThenCorrectAllocationCreated) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::kernelIsa;
    allocData.storageInfo.memoryBanks = 0b1011;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto kernelIsaAllocation = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status));

    EXPECT_NE(nullptr, kernelIsaAllocation);

    auto gpuAddress = kernelIsaAllocation->getGpuAddress();
    auto &bos = kernelIsaAllocation->getBOs();

    EXPECT_NE(nullptr, bos[0]);
    EXPECT_EQ(gpuAddress, bos[0]->peekAddress());
    EXPECT_NE(nullptr, bos[1]);
    EXPECT_EQ(gpuAddress, bos[1]->peekAddress());

    EXPECT_EQ(nullptr, bos[2]);

    EXPECT_NE(nullptr, bos[3]);
    EXPECT_EQ(gpuAddress, bos[3]->peekAddress());

    auto &storageInfo = kernelIsaAllocation->storageInfo;
    EXPECT_EQ(0b1011u, storageInfo.memoryBanks.to_ulong());

    memoryManager->freeGraphicsMemory(kernelIsaAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDeviceBitfieldWithHolesWhenMappingPhysicalHostMemoryThenMappingIsSuccessful) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));
    for (uint32_t i = 0; i < static_cast<uint32_t>(rootDeviceIndices.size()); i++) {
        EXPECT_NE(nullptr, multiGraphicsAllocation.getGraphicsAllocation(i));
    }

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, true));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

namespace {
DrmMockCustom *getRootDeviceDrmMock(ExecutionEnvironment &executionEnvironment, uint32_t rootDeviceIndex) {
    return static_cast<DrmMockCustom *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>());
}
} // namespace

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenMultipleRootDevicesWhenMappingPhysicalHostMemoryThenEachMappingAllocationHasOwnBufferGmmAndBoPatIsQueriedWithIt) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    const uint64_t mappedGpuAddress = 0x1234;

    auto freeAllocation = [this](GraphicsAllocation *allocation) { this->memoryManager->freeGraphicsMemory(allocation); };
    std::unique_ptr<GraphicsAllocation, decltype(freeAllocation)> physicalAllocation(memoryManager->allocatePhysicalHostMemory(allocData, status), freeAllocation);
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    for (const auto index : rootDeviceIndices) {
        getRootDeviceDrmMock(*executionEnvironment, index)->vmBindPatIndexProgrammingSupported = true;
    }
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation.get(), mappedGpuAddress, allocData.size, 0u, true));
    auto unmap = [&](MultiGraphicsAllocation *mapping) {
        EXPECT_TRUE(this->memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(*mapping, physicalAllocation.get(), mappedGpuAddress, allocData.size, true));
    };
    std::unique_ptr<MultiGraphicsAllocation, decltype(unmap)> mapping(&multiGraphicsAllocation, unmap);

    for (const auto index : rootDeviceIndices) {
        auto mappingAllocation = multiGraphicsAllocation.getGraphicsAllocation(index);
        ASSERT_NE(nullptr, mappingAllocation);
        auto gmm = mappingAllocation->getDefaultGmm();
        ASSERT_NE(nullptr, gmm);
        EXPECT_NE(physicalAllocation->getDefaultGmm(), gmm);
        EXPECT_EQ(memoryManager->getGmmHelper(index), gmm->getGmmHelper());
        auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[index];
        const auto expectedUsage = CacheSettingsHelper::getGmmUsageType(AllocationType::bufferHostMemory, false, rootDeviceEnvironment.getProductHelper(), *rootDeviceEnvironment.getHardwareInfo());
        EXPECT_EQ(expectedUsage, gmm->getResourceUsageType());
        auto mockClientContext = static_cast<MockGmmClientContextBase *>(rootDeviceEnvironment.getGmmClientContext());
        EXPECT_EQ(gmm->gmmResourceInfo->peekGmmResourceInfo(), mockClientContext->passedResourceInfoForGetPatIndexQuery);
    }
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenMultipleRootDevicesWhenMappingPhysicalHostMemoryThenSharedHandleIsImportedThroughEachImportingDeviceDrm) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    auto ownerDrm = getRootDeviceDrmMock(*executionEnvironment, rootDeviceIndex);
    auto importDrm0 = getRootDeviceDrmMock(*executionEnvironment, 0u);
    auto importDrm2 = getRootDeviceDrmMock(*executionEnvironment, 2u);
    const auto ownerImportsBefore = ownerDrm->ioctlCnt.primeFdToHandle.load();
    const auto importDrm0ImportsBefore = importDrm0->ioctlCnt.primeFdToHandle.load();
    const auto importDrm2ImportsBefore = importDrm2->ioctlCnt.primeFdToHandle.load();

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));

    EXPECT_EQ(ownerImportsBefore, ownerDrm->ioctlCnt.primeFdToHandle.load());
    EXPECT_EQ(importDrm0ImportsBefore + 1, importDrm0->ioctlCnt.primeFdToHandle.load());
    EXPECT_EQ(importDrm2ImportsBefore + 1, importDrm2->ioctlCnt.primeFdToHandle.load());
    for (uint32_t i = 0; i < static_cast<uint32_t>(rootDeviceIndices.size()); i++) {
        auto allocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(i));
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(getRootDeviceDrmMock(*executionEnvironment, i), allocation->getBO()->peekDrm());
    }

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, true));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenMultipleRootDevicesWhenMappingPhysicalHostMemoryWithOffsetThenEachDeviceBufferObjectCarriesTheOffsetAndMappingSize) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;
    enableMmapWindowRelocation(mock);
    resetCapturedMremap();
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 4 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;
    size_t offset = 2 * MemoryConstants::pageSize;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    auto gmmHelper = device->getGmmHelper();
    for (uint32_t i = 0; i < static_cast<uint32_t>(rootDeviceIndices.size()); i++) {
        auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(i));
        ASSERT_NE(nullptr, mappedAllocation);
        auto mappedBo = mappedAllocation->getBO();
        ASSERT_NE(nullptr, mappedBo);
        EXPECT_EQ(gmmHelper->canonize(gpuAddress), mappedBo->peekAddress());
        EXPECT_EQ(offset, mappedBo->getPhysicalMemoryOffset());
        EXPECT_EQ(mappingSize, mappedBo->getVirtualMappingSize());
    }

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, true));
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenVmBindAvailableAndZeroOffsetWhenMmapFailsThenMappingPhysicalHostMemoryReturnsFalse) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;
    resetCapturedMremap();
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x100000;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = [](void *, size_t, int, int, int, off_t) throw()->void * { return MAP_FAILED; };

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{numRootDevices};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, 0u, true));

    EXPECT_EQ(0u, capturedMremapCalls);
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenMmapFailsForOffsetWindowWhenMappingPhysicalHostMemoryThenFalseIsReturnedGracefully) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x100000;
    size_t offset = MemoryConstants::pageSize;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = [](void *, size_t, int, int, int, off_t) throw()->void * { return MAP_FAILED; };

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{numRootDevices};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenVmBindUnavailableWhenMappingPhysicalHostMemoryWithOffsetThenMmapTokenIsUnmodifiedAndBaseFoldsTheOffset) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;

    capturedHostMmapAddr = nullptr;
    capturedHostMmapLen = 0u;
    capturedHostMmapOffset = 0;
    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = capturingHostMmap;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x100000;
    size_t offset = MemoryConstants::pageSize;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);
    auto token = physicalAllocation->getBO()->getMmapOffset();

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{numRootDevices};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    EXPECT_EQ(static_cast<off_t>(token), capturedHostMmapOffset);
    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress - offset), capturedHostMmapAddr);
    EXPECT_EQ(offset + mappingSize, capturedHostMmapLen);

    auto mappedBo = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex))->getBO();
    ASSERT_NE(nullptr, mappedBo);
    auto gmmHelper = device->getGmmHelper();
    EXPECT_EQ(gmmHelper->canonize(gpuAddress - offset), mappedBo->peekAddress());
    EXPECT_EQ(offset + mappingSize, mappedBo->peekSize());

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, true));

    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenPrimeFdToHandleFailingWhenMappingPhysicalHostMemoryThenReservationPlaceholderIsRestoredOnRollback) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = capturingHostMmap;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x100000;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};

    capturedHostMmapAddr = nullptr;
    capturedHostMmapLen = 0u;
    capturedHostMmapProt = -1;
    capturedHostMmapFlags = 0;
    auto importDrm = getRootDeviceDrmMock(*executionEnvironment, 0u);
    importDrm->failOnPrimeFdToHandle = true;

    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, 0u, true));

    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress), capturedHostMmapAddr);
    EXPECT_EQ(mappingSize, capturedHostMmapLen);
    EXPECT_EQ(PROT_NONE, capturedHostMmapProt);
    EXPECT_NE(0, capturedHostMmapFlags & MAP_ANONYMOUS);
    EXPECT_NE(0, capturedHostMmapFlags & MAP_FIXED);

    importDrm->failOnPrimeFdToHandle = false;
    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenNonSvmReservationAndPrimeFdToHandleFailingWhenMappingPhysicalHostMemoryThenRangeIsReleasedInsteadOfLeavingAPlaceholder) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;

    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = capturingHostMmap;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x100000;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};

    capturedHostMmapProt = -1;
    auto importDrm = getRootDeviceDrmMock(*executionEnvironment, 0u);
    importDrm->failOnPrimeFdToHandle = true;
    auto munmapCallsBefore = SysCalls::munmapFuncCalled;

    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, 0u, false));

    EXPECT_EQ(munmapCallsBefore + 1u, SysCalls::munmapFuncCalled);
    EXPECT_EQ(PROT_READ | PROT_WRITE, capturedHostMmapProt);

    importDrm->failOnPrimeFdToHandle = false;
    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

struct PhysicalHostOffsetMapFixture : DrmMemoryManagerWithExplicitExpectationsTest {
    DrmAllocation *createPhysicalHostAllocation() {
        allocData.allFlags = 0;
        allocData.size = 4 * MemoryConstants::pageSize;
        allocData.flags.allocateMemory = true;
        allocData.flags.isUSMHostAllocation = true;
        allocData.type = AllocationType::bufferHostMemory;
        allocData.storageInfo.multiStorage = false;
        allocData.rootDeviceIndex = rootDeviceIndex;
        MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
        return static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    }
    AllocationData allocData{};
    static constexpr uint64_t gpuAddress = 0x100000;
    static constexpr size_t offset = MemoryConstants::pageSize;
    static constexpr size_t mappingSize = MemoryConstants::pageSize;
};

TEST_F(PhysicalHostOffsetMapFixture, givenNonSvmReservationWhenUnmappingPhysicalHostMemoryThenRangeIsReleasedInsteadOfLeavingAPlaceholder) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;
    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = capturingHostMmap;

    auto physicalAllocation = createPhysicalHostAllocation();
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{numRootDevices};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, 0u, true));

    capturedHostMmapAddr = nullptr;
    capturedHostMmapProt = -1;
    auto munmapCallsBefore = SysCalls::munmapFuncCalled;

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, false));

    EXPECT_EQ(munmapCallsBefore + 1u, SysCalls::munmapFuncCalled);
    EXPECT_EQ(nullptr, capturedHostMmapAddr);

    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(PhysicalHostOffsetMapFixture, givenWholeObjectMmapFailingWhenRelocatingWindowThenMappingIsRejectedBeforeRemap) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;
    enableMmapWindowRelocation(mock);
    resetCapturedMremap();
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    auto physicalAllocation = createPhysicalHostAllocation();
    ASSERT_NE(nullptr, physicalAllocation);

    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = [](void *, size_t, int, int, int, off_t) throw()->void * { return MAP_FAILED; };

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{numRootDevices};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    EXPECT_EQ(0u, capturedMremapCalls);
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(PhysicalHostOffsetMapFixture, givenWindowRelocationSupportThenPhysicalHostMemoryOffsetFoldIsRequiredOnlyWithoutIt) {
    EXPECT_TRUE(memoryManager->isPhysicalHostMemoryOffsetFoldRequired(rootDeviceIndex));
    enableMmapWindowRelocation(mock);
    EXPECT_FALSE(memoryManager->isPhysicalHostMemoryOffsetFoldRequired(rootDeviceIndex));
}

#if defined(__linux__)
TEST_F(PhysicalHostOffsetMapFixture, givenRangeOverlappingAnExistingMappingWhenReservingExactCpuAddressThenClaimIsRejected) {
    memoryManager->mmapFixedNoReplaceFunction = [](void *address, size_t size) noexcept -> void * {
        return ::mmap(address, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
    };

    const size_t claimSize = 2 * MemoryConstants::pageSize;
    auto occupied = ::mmap(nullptr, claimSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    ASSERT_NE(MAP_FAILED, occupied);

    EXPECT_FALSE(memoryManager->reserveExactCpuAddress(castToUint64(occupied), claimSize));
    EXPECT_FALSE(memoryManager->reserveExactCpuAddress(castToUint64(occupied) + MemoryConstants::pageSize, MemoryConstants::pageSize));

    ::munmap(occupied, claimSize);
    EXPECT_TRUE(memoryManager->reserveExactCpuAddress(castToUint64(occupied), claimSize));
    ::munmap(occupied, claimSize);

    memoryManager->mmapFixedNoReplaceFunction = SysCalls::mmapFixedNoReplace;
}
#endif

TEST_F(PhysicalHostOffsetMapFixture, givenReserveExactCpuAddressThenClaimIsReportedFromTheUnderlyingMapping) {
    resetCapturedNoReplace();
    auto originalNoReplace = memoryManager->mmapFixedNoReplaceFunction;
    memoryManager->mmapFixedNoReplaceFunction = capturingMmapFixedNoReplace;

    EXPECT_TRUE(memoryManager->reserveExactCpuAddress(gpuAddress - offset, offset));
    EXPECT_EQ(1u, capturedNoReplaceCalls);
    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress - offset), capturedNoReplaceAddress);
    EXPECT_EQ(offset, capturedNoReplaceSize);

    failCapturedNoReplace = true;
    EXPECT_FALSE(memoryManager->reserveExactCpuAddress(gpuAddress - offset, offset));
    EXPECT_EQ(2u, capturedNoReplaceCalls);

    failCapturedNoReplace = false;
    memoryManager->mmapFixedNoReplaceFunction = originalNoReplace;
}

TEST_F(PhysicalHostOffsetMapFixture, givenVmBindAvailableButWindowRelocationUnsupportedWhenMappingWithOffsetThenOffsetIsFoldedInsteadOfMappingObjectStart) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;
    resetCapturedNoReplace();
    resetCapturedMremap();
    auto originalNoReplace = memoryManager->mmapFixedNoReplaceFunction;
    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFixedNoReplaceFunction = capturingMmapFixedNoReplace;
    memoryManager->mremapFixedFunction = capturingMremapFixed;
    memoryManager->mmapFunction = capturingHostMmap;

    auto physicalAllocation = createPhysicalHostAllocation();
    ASSERT_NE(nullptr, physicalAllocation);
    auto token = physicalAllocation->getBO()->getMmapOffset();

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{numRootDevices};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    EXPECT_EQ(0u, capturedMremapCalls);
    EXPECT_EQ(static_cast<off_t>(token), capturedHostMmapOffset);
    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress - offset), capturedHostMmapAddr);
    EXPECT_EQ(offset + mappingSize, capturedHostMmapLen);

    auto mappedBo = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex))->getBO();
    ASSERT_NE(nullptr, mappedBo);
    EXPECT_EQ(device->getGmmHelper()->canonize(gpuAddress), mappedBo->peekAddress());
    EXPECT_EQ(offset, mappedBo->getPhysicalMemoryOffset());
    EXPECT_EQ(mappingSize, mappedBo->getVirtualMappingSize());

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, true));
    memoryManager->mmapFunction = originalMmap;
    memoryManager->mmapFixedNoReplaceFunction = originalNoReplace;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenPhysicalHostMemoryMappedWithOffsetWhenUnmappingThenReservationPlaceholderIsRestoredInsteadOfReleasingTheRange) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;

    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = capturingHostMmap;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x100000;
    size_t offset = MemoryConstants::pageSize;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{numRootDevices};
    ASSERT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    capturedHostMmapAddr = nullptr;
    capturedHostMmapLen = 0u;
    capturedHostMmapProt = -1;
    capturedHostMmapFlags = 0;
    auto munmapCallsBeforeUnmap = SysCalls::munmapFuncCalled;

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, true));

    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress - offset), capturedHostMmapAddr);
    EXPECT_EQ(offset + mappingSize, capturedHostMmapLen);
    EXPECT_EQ(PROT_NONE, capturedHostMmapProt);
    EXPECT_NE(0, capturedHostMmapFlags & MAP_ANONYMOUS);
    EXPECT_NE(0, capturedHostMmapFlags & MAP_FIXED);
    EXPECT_EQ(munmapCallsBeforeUnmap, SysCalls::munmapFuncCalled);

    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenVmBindUnavailableWhenMappingSinglePhysicalHostMemoryToMultipleVirtualRangesThenMappingsAreNotForcedIntoGlobalResidency) {
    // On the non-vmBind (softpin/execbuffer) path every VA mapping of one physical allocation
    // shares the same GEM handle. Forcing them into the persistent global residency would place
    // the same handle at conflicting addresses in a single execbuffer, which the kernel rejects.
    // The map path must therefore leave residency to the referencing command list.
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = false;

    // The fixture's device already registers engines with the memory manager, so the pre-fix map
    // path would have iterated them and pushed each mapping into the operations handler's residency
    // list. The assertions below therefore fail on the old (forced-residency) behaviour and pass on
    // the fixed one, making this a genuine regression guard.
    ASSERT_FALSE(memoryManager->getRegisteredEngines(rootDeviceIndex).empty());

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 2 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);

    uint64_t gpuAddress0 = 0x100000;
    uint64_t gpuAddress1 = 0x200000;
    MultiGraphicsAllocation multiGraphicsAllocation0{numRootDevices};
    MultiGraphicsAllocation multiGraphicsAllocation1{numRootDevices};

    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation0, physicalAllocation, gpuAddress0, allocData.size, 0u, true));
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation1, physicalAllocation, gpuAddress1, allocData.size, 0u, true));

    auto mappedAllocation0 = multiGraphicsAllocation0.getGraphicsAllocation(rootDeviceIndex);
    auto mappedAllocation1 = multiGraphicsAllocation1.getGraphicsAllocation(rootDeviceIndex);
    ASSERT_NE(nullptr, mappedAllocation0);
    ASSERT_NE(nullptr, mappedAllocation1);

    auto drmMemoryOperationsHandler = static_cast<DrmMemoryOperationsHandler *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get());
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, drmMemoryOperationsHandler->isResident(device.get(), *mappedAllocation0));
    EXPECT_EQ(MemoryOperationsStatus::memoryNotFound, drmMemoryOperationsHandler->isResident(device.get(), *mappedAllocation1));

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation0, physicalAllocation, gpuAddress0, allocData.size, true));
    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation1, physicalAllocation, gpuAddress1, allocData.size, true));

    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDeviceBitfieldWithHolesAndPrimeHandleToFdFailsWhenMappingPhysicalHostMemoryThenMappingFails) {
    mock->failOnPrimeHandleToFd = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));

    for (uint32_t i = 0; i < static_cast<uint32_t>(rootDeviceIndices.size()); i++) {
        EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(i));
    }

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDeviceBitfieldWithHolesAndPrimeFdToHandleFailsWhenMappingPhysicalHostMemoryThenMappingFails) {
    getRootDeviceDrmMock(*executionEnvironment, 0u)->failOnPrimeFdToHandle = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));

    for (uint32_t i = 0; i < static_cast<uint32_t>(rootDeviceIndices.size()); i++) {
        EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(i));
    }

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDeviceBitfieldWithHolesAndSecondPrimeFdToHandleFailsWhenMappingPhysicalHostMemoryThenMappingFails) {
    getRootDeviceDrmMock(*executionEnvironment, 2u)->failOnPrimeFdToHandle = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    rootDeviceIndices.pushUnique(1);
    rootDeviceIndices.pushUnique(2);
    MultiGraphicsAllocation multiGraphicsAllocation{static_cast<uint32_t>(rootDeviceIndices.size())};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));

    for (uint32_t i = 0; i < static_cast<uint32_t>(rootDeviceIndices.size()); i++) {
        EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(i));
    }

    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenSingleRootDeviceWhenMappingPhysicalHostMemoryThenMappingIsSuccessful) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{1u};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));
    EXPECT_NE(nullptr, multiGraphicsAllocation.getDefaultGraphicsAllocation());
    EXPECT_NE(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, true));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenSingleRootDeviceWhenMappingPhysicalHostMemoryWithOffsetThenWindowIsRelocatedOntoTheReservationAndCarriedByGpuBind) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;
    enableMmapWindowRelocation(mock);
    resetCapturedMremap();
    resetCapturedNoReplace();
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 4 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;
    size_t offset = 2 * MemoryConstants::pageSize;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);
    auto physicalMmapOffset = physicalAllocation->getBO()->getMmapOffset();

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{1u};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    auto mappedAllocation = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    ASSERT_NE(nullptr, mappedAllocation);
    auto mappedBo = mappedAllocation->getBO();
    ASSERT_NE(nullptr, mappedBo);

    EXPECT_EQ(physicalMmapOffset, mappedBo->getMmapOffset());
    EXPECT_EQ(device->getGmmHelper()->canonize(gpuAddress), mappedBo->peekAddress());
    EXPECT_EQ(offset, mappedBo->getPhysicalMemoryOffset());
    EXPECT_EQ(mappingSize, mappedBo->getVirtualMappingSize());

    EXPECT_EQ(1u, capturedMremapCalls);
    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress), capturedMremapNewAddress);
    EXPECT_EQ(mappingSize, capturedMremapSize);
    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress), mappedAllocation->getMmapPtr());
    EXPECT_EQ(mappingSize, mappedAllocation->getMmapSize());
    EXPECT_EQ(0u, capturedNoReplaceCalls);

    capturedHostMmapAddr = nullptr;
    capturedHostMmapLen = 0u;
    capturedHostMmapProt = -1;
    capturedHostMmapFlags = 0;
    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = capturingHostMmap;

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, true));

    EXPECT_EQ(reinterpret_cast<void *>(gpuAddress), capturedHostMmapAddr);
    EXPECT_EQ(mappingSize, capturedHostMmapLen);
    EXPECT_EQ(PROT_NONE, capturedHostMmapProt);
    EXPECT_NE(0, capturedHostMmapFlags & MAP_ANONYMOUS);
    EXPECT_NE(0, capturedHostMmapFlags & MAP_FIXED);

    memoryManager->mmapFunction = originalMmap;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenMremapFailingWhenMappingPhysicalHostMemoryWithOffsetThenWholeObjectMappingIsReleasedAndFalseIsReturned) {
    mock->isVmBindAvailableCall.callParent = false;
    mock->isVmBindAvailableCall.returnValue = true;
    enableMmapWindowRelocation(mock);
    resetCapturedMremap();
    failCapturedMremap = true;
    memoryManager->mremapFixedFunction = capturingMremapFixed;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 4 * MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;
    size_t offset = 2 * MemoryConstants::pageSize;
    size_t mappingSize = MemoryConstants::pageSize;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    ASSERT_NE(nullptr, physicalAllocation);

    auto munmapCallsBefore = SysCalls::munmapFuncCalled;

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{1u};
    EXPECT_FALSE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, mappingSize, offset, true));

    EXPECT_EQ(1u, capturedMremapCalls);
    EXPECT_EQ(munmapCallsBefore + 1u, SysCalls::munmapFuncCalled);
    EXPECT_EQ(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    failCapturedMremap = false;
    mock->isVmBindAvailableCall.callParent = true;
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenSingleRootDeviceWhenMappingLockedPhysicalHostMemoryThenMappingIsSuccessful) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);
    physicalAllocation->lock(addrToPtr(gpuAddress));

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{1u};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));
    EXPECT_NE(nullptr, multiGraphicsAllocation.getDefaultGraphicsAllocation());
    EXPECT_NE(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));
    multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex)->lock(addrToPtr(gpuAddress));

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, true));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenSingleRootDeviceAndPrimeHandleToFdFailsWhenMappingPhysicalHostMemoryThenMappingIsSuccessful) {
    mock->failOnPrimeHandleToFd = true;

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.flags.isUSMHostAllocation = true;
    allocData.type = AllocationType::bufferHostMemory;
    allocData.storageInfo.multiStorage = false;
    allocData.rootDeviceIndex = rootDeviceIndex;
    uint64_t gpuAddress = 0x1234;

    auto physicalAllocation = static_cast<DrmAllocation *>(memoryManager->allocatePhysicalHostMemory(allocData, status));
    EXPECT_NE(nullptr, physicalAllocation);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);
    MultiGraphicsAllocation multiGraphicsAllocation{1u};
    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToVirtualMemory(rootDeviceIndices, multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, 0u, true));
    EXPECT_NE(nullptr, multiGraphicsAllocation.getDefaultGraphicsAllocation());
    EXPECT_NE(nullptr, multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex));

    EXPECT_TRUE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuAddress, allocData.size, true));
    memoryManager->freeGraphicsMemory(physicalAllocation);
}

struct DrmMemoryManagerLocalMemoryAlignmentTest : DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest {
    std::unique_ptr<TestedDrmMemoryManager> createMemoryManager() {
        return std::make_unique<TestedDrmMemoryManager>(true, false, false, *executionEnvironment);
    }

    bool isAllocationWithinHeap(MemoryManager &memoryManager, const GraphicsAllocation &allocation, HeapIndex heap) {
        const auto allocationStart = allocation.getGpuAddress();
        const auto allocationEnd = allocationStart + allocation.getUnderlyingBufferSize();
        const auto gmmHelper = device->getGmmHelper();
        const auto heapStart = gmmHelper->canonize(memoryManager.getGfxPartition(rootDeviceIndex)->getHeapBase(heap));
        const auto heapEnd = gmmHelper->canonize(memoryManager.getGfxPartition(rootDeviceIndex)->getHeapLimit(heap));
        return heapStart <= allocationStart && allocationEnd <= heapEnd;
    }

    const uint32_t rootDeviceIndex = 1u;
    DebugManagerStateRestore restore{};
};

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenLocalMemoryAlignmentWhenAllocatingSmallAllocationThenUsePlatformAppropriateHeap) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = MemoryConstants::pageSize;
    allocationData.flags.allocateMemory = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::buffer;
    allocationData.flags.resource48Bit = true;
    MemoryManager::AllocationStatus allocationStatus;

    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(-1);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
        auto expectedHeap = productHelper.is2MBLocalMemAlignmentEnabled() ? HeapIndex::heapStandard2MB : HeapIndex::heapStandard64KB;
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, expectedHeap));
        memoryManager->freeGraphicsMemory(allocation);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(0);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard64KB));
        memoryManager->freeGraphicsMemory(allocation);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(1);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
        auto expectedHeap = productHelper.is2MBLocalMemAlignmentEnabled() ? HeapIndex::heapStandard2MB : HeapIndex::heapStandard64KB;
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, expectedHeap));
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenLocalMemoryAlignmentWhenAllocatingLargeAllocationThenUse2MbHeap) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = 2 * MemoryConstants::megaByte;
    allocationData.flags.allocateMemory = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::buffer;
    allocationData.flags.resource48Bit = true;
    MemoryManager::AllocationStatus allocationStatus;

    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(-1);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        memoryManager->freeGraphicsMemory(allocation);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(0);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard64KB));
        memoryManager->freeGraphicsMemory(allocation);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(1);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        EXPECT_TRUE(isAligned(allocation->getGpuAddress(), MemoryConstants::pageSize2M));
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenExtendedHeapPreferredAnd2MbAlignmentAllowedWhenAllocatingAllocationBiggerThenUseExtendedHeap) {
    if (memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapExtended) == 0) {
        GTEST_SKIP();
    }

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = 2 * MemoryConstants::megaByte;
    allocationData.flags.allocateMemory = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::buffer;
    allocationData.flags.resource48Bit = false;
    MemoryManager::AllocationStatus allocationStatus;

    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(-1);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAligned(allocation->getGpuAddress(), MemoryConstants::pageSize2M));
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapExtended));
        memoryManager->freeGraphicsMemory(allocation);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(0);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapExtended));
        memoryManager->freeGraphicsMemory(allocation);
    }
    {
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(1);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapExtended));
        EXPECT_TRUE(isAligned(allocation->getGpuAddress(), MemoryConstants::pageSize2M));
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenCustomAlignmentWhenAllocatingAllocationBiggerThanTheAlignmentThenAlignProperly) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.flags.allocateMemory = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::buffer;
    allocationData.flags.resource48Bit = true;
    MemoryManager::AllocationStatus allocationStatus;

    {
        // size==2MB, use 2MB heap
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(2 * MemoryConstants::megaByte);
        allocationData.size = 2 * MemoryConstants::megaByte;
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        EXPECT_TRUE(isAligned(allocation->getGpuAddress(), 2 * MemoryConstants::megaByte));
        memoryManager->freeGraphicsMemory(allocation);
    }

    {
        // size > 2MB, use 2MB heap
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(16 * MemoryConstants::megaByte);
        allocationData.size = 16 * MemoryConstants::megaByte;
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        EXPECT_TRUE(isAligned(allocation->getGpuAddress(), 16 * MemoryConstants::megaByte));
        memoryManager->freeGraphicsMemory(allocation);
    }

    {
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(8 * MemoryConstants::pageSize64k);
        allocationData.size = 8 * MemoryConstants::pageSize64k;
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
        auto expectedHeap = productHelper.is2MBLocalMemAlignmentEnabled() ? HeapIndex::heapStandard2MB : HeapIndex::heapStandard64KB;
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, expectedHeap));
        EXPECT_TRUE(isAligned(allocation->getGpuAddress(), 8 * MemoryConstants::pageSize64k));
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenCustomAlignmentWhenAllocatingAllocationLessThanTheAlignmentThenIgnoreCustomAlignment) {
    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.size = 3 * MemoryConstants::megaByte;
    allocationData.flags.allocateMemory = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::buffer;
    allocationData.flags.resource48Bit = true;
    MemoryManager::AllocationStatus allocationStatus;

    {
        // Too small allocation, fallback to 2MB heap
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(0);
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(32 * MemoryConstants::megaByte);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        memoryManager->freeGraphicsMemory(allocation);
    }

    {
        // Too small allocation, fallback to 2MB heap
        debugManager.flags.AlignLocalMemoryVaTo2MB.set(1);
        debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.set(32 * MemoryConstants::megaByte);
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenForced2MBSizeAlignmentWhenAllocatingAllocationThenUseProperAlignment) {
    debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.set(true);

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.flags.allocateMemory = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::buffer;
    allocationData.flags.resource48Bit = true;
    MemoryManager::AllocationStatus allocationStatus;

    {
        allocationData.size = 1;
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        EXPECT_EQ(2 * MemoryConstants::megaByte, allocation->getUnderlyingBufferSize());
        EXPECT_EQ(2 * MemoryConstants::megaByte, allocation->getReservedAddressSize());
        memoryManager->freeGraphicsMemory(allocation);
    }

    {
        allocationData.size = 2 * MemoryConstants::megaByte + 1;
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        EXPECT_EQ(4 * MemoryConstants::megaByte, allocation->getUnderlyingBufferSize());
        EXPECT_EQ(4 * MemoryConstants::megaByte, allocation->getReservedAddressSize());
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenEnabled2MBSizeAlignmentWhenAllocatingAllocationThenUseProperAlignment) {
    auto mockProductHelper = new MockProductHelper;
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper.reset(mockProductHelper);
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;

    ASSERT_TRUE(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper->is2MBLocalMemAlignmentEnabled());

    AllocationData allocationData;
    allocationData.allFlags = 0;
    allocationData.flags.allocateMemory = true;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::buffer;
    allocationData.flags.resource48Bit = true;
    MemoryManager::AllocationStatus allocationStatus;

    allocationData.size = 2 * MemoryConstants::megaByte + 1;
    auto memoryManager = createMemoryManager();
    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
    EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
    EXPECT_EQ(4 * MemoryConstants::megaByte, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(4 * MemoryConstants::megaByte, allocation->getReservedAddressSize());
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, givenEnabled2MBSizeAlignmentWhenAllocatingLargeKernelIsaThenAllocationIsAlignedTo2MB) {
    auto mockProductHelper = new MockProductHelper;
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper.reset(mockProductHelper);
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;

    ASSERT_TRUE(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper->is2MBLocalMemAlignmentEnabled());

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize2M + 1;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::kernelIsa;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto memoryManager = createMemoryManager();
    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());
    EXPECT_TRUE(isAligned(allocation->getGpuAddress(), MemoryConstants::pageSize2M));
    EXPECT_TRUE(isAligned(allocation->getUnderlyingBufferSize(), MemoryConstants::pageSize2M));

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto bo = drmAllocation->getBO();
    EXPECT_NE(nullptr, bo);
    EXPECT_EQ(allocation->getGpuAddress(), bo->peekAddress());
    EXPECT_TRUE(isAligned(bo->peekAddress(), MemoryConstants::pageSize2M));
    EXPECT_TRUE(isAligned(bo->peekSize(), MemoryConstants::pageSize2M));

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerLocalMemoryAlignmentTest, Given2MBLocalMemAlignmentEnabledWhenAllocating2MBPageTypeInDevicePoolThenAllocationIs2MBAligned) {
    auto mockProductHelper = new MockProductHelper;
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper.reset(mockProductHelper);
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;

    ASSERT_TRUE(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper->is2MBLocalMemAlignmentEnabled());

    for (uint32_t i = 0; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocType = static_cast<AllocationType>(i);

        if (!GraphicsAllocation::is2MBPageAllocationType(allocType)) {
            continue;
        }

        const auto requestedSize = MemoryConstants::pageSize;
        const auto expectedAlignedSize = alignUp(requestedSize, MemoryConstants::pageSize2M);

        AllocationData allocationData;
        allocationData.allFlags = 0;
        allocationData.flags.allocateMemory = true;
        allocationData.rootDeviceIndex = rootDeviceIndex;
        allocationData.type = allocType;
        allocationData.flags.resource48Bit = true;
        allocationData.size = requestedSize;

        MemoryManager::AllocationStatus allocationStatus;
        auto memoryManager = createMemoryManager();
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocationData, allocationStatus);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, allocationStatus);
        EXPECT_TRUE(isAllocationWithinHeap(*memoryManager, *allocation, HeapIndex::heapStandard2MB));
        EXPECT_EQ(expectedAlignedSize, allocation->getUnderlyingBufferSize());
        EXPECT_EQ(expectedAlignedSize, allocation->getReservedAddressSize());
        EXPECT_TRUE(isAligned<MemoryConstants::pageSize2M>(allocation->getGpuAddress()));
        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenNotSetUseSystemMemoryWhenGraphicsAllocationInDevicePoolIsAllocatedForBufferThenLocalMemoryAllocationIsReturnedFromStandard64KbHeap) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
    auto alignmentSize = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    auto sizeAligned = alignUp(allocData.size, alignmentSize);

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());

    auto gmm = allocation->getDefaultGmm();
    EXPECT_NE(nullptr, gmm);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);

    EXPECT_EQ(RESOURCE_BUFFER, gmmResourceParams->Type);
    EXPECT_EQ(sizeAligned, gmmResourceParams->BaseWidth64);
    EXPECT_NE(nullptr, gmm->gmmResourceInfo->peekHandle());
    EXPECT_NE(0u, gmm->gmmResourceInfo->getHAlign());

    auto gpuAddress = allocation->getGpuAddress();
    EXPECT_NE(0u, gpuAddress);

    auto heap = productHelper.is2MBLocalMemAlignmentEnabled() ? HeapIndex::heapStandard2MB : HeapIndex::heapStandard64KB;
    if (memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        heap = HeapIndex::heapExtended;
    }

    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(heap)), gpuAddress);
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(heap)), gpuAddress);
    EXPECT_EQ(0u, allocation->getGpuBaseAddress());
    EXPECT_EQ(sizeAligned, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(gpuAddress, reinterpret_cast<uint64_t>(allocation->getReservedAddressPtr()));
    EXPECT_EQ(sizeAligned, allocation->getReservedAddressSize());

    EXPECT_EQ(allocData.storageInfo.memoryBanks, allocation->storageInfo.memoryBanks);
    EXPECT_EQ(allocData.storageInfo.pageTablesVisibility, allocation->storageInfo.pageTablesVisibility);
    EXPECT_EQ(allocData.storageInfo.cloningOfPageTables, allocation->storageInfo.cloningOfPageTables);
    EXPECT_EQ(allocData.storageInfo.tileInstanced, allocation->storageInfo.tileInstanced);
    EXPECT_EQ(allocData.storageInfo.multiStorage, allocation->storageInfo.multiStorage);
    EXPECT_EQ(allocData.flags.flushL3, allocation->isFlushL3Required());

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto bo = drmAllocation->getBO();
    EXPECT_NE(nullptr, bo);
    EXPECT_EQ(gpuAddress, bo->peekAddress());
    EXPECT_EQ(sizeAligned, bo->peekSize());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenPatIndexProgrammingAllowedWhenCreatingAllocationThenSetValidPatIndex) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    ASSERT_NE(nullptr, drmAllocation->getBO());
    auto &productHelper = this->device->getProductHelper();
    auto isVmBindPatIndexProgrammingSupported = productHelper.isVmBindPatIndexProgrammingSupported();

    EXPECT_EQ(isVmBindPatIndexProgrammingSupported, mock->isVmBindPatIndexProgrammingSupported());

    if (isVmBindPatIndexProgrammingSupported) {
        auto expectedIndex = mock->getPatIndex(allocation->getDefaultGmm(), allocation->getAllocationType(), CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false);

        EXPECT_NE(CommonConstants::unsupportedPatIndex, drmAllocation->getBO()->peekPatIndex());
        EXPECT_EQ(expectedIndex, drmAllocation->getBO()->peekPatIndex());
    } else {
        EXPECT_EQ(CommonConstants::unsupportedPatIndex, drmAllocation->getBO()->peekPatIndex());
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenCompressedAndCacheableAllocationWhenQueryingPatIndexThenPassCorrectParams) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = 1;
    allocData.flags.allocateMemory = true;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    ASSERT_NE(nullptr, drmAllocation->getBO());
    auto &productHelper = this->device->getProductHelper();
    auto isVmBindPatIndexProgrammingSupported = productHelper.isVmBindPatIndexProgrammingSupported();

    if (isVmBindPatIndexProgrammingSupported) {
        auto mockClientContext = static_cast<MockGmmClientContextBase *>(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmClientContext());
        auto gmm = allocation->getDefaultGmm();

        {
            gmm->setCompressionEnabled(true);
            static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.Cacheable = 1;

            mock->getPatIndex(allocation->getDefaultGmm(), allocation->getAllocationType(), CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false);

            EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
            EXPECT_TRUE(mockClientContext->passedCompressedSettingForGetPatIndexQuery);
        }

        {
            gmm->setCompressionEnabled(false);
            static_cast<MockGmmResourceInfo *>(gmm->gmmResourceInfo.get())->mockResourceCreateParams.Flags.Info.Cacheable = 0;

            mock->getPatIndex(allocation->getDefaultGmm(), allocation->getAllocationType(), CacheRegion::defaultRegion, CachePolicy::writeBack, false, false, false);

            EXPECT_FALSE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
            EXPECT_FALSE(mockClientContext->passedCompressedSettingForGetPatIndexQuery);
        }
    }

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenNotSetUseSystemMemoryWhenGraphicsAllocationInDevicePoolIsAllocatedForImageThenLocalMemoryAllocationIsReturnedFromStandard64KbHeap) {
    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image2D;
    imgDesc.imageWidth = 512;
    imgDesc.imageHeight = 512;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::image;
    allocData.flags.resource48Bit = true;
    allocData.imgInfo = &imgInfo;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_TRUE(allocData.imgInfo->useLocalMemory);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());

    auto gmm = allocation->getDefaultGmm();
    EXPECT_NE(nullptr, gmm);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);

    auto gpuAddress = allocation->getGpuAddress();

    auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
    auto alignmentSize = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    auto sizeAligned = alignUp(allocData.imgInfo->size, alignmentSize);
    EXPECT_NE(0u, gpuAddress);

    auto heap = productHelper.is2MBLocalMemAlignmentEnabled() ? HeapIndex::heapStandard2MB : HeapIndex::heapStandard64KB;
    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(heap)), gpuAddress);
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(heap)), gpuAddress);
    EXPECT_EQ(0u, allocation->getGpuBaseAddress());
    EXPECT_EQ(sizeAligned, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(gpuAddress, reinterpret_cast<uint64_t>(allocation->getReservedAddressPtr()));
    EXPECT_EQ(sizeAligned, allocation->getReservedAddressSize());

    EXPECT_EQ(allocData.storageInfo.memoryBanks, allocation->storageInfo.memoryBanks);
    EXPECT_EQ(allocData.storageInfo.pageTablesVisibility, allocation->storageInfo.pageTablesVisibility);
    EXPECT_EQ(allocData.storageInfo.cloningOfPageTables, allocation->storageInfo.cloningOfPageTables);
    EXPECT_EQ(allocData.storageInfo.tileInstanced, allocation->storageInfo.tileInstanced);
    EXPECT_EQ(allocData.storageInfo.multiStorage, allocation->storageInfo.multiStorage);
    EXPECT_EQ(allocData.flags.flushL3, allocation->isFlushL3Required());

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto bo = drmAllocation->getBO();
    EXPECT_NE(nullptr, bo);
    EXPECT_EQ(gpuAddress, bo->peekAddress());
    EXPECT_EQ(sizeAligned, bo->peekSize());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenNotSetUseSystemMemoryWhenGraphicsAllocatioInDevicePoolIsAllocatednForKernelIsaThenLocalMemoryAllocationIsReturnedFromInternalHeap) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto &productHelper = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper;
    auto alignmentSize = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    auto sizeAligned = alignUp(allocData.size, alignmentSize);

    AllocationType isaTypes[] = {AllocationType::kernelIsa, AllocationType::kernelIsaInternal};
    for (uint32_t i = 0; i < 2; i++) {
        allocData.type = isaTypes[i];
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        EXPECT_NE(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());

        auto gpuAddress = allocation->getGpuAddress();
        auto gmmHelper = device->getGmmHelper();
        EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapInternalDeviceMemory)), gpuAddress);
        EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapInternalDeviceMemory)), gpuAddress);
        EXPECT_EQ(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapInternalDeviceMemory)), allocation->getGpuBaseAddress());
        EXPECT_EQ(sizeAligned, allocation->getUnderlyingBufferSize());
        EXPECT_EQ(gpuAddress, reinterpret_cast<uint64_t>(allocation->getReservedAddressPtr()));
        EXPECT_EQ(sizeAligned, allocation->getReservedAddressSize());

        auto drmAllocation = static_cast<DrmAllocation *>(allocation);
        auto bo = drmAllocation->getBO();
        EXPECT_NE(nullptr, bo);
        EXPECT_EQ(gpuAddress, bo->peekAddress());
        EXPECT_EQ(sizeAligned, bo->peekSize());

        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenUnsupportedTypeWhenAllocatingInDevicePoolThenRetryInNonDevicePoolStatusAndNullptrIsReturned) {
    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.flags.allocateMemory = true;
    allocData.rootDeviceIndex = rootDeviceIndex;

    AllocationType unsupportedTypes[] = {AllocationType::sharedResourceCopy};

    for (auto unsupportedType : unsupportedTypes) {
        allocData.type = unsupportedType;

        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        ASSERT_EQ(nullptr, allocation);
        EXPECT_EQ(MemoryManager::AllocationStatus::RetryInNonDevicePool, status);

        memoryManager->freeGraphicsMemory(allocation);
    }
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenAllocationsThatAreAlignedToPowerOf2InSizeAndAreGreaterThen8GBThenTheyAreAlignedToPreviousPowerOfTwoForGpuVirtualAddress) {
    if (!memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }
    auto &productHelper = this->device->getProductHelper();

    auto size = 8 * MemoryConstants::gigaByte;

    auto status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.size = size;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(allocData.size, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(allocData.size, static_cast<DrmAllocation *>(allocation)->getBO()->peekSize());
    EXPECT_TRUE(allocation->getGpuAddress() % size == 0u);

    size = 8 * MemoryConstants::gigaByte + MemoryConstants::pageSize64k;
    size_t expectedSize{};

    if (productHelper.is2MBLocalMemAlignmentEnabled()) {
        expectedSize = alignUp(size, MemoryConstants::pageSize2M);
    } else {
        expectedSize = alignUp(size, MemoryConstants::pageSize64k);
    }

    allocData.size = size;
    auto allocation2 = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    ASSERT_NE(nullptr, allocation2);
    EXPECT_EQ(expectedSize, allocation2->getUnderlyingBufferSize());
    EXPECT_EQ(expectedSize, static_cast<DrmAllocation *>(allocation2)->getBO()->peekSize());
    EXPECT_TRUE(allocation2->getGpuAddress() % MemoryConstants::pageSize2M == 0u);

    memoryManager->freeGraphicsMemory(allocation);
    memoryManager->freeGraphicsMemory(allocation2);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDebugVariableToDisableAddressAlignmentWhenAllocationsAreMadeTheyAreAlignedTo2MB) {
    if (!memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }
    DebugManagerStateRestore restorer;
    debugManager.flags.UseHighAlignmentForHeapExtended.set(0);

    auto size = 16 * MemoryConstants::megaByte;

    auto status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.size = size;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;
    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    ASSERT_NE(nullptr, allocation);
    EXPECT_EQ(allocData.size, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(allocData.size, static_cast<DrmAllocation *>(allocation)->getBO()->peekSize());
    EXPECT_TRUE(allocation->getGpuAddress() % MemoryConstants::pageSize2M == 0u);

    size = 32 * MemoryConstants::megaByte;
    allocData.size = size;
    auto allocation2 = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    ASSERT_NE(nullptr, allocation2);
    EXPECT_EQ(allocData.size, allocation2->getUnderlyingBufferSize());
    EXPECT_EQ(allocData.size, static_cast<DrmAllocation *>(allocation2)->getBO()->peekSize());
    EXPECT_TRUE(allocation2->getGpuAddress() % MemoryConstants::pageSize2M == 0u);

    memoryManager->freeGraphicsMemory(allocation);
    memoryManager->freeGraphicsMemory(allocation2);
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenEnabled2MBSizeAlignmentWhenAllocatingLargeImageAllocationThenUseProperAlignment) {
    auto mockProductHelper = new MockProductHelper;
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper.reset(mockProductHelper);
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;

    ASSERT_TRUE(executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->productHelper->is2MBLocalMemAlignmentEnabled());

    ImageDescriptor imgDesc = {};
    imgDesc.imageType = ImageType::image1D;
    imgDesc.imageWidth = 2 * MemoryConstants::megaByte + 1;
    auto imgInfo = MockGmm::initImgInfo(imgDesc, 0, nullptr);

    MemoryManager::AllocationStatus status = MemoryManager::AllocationStatus::Success;
    AllocationData allocData;
    allocData.allFlags = 0;
    allocData.size = MemoryConstants::pageSize;
    allocData.type = AllocationType::image;
    allocData.flags.resource48Bit = true;
    allocData.imgInfo = &imgInfo;
    allocData.rootDeviceIndex = rootDeviceIndex;

    auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);

    EXPECT_TRUE(allocData.imgInfo->useLocalMemory);
    EXPECT_EQ(MemoryPool::localMemory, allocation->getMemoryPool());

    auto gmm = allocation->getDefaultGmm();
    EXPECT_NE(nullptr, gmm);
    auto *gmmResourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(gmm->resourceParamsData.data());
    EXPECT_EQ(0u, gmmResourceParams->Flags.Info.NonLocalOnly);

    auto gpuAddress = allocation->getGpuAddress();
    auto sizeAligned = alignUp(allocData.imgInfo->size, MemoryConstants::pageSize2M);

    EXPECT_NE(0u, gpuAddress);

    auto gmmHelper = device->getGmmHelper();
    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(HeapIndex::heapStandard2MB)), gpuAddress);
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapStandard2MB)), gpuAddress);
    EXPECT_EQ(0u, allocation->getGpuBaseAddress());
    EXPECT_EQ(sizeAligned, allocation->getUnderlyingBufferSize());
    EXPECT_EQ(gpuAddress, reinterpret_cast<uint64_t>(allocation->getReservedAddressPtr()));
    EXPECT_EQ(sizeAligned, allocation->getReservedAddressSize());

    auto drmAllocation = static_cast<DrmAllocation *>(allocation);
    auto bo = drmAllocation->getBO();
    EXPECT_NE(nullptr, bo);
    EXPECT_EQ(gpuAddress, bo->peekAddress());
    EXPECT_EQ(sizeAligned, bo->peekSize());

    memoryManager->freeGraphicsMemory(allocation);
}

struct DrmMemoryManagerToTestCopyMemoryToAllocationBanks : public DrmMemoryManager {
    DrmMemoryManagerToTestCopyMemoryToAllocationBanks(ExecutionEnvironment &executionEnvironment, size_t lockableLocalMemorySize)
        : DrmMemoryManager(GemCloseWorkerMode::gemCloseWorkerInactive, false, false, executionEnvironment) {
        lockedLocalMemorySize = lockableLocalMemorySize;
    }
    void *lockBufferObject(BufferObject *bo) override {
        if (lockedLocalMemorySize > 0) {
            if (static_cast<uint32_t>(bo->peekHandle()) < lockedLocalMemory.size()) {
                lockedLocalMemory[bo->peekHandle()].reset(new uint8_t[lockedLocalMemorySize]);
                return lockedLocalMemory[bo->peekHandle()].get();
            }
        }
        return nullptr;
    }
    void unlockBufferObject(BufferObject *bo) override {
    }
    std::array<std::unique_ptr<uint8_t[]>, 4> lockedLocalMemory;
    size_t lockedLocalMemorySize = 0;
};

TEST(DrmMemoryManagerCopyMemoryToAllocationBanksTest, givenDrmMemoryManagerWhenCopyMemoryToAllocationOnSpecificMemoryBanksThenAllocationIsFilledWithCorrectDataOnSpecificBanks) {
    uint8_t sourceData[64]{};
    size_t offset = 3;
    size_t sourceAllocationSize = sizeof(sourceData);
    size_t destinationAllocationSize = sourceAllocationSize + offset;
    MockExecutionEnvironment executionEnvironment;
    auto drm = new DrmMock(mockFd, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface.reset(new OSInterface());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    DrmMemoryManagerToTestCopyMemoryToAllocationBanks drmMemoryManager(executionEnvironment, destinationAllocationSize);
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    MockDrmAllocation mockAllocation(0u, AllocationType::workPartitionSurface, MemoryPool::localMemory);

    mockAllocation.storageInfo.memoryBanks = 0b1110;
    DeviceBitfield memoryBanksToCopy = 0b1010;
    mockAllocation.bufferObjects.clear();

    for (auto index = 1u; index < 4; index++) {
        drmMemoryManager.lockedLocalMemory[index].reset();
        mockAllocation.bufferObjects.push_back(new BufferObject(0u, drm, 3, index, sourceAllocationSize, 3));
    }

    auto ret = drmMemoryManager.copyMemoryToAllocationBanks(&mockAllocation, offset, dataToCopy.data(), dataToCopy.size(), memoryBanksToCopy);
    EXPECT_TRUE(ret);

    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[0].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[1].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[2].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[3].get());

    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[1].get(), offset), dataToCopy.data(), dataToCopy.size()));
    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[3].get(), offset), dataToCopy.data(), dataToCopy.size()));

    for (auto bufferObject : mockAllocation.bufferObjects) {
        delete bufferObject;
    }
}

TEST(DrmMemoryManagerCopyMemoryToAllocationBanksTest, givenDrmMemoryManagerWhenCopyMemoryToAllocationAndThereIsNoUnderlyingBufferThenAllocationIsFilledWithCorrectDataOnAllBanks) {
    uint8_t sourceData[64]{};
    size_t offset = 3;
    size_t sourceAllocationSize = sizeof(sourceData);
    size_t destinationAllocationSize = sourceAllocationSize + offset;
    MockExecutionEnvironment executionEnvironment;
    auto drm = new DrmMock(mockFd, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface.reset(new OSInterface());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    DrmMemoryManagerToTestCopyMemoryToAllocationBanks drmMemoryManager(executionEnvironment, destinationAllocationSize);
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    MockDrmAllocation mockAllocation(0u, AllocationType::workPartitionSurface, MemoryPool::localMemory);

    mockAllocation.storageInfo.memoryBanks = 0b1110;
    mockAllocation.bufferObjects.clear();

    for (auto index = 1u; index < 4; index++) {
        drmMemoryManager.lockedLocalMemory[index].reset();
        mockAllocation.bufferObjects.push_back(new BufferObject(0u, drm, 3, index, sourceAllocationSize, 3));
    }

    auto ret = drmMemoryManager.copyMemoryToAllocation(&mockAllocation, offset, dataToCopy.data(), dataToCopy.size());
    EXPECT_TRUE(ret);

    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[0].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[1].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[2].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[3].get());

    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[1].get(), offset), dataToCopy.data(), dataToCopy.size()));
    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[2].get(), offset), dataToCopy.data(), dataToCopy.size()));
    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[3].get(), offset), dataToCopy.data(), dataToCopy.size()));

    for (auto bufferObject : mockAllocation.bufferObjects) {
        delete bufferObject;
    }
}

TEST(DrmMemoryManagerCopyMemoryToAllocationBanksTest, givenDrmMemoryManagerWhenCopyMemoryToSystemMemoryAllocationAndThereIsNoUnderlyingBufferThenAllocationIsFilledWithTheFirstBufferObject) {
    uint8_t sourceData[64]{};
    size_t offset = 3;
    size_t sourceAllocationSize = sizeof(sourceData);
    size_t destinationAllocationSize = sourceAllocationSize + offset;
    MockExecutionEnvironment executionEnvironment;
    auto drm = new DrmMock(mockFd, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface.reset(new OSInterface());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    DrmMemoryManagerToTestCopyMemoryToAllocationBanks drmMemoryManager(executionEnvironment, destinationAllocationSize);
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    MockDrmAllocation mockAllocation(0u, AllocationType::constantSurface, MemoryPool::systemCpuInaccessible);

    mockAllocation.storageInfo.memoryBanks = 0b0;
    mockAllocation.bufferObjects.clear();

    drmMemoryManager.lockedLocalMemory[0].reset();
    mockAllocation.bufferObjects.push_back(new BufferObject(0u, drm, 3, 0, sourceAllocationSize, 3));

    auto ret = drmMemoryManager.copyMemoryToAllocation(&mockAllocation, offset, dataToCopy.data(), dataToCopy.size());
    EXPECT_TRUE(ret);

    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[0].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[1].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[2].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[3].get());

    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[0].get(), offset), dataToCopy.data(), dataToCopy.size()));

    for (auto bufferObject : mockAllocation.bufferObjects) {
        delete bufferObject;
    }
}

TEST(DrmMemoryManagerCopyMemoryToAllocationBanksTest, givenDrmMemoryManagerWhenMemsetAllocationOnSpecificMemoryBanksThenAllocationIsFilledWithCorrectDataOnSpecificBanks) {
    uint8_t sourceData[64]{};
    size_t offset = 3;
    size_t sourceAllocationSize = sizeof(sourceData);
    size_t destinationAllocationSize = sourceAllocationSize + offset;
    MockExecutionEnvironment executionEnvironment;
    auto drm = new DrmMock(mockFd, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface.reset(new OSInterface());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    DrmMemoryManagerToTestCopyMemoryToAllocationBanks drmMemoryManager(executionEnvironment, destinationAllocationSize);
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    MockDrmAllocation mockAllocation(0u, AllocationType::workPartitionSurface, MemoryPool::localMemory);

    mockAllocation.storageInfo.memoryBanks = 0b1110;
    DeviceBitfield memoryBanksToCopy = 0b1010;
    mockAllocation.bufferObjects.clear();

    for (auto index = 1u; index < 4; index++) {
        drmMemoryManager.lockedLocalMemory[index].reset();
        mockAllocation.bufferObjects.push_back(new BufferObject(0u, drm, 3, index, sourceAllocationSize, 3));
    }

    auto ret = drmMemoryManager.memsetAllocationBanks(&mockAllocation, offset, dataToCopy.front(), dataToCopy.size(), memoryBanksToCopy);
    EXPECT_TRUE(ret);

    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[0].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[1].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[2].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[3].get());

    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[1].get(), offset), dataToCopy.data(), dataToCopy.size()));
    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[3].get(), offset), dataToCopy.data(), dataToCopy.size()));

    for (auto bufferObject : mockAllocation.bufferObjects) {
        delete bufferObject;
    }
}

TEST(DrmMemoryManagerCopyMemoryToAllocationBanksTest, givenDrmMemoryManagerWhenMemsetAllocationAndThereIsNoUnderlyingBufferThenAllocationIsFilledWithCorrectDataOnAllBanks) {
    uint8_t sourceData[64]{};
    size_t offset = 3;
    size_t sourceAllocationSize = sizeof(sourceData);
    size_t destinationAllocationSize = sourceAllocationSize + offset;
    MockExecutionEnvironment executionEnvironment;
    auto drm = new DrmMock(mockFd, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface.reset(new OSInterface());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    DrmMemoryManagerToTestCopyMemoryToAllocationBanks drmMemoryManager(executionEnvironment, destinationAllocationSize);
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    MockDrmAllocation mockAllocation(0u, AllocationType::workPartitionSurface, MemoryPool::localMemory);

    mockAllocation.storageInfo.memoryBanks = 0b1110;
    mockAllocation.bufferObjects.clear();

    for (auto index = 1u; index < 4; index++) {
        drmMemoryManager.lockedLocalMemory[index].reset();
        mockAllocation.bufferObjects.push_back(new BufferObject(0u, drm, 3, index, sourceAllocationSize, 3));
    }

    auto ret = drmMemoryManager.memsetAllocation(&mockAllocation, offset, dataToCopy.front(), dataToCopy.size());
    EXPECT_TRUE(ret);

    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[0].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[1].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[2].get());
    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[3].get());

    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[1].get(), offset), dataToCopy.data(), dataToCopy.size()));
    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[2].get(), offset), dataToCopy.data(), dataToCopy.size()));
    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[3].get(), offset), dataToCopy.data(), dataToCopy.size()));

    for (auto bufferObject : mockAllocation.bufferObjects) {
        delete bufferObject;
    }
}

TEST(DrmMemoryManagerCopyMemoryToAllocationBanksTest, givenDrmMemoryManagerWhenMemsetSystemMemoryAllocationAndThereIsNoUnderlyingBufferThenAllocationIsFilledWithTheFirstBufferObject) {
    uint8_t sourceData[64]{};
    size_t offset = 3;
    size_t sourceAllocationSize = sizeof(sourceData);
    size_t destinationAllocationSize = sourceAllocationSize + offset;
    MockExecutionEnvironment executionEnvironment;
    auto drm = new DrmMock(mockFd, *executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface.reset(new OSInterface());
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));
    DrmMemoryManagerToTestCopyMemoryToAllocationBanks drmMemoryManager(executionEnvironment, destinationAllocationSize);
    std::vector<uint8_t> dataToCopy(sourceAllocationSize, 1u);

    MockDrmAllocation mockAllocation(0u, AllocationType::constantSurface, MemoryPool::systemCpuInaccessible);

    mockAllocation.storageInfo.memoryBanks = 0b0;
    mockAllocation.bufferObjects.clear();

    drmMemoryManager.lockedLocalMemory[0].reset();
    mockAllocation.bufferObjects.push_back(new BufferObject(0u, drm, 3, 0, sourceAllocationSize, 3));

    auto ret = drmMemoryManager.memsetAllocation(&mockAllocation, offset, dataToCopy.front(), dataToCopy.size());
    EXPECT_TRUE(ret);

    ASSERT_NE(nullptr, drmMemoryManager.lockedLocalMemory[0].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[1].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[2].get());
    EXPECT_EQ(nullptr, drmMemoryManager.lockedLocalMemory[3].get());

    EXPECT_EQ(0, memcmp(ptrOffset(drmMemoryManager.lockedLocalMemory[0].get(), offset), dataToCopy.data(), dataToCopy.size()));

    for (auto bufferObject : mockAllocation.bufferObjects) {
        delete bufferObject;
    }
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmWhenRetrieveMmapOffsetForBufferObjectSucceedsThenReturnTrueAndCorrectOffset, IsAtMostXeCore) {
    mock->ioctlExpected.gemMmapOffset = 1;
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);
    mock->mmapOffsetExpected = 21;

    auto drm = bo.peekDrm();
    auto ioctlHelper = drm->getIoctlHelper();

    uint64_t offset = 0;
    auto ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, 0, offset);

    EXPECT_TRUE(ret);
    EXPECT_EQ(21u, offset);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmWhenRetrieveMmapOffsetForBufferObjectFailsThenReturnFalse, IsAtMostXeCore) {
    mock->ioctlExpected.gemMmapOffset = 2;
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);
    mock->failOnMmapOffset = true;

    auto drm = bo.peekDrm();
    auto ioctlHelper = drm->getIoctlHelper();

    uint64_t offset = 0;
    auto ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, 0, offset);

    EXPECT_FALSE(ret);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmWhenRetrieveMmapOffsetForBufferObjectFailsThenReturnFalseTestErrorDescription, IsAtMostXeCore) {
    mock->ioctlExpected.gemMmapOffset = 2;
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);
    mock->failOnMmapOffset = true;

    // To set the error value used to create the debug string in retrieveMmapOffsetForBufferObject()
    mock->errnoValue = -2;

    auto drm = bo.peekDrm();
    auto ioctlHelper = drm->getIoctlHelper();

    uint64_t offset = 0;
    auto ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, 0, offset);

    const char *systemErrorDescription = nullptr;
    executionEnvironment->getErrorDescription(&systemErrorDescription);

    char expectedErrorDescription[256];
    snprintf(expectedErrorDescription, 256, "ioctl(DRM_IOCTL_I915_GEM_MMAP_OFFSET) failed with %d. errno=%d(%s)\n", -1, mock->getErrno(), strerror(mock->getErrno()));

    EXPECT_STREQ(expectedErrorDescription, systemErrorDescription);

    EXPECT_FALSE(ret);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenDrmWhenRetrieveMmapOffsetForBufferObjectIsCalledForLocalMemoryThenApplyCorrectFlags, IsAtMostXeCore) {
    mock->ioctlExpected.gemMmapOffset = 5;
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);

    auto drm = bo.peekDrm();
    auto ioctlHelper = drm->getIoctlHelper();

    uint64_t offset = 0;
    auto ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, 0, offset);

    EXPECT_TRUE(ret);
    EXPECT_EQ(4u, mock->mmapOffsetFlags);

    mock->failOnMmapOffset = true;

    for (uint64_t flags : {I915_MMAP_OFFSET_WC, I915_MMAP_OFFSET_WB}) {
        ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, flags, offset);

        EXPECT_FALSE(ret);
        EXPECT_EQ(flags, mock->mmapOffsetFlags);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerWithLocalMemoryTest, givenMakeResidentBeforeLockNeededWhenCreateSharedUnifiedMemoryAllocationThenRequireImmediateBindingIsSetAndBindIsCalled) {
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemCreateExt = 1;
    mock->ioctlExpected.gemMmapOffset = 1;

    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    mockIoctlHelper->isDeferBackingEnabledForAllocationResult = true;
    mockIoctlHelper->callBaseVmAdviseAtomicAttribute = false;
    mockIoctlHelper->vmAdviseAtomicAttribute = std::nullopt;

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));

    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    drm.ioctlHelper.reset(mockIoctlHelper);

    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.reset(
        new DrmMemoryOperationsHandlerBind(*executionEnvironment->rootDeviceEnvironments[rootDeviceIndex].get(), 0));

    AllocationData allocationData{};
    allocationData.size = MemoryConstants::pageSize64k;
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.type = AllocationType::unifiedSharedMemory;
    allocationData.storageInfo.subDeviceBitfield = 0x1;
    allocationData.alignment = MemoryConstants::pageSize;
    allocationData.useMmapObject = true;

    auto sharedUSM = memoryManager->createSharedUnifiedMemoryAllocation(allocationData);
    ASSERT_NE(nullptr, sharedUSM);

    auto osContext = device->getDefaultEngine().osContext;
    EXPECT_TRUE(sharedUSM->isAlwaysResident(osContext->getContextId()));

    memoryManager->freeGraphicsMemory(sharedUSM);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTest, givenDrmWhenRetrieveMmapOffsetForBufferObjectIsCalledForSystemMemoryThenApplyCorrectFlags, IsAtMostXeCore) {
    mock->ioctlExpected.gemMmapOffset = 8;
    BufferObject bo(rootDeviceIndex, mock, 3, 1, 1024, 0);

    uint64_t offset = 0;
    bool ret = false;
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[0]->getHelper<ProductHelper>();
    bo.setBOType(BufferObject::BOType::legacy);

    auto drm = bo.peekDrm();
    auto ioctlHelper = drm->getIoctlHelper();

    for (uint64_t flags : {I915_MMAP_OFFSET_WC, I915_MMAP_OFFSET_WB}) {
        ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, flags, offset);

        EXPECT_TRUE(ret);
        if (productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
            EXPECT_EQ(static_cast<uint32_t>(I915_MMAP_OFFSET_WB), mock->mmapOffsetFlags);
        } else {
            EXPECT_EQ(flags, mock->mmapOffsetFlags);
        }
    }

    bo.setBOType(BufferObject::BOType::coherent);
    for (uint64_t flags : {I915_MMAP_OFFSET_WC, I915_MMAP_OFFSET_WB}) {
        ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, flags, offset);

        EXPECT_TRUE(ret);
        if (productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
            EXPECT_EQ(static_cast<uint32_t>(I915_MMAP_OFFSET_WB), mock->mmapOffsetFlags);
        } else {
            EXPECT_EQ(flags, mock->mmapOffsetFlags);
        }
    }

    bo.setBOType(BufferObject::BOType::nonCoherent);
    for (uint64_t flags : {I915_MMAP_OFFSET_WC, I915_MMAP_OFFSET_WB}) {
        ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, flags, offset);

        EXPECT_TRUE(ret);
        if (productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
            EXPECT_EQ(static_cast<uint32_t>(I915_MMAP_OFFSET_WC), mock->mmapOffsetFlags);
        } else {
            EXPECT_EQ(flags, mock->mmapOffsetFlags);
        }
    }

    mock->failOnMmapOffset = true;

    for (uint64_t flags : {I915_MMAP_OFFSET_WC, I915_MMAP_OFFSET_WB}) {
        ret = ioctlHelper->retrieveMmapOffsetForBufferObject(bo, flags, offset);

        EXPECT_FALSE(ret);
        if (productHelper.useGemCreateExtInAllocateMemoryByKMD()) {
            EXPECT_EQ(static_cast<uint32_t>(I915_MMAP_OFFSET_WC), mock->mmapOffsetFlags);
        } else {
            EXPECT_EQ(flags, mock->mmapOffsetFlags);
        }
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmWhenGetBOTypeFromPatIndexIsCalledThenReturnCorrectBOType) {
    const bool isPatIndexSupported = memoryManager->getGmmHelper(mockRootDeviceIndex)->getRootDeviceEnvironment().getProductHelper().isVmBindPatIndexProgrammingSupported();
    if (!isPatIndexSupported) {
        EXPECT_EQ(BufferObject::BOType::legacy, memoryManager->getBOTypeFromPatIndex(0, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::legacy, memoryManager->getBOTypeFromPatIndex(1, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::legacy, memoryManager->getBOTypeFromPatIndex(2, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::legacy, memoryManager->getBOTypeFromPatIndex(3, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::legacy, memoryManager->getBOTypeFromPatIndex(4, isPatIndexSupported));
    } else {
        EXPECT_EQ(BufferObject::BOType::nonCoherent, memoryManager->getBOTypeFromPatIndex(0, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::nonCoherent, memoryManager->getBOTypeFromPatIndex(1, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::nonCoherent, memoryManager->getBOTypeFromPatIndex(2, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::coherent, memoryManager->getBOTypeFromPatIndex(3, isPatIndexSupported));
        EXPECT_EQ(BufferObject::BOType::coherent, memoryManager->getBOTypeFromPatIndex(4, isPatIndexSupported));
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenEligbleAllocationTypeWhenCheckingAllocationEligbleForCompletionFenceThenReturnTrue) {
    constexpr size_t arraySize = 5;

    AllocationType validAllocations[arraySize] = {
        AllocationType::commandBuffer,
        AllocationType::ringBuffer,
        AllocationType::deferredTasksList,
        AllocationType::semaphoreBuffer,
        AllocationType::tagBuffer};

    for (size_t i = 0; i < arraySize; i++) {
        EXPECT_TRUE(memoryManager->allocationTypeForCompletionFence(validAllocations[i]));
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNotEligbleAllocationTypeWhenCheckingAllocationEligbleForCompletionFenceThenReturnFalse) {
    AllocationType invalidAllocations[] = {
        AllocationType::bufferHostMemory,
        AllocationType::constantSurface,
        AllocationType::fillPattern,
        AllocationType::globalSurface};

    for (size_t i = 0; i < 4; i++) {
        EXPECT_FALSE(memoryManager->allocationTypeForCompletionFence(invalidAllocations[i]));
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, GivenNotEligbleAllocationTypeAndDebugFlagOverridingWhenCheckingAllocationEligbleForCompletionFenceThenReturnTrue) {
    DebugManagerStateRestore dbgState;
    debugManager.flags.UseDrmCompletionFenceForAllAllocations.set(1);

    AllocationType invalidAllocations[] = {
        AllocationType::bufferHostMemory,
        AllocationType::constantSurface,
        AllocationType::fillPattern,
        AllocationType::globalSurface};

    for (size_t i = 0; i < 4; i++) {
        EXPECT_TRUE(memoryManager->allocationTypeForCompletionFence(invalidAllocations[i]));
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenCompletionFenceEnabledWhenHandlingCompletionOfUsedAndEligbleAllocationThenCallWaitUserFence) {
    mock->ioctlExpected.total = -1;

    VariableBackup<bool> backupFenceSupported{&mock->completionFenceSupported, true};
    VariableBackup<bool> backupVmBindCallParent{&mock->isVmBindAvailableCall.callParent, false};
    VariableBackup<bool> backupVmBindReturnValue{&mock->isVmBindAvailableCall.returnValue, true};

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, 1024, AllocationType::commandBuffer});
    auto engine = memoryManager->getRegisteredEngines(rootDeviceIndex)[0];
    allocation->updateTaskCount(2, engine.osContext->getContextId());

    uint64_t expectedFenceAddress = castToUint64(const_cast<TagAddressType *>(engine.commandStreamReceiver->getTagAddress())) + TagAllocationLayout::completionFenceOffset;
    constexpr uint64_t expectedValue = 2;

    memoryManager->handleFenceCompletion(allocation);

    EXPECT_EQ(1u, mock->waitUserFenceCall.called);
    EXPECT_EQ(expectedFenceAddress, mock->waitUserFenceCall.address);
    EXPECT_EQ(expectedValue, mock->waitUserFenceCall.value);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmAllocationWithDifferentScratchPageOptionsWhenHandleFenceCompletionThenCallResetStatsOnlyWithScratchPageDisabledAndProperFaultCheckThreshold) {
    mock->ioctlExpected.total = -1;

    DebugManagerStateRestore dbgStateRestore;

    VariableBackup<bool> backupFenceSupported{&mock->completionFenceSupported, true};
    VariableBackup<bool> backupVmBindCallParent{&mock->isVmBindAvailableCall.callParent, false};
    VariableBackup<bool> backupVmBindReturnValue{&mock->isVmBindAvailableCall.returnValue, true};

    for (int err : {EIO, ETIME}) {
        for (bool disableScratchPage : {false, true}) {
            for (int gpuFaultCheckThreshold : {0, 10}) {
                debugManager.flags.DisableScratchPages.set(disableScratchPage);
                debugManager.flags.GpuFaultCheckThreshold.set(gpuFaultCheckThreshold);

                mock->configureScratchPagePolicy();
                mock->configureGpuFaultCheckThreshold();

                mock->ioctlCnt.reset();
                mock->waitUserFenceCall.called = 0u;
                mock->checkResetStatusCalled = 0u;

                mock->waitUserFenceCall.failOnWaitUserFence = true;
                mock->errnoValue = err;

                auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, 1024, AllocationType::commandBuffer});
                auto engine = memoryManager->getRegisteredEngines(rootDeviceIndex)[0];
                allocation->updateTaskCount(2, engine.osContext->getContextId());

                uint64_t expectedFenceAddress = castToUint64(const_cast<TagAddressType *>(engine.commandStreamReceiver->getTagAddress())) + TagAllocationLayout::completionFenceOffset;
                constexpr uint64_t expectedValue = 2;

                memoryManager->handleFenceCompletion(allocation);

                EXPECT_EQ(1u, mock->waitUserFenceCall.called);
                EXPECT_EQ(expectedFenceAddress, mock->waitUserFenceCall.address);
                EXPECT_EQ(expectedValue, mock->waitUserFenceCall.value);
                if (err == EIO && disableScratchPage && gpuFaultCheckThreshold != 0) {
                    EXPECT_EQ(1u, mock->checkResetStatusCalled);
                } else {
                    EXPECT_EQ(0u, mock->checkResetStatusCalled);
                }

                memoryManager->freeGraphicsMemory(allocation);
            }
        }
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenCompletionFenceEnabledWhenHandlingCompletionOfNotUsedAndEligbleAllocationThenDoNotCallWaitUserFence) {
    mock->ioctlExpected.total = -1;

    VariableBackup<bool> backupFenceSupported{&mock->completionFenceSupported, true};
    VariableBackup<bool> backupVmBindCallParent{&mock->isVmBindAvailableCall.callParent, false};
    VariableBackup<bool> backupVmBindReturnValue{&mock->isVmBindAvailableCall.returnValue, true};

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, 1024, AllocationType::commandBuffer});

    memoryManager->handleFenceCompletion(allocation);

    EXPECT_EQ(0u, mock->waitUserFenceCall.called);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenCompletionFenceEnabledWhenHandlingCompletionOfUsedAndNotEligbleAllocationThenDoNotCallWaitUserFence) {
    mock->ioctlExpected.total = -1;

    VariableBackup<bool> backupFenceSupported{&mock->completionFenceSupported, true};
    VariableBackup<bool> backupVmBindCallParent{&mock->isVmBindAvailableCall.callParent, false};
    VariableBackup<bool> backupVmBindReturnValue{&mock->isVmBindAvailableCall.returnValue, true};

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, 1024, AllocationType::globalSurface});
    auto engine = memoryManager->getRegisteredEngines(rootDeviceIndex)[0];
    allocation->updateTaskCount(2, engine.osContext->getContextId());

    memoryManager->handleFenceCompletion(allocation);

    EXPECT_EQ(0u, mock->waitUserFenceCall.called);

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenCompletionFenceEnabledWhenHandlingCompletionAndTagAddressIsNullThenDoNotCallWaitUserFence) {
    mock->ioctlExpected.total = -1;

    VariableBackup<bool> backupFenceSupported{&mock->completionFenceSupported, true};
    VariableBackup<bool> backupVmBindCallParent{&mock->isVmBindAvailableCall.callParent, false};
    VariableBackup<bool> backupVmBindReturnValue{&mock->isVmBindAvailableCall.returnValue, true};

    auto allocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{rootDeviceIndex, 1024, AllocationType::commandBuffer});
    auto engine = memoryManager->getRegisteredEngines(rootDeviceIndex)[0];
    allocation->updateTaskCount(2, engine.osContext->getContextId());

    auto testCsr = static_cast<TestedDrmCommandStreamReceiver<FamilyType> *>(engine.commandStreamReceiver);
    auto backupTagAddress = testCsr->tagAddress;
    testCsr->tagAddress = nullptr;

    memoryManager->handleFenceCompletion(allocation);
    EXPECT_EQ(0u, mock->waitUserFenceCall.called);

    testCsr->tagAddress = backupTagAddress;

    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenSingleSubDevicesBitfieldWhenAllocatingSbaTrackingBufferThenSingleHostAllocationReturned) {
    mock->ioctlExpected.total = -1;

    NEO::AllocationProperties properties{device->getRootDeviceIndex(), true, MemoryConstants::pageSize,
                                         NEO::AllocationType::debugSbaTrackingBuffer,
                                         false, false,
                                         0b0001};

    const uint64_t gpuAddresses[] = {0, 0x12340000};

    for (auto gpuAddress : gpuAddresses) {
        properties.gpuAddress = gpuAddress;

        auto sbaBuffer = static_cast<DrmAllocation *>(memoryManager->allocateGraphicsMemoryWithProperties(properties));

        EXPECT_NE(nullptr, sbaBuffer);

        EXPECT_EQ(MemoryPool::system4KBPages, sbaBuffer->getMemoryPool());
        EXPECT_EQ(1u, sbaBuffer->getNumGmms());

        EXPECT_NE(nullptr, sbaBuffer->getUnderlyingBuffer());
        EXPECT_EQ(MemoryConstants::pageSize, sbaBuffer->getUnderlyingBufferSize());

        auto &bos = sbaBuffer->getBOs();

        EXPECT_NE(nullptr, bos[0]);
        EXPECT_EQ(nullptr, bos[1]);
        EXPECT_EQ(nullptr, bos[2]);
        EXPECT_EQ(nullptr, bos[3]);

        if (gpuAddress != 0) {
            EXPECT_EQ(gpuAddress, sbaBuffer->getGpuAddress());
            EXPECT_EQ(gpuAddress, bos[0]->peekAddress());
        } else {
            EXPECT_NE(0u, sbaBuffer->getGpuAddress());
        }

        memoryManager->freeGraphicsMemory(sbaBuffer);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMakeBosResidentErrorWhenRegisteringMemoryAllocationThenErrorIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.MakeEachAllocationResident.set(1);
    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.vmIdToCreate = 1;
    drm.createVirtualMemoryAddressSpace(1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::system4KBPages);
    allocation.makeBOsResidentResult = ENOSPC;

    EXPECT_EQ(MemoryManager::AllocationStatus::Error, memoryManager->registerSysMemAlloc(&allocation));

    EXPECT_EQ(MemoryManager::AllocationStatus::Error, memoryManager->registerLocalMemAlloc(&allocation, rootDeviceIndex));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMakeBosResidentSuccessWhenRegisteringMemoryAllocationThenSuccessIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.MakeEachAllocationResident.set(1);
    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(0));
    drm.vmIdToCreate = 1;
    drm.createVirtualMemoryAddressSpace(1);
    MockDrmAllocation allocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::system4KBPages);
    allocation.makeBOsResidentResult = 0;

    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager->registerSysMemAlloc(&allocation));

    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager->registerLocalMemAlloc(&allocation, 0));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMakeBosResidentErrorWhenRegisteringDeferBackedLocalMemoryAllocationThenUnregisteringItKeepsDeferBackedSizeOfOtherAllocations) {
    DebugManagerStateRestore restorer;
    debugManager.flags.MakeEachAllocationResident.set(1);
    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.vmIdToCreate = 1;
    drm.createVirtualMemoryAddressSpace(1);

    MockBufferObject registeredBo(rootDeviceIndex, &drm, 3, 0, 500u, 1);
    registeredBo.setDeferBackingUsed(true);
    MockDrmAllocation registeredAllocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    registeredAllocation.bufferObjects[0] = &registeredBo;
    registeredAllocation.setSize(500u);
    registeredAllocation.makeBOsResidentResult = 0;

    MockBufferObject failedBo(rootDeviceIndex, &drm, 3, 0, 1000u, 1);
    failedBo.setDeferBackingUsed(true);
    MockDrmAllocation failedAllocation(rootDeviceIndex, AllocationType::buffer, MemoryPool::localMemory);
    failedAllocation.bufferObjects[0] = &failedBo;
    failedAllocation.setSize(1000u);
    failedAllocation.makeBOsResidentResult = ENOSPC;

    EXPECT_EQ(MemoryManager::AllocationStatus::Success, memoryManager->registerLocalMemAlloc(&registeredAllocation, rootDeviceIndex));
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, memoryManager->registerLocalMemAlloc(&failedAllocation, rootDeviceIndex));
    EXPECT_EQ(500u, memoryManager->deferBackedLocalMemAllocsSize);

    memoryManager->localMemAllocsSize[rootDeviceIndex] += 1000u;
    memoryManager->unregisterAllocation(&failedAllocation);
    EXPECT_EQ(500u, memoryManager->deferBackedLocalMemAllocsSize);

    memoryManager->unregisterAllocation(&registeredAllocation);
    EXPECT_EQ(0u, memoryManager->deferBackedLocalMemAllocsSize);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedWithKnownAddressAtIndex1ThenAddressFromGfxPartitionIsUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(1);
    uint32_t rootDeviceIndexReserved = 0;
    auto gmmHelper = memoryManager->getGmmHelper(1);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    uint64_t requiredAddr = addressRange.address;
    memoryManager->freeGpuAddress(addressRange, 1);
    addressRange = memoryManager->reserveGpuAddressOnHeap(requiredAddr, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_EQ(addressRange.address, requiredAddr);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    memoryManager->freeGpuAddress(addressRange, 1);

    addressRange = memoryManager->reserveGpuAddress(0ull, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    requiredAddr = addressRange.address;
    memoryManager->freeGpuAddress(addressRange, 1);
    addressRange = memoryManager->reserveGpuAddress(requiredAddr, MemoryConstants::pageSize, rootDeviceIndices, &rootDeviceIndexReserved);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_EQ(addressRange.address, requiredAddr);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    memoryManager->freeGpuAddress(addressRange, 1);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedWithSizeGreaterThanSizeThreshold4MBInAKnownRegionThenRequiredAddressIsFoundAndUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(1);
    uint32_t rootDeviceIndexReserved = 0;
    auto gmmHelper = memoryManager->getGmmHelper(1);

    size_t sizeToAllocate = 128 * MemoryConstants::pageSize64k; // 8MB = 128 * 64KB
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, sizeToAllocate, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    uint64_t requiredAddr = addressRange.address + sizeToAllocate;
    memoryManager->freeGpuAddress(addressRange, 1);
    addressRange = memoryManager->reserveGpuAddressOnHeap(requiredAddr, sizeToAllocate, rootDeviceIndices, &rootDeviceIndexReserved, NEO::HeapIndex::heapStandard, MemoryConstants::pageSize64k);

    EXPECT_EQ(rootDeviceIndexReserved, 1u);
    EXPECT_EQ(addressRange.address, requiredAddr);
    EXPECT_LE(memoryManager->getGfxPartition(1)->getHeapBase(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    EXPECT_GT(memoryManager->getGfxPartition(1)->getHeapLimit(HeapIndex::heapStandard), gmmHelper->decanonize(addressRange.address));
    memoryManager->freeGpuAddress(addressRange, 1);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenGpuAddressReservationIsAttemptedOnHeapExtendedWithCustomAlignmentThenRequiredAddressIsFoundAndUsed) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);
    auto gfxPartition = memoryManager->getGfxPartition(0);
    auto gmmHelper = memoryManager->getGmmHelper(0);
    if (!gfxPartition->getHeapLimit(HeapIndex::heapExtended)) {
        GTEST_SKIP();
    }

    gfxPartition->heapInitWithAllocationAlignment(HeapIndex::heapExtended, 0x0, 0x800200400000, MemoryConstants::pageSize);

    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(0);
    uint32_t rootDeviceIndexReserved = 1;

    HeapIndex heap = HeapIndex::heapStandard;
    size_t size = 128 * MemoryConstants::pageSize64k; // 8MB = 128 * 64KB
    auto alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    auto addressRange = memoryManager->reserveGpuAddressOnHeap(0ull, size, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(rootDeviceIndexReserved, 0u);
    EXPECT_NE(addressRange.address, 0ull);
    EXPECT_NE(addressRange.size, 0ull);

    heap = HeapIndex::heapStandard;
    size = 8 * MemoryConstants::gigaByte;
    alignment = memoryManager->selectAlignmentAndHeap(size, &heap);
    uint64_t requiredAddr = alignUp(addressRange.address + size, alignment);
    auto addressRange2 = memoryManager->reserveGpuAddressOnHeap(requiredAddr, size, rootDeviceIndices, &rootDeviceIndexReserved, heap, alignment);
    EXPECT_EQ(heap, HeapIndex::heapExtended);
    EXPECT_EQ(size, alignment);
    EXPECT_EQ(rootDeviceIndexReserved, 0u);
    EXPECT_EQ(addressRange2.address, requiredAddr);

    EXPECT_LE(memoryManager->getGfxPartition(0)->getHeapBase(HeapIndex::heapExtended), gmmHelper->decanonize(addressRange2.address));
    EXPECT_GT(memoryManager->getGfxPartition(0)->getHeapLimit(HeapIndex::heapExtended), gmmHelper->decanonize(addressRange2.address));

    memoryManager->freeGpuAddress(addressRange, 0);
    memoryManager->freeGpuAddress(addressRange2, 0);
}

TEST_F(DrmMemoryManagerWithExplicitExpectationsTest, givenDrmMemoryManagerWhenCpuAddressReservationIsAttemptedThenCorrectAddressRangesAreReturned) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(false, true, false, *executionEnvironment);

    auto addressRange = memoryManager->reserveCpuAddress(0, 0);
    EXPECT_EQ(0u, addressRange.address);
    EXPECT_EQ(0u, addressRange.size);

    addressRange = memoryManager->reserveCpuAddress(0, MemoryConstants::pageSize);
    EXPECT_NE(0u, addressRange.address);
    EXPECT_EQ(MemoryConstants::pageSize, addressRange.size);
    memoryManager->freeCpuAddress(addressRange);

    addressRange = memoryManager->reserveCpuAddress(MemoryConstants::pageSize * 1234, MemoryConstants::pageSize);
    EXPECT_NE(0u, addressRange.address);
    EXPECT_EQ(MemoryConstants::pageSize, addressRange.size);
    memoryManager->freeCpuAddress(addressRange);

    VariableBackup<bool> backup(&SysCalls::failMmap, true);
    addressRange = memoryManager->reserveCpuAddress(0, 0);
    EXPECT_EQ(0u, addressRange.address);
    EXPECT_EQ(0u, addressRange.size);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given57bAddressSpaceCpuAndGpuWhenAllocatingHostUSMThenAddressFromExtendedHeapIsPassedAsHintAndSetAsGpuAddressAndReservedAddress) {
    if (defaultHwInfo->capabilityTable.gpuAddressSpace < maxNBitValue(57)) {
        GTEST_SKIP();
    }
    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->initHeap(HeapIndex::heapExtendedHost, maxNBitValue(48) + 1, MemoryConstants::teraByte, MemoryConstants::pageSize64k);
    memoryManager->overrideGfxPartition(mockGfxPartition.release());
    VariableBackup<bool> backupCaptureExtendedPointers(&SysCalls::mmapCaptureExtendedPointers, true);
    VariableBackup<bool> backupAllowExtendedPointers(&SysCalls::mmapAllowExtendedPointers, true);
    SysCalls::mmapCapturedExtendedPointers.clear();
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    AllocationProperties allocationProperties(mockRootDeviceIndex, MemoryConstants::cacheLineSize, AllocationType::svmCpu, {});
    allocationProperties.flags.isUSMHostAllocation = true;
    auto hostUSM = memoryManager->allocateGraphicsMemoryInPreferredPool(allocationProperties, nullptr);
    EXPECT_NE(nullptr, hostUSM);

    EXPECT_EQ(2u, SysCalls::mmapCapturedExtendedPointers.size());
    auto gpuAddress = reinterpret_cast<uint64_t>(SysCalls::mmapCapturedExtendedPointers[0]);
    SysCalls::mmapCapturedExtendedPointers.clear();
    auto gmmHelper = memoryManager->getGmmHelper(mockRootDeviceIndex);
    EXPECT_LE(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapBase(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));
    EXPECT_GT(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapLimit(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));

    auto &productHelper = *executionEnvironment->rootDeviceEnvironments[mockRootDeviceIndex]->productHelper;
    auto maxDiff = productHelper.is2MBLocalMemAlignmentEnabled() ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    EXPECT_LE(hostUSM->getGpuAddress(), gpuAddress + maxDiff);
    EXPECT_GE(hostUSM->getGpuAddress(), gpuAddress);
    EXPECT_LE(reinterpret_cast<uint64_t>(hostUSM->getReservedAddressPtr()), gpuAddress + maxDiff);
    EXPECT_GE(reinterpret_cast<uint64_t>(hostUSM->getReservedAddressPtr()), gpuAddress);
    memoryManager->freeGraphicsMemory(hostUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given48bAddressSpaceCpuAnd57bGpuWhenAllocatingHostUSMThenAddressFromExtendedHeapIsPassedAsHintAndThenIgnored) {
    if (defaultHwInfo->capabilityTable.gpuAddressSpace < maxNBitValue(57)) {
        GTEST_SKIP();
    }
    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->initHeap(HeapIndex::heapExtendedHost, maxNBitValue(48) + 1, MemoryConstants::teraByte, MemoryConstants::pageSize64k);
    memoryManager->overrideGfxPartition(mockGfxPartition.release());
    VariableBackup<bool> backupCaptureExtendedPointers(&SysCalls::mmapCaptureExtendedPointers, true);
    VariableBackup<bool> backupAllowExtendedPointers(&SysCalls::mmapAllowExtendedPointers, false);
    SysCalls::mmapCapturedExtendedPointers.clear();
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    AllocationProperties allocationProperties(mockRootDeviceIndex, MemoryConstants::cacheLineSize, AllocationType::svmCpu, {});
    allocationProperties.flags.isUSMHostAllocation = true;
    auto hostUSM = memoryManager->allocateGraphicsMemoryInPreferredPool(allocationProperties, nullptr);
    EXPECT_NE(nullptr, hostUSM);

    EXPECT_EQ(1u, SysCalls::mmapCapturedExtendedPointers.size());
    auto gpuAddress = reinterpret_cast<uint64_t>(SysCalls::mmapCapturedExtendedPointers[0]);
    SysCalls::mmapCapturedExtendedPointers.clear();
    auto gmmHelper = memoryManager->getGmmHelper(mockRootDeviceIndex);
    EXPECT_LE(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapBase(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));
    EXPECT_GT(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapLimit(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));

    EXPECT_NE(hostUSM->getGpuAddress(), gpuAddress);
    memoryManager->freeGraphicsMemory(hostUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given57bAddressSpaceCpuAndGpuAndDisabledHeapExtendedUsageForUsmHostWhenAllocatingHostUSMThenAddressFromExtendedHeapIsNotUsed) {
    if (defaultHwInfo->capabilityTable.gpuAddressSpace < maxNBitValue(57)) {
        GTEST_SKIP();
    }

    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->initHeap(HeapIndex::heapExtendedHost, maxNBitValue(48) + 1, MemoryConstants::teraByte, MemoryConstants::pageSize64k);
    memoryManager->overrideGfxPartition(mockGfxPartition.release());
    DebugManagerStateRestore restorer;
    debugManager.flags.AllocateHostAllocationsInHeapExtendedHost.set(false);
    VariableBackup<bool> backupCaptureExtendedPointers(&SysCalls::mmapCaptureExtendedPointers, true);
    VariableBackup<bool> backupAllowExtendedPointers(&SysCalls::mmapAllowExtendedPointers, true);
    SysCalls::mmapCapturedExtendedPointers.clear();
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    AllocationProperties allocationProperties(mockRootDeviceIndex, MemoryConstants::cacheLineSize, AllocationType::svmCpu, {});
    allocationProperties.flags.isUSMHostAllocation = true;
    auto hostUSM = memoryManager->allocateGraphicsMemoryInPreferredPool(allocationProperties, nullptr);
    EXPECT_NE(nullptr, hostUSM);

    EXPECT_EQ(0u, SysCalls::mmapCapturedExtendedPointers.size());
    memoryManager->freeGraphicsMemory(hostUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given57bAddressSpaceCpuAndGpuWhenAllocatingSharedUSMThenAddressFromExtendedHeapIsPassedAsHintAndSetAsGpuAddressAndReservedAddress) {
    if (defaultHwInfo->capabilityTable.gpuAddressSpace < maxNBitValue(57)) {
        GTEST_SKIP();
    }

    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->initHeap(HeapIndex::heapExtendedHost, maxNBitValue(48) + 1, MemoryConstants::teraByte, MemoryConstants::pageSize64k);
    memoryManager->overrideGfxPartition(mockGfxPartition.release());
    DebugManagerStateRestore restorer;
    debugManager.flags.AllocateSharedAllocationsInHeapExtendedHost.set(true);
    VariableBackup<bool> backupCaptureExtendedPointers(&SysCalls::mmapCaptureExtendedPointers, true);
    VariableBackup<bool> backupAllowExtendedPointers(&SysCalls::mmapAllowExtendedPointers, true);
    SysCalls::mmapCapturedExtendedPointers.clear();
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    drm.ioctlHelper = std::make_unique<MockIoctlHelper>(drm);

    AllocationData allocationData{};
    allocationData.size = MemoryConstants::cacheLineSize;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;
    allocationData.alignment = MemoryConstants::pageSize;
    allocationData.useMmapObject = true;

    auto sharedUSM = memoryManager->createSharedUnifiedMemoryAllocation(allocationData);
    EXPECT_NE(nullptr, sharedUSM);

    EXPECT_EQ(2u, SysCalls::mmapCapturedExtendedPointers.size());
    auto gpuAddress = reinterpret_cast<uint64_t>(SysCalls::mmapCapturedExtendedPointers[0]);
    SysCalls::mmapCapturedExtendedPointers.clear();
    auto gmmHelper = memoryManager->getGmmHelper(mockRootDeviceIndex);
    EXPECT_LE(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapBase(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));
    EXPECT_GT(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapLimit(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));

    EXPECT_EQ(sharedUSM->getGpuAddress(), gpuAddress);
    EXPECT_EQ(sharedUSM->getReservedAddressPtr(), reinterpret_cast<void *>(gpuAddress));
    memoryManager->freeGraphicsMemory(sharedUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given48bAddressSpaceCpuAnd57bGpuWhenAllocatingSharedUSMThenAddressFromExtendedHeapIsPassedAsHintAndThenIgnored) {
    if (defaultHwInfo->capabilityTable.gpuAddressSpace < maxNBitValue(57)) {
        GTEST_SKIP();
    }
    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->initHeap(HeapIndex::heapExtendedHost, maxNBitValue(48) + 1, MemoryConstants::teraByte, MemoryConstants::pageSize64k);
    memoryManager->overrideGfxPartition(mockGfxPartition.release());
    DebugManagerStateRestore restorer;
    debugManager.flags.AllocateSharedAllocationsInHeapExtendedHost.set(true);
    VariableBackup<bool> backupCaptureExtendedPointers(&SysCalls::mmapCaptureExtendedPointers, true);
    VariableBackup<bool> backupAllowExtendedPointers(&SysCalls::mmapAllowExtendedPointers, false);
    SysCalls::mmapCapturedExtendedPointers.clear();
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    drm.ioctlHelper = std::make_unique<MockIoctlHelper>(drm);

    AllocationData allocationData{};
    allocationData.size = MemoryConstants::cacheLineSize;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;
    allocationData.alignment = MemoryConstants::pageSize;
    allocationData.useMmapObject = true;

    auto sharedUSM = memoryManager->createSharedUnifiedMemoryAllocation(allocationData);
    EXPECT_NE(nullptr, sharedUSM);

    EXPECT_EQ(1u, SysCalls::mmapCapturedExtendedPointers.size());
    auto gpuAddress = reinterpret_cast<uint64_t>(SysCalls::mmapCapturedExtendedPointers[0]);
    SysCalls::mmapCapturedExtendedPointers.clear();
    auto gmmHelper = memoryManager->getGmmHelper(mockRootDeviceIndex);
    EXPECT_LE(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapBase(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));
    EXPECT_GT(memoryManager->getGfxPartition(mockRootDeviceIndex)->getHeapLimit(HeapIndex::heapExtendedHost), gmmHelper->decanonize(gpuAddress));

    EXPECT_NE(sharedUSM->getGpuAddress(), gpuAddress);
    memoryManager->freeGraphicsMemory(sharedUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given57bAddressSpaceCpuAndGpuWhenAllocating48bResourceSharedUSMThenAddressFromExtendedHeapIsNotUsed) {
    if (defaultHwInfo->capabilityTable.gpuAddressSpace < maxNBitValue(57)) {
        GTEST_SKIP();
    }
    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->initHeap(HeapIndex::heapExtendedHost, maxNBitValue(48) + 1, MemoryConstants::teraByte, MemoryConstants::pageSize64k);
    memoryManager->overrideGfxPartition(mockGfxPartition.release());
    DebugManagerStateRestore restorer;
    debugManager.flags.AllocateSharedAllocationsInHeapExtendedHost.set(true);
    VariableBackup<bool> backupCaptureExtendedPointers(&SysCalls::mmapCaptureExtendedPointers, true);
    VariableBackup<bool> backupAllowExtendedPointers(&SysCalls::mmapAllowExtendedPointers, true);
    SysCalls::mmapCapturedExtendedPointers.clear();
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    drm.ioctlHelper = std::make_unique<MockIoctlHelper>(drm);

    AllocationData allocationData{};
    allocationData.size = MemoryConstants::cacheLineSize;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;
    allocationData.alignment = MemoryConstants::pageSize;
    allocationData.useMmapObject = true;
    allocationData.flags.resource48Bit = true;

    auto sharedUSM = memoryManager->createSharedUnifiedMemoryAllocation(allocationData);
    EXPECT_NE(nullptr, sharedUSM);

    EXPECT_EQ(0u, SysCalls::mmapCapturedExtendedPointers.size());

    EXPECT_LT(sharedUSM->getGpuAddress(), maxNBitValue(48));
    EXPECT_EQ(sharedUSM->getReservedAddressPtr(), nullptr);
    memoryManager->freeGraphicsMemory(sharedUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDebugVariableToToggleGpuVaBitsWhenAllocatingResourceInHeapExtendedThenSpecificBitIsToggled) {
    if (defaultHwInfo->capabilityTable.gpuAddressSpace < maxNBitValue(57)) {
        GTEST_SKIP();
    }
    auto mockGfxPartition = std::make_unique<MockGfxPartition>();
    mockGfxPartition->initHeap(HeapIndex::heapExtended, maxNBitValue(56) + 1, MemoryConstants::teraByte, MemoryConstants::pageSize64k);
    memoryManager->gfxPartitions[1] = std::move(mockGfxPartition);

    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(rootDeviceIndex));
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    drm.ioctlHelper = std::make_unique<MockIoctlHelper>(drm);
    memoryManager->localMemorySupported[rootDeviceIndex] = true;

    mock->ioctlExpected.gemCreateExt = 3;
    mock->ioctlExpected.gemWait = 3;
    mock->ioctlExpected.gemClose = 3;

    DebugManagerStateRestore restorer;
    EXPECT_EQ(4u, static_cast<uint32_t>(AllocationType::constantSurface));
    EXPECT_EQ(7u, static_cast<uint32_t>(AllocationType::globalSurface));
    debugManager.flags.ToggleBitIn57GpuVa.set("4:55,7:32");

    auto size = MemoryConstants::kiloByte;

    auto status = MemoryManager::AllocationStatus::Error;
    AllocationData allocData;
    allocData.size = size;
    allocData.type = AllocationType::buffer;
    allocData.rootDeviceIndex = rootDeviceIndex;

    {
        allocData.type = AllocationType::buffer;
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        ASSERT_NE(nullptr, allocation);

        auto gpuVA = allocation->getGpuAddress();

        EXPECT_TRUE(isBitSet(gpuVA, 56));
        EXPECT_FALSE(isBitSet(gpuVA, 55));
        EXPECT_TRUE(isBitSet(gpuVA, 32));

        memoryManager->freeGraphicsMemory(allocation);
    }
    {
        allocData.type = AllocationType::constantSurface;
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        ASSERT_NE(nullptr, allocation);

        auto gpuVA = allocation->getGpuAddress();

        EXPECT_TRUE(isBitSet(gpuVA, 56));
        EXPECT_TRUE(isBitSet(gpuVA, 55));
        EXPECT_TRUE(isBitSet(gpuVA, 32));

        memoryManager->freeGraphicsMemory(allocation);
    }

    {
        allocData.type = AllocationType::globalSurface;
        auto allocation = memoryManager->allocateGraphicsMemoryInDevicePool(allocData, status);
        EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
        ASSERT_NE(nullptr, allocation);

        auto gpuVA = allocation->getGpuAddress();

        EXPECT_TRUE(isBitSet(gpuVA, 56));
        EXPECT_FALSE(isBitSet(gpuVA, 55));
        EXPECT_FALSE(isBitSet(gpuVA, 32));

        memoryManager->freeGraphicsMemory(allocation);
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenIsCompressionSupportedForShareableThenReturnCorrectValue) {
    EXPECT_FALSE(memoryManager->isCompressionSupportedForShareable(true));
    EXPECT_TRUE(memoryManager->isCompressionSupportedForShareable(false));
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenVmAdviseAtomicAttributeEqualZeroWhenCreateSharedUnifiedMemoryAllocationIsCalledThenNullptrReturned) {
    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    drm.ioctlHelper.reset(mockIoctlHelper);

    AllocationData allocationData{};
    allocationData.size = MemoryConstants::cacheLineSize;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;
    allocationData.alignment = MemoryConstants::pageSize;

    mockIoctlHelper->callBaseVmAdviseAtomicAttribute = false;
    mockIoctlHelper->vmAdviseAtomicAttribute = 0;

    auto sharedUSM = memoryManager->createSharedUnifiedMemoryAllocation(allocationData);
    EXPECT_EQ(nullptr, sharedUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenVmAdviseAtomicAttributeNotPresentWhenCreateSharedUnifiedMemoryAllocationIsCalledThenAllocationIsCreatedSuccessfully) {
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemCreateExt = 1;
    mock->ioctlExpected.gemMmapOffset = 1;

    std::vector<MemoryRegion> regionInfo(1);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    drm.memoryInfo.reset(new MemoryInfo(regionInfo, drm));
    drm.ioctlHelper.reset(mockIoctlHelper);

    AllocationData allocationData{};
    allocationData.size = MemoryConstants::cacheLineSize;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;
    allocationData.alignment = MemoryConstants::pageSize;

    mockIoctlHelper->callBaseVmAdviseAtomicAttribute = false;
    mockIoctlHelper->vmAdviseAtomicAttribute = std::nullopt;

    auto sharedUSM = memoryManager->createSharedUnifiedMemoryAllocation(allocationData);
    EXPECT_NE(nullptr, sharedUSM);

    memoryManager->freeGraphicsMemory(sharedUSM);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenGfxPartitionWhenReleasedAndReinitializedThenNewGfxPartitionIsCorrect) {

    auto gfxPartition = memoryManager->getGfxPartition(0);

    auto heapExternal = gfxPartition->getHeapBase(HeapIndex::heapExternal);
    auto heapStandard = gfxPartition->getHeapBase(HeapIndex::heapStandard);
    auto heapStandard64KB = gfxPartition->getHeapBase(HeapIndex::heapStandard64KB);
    auto heapSvm = gfxPartition->getHeapBase(HeapIndex::heapSvm);
    auto heapExtended = gfxPartition->getHeapBase(HeapIndex::heapExtended);
    auto heapExternalFrontWindow = gfxPartition->getHeapBase(HeapIndex::heapExternalFrontWindow);
    auto heapExternalDeviceFrontWindow = gfxPartition->getHeapBase(HeapIndex::heapExternalDeviceFrontWindow);
    auto heapInternalFrontWindow = gfxPartition->getHeapBase(HeapIndex::heapInternalFrontWindow);
    auto heapInternalDeviceFrontWindow = gfxPartition->getHeapBase(HeapIndex::heapInternalDeviceFrontWindow);

    memoryManager->releaseDeviceSpecificGfxPartition(0);
    EXPECT_EQ(nullptr, memoryManager->getGfxPartition(0));
    memoryManager->reInitDeviceSpecificGfxPartition(0);

    EXPECT_NE(nullptr, memoryManager->getGfxPartition(0));

    gfxPartition = memoryManager->getGfxPartition(0);

    auto heapExternal2 = gfxPartition->getHeapBase(HeapIndex::heapExternal);
    auto heapStandard2 = gfxPartition->getHeapBase(HeapIndex::heapStandard);
    auto heapStandard64KB2 = gfxPartition->getHeapBase(HeapIndex::heapStandard64KB);
    auto heapSvm2 = gfxPartition->getHeapBase(HeapIndex::heapSvm);
    auto heapExtended2 = gfxPartition->getHeapBase(HeapIndex::heapExtended);
    auto heapExternalFrontWindow2 = gfxPartition->getHeapBase(HeapIndex::heapExternalFrontWindow);
    auto heapExternalDeviceFrontWindow2 = gfxPartition->getHeapBase(HeapIndex::heapExternalDeviceFrontWindow);
    auto heapInternalFrontWindow2 = gfxPartition->getHeapBase(HeapIndex::heapInternalFrontWindow);
    auto heapInternalDeviceFrontWindow2 = gfxPartition->getHeapBase(HeapIndex::heapInternalDeviceFrontWindow);

    EXPECT_EQ(heapExternal, heapExternal2);
    EXPECT_EQ(heapStandard, heapStandard2);
    EXPECT_EQ(heapStandard64KB, heapStandard64KB2);
    EXPECT_EQ(heapSvm, heapSvm2);
    EXPECT_EQ(heapExtended, heapExtended2);
    EXPECT_EQ(heapExternalFrontWindow, heapExternalFrontWindow2);
    EXPECT_EQ(heapExternalDeviceFrontWindow, heapExternalDeviceFrontWindow2);
    EXPECT_EQ(heapInternalFrontWindow, heapInternalFrontWindow2);
    EXPECT_EQ(heapInternalDeviceFrontWindow, heapInternalDeviceFrontWindow2);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDeviceUsmAllocationWhenLocalOnlyFlagValueComputedThenProductHelperIsNotUsed) {
    constexpr bool preferCompressed{false};
    MockProductHelper productHelper{};
    auto hwInfo = *defaultHwInfo;
    hwInfo.caps.localOnlyAllowed = true;

    EXPECT_EQ(0U, productHelper.getStorageInfoLocalOnlyFlagCalled);

    productHelper.getStorageInfoLocalOnlyFlagResult = false;
    EXPECT_EQ(memoryManager->getLocalOnlyRequired(AllocationType::buffer, productHelper, hwInfo, preferCompressed), true);
    EXPECT_EQ(memoryManager->getLocalOnlyRequired(AllocationType::svmGpu, productHelper, hwInfo, preferCompressed), true);

    EXPECT_EQ(0U, productHelper.getStorageInfoLocalOnlyFlagCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenUsmDeviceAllocationModeWhenLocalOnlyFlagValueComputedForDeviceUsmAllocationThenModeIsHonored) {
    constexpr bool preferCompressed{false};
    MockProductHelper productHelper{};

    for (const bool localOnlyAllowed : {false, true}) {
        auto hwInfo = *defaultHwInfo;
        hwInfo.caps.localOnlyAllowed = localOnlyAllowed;

        for (const auto allocationType : {AllocationType::buffer, AllocationType::svmGpu}) {
            memoryManager->usmDeviceAllocationMode = LocalMemAllocationMode::hwDefault;
            EXPECT_EQ(localOnlyAllowed, memoryManager->getLocalOnlyRequired(allocationType, productHelper, hwInfo, preferCompressed));

            memoryManager->usmDeviceAllocationMode = LocalMemAllocationMode::localOnly;
            EXPECT_TRUE(memoryManager->getLocalOnlyRequired(allocationType, productHelper, hwInfo, preferCompressed));

            memoryManager->usmDeviceAllocationMode = LocalMemAllocationMode::localPreferred;
            EXPECT_FALSE(memoryManager->getLocalOnlyRequired(allocationType, productHelper, hwInfo, preferCompressed));
        }
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenLocalOnlyModeWhenLocalOnlyFlagValueComputedForNonUsmAllocationThenModeIsIgnored) {
    MockProductHelper productHelper{};
    auto hwInfo = *defaultHwInfo;
    hwInfo.caps.localOnlyAllowed = true;
    memoryManager->usmDeviceAllocationMode = LocalMemAllocationMode::localOnly;

    EXPECT_FALSE(memoryManager->getLocalOnlyRequired(AllocationType::commandBuffer, productHelper, hwInfo, false));
    EXPECT_TRUE(memoryManager->getLocalOnlyRequired(AllocationType::commandBuffer, productHelper, hwInfo, true));
}

// Test: unbind a device virtual memory allocation fails.
HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmDeviceVMAllocationBufferObjectUnbindFails) {
    const uint64_t gpuAddr = 0x1234;
    const uint32_t rootDeviceIdx = 0u;

    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIdx]);
    MockBufferObject *bo = new MockBufferObject(rootDeviceIdx, &drm, 3, 0, 0, 1);

    MockDrmAllocation *allocation = new MockDrmAllocation(rootDeviceIdx, AllocationType::buffer, MemoryPool::system4KBPages);
    allocation->setSize(MemoryConstants::pageSize);

    bo->setAddress(gpuAddr);
    allocation->bufferObjects[0] = bo;

    auto osContext = device->getDefaultEngine().osContext;
    auto gfxAlloc = static_cast<GraphicsAllocation *>(allocation);

    MultiGraphicsAllocation gfxAllocs{1u};
    gfxAllocs.addAllocation(gfxAlloc);

    bo->unbindErrno = EINVAL;
    EXPECT_FALSE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(gfxAllocs, gfxAlloc, gpuAddr, MemoryConstants::pageSize, osContext, rootDeviceIdx));
    errno = 0;
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenUnmapPhysicalDeviceMemoryWhenAllocationNotRegisteredThenReturnFalse) {
    const uint64_t gpuAddr = 0x1234;
    const uint32_t rootDeviceIdx = 0u;

    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIdx]);
    MockBufferObject *bo = new MockBufferObject(rootDeviceIdx, &drm, 3, 0, 0, 1);

    MockDrmAllocation *allocation = new MockDrmAllocation(rootDeviceIdx, AllocationType::buffer, MemoryPool::system4KBPages);
    allocation->setSize(MemoryConstants::pageSize);

    bo->setAddress(gpuAddr);
    allocation->bufferObjects[0] = bo;

    auto osContext = device->getDefaultEngine().osContext;
    auto gfxAlloc = static_cast<GraphicsAllocation *>(allocation);

    MultiGraphicsAllocation gfxAllocs{1u};

    EXPECT_FALSE(memoryManager->unMapPhysicalDeviceMemoryFromVirtualMemory(gfxAllocs, gfxAlloc, gpuAddr, MemoryConstants::pageSize, osContext, rootDeviceIdx));

    memoryManager->freeGraphicsMemory(allocation);
}

// Test: unmap host virtual memory allocations fails.
HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenDrmHostVMAllocationPlaceholderRestoreFails) {
    const uint64_t gpuAddr = 0x1234;
    const uint32_t rootDeviceIdx = 0u;

    DrmMockResources drm(*executionEnvironment->rootDeviceEnvironments[rootDeviceIdx]);
    MockBufferObject *bo = new MockBufferObject(rootDeviceIdx, &drm, 3, 0, 0, 1);

    MockDrmAllocation *allocation = new MockDrmAllocation(rootDeviceIdx, AllocationType::bufferHostMemory, MemoryPool::system4KBPages);
    allocation->setSize(MemoryConstants::pageSize);

    bo->setAddress(gpuAddr);
    allocation->bufferObjects[0] = bo;

    auto gfxAlloc = static_cast<GraphicsAllocation *>(allocation);

    MultiGraphicsAllocation gfxAllocs{1u};
    gfxAllocs.addAllocation(gfxAlloc);

    auto originalMmap = memoryManager->mmapFunction;
    memoryManager->mmapFunction = [](void *, size_t, int, int, int, off_t) throw()->void * { return MAP_FAILED; };
    EXPECT_FALSE(memoryManager->unMapPhysicalHostMemoryFromVirtualMemory(gfxAllocs, gfxAlloc, gpuAddr, MemoryConstants::pageSize, true));
    memoryManager->mmapFunction = originalMmap;
}

TEST_F(DrmMemoryManagerWithLocalMemoryAndExplicitExpectationsTest, givenDrmMemoryManagerWhenCpuAddressReservationIsAttemptedwithMmapFailureThenNullptrAllocationReturned) {
    // Configure mock to use mock behavior for createBufferObjectInMemoryRegion
    memoryManager->createBufferObjectInMemoryRegionCallBase = false;

    AllocationData allocationData{};
    allocationData.size = MemoryConstants::pageSize;
    allocationData.type = AllocationType::debugContextSaveArea;
    allocationData.rootDeviceIndex = 0;
    allocationData.storageInfo.memoryBanks = 0b1;
    allocationData.gpuAddress = 0x1000;

    VariableBackup<bool> backup(&SysCalls::failMmap, true);
    memoryManager->mmapFunction = [](void *addr, size_t len, int prot,
                                     int flags, int fd, off_t offset) throw() {
        errno = EINVAL; // Simulate mmap failure
        return MAP_FAILED;
    };
    auto allocation = memoryManager->createMultiHostDebugSurfaceAllocation(allocationData);
    EXPECT_EQ(nullptr, allocation);
    memoryManager->mmapFunction = SysCalls::mmap; // Restore original mmap function
}
TEST_F(DrmMemoryManagerTest, givenAlignmentGreaterThan2MBWhenAllocatingGraphicsMemoryWithAlignmentImplThenProperAlignmentIsUsed) {

    auto mockExecutionEnvironment = std::make_unique<MockExecutionEnvironment>();

    auto rootDeviceEnvironment = mockExecutionEnvironment->rootDeviceEnvironments[0].get();
    rootDeviceEnvironment->setHwInfoAndInitHelpers(defaultHwInfo.get());
    rootDeviceEnvironment->osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment->osInterface->setDriverModel(std::unique_ptr<DriverModel>(new DrmMock(*rootDeviceEnvironment)));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(*mockExecutionEnvironment);
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;
    rootDeviceEnvironment->productHelper.reset(mockProductHelper.release());
    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::megaByte;
    allocationData.alignment = 4 * MemoryConstants::megaByte; // < 2MB
    allocationData.type = AllocationType::svmCpu;
    allocationData.rootDeviceIndex = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignmentImpl(allocationData);

    EXPECT_EQ(4 * MemoryConstants::megaByte, memoryManager->passedAlignment);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerTest, givenMmapAlignmentLessOrEqual2MBWhenAllocatingGraphicsMemoryWithAlignmentImplThenMmapAlignmentIs2MB) {
    auto mockExecutionEnvironment = std::make_unique<MockExecutionEnvironment>();

    auto rootDeviceEnvironment = mockExecutionEnvironment->rootDeviceEnvironments[0].get();
    rootDeviceEnvironment->setHwInfoAndInitHelpers(defaultHwInfo.get());
    rootDeviceEnvironment->osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment->osInterface->setDriverModel(std::unique_ptr<DriverModel>(new DrmMock(*rootDeviceEnvironment)));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(*mockExecutionEnvironment);
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = true;
    rootDeviceEnvironment->productHelper.reset(mockProductHelper.release());
    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::megaByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::svmCpu;
    allocationData.makeGPUVaDifferentThanCPUPtr = true;
    allocationData.rootDeviceIndex = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignmentImpl(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(2 * MemoryConstants::megaByte, memoryManager->passedAlignment);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerTest, givenLargeAllocationWhen2MBLocalMemAlignmentDisabledThenMmapAlignmentIs2MB) {
    auto mockExecutionEnvironment = std::make_unique<MockExecutionEnvironment>();

    auto rootDeviceEnvironment = mockExecutionEnvironment->rootDeviceEnvironments[0].get();
    rootDeviceEnvironment->setHwInfoAndInitHelpers(defaultHwInfo.get());
    rootDeviceEnvironment->osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment->osInterface->setDriverModel(std::unique_ptr<DriverModel>(new DrmMock(*rootDeviceEnvironment)));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(*mockExecutionEnvironment);
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = false;
    rootDeviceEnvironment->productHelper.reset(mockProductHelper.release());
    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::megaByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::buffer;
    allocationData.rootDeviceIndex = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignmentImpl(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(2 * MemoryConstants::megaByte, memoryManager->passedAlignment);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerTest, givenSmallAllocationWhenAllocatingGraphicsMemoryWithAlignmentImplThenMmapAlignmentIsNotChanged) {
    auto mockExecutionEnvironment = std::make_unique<MockExecutionEnvironment>();

    auto rootDeviceEnvironment = mockExecutionEnvironment->rootDeviceEnvironments[0].get();
    rootDeviceEnvironment->setHwInfoAndInitHelpers(defaultHwInfo.get());
    rootDeviceEnvironment->osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment->osInterface->setDriverModel(std::unique_ptr<DriverModel>(new DrmMock(*rootDeviceEnvironment)));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(*mockExecutionEnvironment);
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = false;
    rootDeviceEnvironment->productHelper.reset(mockProductHelper.release());
    AllocationData allocationData;
    allocationData.size = 1 * MemoryConstants::megaByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::buffer;
    allocationData.rootDeviceIndex = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignmentImpl(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(MemoryConstants::pageSize64k, memoryManager->passedAlignment);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerTest, givenExactly2MBAllocationWhenAllocatingGraphicsMemoryWithAlignmentImplThenMmapAlignmentIs2MB) {
    auto mockExecutionEnvironment = std::make_unique<MockExecutionEnvironment>();

    auto rootDeviceEnvironment = mockExecutionEnvironment->rootDeviceEnvironments[0].get();
    rootDeviceEnvironment->setHwInfoAndInitHelpers(defaultHwInfo.get());
    rootDeviceEnvironment->osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment->osInterface->setDriverModel(std::unique_ptr<DriverModel>(new DrmMock(*rootDeviceEnvironment)));
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(*mockExecutionEnvironment);
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->is2MBLocalMemAlignmentEnabledResult = false;
    rootDeviceEnvironment->productHelper.reset(mockProductHelper.release());
    AllocationData allocationData;
    allocationData.size = 2 * MemoryConstants::megaByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::buffer;
    allocationData.rootDeviceIndex = 0;

    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignmentImpl(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(2 * MemoryConstants::megaByte, memoryManager->passedAlignment);
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given2MBAlignmentRequiredWhenUnalignedSizePassedToAllocateWithAlignmentThenSizeAlignedTo2MB) {
    mock->ioctlExpected.gemUserptr = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::megaByte + 1 * MemoryConstants::megaByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::buffer;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;

    mockIoctlHelper->is2MBSizeAlignmentRequiredResult = true;
    auto allocation = memoryManager->allocateGraphicsMemoryWithAlignmentImpl(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(2 * MemoryConstants::megaByte, memoryManager->passedAlignment);
    EXPECT_EQ(6 * MemoryConstants::megaByte, allocation->getReservedAddressSize());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given2MBAlignmentRequiredWhenUnalignedSizePassedToAllocateByKmdThenSizeAlignedTo2MB) {
    mock->ioctlExpected.gemCreate = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::megaByte + 1 * MemoryConstants::megaByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::buffer;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;

    mockIoctlHelper->is2MBSizeAlignmentRequiredResult = true;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);

    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(6 * MemoryConstants::megaByte, allocation->getReservedAddressSize());
    memoryManager->freeGraphicsMemory(allocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, given2MBAllocationWhenAllocateByKMDThenAssignGpuVAFrom2MBHeap) {
    mock->ioctlExpected.gemCreate = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    auto mockIoctlHelper = new MockIoctlHelper(*mock);
    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper.reset(mockIoctlHelper);

    AllocationData allocationData;
    allocationData.size = 4 * MemoryConstants::megaByte;
    allocationData.alignment = MemoryConstants::pageSize64k;
    allocationData.type = AllocationType::buffer;
    allocationData.rootDeviceIndex = mockRootDeviceIndex;
    auto allocation = memoryManager->allocateMemoryByKMD(allocationData);
    EXPECT_NE(nullptr, allocation);
    EXPECT_EQ(HeapIndex::heapStandard2MB, memoryManager->acquireGpuRangeLastHeapIndex);
    memoryManager->freeGraphicsMemory(allocation);
}

struct MockDrmFabric : public DrmFabric {
    MockDrmFabric() = default;

    bool isAvailable() const override { return true; }

    int exportHandle(int32_t dmabufFd, uint32_t boHandle, void *reservedHandleData) override {
        exportHandleCalled++;
        lastDmabufFd = dmabufFd;
        lastBoHandle = boHandle;
        return exportHandleReturnValue;
    }

    int handleClose(const void *reservedHandleData) override {
        handleCloseCalled++;
        return -1;
    }

    int handleToFd(const void *reservedHandleData, int32_t &dmabufFd) override {
        handleToFdCalled++;
        if (handleToFdReturnValue == 0) {
            dmabufFd = 1;
        }
        return handleToFdReturnValue;
    }

    uint32_t exportHandleCalled = 0;
    int32_t lastDmabufFd = -1;
    uint32_t lastBoHandle = 0;
    int exportHandleReturnValue = -1;
    uint32_t handleCloseCalled = 0;
    uint32_t handleToFdCalled = 0;
    int handleToFdReturnValue = -1;
};

struct DrmMemoryManagerHandleTracking : public TestedDrmMemoryManager {
    using TestedDrmMemoryManager::TestedDrmMemoryManager;

    void closeInternalHandle(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation) override {
        closeInternalHandleCalled++;
        TestedDrmMemoryManager::closeInternalHandle(handle, handleId, graphicsAllocation);
    }

    uint32_t closeInternalHandleCalled = 0;
};

TEST(DrmMemoryManagerReservedHandleDataTest, givenFabricNotAvailableWhenObtainReservedHandleDataThenReturnsError) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    drm->drmFabric.reset();
    drm->setupDrmFabric();

    TestedDrmMemoryManager memoryManager(executionEnvironment);
    uint8_t reservedData[32] = {0};

    int result = memoryManager.obtainReservedHandleData(123, 0, 0, reservedData);

    EXPECT_NE(0, result);
}

TEST(DrmMemoryManagerReservedHandleDataTest, givenAvailableFabricWhenObtainReservedHandleDataThenFdAndBoHandleArePassedToExportHandle) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    auto mockFabric = new MockDrmFabric();
    mockFabric->exportHandleReturnValue = 0;
    drm->drmFabric.reset(mockFabric);

    TestedDrmMemoryManager memoryManager(executionEnvironment);
    uint8_t reservedData[32] = {0};

    int result = memoryManager.obtainReservedHandleData(123, 456, 0, reservedData);

    EXPECT_EQ(0, result);
    EXPECT_EQ(1u, mockFabric->exportHandleCalled);
    EXPECT_EQ(123, mockFabric->lastDmabufFd);
    EXPECT_EQ(456u, mockFabric->lastBoHandle);
}

TEST(DrmMemoryManagerReservedHandleDataTest, givenNullReservedHandleDataWhenCloseInternalHandleWithReservedDataThenClosesInternalHandleButNotFabricHandle) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    auto mockFabric = new MockDrmFabric();
    drm->drmFabric.reset(mockFabric);

    DrmMemoryManagerHandleTracking memoryManager(executionEnvironment);
    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties({0, MemoryConstants::pageSize, AllocationType::buffer, 1});

    uint64_t handle = 123;

    memoryManager.closeInternalHandleWithReservedData(handle, 0, allocation, nullptr);

    EXPECT_NE(0u, memoryManager.closeInternalHandleCalled);
    EXPECT_EQ(0u, mockFabric->handleCloseCalled);

    memoryManager.freeGraphicsMemory(allocation);
}

TEST(DrmMemoryManagerReservedHandleDataTest, givenNullGraphicsAllocationWhenCloseInternalHandleWithReservedDataThenReturnsEarlyWithoutClosingHandles) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    auto mockFabric = new MockDrmFabric();
    drm->drmFabric.reset(mockFabric);

    DrmMemoryManagerHandleTracking memoryManager(executionEnvironment);
    uint8_t reservedData[32] = {1, 2, 3};
    uint64_t handle = 123;

    memoryManager.closeInternalHandleWithReservedData(handle, 0, nullptr, reservedData);

    EXPECT_NE(0u, memoryManager.closeInternalHandleCalled);
    EXPECT_EQ(0u, mockFabric->handleCloseCalled);
}

TEST(DrmMemoryManagerReservedHandleDataTest, givenValidPointersWhenCloseInternalHandleWithReservedDataThenClosesBothInternalAndFabricHandles) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    auto mockFabric = new MockDrmFabric();
    drm->drmFabric.reset(mockFabric);

    DrmMemoryManagerHandleTracking memoryManager(executionEnvironment);
    auto allocation = memoryManager.allocateGraphicsMemoryWithProperties({0, MemoryConstants::pageSize, AllocationType::buffer, 1});

    uint8_t reservedData[32] = {1, 2, 3};
    uint64_t handle = 123;

    memoryManager.closeInternalHandleWithReservedData(handle, 0, allocation, reservedData);

    EXPECT_NE(0u, memoryManager.closeInternalHandleCalled);
    EXPECT_NE(0u, mockFabric->handleCloseCalled);

    memoryManager.freeGraphicsMemory(allocation);
}

TEST(DrmMemoryManagerReservedHandleDataTest, givenFabricNotAvailableAndNullReservedHandleDataWhenGetImportHandleFromReservedHandleDataThenReturnsMinusOne) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    drm->drmFabric.reset();
    drm->setupDrmFabric();

    TestedDrmMemoryManager memoryManager(executionEnvironment);

    int result = memoryManager.getImportHandleFromReservedHandleData(nullptr, 0);

    EXPECT_EQ(-1, result);
}

TEST(DrmMemoryManagerReservedHandleDataTest, givenDrmFabricStubWhenGetImportHandleFromReservedHandleDataThenReturnsMinusOne) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    drm->drmFabric.reset();
    drm->setupDrmFabric();

    TestedDrmMemoryManager memoryManager(executionEnvironment);
    uint8_t reservedData[32] = {1, 2, 3};

    int result = memoryManager.getImportHandleFromReservedHandleData(reservedData, 0);

    EXPECT_EQ(-1, result);
}

TEST(DrmMemoryManagerReservedHandleDataTest, givenValidReservedHandleDataAndSuccessfulHandleToFdWhenGetImportHandleFromReservedHandleDataThenReturnsSuccess) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->osInterface = std::make_unique<OSInterface>();
    auto drm = new DrmMock(*executionEnvironment.rootDeviceEnvironments[0]);
    executionEnvironment.rootDeviceEnvironments[0]->osInterface->setDriverModel(std::unique_ptr<DriverModel>(drm));

    auto mockIoctlHelper = new MockIoctlHelper(*drm);
    drm->ioctlHelper.reset(mockIoctlHelper);
    auto mockFabric = new MockDrmFabric();
    drm->drmFabric.reset(mockFabric);

    TestedDrmMemoryManager memoryManager(executionEnvironment);
    uint8_t reservedData[32] = {1, 2, 3};

    mockFabric->handleToFdReturnValue = 0;

    int result = memoryManager.getImportHandleFromReservedHandleData(reservedData, 0);

    EXPECT_GT(result, 0);
    EXPECT_NE(0u, mockFabric->handleToFdCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenValidMemoryInfoWhenGetCurrentUsedLocalMemorySizeThenReturnsCorrectUsedMemory) {
    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper = std::make_unique<MockIoctlHelper>(drm);

    uint32_t deviceBitfield = 1;

    uint64_t usedMemory = memoryManager->getCurrentUsedLocalMemorySize(mockRootDeviceIndex, deviceBitfield);

    uint64_t expectedUsed = probedSizeRegionOne - unallocatedSizeRegionOne;
    EXPECT_EQ(expectedUsed, usedMemory);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMultipleTilesWhenQueryingSpecificTileThenReturnsCorrectUsage) {
    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleSubDevices.set(2);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper = std::make_unique<MockIoctlHelper>(drm);

    uint32_t regionOneBitfield = (1 << 0);
    uint64_t regionOneUsed = memoryManager->getCurrentUsedLocalMemorySize(mockRootDeviceIndex, regionOneBitfield);
    EXPECT_EQ(probedSizeRegionOne - unallocatedSizeRegionOne, regionOneUsed);

    uint32_t regionFourBitfield = (1 << 1);
    uint64_t regionFourUsed = memoryManager->getCurrentUsedLocalMemorySize(mockRootDeviceIndex, regionFourBitfield);
    EXPECT_EQ(probedSizeRegionFour - unallocatedSizeRegionFour, regionFourUsed);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenMultiTileRootDeviceBitfieldWhenGetCurrentUsedLocalMemorySizeThenReturnsSumOfAllTiles) {
    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleSubDevices.set(2);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper = std::make_unique<MockIoctlHelper>(drm);

    uint32_t bothTilesBitfield = 0b11;
    uint64_t totalUsed = memoryManager->getCurrentUsedLocalMemorySize(mockRootDeviceIndex, bothTilesBitfield);

    uint64_t expectedUsed = (probedSizeRegionOne - unallocatedSizeRegionOne) +
                            (probedSizeRegionFour - unallocatedSizeRegionFour);
    EXPECT_EQ(expectedUsed, totalUsed);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenUnifiedLocalMemoryRegionWhenGetCurrentUsedLocalMemorySizeThenSharedRegionIsCountedOnce) {
    class UnifiedRegionIoctlHelper : public MockIoctlHelper {
      public:
        using MockIoctlHelper::MockIoctlHelper;

        std::unique_ptr<MemoryInfo> createMemoryInfo() override {
            std::vector<MemoryRegion> regionInfo = {
                {
                    .region = {static_cast<uint16_t>(getDrmParamValue(DrmParam::memoryClassSystem)), 0},
                    .probedSize = probedSizeRegionZero,
                    .unallocatedSize = unallocatedSizeRegionZero,
                },
                {
                    .region = {static_cast<uint16_t>(getDrmParamValue(DrmParam::memoryClassDevice)), 0},
                    .probedSize = probedSizeRegionOne,
                    .unallocatedSize = unallocatedSizeRegionOne,
                },
            };

            return std::make_unique<MemoryInfo>(regionInfo, drm);
        }
    };

    DebugManagerStateRestore restorer;
    debugManager.flags.CreateMultipleSubDevices.set(2);

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper = std::make_unique<UnifiedRegionIoctlHelper>(drm);

    uint32_t bothTilesBitfield = 0b11;
    uint64_t totalUsed = memoryManager->getCurrentUsedLocalMemorySize(mockRootDeviceIndex, bothTilesBitfield);

    uint64_t expectedUsed = probedSizeRegionOne - unallocatedSizeRegionOne;
    EXPECT_EQ(expectedUsed, totalUsed);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenNullMemoryInfoWhenGetCurrentUsedLocalMemorySizeThenReturnsZero) {
    // Create a custom IoctlHelper that returns nullptr for createMemoryInfo
    class NullMemoryInfoIoctlHelper : public MockIoctlHelper {
      public:
        using MockIoctlHelper::MockIoctlHelper;

        std::unique_ptr<MemoryInfo> createMemoryInfo() override {
            return nullptr;
        }
    };

    auto &drm = static_cast<DrmMockCustom &>(memoryManager->getDrm(mockRootDeviceIndex));
    drm.ioctlHelper = std::make_unique<NullMemoryInfoIoctlHelper>(drm);

    uint32_t deviceBitfield = 1;
    uint64_t usedMemory = memoryManager->getCurrentUsedLocalMemorySize(mockRootDeviceIndex, deviceBitfield);

    EXPECT_EQ(0ULL, usedMemory);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenValidSystemMemoryInfoWhenGetCurrentUsedSystemSharedMemorySizeThenReturnsUsedMemory) {
    // Create a mock that simulates successful /proc/meminfo parsing
    class MockDrmMemoryManagerWithMeminfo : public TestedDrmMemoryManager {
      public:
        using TestedDrmMemoryManager::TestedDrmMemoryManager;

        bool getSystemMemoryUsageFromProcMeminfo(uint64_t &totalBytes, uint64_t &freeBytes) override {
            totalBytes = 32 * MemoryConstants::gigaByte;
            freeBytes = 16 * MemoryConstants::gigaByte;
            return true;
        }
    };

    auto memoryManager = std::make_unique<MockDrmMemoryManagerWithMeminfo>(true, false, false, *executionEnvironment);
    uint64_t usedMemory = memoryManager->getCurrentUsedSystemSharedMemorySize(mockRootDeviceIndex);

    EXPECT_EQ(16 * MemoryConstants::gigaByte, usedMemory);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenProcMeminfoReadFailsWhenGetCurrentUsedSystemSharedMemorySizeThenReturnsZero) {
    // Create a mock that simulates failed /proc/meminfo reading
    class MockDrmMemoryManagerWithMeminfoFailure : public TestedDrmMemoryManager {
      public:
        using TestedDrmMemoryManager::TestedDrmMemoryManager;

        bool getSystemMemoryUsageFromProcMeminfo(uint64_t &totalBytes, uint64_t &freeBytes) override {
            return false;
        }
    };

    auto memoryManager = std::make_unique<MockDrmMemoryManagerWithMeminfoFailure>(true, false, false, *executionEnvironment);
    uint64_t usedMemory = memoryManager->getCurrentUsedSystemSharedMemorySize(mockRootDeviceIndex);

    EXPECT_EQ(0ULL, usedMemory);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenOpenFailureWhenReadingProcMeminfoThenReturnsFalse) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(true, false, false, *executionEnvironment);

    VariableBackup<decltype(SysCalls::sysCallsOpen)> openBackup(&SysCalls::sysCallsOpen, [](const char *, int) {
        return -1;
    });

    const auto closeCallsBefore = SysCalls::closeFuncCalled;
    const uint64_t usedMemory = memoryManager->getCurrentUsedSystemSharedMemorySize(mockRootDeviceIndex);

    EXPECT_EQ(0ULL, usedMemory);
    EXPECT_EQ(closeCallsBefore, SysCalls::closeFuncCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenReadFailureWhenReadingProcMeminfoThenReturnsFalseAndClosesFile) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(true, false, false, *executionEnvironment);

    VariableBackup<decltype(SysCalls::sysCallsOpen)> openBackup(&SysCalls::sysCallsOpen, [](const char *, int) {
        return SysCalls::fakeFileDescriptor;
    });
    VariableBackup<decltype(SysCalls::sysCallsRead)> readBackup(&SysCalls::sysCallsRead, [](int, void *, size_t) {
        return static_cast<ssize_t>(-1);
    });

    const auto closeCallsBefore = SysCalls::closeFuncCalled;
    const uint64_t usedMemory = memoryManager->getCurrentUsedSystemSharedMemorySize(mockRootDeviceIndex);

    EXPECT_EQ(0ULL, usedMemory);
    EXPECT_EQ(closeCallsBefore + 1, SysCalls::closeFuncCalled);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTest, givenValidProcMeminfoDataWhenReadingProcMeminfoThenReturnsParsedValues) {
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(true, false, false, *executionEnvironment);

    VariableBackup<decltype(SysCalls::sysCallsOpen)> openBackup(&SysCalls::sysCallsOpen, [](const char *, int) {
        return SysCalls::fakeFileDescriptor;
    });
    VariableBackup<decltype(SysCalls::sysCallsRead)> readBackup(&SysCalls::sysCallsRead, [](int, void *buf, size_t count) {
        static bool dataReturned = false;
        constexpr char meminfoData[] =
            "MemTotal:       1024 kB\n"
            "MemAvailable:    640 kB\n"
            "Buffers:          32 kB\n"
            "Cached:          128 kB\n"
            "SwapCached:        0 kB\n"
            "MemFree:         256 kB\n"
            "SReclaimable:     16 kB\n";

        if (dataReturned) {
            dataReturned = false;
            return static_cast<ssize_t>(0);
        }

        const size_t dataSize = sizeof(meminfoData) - 1;
        const size_t bytesToCopy = count < dataSize ? count : dataSize;
        auto destination = reinterpret_cast<char *>(buf);
        for (size_t i = 0; i < bytesToCopy; i++) {
            destination[i] = meminfoData[i];
        }
        dataReturned = true;
        return static_cast<ssize_t>(bytesToCopy);
    });

    const auto closeCallsBefore = SysCalls::closeFuncCalled;
    const uint64_t usedMemory = memoryManager->getCurrentUsedSystemSharedMemorySize(mockRootDeviceIndex);

    EXPECT_EQ((1024 - 640) * MemoryConstants::kiloByte, usedMemory);
    EXPECT_EQ(closeCallsBefore + 1, SysCalls::closeFuncCalled);
}

namespace {
void *madviseCollapseCapturedAddress = nullptr;
size_t madviseCollapseCapturedSize = 0u;

int captureMadviseCollapse(void *addr, size_t size) {
    madviseCollapseCapturedAddress = addr;
    madviseCollapseCapturedSize = size;
    return 0;
}

uint32_t allocateNonSvmHostPtrAndCountCollapses(TestedDrmMemoryManager &memoryManager, AllocationData &allocationData) {
    VariableBackup<decltype(SysCalls::sysCallsMadviseCollapse)> madviseCollapseBackup(&SysCalls::sysCallsMadviseCollapse, captureMadviseCollapse);
    VariableBackup<uint32_t> madviseCollapseCalledBackup(&SysCalls::madviseCollapseFuncCalled, 0u);
    auto allocation = memoryManager.allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);
    memoryManager.freeGraphicsMemory(allocation);
    return SysCalls::madviseCollapseFuncCalled;
}
} // namespace

TEST_F(DrmMemoryManagerBasic, givenImportedHostPtrWith2MBAlignedStartWhenAllocatingNonSvmHostPtrThenWhole2MBPagesAreCollapsed) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    allocationData.size = 5 * MemoryConstants::megaByte + MemoryConstants::pageSize;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x40000000);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isImportedHostPtr = true;

    EXPECT_EQ(1u, allocateNonSvmHostPtrAndCountCollapses(*memoryManager, allocationData));
    EXPECT_EQ(allocationData.hostPtr, madviseCollapseCapturedAddress);
    EXPECT_EQ(4 * MemoryConstants::megaByte, madviseCollapseCapturedSize);
}

TEST_F(DrmMemoryManagerBasic, givenHugePageCollapseFailsWhenAllocatingImportedNonSvmHostPtrThenAllocationIsCreated) {
    VariableBackup<decltype(SysCalls::sysCallsMadviseCollapse)> madviseCollapseBackup(&SysCalls::sysCallsMadviseCollapse, [](void *, size_t) -> int { return -1; });
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    allocationData.size = 8 * MemoryConstants::megaByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x40000000);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isImportedHostPtr = true;

    auto allocation = memoryManager->allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    EXPECT_NE(nullptr, allocation);
    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerBasic, givenImportedHostPtrWithStartNot2MBAlignedWhenAllocatingNonSvmHostPtrThenNothingIsCollapsed) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    allocationData.size = 8 * MemoryConstants::megaByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x40001000);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isImportedHostPtr = true;

    EXPECT_EQ(0u, allocateNonSvmHostPtrAndCountCollapses(*memoryManager, allocationData));
}

TEST_F(DrmMemoryManagerBasic, givenImportedHostPtrSmallerThan2MBWhenAllocatingNonSvmHostPtrThenNothingIsCollapsed) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    allocationData.size = MemoryConstants::megaByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x40000000);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isImportedHostPtr = true;

    EXPECT_EQ(0u, allocateNonSvmHostPtrAndCountCollapses(*memoryManager, allocationData));
}

TEST_F(DrmMemoryManagerBasic, givenHostPtrNotImportedWhenAllocatingNonSvmHostPtrThenNothingIsCollapsed) {
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    allocationData.size = 8 * MemoryConstants::megaByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x40000000);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isImportedHostPtr = false;

    EXPECT_EQ(0u, allocateNonSvmHostPtrAndCountCollapses(*memoryManager, allocationData));
}

TEST_F(DrmMemoryManagerBasic, givenHugePageCollapseDisabledWhenAllocatingImportedNonSvmHostPtrThenNothingIsCollapsed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableImportedHostPtrHugePageCollapse.set(0);
    AllocationData allocationData;
    std::unique_ptr<TestedDrmMemoryManager> memoryManager(new (std::nothrow) TestedDrmMemoryManager(false, false, false, executionEnvironment));
    allocationData.size = 8 * MemoryConstants::megaByte;
    allocationData.hostPtr = reinterpret_cast<const void *>(0x40000000);
    allocationData.rootDeviceIndex = rootDeviceIndex;
    allocationData.flags.isImportedHostPtr = true;

    EXPECT_EQ(0u, allocateNonSvmHostPtrAndCountCollapses(*memoryManager, allocationData));
}
