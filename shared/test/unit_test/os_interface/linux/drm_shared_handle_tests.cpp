/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/libult/linux/drm_mock_helper.h"
#include "shared/test/common/mocks/mock_gfx_partition.h"
#include "shared/test/common/mocks/mock_gmm_client_context.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/unit_test/os_interface/linux/drm_memory_manager_local_memory_fixture.h"

#include "gtest/gtest.h"

#include <algorithm>

namespace NEO {

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentAndMemoryInfoWhenCreateMultiGraphicsAllocationThenImportAndExportIoctlAreUsed) {
    uint32_t rootDevicesNumber = 3u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        createDrmForRootDevice(i, true);
        rootDeviceIndices.pushUnique(i);
    }
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(true, false, false, *executionEnvironment);

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});

    getDrm(0)->outputFd = 7;

    auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);

    EXPECT_NE(ptr, nullptr);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        if (i != 0) {
            EXPECT_EQ(getDrm(i)->inputFd, 7);
        }
        ASSERT_NE(multiGraphics.getGraphicsAllocation(i), nullptr);
        EXPECT_NE(static_cast<DrmAllocation *>(multiGraphics.getGraphicsAllocation(i))->getMmapPtr(), nullptr);
        memoryManager->freeGraphicsMemory(multiGraphics.getGraphicsAllocation(i));
    }

    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentAndMemoryInfoWhenCreateMultiGraphicsAllocationAndImportFailsThenNullptrIsReturned) {
    uint32_t rootDevicesNumber = 3u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        createDrmForRootDevice(i, true)->fdToHandleRetVal = -1;
        rootDeviceIndices.pushUnique(i);
    }
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(true, false, false, *executionEnvironment);

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});

    auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);

    EXPECT_EQ(ptr, nullptr);

    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentAndNoMemoryInfoWhenCreateMultiGraphicsAllocationThenOldPathIsUsed) {
    uint32_t rootDevicesNumber = 3u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();
    auto hwInfo = *defaultHwInfo;
    hwInfo.featureTable.flags.ftrLocalMemory = true;

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(&hwInfo);
        createDrmForRootDevice(i, false)->fdToHandleRetVal = -1;
        rootDeviceIndices.pushUnique(i);
    }
    auto isLocalMemorySupported = executionEnvironment->rootDeviceEnvironments[0]->getHelper<GfxCoreHelper>().getEnableLocalMemory(hwInfo);
    auto memoryManager = std::make_unique<TestedDrmMemoryManager>(isLocalMemorySupported, false, false, *executionEnvironment);

    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        EXPECT_EQ(memoryManager->localMemBanksCount[i], (isLocalMemorySupported ? 1u : 0u));
    }

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});

    auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);

    EXPECT_NE(ptr, nullptr);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        ASSERT_NE(multiGraphics.getGraphicsAllocation(i), nullptr);
        EXPECT_EQ(static_cast<DrmAllocation *>(multiGraphics.getGraphicsAllocation(i))->getMmapPtr(), nullptr);
        memoryManager->freeGraphicsMemory(multiGraphics.getGraphicsAllocation(i));
    }

    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenOsHandleWhenCreateIsCalledWithBufferHostMemoryAllocationTypeThenGraphicsAllocationIsReturned) {
    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    EXPECT_NE(nullptr, graphicsAllocation->getUnderlyingBuffer());
    EXPECT_EQ(size, graphicsAllocation->getUnderlyingBufferSize());
    EXPECT_EQ(mock->inputFd, static_cast<int>(osHandleData.handle));
    EXPECT_EQ(mock->setTilingHandle, 0u);

    auto bo = static_cast<DrmAllocation *>(graphicsAllocation)->getBO();
    EXPECT_EQ(bo->peekHandle(), static_cast<int>(mock->outputHandle));
    EXPECT_NE(0llu, bo->peekAddress());
    EXPECT_EQ(1u, bo->getRefCount());
    EXPECT_EQ(size, bo->peekSize());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenSharedHandleImportFailureWhenCreatingUsmHostAllocationFromSharedHandleThenNullptrIsReturnedAndErrorDescriptionIsSet) {
    mock->fdToHandleRetVal = -1;

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});

    auto ptr = memoryManager->createUSMHostAllocationFromSharedHandle(1, properties, nullptr, true);
    EXPECT_EQ(ptr, nullptr);

    const char *systemErrorDescription = nullptr;
    executionEnvironment->getErrorDescription(&systemErrorDescription);

    char expectedErrorDescription[256];
    snprintf(expectedErrorDescription, 256, "ioctl(PRIME_FD_TO_HANDLE) failed with %d. errno=%d(%s)\n", mock->fdToHandleRetVal, mock->getErrno(), strerror(mock->getErrno()));
    EXPECT_FALSE(strncmp(expectedErrorDescription, systemErrorDescription, 256));
}

using DrmMemoryManagerUsmSharedHandleTest = DrmMemoryManagerLocalMemoryTest;

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenMemoryInfoWhenCreateUSMHostAllocationFromSharedHandleSucceedsThenAllocationIsReturnedAndRegisteredInSystemMemoryForProperAccounting) {
    setUpSingleDeviceMemoryRegion(*mock);

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(1, properties, nullptr, true);
    ASSERT_NE(allocation, nullptr);

    auto &sysMemAllocs = memoryManager->getSysMemAllocs();
    auto it = std::find(sysMemAllocs.begin(), sysMemAllocs.end(), allocation);
    EXPECT_NE(it, sysMemAllocs.end());
    EXPECT_GE(memoryManager->getUsedSystemMemorySize(), allocation->getUnderlyingBufferSize());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndMappedPtrWhenCreateUSMHostAllocationFromSharedHandleThenFdIsClosedAndSharedHandleIsNonShared) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    int testFd = 123;
    void *testMappedPtr = reinterpret_cast<void *>(0x12345000);

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, testMappedPtr, false, true);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(Sharing::nonSharedResource, allocation->peekSharedHandle());
    EXPECT_GT(memoryManager->getUsedSystemMemorySize(), sysMemBefore);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdFalseAndMappedPtrWhenCreateUSMHostAllocationFromSharedHandleThenFdIsNotClosedAndSharedHandleIsPreserved) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    int testFd = 123;
    void *testMappedPtr = reinterpret_cast<void *>(0x12345000);

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto registerBefore = memoryManager->registerSysMemAllocCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, testMappedPtr, false, false);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(static_cast<unsigned int>(testFd), allocation->peekSharedHandle());
    EXPECT_EQ(memoryManager->getUsedSystemMemorySize(), sysMemBefore);
    EXPECT_EQ(registerBefore, memoryManager->registerSysMemAllocCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndNoBooMmapWhenCreateUSMHostAllocationFromSharedHandleThenFdIsClosedAndRegistered) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = false;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, true);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(Sharing::nonSharedResource, allocation->peekSharedHandle());
    EXPECT_GT(memoryManager->getUsedSystemMemorySize(), sysMemBefore);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdFalseAndNoBooMmapWhenCreateUSMHostAllocationFromSharedHandleThenFdIsNotClosedAndSharedHandlePreserved) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = false;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto registerBefore = memoryManager->registerSysMemAllocCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, false);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(static_cast<unsigned int>(testFd), allocation->peekSharedHandle());
    EXPECT_EQ(memoryManager->getUsedSystemMemorySize(), sysMemBefore);
    EXPECT_EQ(registerBefore, memoryManager->registerSysMemAllocCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndNewBoCreationWhenCreateUSMHostAllocationFromSharedHandleThenFdIsClosedAfterLseek) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);
    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, true);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(Sharing::nonSharedResource, allocation->peekSharedHandle());
    EXPECT_GT(memoryManager->getUsedSystemMemorySize(), sysMemBefore);

    memoryManager->freeGraphicsMemory(allocation);
}

struct SharedHandleCpuMapRecorder {
    struct FileMap {
        int fd;
        off_t offset;
        void *requestedAddress;
        uint32_t closeCallsBeforeMap;
    };
    struct Remap {
        void *oldAddress;
        size_t size;
        void *newAddress;
    };
    static inline std::vector<FileMap> fileMaps;
    static inline std::vector<Remap> remaps;
    static inline std::vector<void *> unmaps;
    static inline std::vector<int> failingFds;
    static inline bool failRemap = false;
    static inline uint8_t dmaBufMappingStorage[MemoryConstants::pageSize] = {};

    static void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset) noexcept {
        if (fd >= 0) {
            fileMaps.push_back({fd, offset, addr, SysCalls::closeFuncCalled});
            if (std::find(failingFds.begin(), failingFds.end(), fd) != failingFds.end()) {
                return MAP_FAILED;
            }
            if (addr == nullptr) {
                return dmaBufMappingStorage;
            }
        }
        return SysCalls::mmap(addr, len, prot, flags, fd, offset);
    }

    static void *mremapFixed(void *oldAddress, size_t size, void *newAddress) noexcept {
        remaps.push_back({oldAddress, size, newAddress});
        return failRemap ? MAP_FAILED : newAddress;
    }

    static int munmap(void *addr, size_t len) noexcept {
        unmaps.push_back(addr);
        return SysCalls::munmap(addr, len);
    }
};

class DrmMemoryManagerUsmSharedHandleCpuMapTest : public DrmMemoryManagerUsmSharedHandleTest {
  public:
    void SetUp() override {
        DrmMemoryManagerUsmSharedHandleTest::SetUp();
        std::vector<MemoryRegion> regionInfo(2);
        regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
        regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
        mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));
        mock->outputHandle = 100;
        memoryManager->mmapFunction = SharedHandleCpuMapRecorder::mmap;
        memoryManager->mremapFixedFunction = SharedHandleCpuMapRecorder::mremapFixed;
        memoryManager->munmapFunction = SharedHandleCpuMapRecorder::munmap;
        properties.useMmapObject = true;
        properties.gpuAddress = 0x1000;
        SysCalls::closeFuncCalled = 0u;
    }

    void TearDown() override {
        memoryManager->mmapFunction = SysCalls::mmap;
        memoryManager->mremapFixedFunction = SysCalls::mremapFixed;
        memoryManager->munmapFunction = SysCalls::munmap;
        DrmMemoryManagerUsmSharedHandleTest::TearDown();
        std::vector<SharedHandleCpuMapRecorder::FileMap>().swap(SharedHandleCpuMapRecorder::fileMaps);
        std::vector<SharedHandleCpuMapRecorder::Remap>().swap(SharedHandleCpuMapRecorder::remaps);
        std::vector<void *>().swap(SharedHandleCpuMapRecorder::unmaps);
        std::vector<int>().swap(SharedHandleCpuMapRecorder::failingFds);
    }

    DrmAllocation *importSharedHandle() {
        retrieveMmapOffsetCallsBeforeImport = ioctlHelper->retrieveMmapOffsetCalled;
        return memoryManager->createUSMHostAllocationFromSharedHandle(testFd, properties, nullptr, false, true);
    }

    uint32_t mmapOffsetLookupsDuringImport() const {
        return ioctlHelper->retrieveMmapOffsetCalled - retrieveMmapOffsetCallsBeforeImport;
    }

    bool dmaBufMappingWasUnmapped() const {
        const auto &unmaps = SharedHandleCpuMapRecorder::unmaps;
        return std::find(unmaps.begin(), unmaps.end(), static_cast<void *>(SharedHandleCpuMapRecorder::dmaBufMappingStorage)) != unmaps.end();
    }

    static constexpr int testFd = 123;
    uint32_t retrieveMmapOffsetCallsBeforeImport = 0u;
    DebugManagerStateRestore restorer;
    VariableBackup<uint32_t> closeCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<off_t> lseekRetValBackup{&SysCalls::lseekReturn, MemoryConstants::pageSize};
    VariableBackup<bool> failRemapBackup{&SharedHandleCpuMapRecorder::failRemap, false};
    AllocationProperties properties = AllocationProperties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
};

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenIoctlHelperPreferringDmaBufMmapWhenImportingHostSharedHandleThenDmaBufIsMappedBeforeFdIsClosedAndMovedOverReservation) {
    ioctlHelper->isDmaBufMmapPreferredForImportedHostMemoryResult = true;

    auto allocation = importSharedHandle();

    ASSERT_NE(allocation, nullptr);
    ASSERT_EQ(1u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(testFd, SharedHandleCpuMapRecorder::fileMaps[0].fd);
    EXPECT_EQ(0, SharedHandleCpuMapRecorder::fileMaps[0].offset);
    EXPECT_EQ(nullptr, SharedHandleCpuMapRecorder::fileMaps[0].requestedAddress);
    EXPECT_EQ(0u, SharedHandleCpuMapRecorder::fileMaps[0].closeCallsBeforeMap);
    ASSERT_EQ(1u, SharedHandleCpuMapRecorder::remaps.size());
    EXPECT_EQ(static_cast<void *>(SharedHandleCpuMapRecorder::dmaBufMappingStorage), SharedHandleCpuMapRecorder::remaps[0].oldAddress);
    EXPECT_EQ(MemoryConstants::pageSize, SharedHandleCpuMapRecorder::remaps[0].size);
    EXPECT_EQ(allocation->getUnderlyingBuffer(), SharedHandleCpuMapRecorder::remaps[0].newAddress);
    EXPECT_FALSE(dmaBufMappingWasUnmapped());
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(0u, mmapOffsetLookupsDuringImport());
    EXPECT_EQ(allocation->getUnderlyingBuffer(), allocation->getMmapPtr());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenIoctlHelperNotPreferringDmaBufMmapWhenImportingHostSharedHandleThenCpuMappingUsesDeviceMmapOffset) {
    auto allocation = importSharedHandle();

    ASSERT_NE(allocation, nullptr);
    ASSERT_EQ(1u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(mock->getFileDescriptor(), SharedHandleCpuMapRecorder::fileMaps[0].fd);
    EXPECT_EQ(allocation->getUnderlyingBuffer(), SharedHandleCpuMapRecorder::fileMaps[0].requestedAddress);
    EXPECT_TRUE(SharedHandleCpuMapRecorder::remaps.empty());
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(1u, mmapOffsetLookupsDuringImport());
    EXPECT_EQ(allocation->getUnderlyingBuffer(), allocation->getMmapPtr());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenDmaBufMmapDisabledByDebugFlagWhenIoctlHelperPrefersItThenCpuMappingUsesDeviceMmapOffset) {
    debugManager.flags.MapImportedHostMemoryThroughDmaBuf.set(0);
    ioctlHelper->isDmaBufMmapPreferredForImportedHostMemoryResult = true;

    auto allocation = importSharedHandle();

    ASSERT_NE(allocation, nullptr);
    ASSERT_EQ(1u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(mock->getFileDescriptor(), SharedHandleCpuMapRecorder::fileMaps[0].fd);
    EXPECT_TRUE(SharedHandleCpuMapRecorder::remaps.empty());
    EXPECT_EQ(1u, mmapOffsetLookupsDuringImport());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenDmaBufMmapEnabledByDebugFlagWhenIoctlHelperDoesNotPreferItThenCpuMappingUsesDmaBufFd) {
    debugManager.flags.MapImportedHostMemoryThroughDmaBuf.set(1);

    auto allocation = importSharedHandle();

    ASSERT_NE(allocation, nullptr);
    ASSERT_EQ(1u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(testFd, SharedHandleCpuMapRecorder::fileMaps[0].fd);
    EXPECT_EQ(1u, SharedHandleCpuMapRecorder::remaps.size());
    EXPECT_EQ(0u, mmapOffsetLookupsDuringImport());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenDmaBufMmapFailsWhenImportingHostSharedHandleThenReservationIsKeptAndCpuMappingFallsBackToDeviceMmapOffset) {
    ioctlHelper->isDmaBufMmapPreferredForImportedHostMemoryResult = true;
    SharedHandleCpuMapRecorder::failingFds = {testFd};

    auto allocation = importSharedHandle();

    ASSERT_NE(allocation, nullptr);
    ASSERT_EQ(2u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(testFd, SharedHandleCpuMapRecorder::fileMaps[0].fd);
    EXPECT_EQ(nullptr, SharedHandleCpuMapRecorder::fileMaps[0].requestedAddress);
    EXPECT_EQ(mock->getFileDescriptor(), SharedHandleCpuMapRecorder::fileMaps[1].fd);
    EXPECT_EQ(allocation->getUnderlyingBuffer(), SharedHandleCpuMapRecorder::fileMaps[1].requestedAddress);
    EXPECT_EQ(0u, SharedHandleCpuMapRecorder::fileMaps[1].closeCallsBeforeMap);
    EXPECT_TRUE(SharedHandleCpuMapRecorder::remaps.empty());
    EXPECT_TRUE(SharedHandleCpuMapRecorder::unmaps.empty());
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(1u, mmapOffsetLookupsDuringImport());
    EXPECT_EQ(allocation->getUnderlyingBuffer(), allocation->getMmapPtr());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenDmaBufRemapFailsWhenImportingHostSharedHandleThenTemporaryMappingIsUnmappedAndCpuMappingFallsBackToDeviceMmapOffset) {
    ioctlHelper->isDmaBufMmapPreferredForImportedHostMemoryResult = true;
    SharedHandleCpuMapRecorder::failRemap = true;

    auto allocation = importSharedHandle();

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(1u, SharedHandleCpuMapRecorder::remaps.size());
    ASSERT_EQ(1u, SharedHandleCpuMapRecorder::unmaps.size());
    EXPECT_TRUE(dmaBufMappingWasUnmapped());
    EXPECT_EQ(1u, mmapOffsetLookupsDuringImport());
    ASSERT_EQ(2u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(mock->getFileDescriptor(), SharedHandleCpuMapRecorder::fileMaps[1].fd);
    EXPECT_EQ(allocation->getUnderlyingBuffer(), SharedHandleCpuMapRecorder::fileMaps[1].requestedAddress);
    EXPECT_EQ(allocation->getUnderlyingBuffer(), allocation->getMmapPtr());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenDmaBufMmapFailsAndDeviceMmapOffsetIsRefusedWhenImportingHostSharedHandleThenNullptrIsReturnedAndNothingIsRegistered) {
    ioctlHelper->isDmaBufMmapPreferredForImportedHostMemoryResult = true;
    ioctlHelper->retrieveMmapOffsetResult = false;
    SharedHandleCpuMapRecorder::failingFds = {testFd};
    const auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    const auto sharedBosBefore = memoryManager->sharingBufferObjects.size();

    auto allocation = importSharedHandle();

    EXPECT_EQ(nullptr, allocation);
    ASSERT_EQ(1u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(testFd, SharedHandleCpuMapRecorder::fileMaps[0].fd);
    EXPECT_EQ(1u, mmapOffsetLookupsDuringImport());
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(sharedBosBefore, memoryManager->sharingBufferObjects.size());
}

TEST_F(DrmMemoryManagerUsmSharedHandleCpuMapTest, givenAllCpuMappingsFailWhenImportingHostSharedHandleThenNullptrIsReturnedAndNothingIsRegistered) {
    ioctlHelper->isDmaBufMmapPreferredForImportedHostMemoryResult = true;
    SharedHandleCpuMapRecorder::failingFds = {testFd, mock->getFileDescriptor()};
    const auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    const auto sharedBosBefore = memoryManager->sharingBufferObjects.size();

    auto allocation = importSharedHandle();

    EXPECT_EQ(nullptr, allocation);
    EXPECT_EQ(2u, SharedHandleCpuMapRecorder::fileMaps.size());
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(sharedBosBefore, memoryManager->sharingBufferObjects.size());
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdFalseAndNewBoCreationWhenCreateUSMHostAllocationFromSharedHandleThenFdIsNotClosed) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, false);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndReuseSharedAllocationWhenCreateUSMHostAllocationFromSharedHandleThenFdIsClosedAndBoIsReused) {
    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd1 = 123;
    int testFd2 = 456;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    auto allocation1 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd1, properties, nullptr, false, false);
    ASSERT_NE(allocation1, nullptr);

    auto sysMemAfterFirst = memoryManager->getUsedSystemMemorySize();

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    auto allocation2 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd2, properties, nullptr, true, true);

    ASSERT_NE(allocation2, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd2, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(Sharing::nonSharedResource, allocation2->peekSharedHandle());
    EXPECT_GT(memoryManager->getUsedSystemMemorySize(), sysMemAfterFirst);

    auto bo1 = static_cast<DrmAllocation *>(allocation1)->getBO();
    auto bo2 = static_cast<DrmAllocation *>(allocation2)->getBO();
    EXPECT_EQ(bo1, bo2);

    memoryManager->freeGraphicsMemory(allocation1);
    memoryManager->freeGraphicsMemory(allocation2);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdFalseAndReuseSharedAllocationWhenCreateUSMHostAllocationFromSharedHandleThenFdIsNotClosedAndBoIsReused) {
    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd1 = 123;
    int testFd2 = 456;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    auto allocation1 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd1, properties, nullptr, false, false);
    ASSERT_NE(allocation1, nullptr);

    auto sysMemAfterFirst = memoryManager->getUsedSystemMemorySize();

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    auto registerBefore = memoryManager->registerSysMemAllocCalled;

    auto allocation2 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd2, properties, nullptr, true, false);

    ASSERT_NE(allocation2, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(static_cast<unsigned int>(testFd2), allocation2->peekSharedHandle());
    EXPECT_EQ(memoryManager->getUsedSystemMemorySize(), sysMemAfterFirst);
    EXPECT_EQ(registerBefore, memoryManager->registerSysMemAllocCalled);

    memoryManager->freeGraphicsMemory(allocation1);
    memoryManager->freeGraphicsMemory(allocation2);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenDefaultConsumeFdWhenCreateUSMHostAllocationFromSharedHandleCalledThenConsumeFdIsFalse) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = false;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(static_cast<unsigned int>(testFd), allocation->peekSharedHandle());

    memoryManager->freeGraphicsMemory(allocation);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndIoctlFailureWhenCreateUSMHostAllocationFromSharedHandleThenFdIsNotClosedAndNullptrReturned) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.gpuAddress = 0x1000;

    mock->fdToHandleRetVal = -1;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, true);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdFalseAndIoctlFailureWhenCreateUSMHostAllocationFromSharedHandleThenFdIsNotClosedAndNullptrReturned) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.gpuAddress = 0x1000;

    mock->fdToHandleRetVal = -1;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, false);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndMappedPtrWhenRegisterSysMemAllocFailsThenNullptrReturnedAndBoUnreferenced) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    int testFd = 123;
    void *testMappedPtr = reinterpret_cast<void *>(0x12345000);

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;
    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unreferenceBefore = memoryManager->unreferenceCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, testMappedPtr, false, true);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_GT(memoryManager->unreferenceCalled, unreferenceBefore);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndNoBooMmapWhenRegisterSysMemAllocFailsThenNullptrReturnedAndAccountingConsistent) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = false;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;
    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unregisterBefore = memoryManager->unregisterAllocationCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, true);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(unregisterBefore, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(0u, memoryManager->callsToCloseSharedHandle);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenNewBoCreationWhenRegisterSysMemAllocFailsThenNullptrReturnedAndAccountingConsistent) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unregisterBefore = memoryManager->unregisterAllocationCalled;

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd, properties, nullptr, false, true);

    EXPECT_EQ(allocation, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(unregisterBefore, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(0u, memoryManager->callsToCloseSharedHandle);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenConsumeFdTrueAndReuseSharedAllocationWhenRegisterSysMemAllocFailsThenNullptrReturnedAndAccountingConsistent) {
    VariableBackup<off_t> lseekRetValBackup(&SysCalls::lseekReturn, MemoryConstants::pageSize);

    int testFd1 = 123;
    int testFd2 = 456;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = true;
    properties.gpuAddress = 0x1000;

    mock->outputHandle = 100;

    std::vector<MemoryRegion> regionInfo(2);
    regionInfo[0].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_SYSTEM, 0};
    regionInfo[1].region = {drm_i915_gem_memory_class::I915_MEMORY_CLASS_DEVICE, DrmMockHelper::getEngineOrMemoryInstanceValue(0, 0)};
    mock->memoryInfo.reset(new MemoryInfo(regionInfo, *mock));

    auto allocation1 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd1, properties, nullptr, false, false);
    ASSERT_NE(allocation1, nullptr);

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);

    memoryManager->failRegisterSysMemAlloc = true;

    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();
    auto unregisterBefore = memoryManager->unregisterAllocationCalled;

    auto allocation2 = memoryManager->createUSMHostAllocationFromSharedHandle(
        testFd2, properties, nullptr, true, true);

    EXPECT_EQ(allocation2, nullptr);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
    EXPECT_EQ(sysMemBefore, memoryManager->getUsedSystemMemorySize());
    EXPECT_EQ(unregisterBefore, memoryManager->unregisterAllocationCalled);
    EXPECT_EQ(0u, memoryManager->callsToCloseSharedHandle);

    memoryManager->freeGraphicsMemory(allocation1);
}

TEST_F(DrmMemoryManagerUsmSharedHandleTest, givenIsHostIpcAllocationWhenCreateGraphicsAllocationFromSharedHandleCalledThenConsumeFdIsTrue) {
    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    int testFd = 123;

    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::buffer, 1);
    properties.useMmapObject = false;
    properties.gpuAddress = 0x1000;

    TestedDrmMemoryManager::OsHandleData osHandleData{static_cast<uint64_t>(testFd)};

    mock->outputHandle = 100;

    auto allocation = memoryManager->createGraphicsAllocationFromSharedHandle(
        osHandleData, properties, false, true, false, nullptr);

    ASSERT_NE(allocation, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(testFd, SysCalls::closeFuncArgPassed);
    EXPECT_EQ(Sharing::nonSharedResource, allocation->peekSharedHandle());

    memoryManager->freeGraphicsMemory(allocation);
}

class DrmMemoryManagerUsmHostImportGmmTest : public DrmMemoryManagerUsmSharedHandleTest {
  public:
    void SetUp() override {
        DrmMemoryManagerUsmSharedHandleTest::SetUp();
        mock->vmBindPatIndexProgrammingSupported = true;
        setUpSingleDeviceMemoryRegion(*mock);
        mockClientContext = static_cast<MockGmmClientContextBase *>(mock->getRootDeviceEnvironment().getGmmClientContext());
    }

    void expectNotCompressedBufferGmm(const Gmm &gmm, size_t size) {
        EXPECT_FALSE(gmm.isCompressionEnabled());
        EXPECT_EQ(size, gmm.gmmResourceInfo->getSizeAllocation());
    }

    VariableBackup<off_t> lseekBackup{&SysCalls::lseekReturn, 2 * MemoryConstants::pageSize};
    MockGmmClientContextBase *mockClientContext = nullptr;
    const std::pair<void *, bool> importCases[3] = {{reinterpret_cast<void *>(0x12345000), true}, {nullptr, false}, {nullptr, true}};
};

TEST_F(DrmMemoryManagerUsmHostImportGmmTest, givenPatIndexProgrammingSupportedWhenCreateUSMHostAllocationFromSharedHandleCreatesBoThenPatIndexIsQueriedWithGmmOfAllocation) {
    for (const auto &[mappedPtr, useMmapObject] : importCases) {
        mockClientContext->getPatIndexQueryCalled = 0u;
        AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
        properties.useMmapObject = useMmapObject;
        properties.gpuAddress = 0x1000;

        auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(123, properties, mappedPtr, false, false);
        auto allocationGuard = makeUniqueGraphicsAllocation(memoryManager, allocation);
        ASSERT_NE(nullptr, allocation);
        auto gmm = allocation->getDefaultGmm();
        ASSERT_NE(nullptr, gmm);
        expectNotCompressedBufferGmm(*gmm, allocation->getBO()->peekSize());
        EXPECT_EQ(1u, mockClientContext->getPatIndexQueryCalled);
        EXPECT_EQ(gmm->gmmResourceInfo.get(), mockClientContext->passedResourceInfoForGetPatIndexQuery);
    }
}

TEST_F(DrmMemoryManagerUsmHostImportGmmTest, givenL3FlushAfterPostSyncSupportedWhenCreateUSMHostAllocationFromSharedHandleCreatesBoThenCoherentSystemMemoryPatIndexIsUsed) {
    auto &rootDeviceEnvironment = *executionEnvironment->rootDeviceEnvironments[rootDeviceIndex];
    auto mockProductHelper = std::make_unique<MockProductHelper>();
    mockProductHelper->isL3FlushAfterPostSyncSupportedResult = true;
    rootDeviceEnvironment.productHelper = std::move(mockProductHelper);
    rootDeviceEnvironment.getMutableHardwareInfo()->caps.appTransientCoherentPatRequired = false;
    rootDeviceEnvironment.getMutableHardwareInfo()->caps.forcedSystemMemoryPatIndex = std::nullopt;

    for (const auto &[mappedPtr, useMmapObject] : importCases) {
        AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
        properties.useMmapObject = useMmapObject;
        properties.gpuAddress = 0x1000;

        auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(123, properties, mappedPtr, false, false);
        auto allocationGuard = makeUniqueGraphicsAllocation(memoryManager, allocation);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(MockGmmClientContextBase::MockPatIndex::twoWayCoherent, allocation->getBO()->peekPatIndex());
    }
}

TEST_F(DrmMemoryManagerUsmHostImportGmmTest, givenLocalMemorySupportedWhenCreateUSMHostAllocationFromSharedHandleThenGmmIsPlacedInSystemMemory) {
    mock->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    for (const auto &[mappedPtr, useMmapObject] : importCases) {
        AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::timestampPacketTagBuffer, 1);
        properties.useMmapObject = useMmapObject;
        properties.gpuAddress = 0x1000;

        auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(123, properties, mappedPtr, false, false);
        auto allocationGuard = makeUniqueGraphicsAllocation(memoryManager, allocation);
        ASSERT_NE(nullptr, allocation);
        auto gmm = allocation->getDefaultGmm();
        ASSERT_NE(nullptr, gmm);
        auto resourceParams = &gmm->resourceCreateDesc;
        EXPECT_TRUE(resourceParams->flags.nonLocalOnly);
    }
}

TEST_F(DrmMemoryManagerUsmHostImportGmmTest, givenReusedBoWhenCreateUSMHostAllocationFromSharedHandleThenGmmIsAttachedAndPatIndexIsNotQueried) {
    mock->getRootDeviceEnvironment().getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);

    auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(123, properties, nullptr, false, false);
    auto allocationGuard = makeUniqueGraphicsAllocation(memoryManager, allocation);
    ASSERT_NE(nullptr, allocation);
    allocation->getBO()->setPatIndex(0x1234u);
    mockClientContext->getPatIndexQueryCalled = 0u;
    auto reusedAllocation = memoryManager->createUSMHostAllocationFromSharedHandle(456, properties, nullptr, true, false);
    auto reusedAllocationGuard = makeUniqueGraphicsAllocation(memoryManager, reusedAllocation);
    ASSERT_NE(nullptr, reusedAllocation);
    ASSERT_EQ(allocation->getBO(), reusedAllocation->getBO());

    auto gmm = reusedAllocation->getDefaultGmm();
    ASSERT_NE(nullptr, gmm);
    EXPECT_NE(allocation->getDefaultGmm(), gmm);
    expectNotCompressedBufferGmm(*gmm, reusedAllocation->getBO()->peekSize());
    auto resourceParams = &gmm->resourceCreateDesc;
    EXPECT_TRUE(resourceParams->flags.nonLocalOnly);
    EXPECT_EQ(0u, mockClientContext->getPatIndexQueryCalled);
    EXPECT_EQ(0x1234u, reusedAllocation->getBO()->peekPatIndex());
}

TEST_F(DrmMemoryManagerUsmHostImportGmmTest, givenPatIndexProgrammingNotSupportedWhenCreateUSMHostAllocationFromSharedHandleThenAllocationHasNoGmm) {
    mock->vmBindPatIndexProgrammingSupported = false;
    for (const auto &[mappedPtr, useMmapObject] : importCases) {
        AllocationProperties properties(rootDeviceIndex, MemoryConstants::pageSize, AllocationType::buffer, 1);
        properties.useMmapObject = useMmapObject;
        properties.gpuAddress = 0x1000;

        auto allocation = memoryManager->createUSMHostAllocationFromSharedHandle(123, properties, mappedPtr, false, false);
        auto allocationGuard = makeUniqueGraphicsAllocation(memoryManager, allocation);
        ASSERT_NE(nullptr, allocation);
        EXPECT_EQ(nullptr, allocation->getDefaultGmm());
    }
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentWhenCreateMultiGraphicsAllocationThenPrimeFdIsClosedAfterImport) {
    uint32_t rootDevicesNumber = 2u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        createDrmForRootDevice(i, true);
        rootDeviceIndices.pushUnique(i);
    }

    memoryManager = new TestedDrmMemoryManager(true, false, false, *executionEnvironment);
    executionEnvironment->memoryManager.reset(memoryManager);

    getDrm(0)->outputFd = 7;
    VariableBackup<uint32_t> closeFuncCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeFuncArgBackup(&SysCalls::closeFuncArgPassed, 0);

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});
    auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);
    ASSERT_NE(ptr, nullptr);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(7, SysCalls::closeFuncArgPassed);

    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        memoryManager->freeGraphicsMemory(multiGraphics.getGraphicsAllocation(i));
    }
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentWhenCreateMultiGraphicsAllocationSucceedsThenInternalHandleCacheIsCleared) {
    uint32_t rootDevicesNumber = 2u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        createDrmForRootDevice(i, true);
        rootDeviceIndices.pushUnique(i);
    }

    memoryManager = new TestedDrmMemoryManager(true, false, false, *executionEnvironment);
    executionEnvironment->memoryManager.reset(memoryManager);

    auto drmMock0 = getDrm(0);
    drmMock0->outputFd = 7;

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});
    auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);
    ASSERT_NE(ptr, nullptr);

    auto primaryAlloc = multiGraphics.getDefaultGraphicsAllocation();
    ASSERT_NE(primaryAlloc, nullptr);

    drmMock0->outputFd = 42;

    uint64_t handleAfterSuccess = 0;
    auto ret = primaryAlloc->peekInternalHandle(memoryManager, handleAfterSuccess, nullptr);
    EXPECT_EQ(ret, 0);
    EXPECT_EQ(42u, handleAfterSuccess);

    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        memoryManager->freeGraphicsMemory(multiGraphics.getGraphicsAllocation(i));
    }
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentWhenCreateMultiGraphicsAllocationWithReadOnlyFlagThenEveryAllocationHasMatchingReadOnlyBufferObject) {
    uint32_t rootDevicesNumber = 2u;
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        createDrmForRootDevice(i, true);
        rootDeviceIndices.pushUnique(i);
    }

    memoryManager = new TestedDrmMemoryManager(true, false, false, *executionEnvironment);
    executionEnvironment->memoryManager.reset(memoryManager);
    getDrm(0)->outputFd = 7;

    for (const bool readOnly : {false, true}) {
        MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
        size_t size = 4096u;
        AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});
        properties.flags.readOnly = readOnly;
        auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);
        ASSERT_NE(ptr, nullptr);

        for (uint32_t i = 0; i < rootDevicesNumber; i++) {
            auto allocation = static_cast<DrmAllocation *>(multiGraphics.getGraphicsAllocation(i));
            ASSERT_NE(nullptr, allocation);
            ASSERT_NE(nullptr, allocation->getBO());
            EXPECT_EQ(readOnly, allocation->getBO()->isReadOnlyGpuResource());
        }
        ASSERT_NE(nullptr, static_cast<DrmAllocation *>(multiGraphics.getDefaultGraphicsAllocation())->getMmapPtr());

        for (uint32_t i = 0; i < rootDevicesNumber; i++) {
            memoryManager->freeGraphicsMemory(multiGraphics.getGraphicsAllocation(i));
        }
    }
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentWhenCreateMultiGraphicsAllocationThenSecondaryAllocationIsRegisteredAndHasNoSharedHandle) {
    uint32_t rootDevicesNumber = 2u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        createDrmForRootDevice(i, true);
        rootDeviceIndices.pushUnique(i);
    }

    memoryManager = new TestedDrmMemoryManager(true, false, false, *executionEnvironment);
    executionEnvironment->memoryManager.reset(memoryManager);

    getDrm(0)->outputFd = 7;

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});
    auto sysMemBefore = memoryManager->getUsedSystemMemorySize();

    auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);
    ASSERT_NE(ptr, nullptr);

    auto secondaryAlloc = multiGraphics.getGraphicsAllocation(1);
    ASSERT_NE(secondaryAlloc, nullptr);
    EXPECT_EQ(Sharing::nonSharedResource, secondaryAlloc->peekSharedHandle());
    EXPECT_GE(memoryManager->getUsedSystemMemorySize(), sysMemBefore + 2 * size);

    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        memoryManager->freeGraphicsMemory(multiGraphics.getGraphicsAllocation(i));
    }
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentWhenCreateMultiGraphicsAllocationFailsOnSecondaryDeviceThenExportedFdIsClosedOnce) {
    uint32_t rootDevicesNumber = 2u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        auto drm = createDrmForRootDevice(i, true);
        if (i == 1) {
            drm->fdToHandleRetVal = -1;
        }
    }

    memoryManager = new TestedDrmMemoryManager(true, false, false, *executionEnvironment);
    executionEnvironment->memoryManager.reset(memoryManager);

    auto drmMock0 = getDrm(0);
    drmMock0->outputFd = 7;

    size_t size = 4096u;
    AllocationProperties properties(0u, true, size, AllocationType::bufferHostMemory, false, {});
    properties.flags.forceSystemMemory = true;

    auto primaryAlloc = memoryManager->allocateGraphicsMemoryWithProperties(properties);
    ASSERT_NE(primaryAlloc, nullptr);
    ASSERT_NE(static_cast<DrmAllocation *>(primaryAlloc)->getMmapPtr(), nullptr);

    multiGraphics.addAllocation(primaryAlloc);

    AllocationProperties secondaryProps(1u, true, size, AllocationType::bufferHostMemory, false, {});
    secondaryProps.flags.forceSystemMemory = true;
    secondaryProps.flags.isUSMHostAllocation = true;
    secondaryProps.flags.allocateMemory = false;

    VariableBackup<uint32_t> closeCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeArgBackup(&SysCalls::closeFuncArgPassed, 0);

    auto result = memoryManager->createGraphicsAllocationFromExistingStorage(
        secondaryProps, reinterpret_cast<void *>(primaryAlloc->getUnderlyingBuffer()), multiGraphics);
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(7, SysCalls::closeFuncArgPassed);

    memoryManager->freeGraphicsMemory(primaryAlloc);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentWhenCreateMultiGraphicsAllocationFailsOnSecondaryDeviceThenInternalHandleCacheIsClearedAndFreshFdObtained) {
    uint32_t rootDevicesNumber = 2u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        auto drm = createDrmForRootDevice(i, true);
        if (i == 1) {
            drm->fdToHandleRetVal = -1;
        }
        rootDeviceIndices.pushUnique(i);
    }

    memoryManager = new TestedDrmMemoryManager(true, false, false, *executionEnvironment);
    executionEnvironment->memoryManager.reset(memoryManager);

    auto drmMock0 = getDrm(0);
    drmMock0->outputFd = 7;

    size_t size = 4096u;
    AllocationProperties properties(0u, true, size, AllocationType::bufferHostMemory, false, {});
    properties.flags.forceSystemMemory = true;

    auto primaryAlloc = memoryManager->allocateGraphicsMemoryWithProperties(properties);
    ASSERT_NE(primaryAlloc, nullptr);
    ASSERT_NE(static_cast<DrmAllocation *>(primaryAlloc)->getMmapPtr(), nullptr);

    multiGraphics.addAllocation(primaryAlloc);

    AllocationProperties secondaryProps(1u, true, size, AllocationType::bufferHostMemory, false, {});
    secondaryProps.flags.forceSystemMemory = true;
    secondaryProps.flags.isUSMHostAllocation = true;
    secondaryProps.flags.allocateMemory = false;

    auto result = memoryManager->createGraphicsAllocationFromExistingStorage(
        secondaryProps, reinterpret_cast<void *>(primaryAlloc->getUnderlyingBuffer()), multiGraphics);
    EXPECT_EQ(result, nullptr);

    drmMock0->outputFd = 42;

    uint64_t handleAfterFailure = 0;
    auto ret = primaryAlloc->peekInternalHandle(memoryManager, handleAfterFailure, nullptr);
    EXPECT_EQ(ret, 0);
    EXPECT_EQ(42u, handleAfterFailure);

    memoryManager->freeGraphicsMemory(primaryAlloc);
    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

TEST_F(DrmMemoryManagerLocalMemoryTest, givenMultiRootDeviceEnvironmentAndMemoryInfoWhenCreateMultiGraphicsAllocationAndObtainFdFromHandleFailsThenNullptrIsReturned) {
    uint32_t rootDevicesNumber = 3u;
    MultiGraphicsAllocation multiGraphics(rootDevicesNumber);
    RootDeviceIndicesContainer rootDeviceIndices;
    auto osInterface = executionEnvironment->rootDeviceEnvironments[0]->osInterface.release();

    executionEnvironment->prepareRootDeviceEnvironments(rootDevicesNumber);
    for (uint32_t i = 0; i < rootDevicesNumber; i++) {
        executionEnvironment->rootDeviceEnvironments[i]->setHwInfoAndInitHelpers(defaultHwInfo.get());
        createDrmForRootDevice(i, true);

        rootDeviceIndices.pushUnique(i);
    }

    memoryManager = new TestedDrmMemoryManager(true, false, false, *executionEnvironment);
    executionEnvironment->memoryManager.reset(memoryManager);

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, {});

    memoryManager->failOnObtainFdFromHandle = true;
    auto ptr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndices, properties, multiGraphics);
    EXPECT_EQ(ptr, nullptr);

    executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(osInterface);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, givenUncacheableFlagWhenCreatingAllocationFromMultipleSharedHandlesThenGmmUsageTypeIsUncached) {
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::buffer, false, device->getDeviceBitfield());
    properties.flags.uncacheable = true;

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    auto gmmHelper = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getGmmHelper();
    auto &productHelper = executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
    auto expectedUsageType = CacheSettingsHelper::getGmmUsageType(AllocationType::buffer, true, productHelper, *gmmHelper->getHardwareInfo());

    for (uint32_t i = 0; i < handles.size(); i++) {
        auto gmm = graphicsAllocation->getGmm(i);
        ASSERT_NE(nullptr, gmm);
        EXPECT_EQ(expectedUsageType, gmm->getResourceUsageType());
        EXPECT_TRUE(CacheSettingsHelper::isUncachedType(gmm->getResourceUsageType()));
    }

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, givenMultipleSharedHandlesWhenCreatingAllocationThenPatIndexIsQueriedWithCpuCacheableGmm) {
    debugManager.flags.EnableLocalMemory.set(1);
    mock->ioctlExpected.primeFdToHandle = 4;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 4;
    mock->vmBindPatIndexProgrammingSupported = true;
    auto mockClientContext = static_cast<MockGmmClientContextBase *>(mock->getRootDeviceEnvironment().getGmmClientContext());

    std::vector<NEO::osHandle> handles{6, 7};
    auto freeAllocation = [this](GraphicsAllocation *allocation) { memoryManager->freeGraphicsMemory(allocation); };

    for (const bool uncacheable : {false, true}) {
        mockClientContext->getPatIndexQueryCalled = 0u;
        AllocationProperties properties(rootDeviceIndex, true, 128 * MemoryConstants::kiloByte, AllocationType::buffer, false, device->getDeviceBitfield());
        properties.flags.uncacheable = uncacheable;

        std::unique_ptr<GraphicsAllocation, decltype(freeAllocation)> graphicsAllocation(memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr), freeAllocation);
        ASSERT_NE(nullptr, graphicsAllocation);
        auto drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation.get());

        EXPECT_EQ(2u, mockClientContext->getPatIndexQueryCalled);
        EXPECT_EQ(drmAllocation->getGmm(1)->gmmResourceInfo.get(), mockClientContext->passedResourceInfoForGetPatIndexQuery);
        EXPECT_TRUE(mockClientContext->passedCpuCacheableSettingForGetPatIndexQuery);
        for (auto bo : drmAllocation->getBOs()) {
            EXPECT_NE(CommonConstants::unsupportedPatIndex, bo->peekPatIndex());
        }
    }
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, givenLocalMemoryWhenImportingMultipleSharedHandlesThenGmmIsDescribedAsSystemMemory) {
    debugManager.flags.EnableLocalMemory.set(1);
    executionEnvironment->rootDeviceEnvironments[rootDeviceIndex]->getMutableHardwareInfo()->featureTable.flags.ftrLocalMemory = true;
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    AllocationProperties properties(rootDeviceIndex, true, 128 * MemoryConstants::kiloByte, AllocationType::buffer, false, device->getDeviceBitfield());

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    for (auto handleId = 0u; handleId < handles.size(); handleId++) {
        auto gmmResourceDesc = &graphicsAllocation->getGmm(handleId)->resourceCreateDesc;
        EXPECT_TRUE(gmmResourceDesc->flags.nonLocalOnly);
    }

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, givenReusedBoWhenImportingMultipleSharedHandlesThenReusedBoKeepsItsPatIndex) {
    debugManager.flags.EnableLocalMemory.set(1);
    mock->ioctlExpected.primeFdToHandle = 3;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;
    mock->vmBindPatIndexProgrammingSupported = true;
    mock->outputHandle = 100u;
    mock->incrementOutputHandleAfterCall = true;
    constexpr uint64_t reusedBoPatIndex = 0x7fu;

    auto freeAllocation = [this](GraphicsAllocation *allocation) { memoryManager->freeGraphicsMemory(allocation); };
    AllocationProperties properties(rootDeviceIndex, true, 128 * MemoryConstants::kiloByte, AllocationType::buffer, false, device->getDeviceBitfield());
    std::vector<NEO::osHandle> firstHandles{6};
    std::unique_ptr<GraphicsAllocation, decltype(freeAllocation)> firstAllocation(memoryManager->createGraphicsAllocationFromMultipleSharedHandles(firstHandles, properties, false, false, true, nullptr), freeAllocation);
    ASSERT_NE(nullptr, firstAllocation);
    auto reusedBo = static_cast<DrmAllocation *>(firstAllocation.get())->getBO();
    reusedBo->setPatIndex(reusedBoPatIndex);

    mock->outputHandle = 100u;
    std::vector<NEO::osHandle> secondHandles{6, 7};
    std::unique_ptr<GraphicsAllocation, decltype(freeAllocation)> secondAllocation(memoryManager->createGraphicsAllocationFromMultipleSharedHandles(secondHandles, properties, false, false, true, nullptr), freeAllocation);
    ASSERT_NE(nullptr, secondAllocation);
    auto &secondBos = static_cast<DrmAllocation *>(secondAllocation.get())->getBOs();

    EXPECT_EQ(reusedBo, secondBos[0]);
    EXPECT_EQ(reusedBoPatIndex, reusedBo->peekPatIndex());
    EXPECT_NE(reusedBoPatIndex, secondBos[1]->peekPatIndex());
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenSettingNumHandlesThenTheyAreRetrievedCorrectly) {
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    uint32_t numHandlesExpected = 8;
    graphicsAllocation->setNumHandles(numHandlesExpected);
    EXPECT_EQ(graphicsAllocation->getNumHandles(), numHandlesExpected);

    graphicsAllocation->setNumHandles(static_cast<uint32_t>(handles.size()));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenCreatingAllocationFromMultipleSharedHandlesWithSharingResourcesThenDifferentAllocationsAreReturned) {
    mock->ioctlExpected.primeFdToHandle = 4;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    memoryManager->failOnfindAndReferenceSharedBufferObject = false;

    auto graphicsAllocationFromReferencedHandle = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocationFromReferencedHandle);

    auto graphicsAllocationFromReferencedHandle2 = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocationFromReferencedHandle2);

    DrmAllocation *drmAllocationFromReferencedHandle = static_cast<DrmAllocation *>(graphicsAllocationFromReferencedHandle);
    auto boFromReferencedHandle = drmAllocationFromReferencedHandle->getBO();
    EXPECT_EQ(boFromReferencedHandle->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, boFromReferencedHandle->peekAddress());

    DrmAllocation *drmAllocationFromReferencedHandle2 = static_cast<DrmAllocation *>(graphicsAllocationFromReferencedHandle2);
    auto boFromReferencedHandle2 = drmAllocationFromReferencedHandle2->getBO();
    EXPECT_EQ(boFromReferencedHandle2->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, boFromReferencedHandle2->peekAddress());

    EXPECT_EQ(boFromReferencedHandle->peekAddress(), boFromReferencedHandle2->peekAddress());

    memoryManager->freeGraphicsMemory(graphicsAllocationFromReferencedHandle2);
    memoryManager->freeGraphicsMemory(graphicsAllocationFromReferencedHandle);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenCreatingAllocationFromMultipleSharedHandlesWithSharingResourcesWithBasePointerThenUnderlyingPointerIsTheSame) {
    mock->ioctlExpected.primeFdToHandle = 4;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    memoryManager->failOnfindAndReferenceSharedBufferObject = false;

    auto graphicsAllocationFromReferencedHandle = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocationFromReferencedHandle);

    auto graphicsAllocationFromReferencedHandle2 = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, reinterpret_cast<void *>(graphicsAllocationFromReferencedHandle->getGpuAddress()));
    ASSERT_NE(nullptr, graphicsAllocationFromReferencedHandle2);

    DrmAllocation *drmAllocationFromReferencedHandle = static_cast<DrmAllocation *>(graphicsAllocationFromReferencedHandle);
    auto boFromReferencedHandle = drmAllocationFromReferencedHandle->getBO();
    EXPECT_EQ(boFromReferencedHandle->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, boFromReferencedHandle->peekAddress());

    DrmAllocation *drmAllocationFromReferencedHandle2 = static_cast<DrmAllocation *>(graphicsAllocationFromReferencedHandle2);
    auto boFromReferencedHandle2 = drmAllocationFromReferencedHandle2->getBO();
    EXPECT_EQ(boFromReferencedHandle2->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, boFromReferencedHandle2->peekAddress());

    EXPECT_EQ(boFromReferencedHandle->peekAddress(), boFromReferencedHandle2->peekAddress());

    EXPECT_EQ(graphicsAllocationFromReferencedHandle->getGpuAddress(), graphicsAllocationFromReferencedHandle2->getGpuAddress());
    memoryManager->freeGraphicsMemory(graphicsAllocationFromReferencedHandle2);
    memoryManager->freeGraphicsMemory(graphicsAllocationFromReferencedHandle);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenCreatingAllocationFromMultipleSharedHandlesWithNoSharingResourcesThenDifferentAllocationsAreReturned) {
    mock->ioctlExpected.primeFdToHandle = 4;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    memoryManager->failOnfindAndReferenceSharedBufferObject = false;

    auto graphicsAllocationFromReferencedHandle = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, graphicsAllocationFromReferencedHandle);

    auto graphicsAllocationFromReferencedHandle2 = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, false, nullptr);
    ASSERT_NE(nullptr, graphicsAllocationFromReferencedHandle2);

    DrmAllocation *drmAllocationFromReferencedHandle = static_cast<DrmAllocation *>(graphicsAllocationFromReferencedHandle);
    auto boFromReferencedHandle = drmAllocationFromReferencedHandle->getBO();
    EXPECT_EQ(boFromReferencedHandle->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, boFromReferencedHandle->peekAddress());

    DrmAllocation *drmAllocationFromReferencedHandle2 = static_cast<DrmAllocation *>(graphicsAllocationFromReferencedHandle2);
    auto boFromReferencedHandle2 = drmAllocationFromReferencedHandle2->getBO();
    EXPECT_EQ(boFromReferencedHandle2->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, boFromReferencedHandle2->peekAddress());

    EXPECT_NE(boFromReferencedHandle->peekAddress(), boFromReferencedHandle2->peekAddress());

    memoryManager->freeGraphicsMemory(graphicsAllocationFromReferencedHandle2);
    memoryManager->freeGraphicsMemory(graphicsAllocationFromReferencedHandle);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenCreatingAllocationFromMultipleSharedHandlesAndFindAndReferenceSharedBufferObjectReturnsNonNullThenAllocationSucceeds) {
    mock->ioctlExpected.primeFdToHandle = 4;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    memoryManager->failOnfindAndReferenceSharedBufferObject = false;
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    auto bo = drmAllocation->getBO();
    EXPECT_EQ(bo->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, bo->peekAddress());

    auto graphicsAllocationFromReferencedHandle = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocationFromReferencedHandle);

    DrmAllocation *drmAllocationFromReferencedHandle = static_cast<DrmAllocation *>(graphicsAllocationFromReferencedHandle);
    auto boFromReferencedHandle = drmAllocationFromReferencedHandle->getBO();
    EXPECT_EQ(boFromReferencedHandle->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, boFromReferencedHandle->peekAddress());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
    memoryManager->freeGraphicsMemory(graphicsAllocationFromReferencedHandle);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenCreatingAllocationFromMultipleSharedHandlesWithOneHandleThenAllocationSucceedsAndGpuAddressIsFromTheExpectedHeap) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    std::vector<NEO::osHandle> handles{6};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    memoryManager->failOnfindAndReferenceSharedBufferObject = false;
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    const bool prefer57bitAddressing = memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(HeapIndex::heapExtended) > 0;
    const auto expectedHeap = prefer57bitAddressing ? HeapIndex::heapExtended : HeapIndex::heapStandard2MB;

    auto gpuAddress = graphicsAllocation->getGpuAddress();
    auto gmmHelper = device->getGmmHelper();

    EXPECT_LT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapBase(expectedHeap)), gpuAddress);
    EXPECT_GT(gmmHelper->canonize(memoryManager->getGfxPartition(rootDeviceIndex)->getHeapLimit(expectedHeap)), gpuAddress);

    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    auto bo = drmAllocation->getBO();
    EXPECT_EQ(bo->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, bo->peekAddress());
    EXPECT_EQ(1u, bo->getRefCount());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenCreatingAllocationFromMultipleSharedHandlesAndIoctlFailsThenNullIsReturned) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 0;
    mock->ioctlExpected.gemClose = 0;
    mock->failOnPrimeFdToHandle = true;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    memoryManager->failOnfindAndReferenceSharedBufferObject = false;
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    EXPECT_EQ(nullptr, graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, whenCreatingAllocationFromMultipleSharedHandlesThenAllocationSucceeds) {
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 2;

    std::vector<NEO::osHandle> handles{6, 7};
    size_t size = 128 * MemoryConstants::kiloByte;
    AllocationProperties properties(rootDeviceIndex, true, size, AllocationType::bufferHostMemory, false, device->getDeviceBitfield());

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromMultipleSharedHandles(handles, properties, false, false, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation);

    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
    auto bo = drmAllocation->getBO();
    EXPECT_EQ(bo->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, bo->peekAddress());
    EXPECT_EQ(1u, bo->getRefCount());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, givenDrmMemoryManagerWithoutMemoryInfoThenDrmAllocationWithoutMappingIsReturned) {
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    mock->memoryInfo.reset();

    TestedDrmMemoryManager::OsHandleData osHandleData{99u};
    this->mock->outputHandle = osHandleData.handle;

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
    EXPECT_EQ(static_cast<int>(osHandleData.handle), static_cast<DrmAllocation *>(graphicsAllocation)->getBO()->peekHandle());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTestImpl, givenOsHandleWhenCreatingAllocationFromSharedHandleThenPrimeGemWaitGemCloseAndMmapOffsetIoctlsAreUsed, IsAtMostXeCore) {
    mock->memoryInfo.reset(new MockMemoryInfo(*mock));
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemMmapOffset = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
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
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTestImpl, whenPrintBOCreateDestroyResultFlagIsSetAndCallToCreateSharedAllocationForHostAllocationThenExpectedMessageIsPrinted, IsAtMostXeCore) {
    mock->memoryInfo.reset(new MockMemoryInfo(*mock));
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemMmapOffset = 1;

    DebugManagerStateRestore stateRestore;
    debugManager.flags.PrintBOCreateDestroyResult.set(true);

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});

    StreamCapture capture;
    capture.captureStdout();
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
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

    std::stringstream expectedOutput;
    expectedOutput << "Created BO-0 range: ";
    expectedOutput << std::hex << graphicsAllocation->getGpuAddress();
    expectedOutput << " - ";
    expectedOutput << std::hex << ptrOffset(graphicsAllocation->getGpuAddress(), MemoryConstants::pageSize);
    expectedOutput << ", size: 4096 from PRIME_FD_TO_HANDLE\nCalling gem close on handle: BO-0\n";

    memoryManager->freeGraphicsMemory(graphicsAllocation);

    std::string output = capture.getCapturedStdout();

    EXPECT_EQ(expectedOutput.str(), output);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTestImpl, givenDrmMemoryManagerAndOsHandleWhenCreateIsCalledForAnExistingAllocationGraphicsAllocationIsReturned, IsAtMostXeCore) {
    mock->memoryInfo.reset(new MockMemoryInfo(*mock));
    mock->ioctlExpected.primeFdToHandle = 2;
    mock->ioctlExpected.gemWait = 2;
    mock->ioctlExpected.gemClose = 1;
    mock->ioctlExpected.gemMmapOffset = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    this->mock->outputHandle = 2u;
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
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

    auto graphicsAllocation2 = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
    ASSERT_NE(nullptr, graphicsAllocation2);

    EXPECT_NE(nullptr, graphicsAllocation2->getUnderlyingBuffer());
    EXPECT_EQ(size, graphicsAllocation2->getUnderlyingBufferSize());

    DrmAllocation *drmAllocation2 = static_cast<DrmAllocation *>(graphicsAllocation2);
    auto bo2 = drmAllocation2->getBO();
    EXPECT_EQ(bo2->peekHandle(), (int)this->mock->outputHandle);
    EXPECT_NE(0llu, bo2->peekAddress());
    EXPECT_EQ(2u, bo2->getRefCount());
    EXPECT_EQ(size, bo2->peekSize());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
    memoryManager->freeGraphicsMemory(graphicsAllocation2);
}

HWTEST2_TEMPLATED_F(DrmMemoryManagerTestImpl, givenDrmMemoryManagerAndOsHandleWhenCreateIsCalledAndMmapOffsetIoctlFailsThenNullAllocationIsReturned, IsAtMostXeCore) {
    mock->memoryInfo.reset(new MockMemoryInfo(*mock));
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemMmapOffset = 2;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});

    mock->returnIoctlExtraErrorValue = true;
    mock->failOnMmapOffset = true;
    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
    EXPECT_EQ(nullptr, graphicsAllocation);

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, givenDrmMemoryManagerAndUseMmapObjectSetToFalseThenDrmAllocationWithoutMappingIsReturned) {
    mock->memoryInfo.reset(new MockMemoryInfo(*mock));
    mock->ioctlExpected.primeFdToHandle = 1;
    mock->ioctlExpected.gemWait = 1;
    mock->ioctlExpected.gemClose = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{99u};
    this->mock->outputHandle = osHandleData.handle;

    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});
    properties.useMmapObject = false;

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);
    EXPECT_EQ(static_cast<int>(osHandleData.handle), static_cast<DrmAllocation *>(graphicsAllocation)->getBO()->peekHandle());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_TEMPLATED_F(DrmMemoryManagerTestImpl, MmapFailWhenUSMHostAllocationFromSharedHandleThenNullPtrReturned) {
    mock->memoryInfo.reset(new MockMemoryInfo(*mock));
    mock->ioctlExpected.primeFdToHandle = 1;

    TestedDrmMemoryManager::OsHandleData osHandleData{1u};
    size_t size = 4096u;
    AllocationProperties properties(rootDeviceIndex, false, size, AllocationType::bufferHostMemory, false, {});

    memoryManager->mmapFunction = [](void *addr, size_t len, int prot,
                                     int flags, int fd, off_t offset) throw() {
        return MAP_FAILED;
    };

    auto graphicsAllocation = memoryManager->createGraphicsAllocationFromSharedHandle(osHandleData, properties, false, true, true, nullptr);

    ASSERT_EQ(nullptr, graphicsAllocation);
}

} // namespace NEO
