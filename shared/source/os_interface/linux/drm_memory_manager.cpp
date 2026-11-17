/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/drm_memory_manager.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/device/device.h"
#include "shared/source/device/sub_device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/heap_assigner.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/helpers/string.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/memory_manager/host_ptr_manager.h"
#include "shared/source/memory_manager/local_memory_usage.h"
#include "shared/source/memory_manager/memory_pool.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"
#include "shared/source/os_interface/linux/allocator_helper.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_gem_close_worker.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler_bind.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/drm_wrappers.h"
#include "shared/source/os_interface/linux/i915_prelim.h"
#include "shared/source/os_interface/linux/memory_info.h"
#include "shared/source/os_interface/linux/numa_library.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/os_interface/linux/sys_calls.h"
#include "shared/source/os_interface/linux/xe/ioctl_helper_xe.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/utilities/logger.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <ranges>
#include <sstream>
#include <string>
#include <sys/ioctl.h>
namespace NEO {

using AllocationStatus = MemoryManager::AllocationStatus;

int debugMunmap(void *ptr, size_t size) noexcept {
    errno = 0;

    int returnVal = munmap(ptr, size);

    PRINT_STRING(true, stdout, "\nmunmap(%p, %zu) = %d, errno: %d \n", ptr, size, returnVal, errno);

    return returnVal;
}

void *debugMmap(void *ptr, size_t size, int prot, int flags, int fd, off_t offset) noexcept {
    errno = 0;

    void *returnVal = mmap(ptr, size, prot, flags, fd, offset);

    PRINT_STRING(true, stdout, "\nmmap(%p, %zu, %d, %d, %d, %ld) = %p, errno: %d \n", ptr, size, prot, flags, fd, offset, returnVal, errno);
    return returnVal;
}

DrmMemoryManager::DrmMemoryManager(GemCloseWorkerMode mode,
                                   bool forcePinAllowed,
                                   bool validateHostPtrMemory,
                                   ExecutionEnvironment &executionEnvironment) : MemoryManager(executionEnvironment),
                                                                                 forcePinEnabled(forcePinAllowed),
                                                                                 validateHostPtrMemory(validateHostPtrMemory) {

    if (debugManager.flags.PrintMmapAndMunMapCalls.get() == 1) {
        this->munmapFunction = debugMunmap;
        this->mmapFunction = debugMmap;
    }

    alignmentSelector.addCandidateAlignment(MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage, HeapIndex::heapStandard64KB);
    if (debugManager.flags.AlignLocalMemoryVaTo2MB.get() != 0) {
        alignmentSelector.addCandidateAlignment(MemoryConstants::pageSize2M, false, AlignmentSelector::anyWastage, HeapIndex::heapStandard2MB);
    }
    const size_t customAlignment = static_cast<size_t>(debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.get());
    if (customAlignment > 0) {
        const auto heapIndex = customAlignment >= MemoryConstants::pageSize2M ? HeapIndex::heapStandard2MB : HeapIndex::heapStandard64KB;
        alignmentSelector.addCandidateAlignment(customAlignment, true, AlignmentSelector::anyWastage, heapIndex);
    }
    osMemory = OSMemory::create();

    const auto rootDeviceCount = executionEnvironment.rootDeviceEnvironments.size();
    cachedMaxLocalMemory = std::make_unique<uint64_t[]>(rootDeviceCount);

    initialize(mode);
}

void DrmMemoryManager::initialize(GemCloseWorkerMode mode) {
    bool disableGemCloseWorker = true;

    localMemBanksCount.resize(localMemorySupported.size());
    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < gfxPartitions.size(); ++rootDeviceIndex) {
        this->getDrm(rootDeviceIndex).initVirtualMemory();
        auto &productHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
        auto gpuAddressSpace = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo()->capabilityTable.gpuAddressSpace;
        uint64_t gfxTop{};
        getDrm(rootDeviceIndex).queryGttSize(gfxTop, false);
        if (!getGfxPartition(rootDeviceIndex)->init(gpuAddressSpace, getSizeToReserve(), rootDeviceIndex, gfxPartitions.size(), heapAssigners[rootDeviceIndex]->apiAllowExternalHeapForSshAndDsh, DrmMemoryManager::getSystemSharedMemory(rootDeviceIndex), gfxTop, &productHelper)) {
            initialized = false;
            return;
        }
        localMemAllocs.emplace_back();
        setLocalMemBanksCount(rootDeviceIndex);
        DrmMemoryManager::cacheMaxLocalMemorySize(rootDeviceIndex);
        disableGemCloseWorker &= getDrm(rootDeviceIndex).isVmBindAvailable();
        isLocalMemoryUsedForIsa(rootDeviceIndex);
    }

    if (disableGemCloseWorker) {
        mode = GemCloseWorkerMode::gemCloseWorkerInactive;
    }

    if (debugManager.flags.EnableGemCloseWorker.get() != -1) {
        mode = debugManager.flags.EnableGemCloseWorker.get() ? GemCloseWorkerMode::gemCloseWorkerActive : GemCloseWorkerMode::gemCloseWorkerInactive;
    }

    if (mode != GemCloseWorkerMode::gemCloseWorkerInactive && DrmMemoryManager::isGemCloseWorkerSupported()) {
        gemCloseWorker.reset(new DrmGemCloseWorker(*this));
    }

    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < gfxPartitions.size(); ++rootDeviceIndex) {
        if (forcePinEnabled || validateHostPtrMemory) {
            auto cpuAddrBo = alignedMallocWrapper(MemoryConstants::pageSize, MemoryConstants::pageSize);
            UNRECOVERABLE_IF(cpuAddrBo == nullptr);
            // Preprogram the Bo with MI_BATCH_BUFFER_END and MI_NOOP. This BO will be used as the last BB in a series to indicate the end of submission.
            reinterpret_cast<uint32_t *>(cpuAddrBo)[0] = 0x05000000; // MI_BATCH_BUFFER_END
            reinterpret_cast<uint32_t *>(cpuAddrBo)[1] = 0;          // MI_NOOP
            memoryForPinBBs.push_back(cpuAddrBo);
            DEBUG_BREAK_IF(memoryForPinBBs[rootDeviceIndex] == nullptr);
        }
        pinBBs.push_back(createRootDeviceBufferObject(rootDeviceIndex));
    }

    initialized = true;
}

void DrmMemoryManager::setLocalMemBanksCount(uint32_t rootDeviceIndex) {
    const auto *memoryInfo = getDrm(rootDeviceIndex).getMemoryInfo();
    if (localMemorySupported[rootDeviceIndex]) {
        localMemBanksCount[rootDeviceIndex] = (memoryInfo ? memoryInfo->getLocalMemoryRegions().size() : 1u);
    }
};

void DrmMemoryManager::cacheMaxLocalMemorySize(uint32_t rootDeviceIndex) {
    if (!isLocalMemorySupported(rootDeviceIndex)) {
        return;
    }
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    const uint32_t subDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);
    const uint32_t deviceBitfield = (subDevicesCount >= 32u) ? std::numeric_limits<uint32_t>::max()
                                                             : ((1u << subDevicesCount) - 1u);
    cachedMaxLocalMemory[rootDeviceIndex] = DrmMemoryManager::getLocalMemorySize(rootDeviceIndex, deviceBitfield);
}

BufferObject *DrmMemoryManager::createRootDeviceBufferObject(uint32_t rootDeviceIndex) {
    BufferObject *bo = nullptr;
    if (forcePinEnabled || validateHostPtrMemory) {
        const auto patIndex = this->queryTemporaryUserptrPatIndex(AllocationType::externalHostPtr, MemoryConstants::pageSize, rootDeviceIndex);
        bo = this->allocUserptr(reinterpret_cast<uintptr_t>(memoryForPinBBs[rootDeviceIndex]), MemoryConstants::pageSize, patIndex, rootDeviceIndex);
        if (!bo) {
            alignedFreeWrapper(memoryForPinBBs[rootDeviceIndex]);
            memoryForPinBBs[rootDeviceIndex] = nullptr;
            DEBUG_BREAK_IF(true);
            UNRECOVERABLE_IF(validateHostPtrMemory);
        }
    }
    return bo;
}

void DrmMemoryManager::createDeviceSpecificMemResources(uint32_t rootDeviceIndex) {
    this->getDrm(rootDeviceIndex).initVirtualMemory();
    pinBBs[rootDeviceIndex] = createRootDeviceBufferObject(rootDeviceIndex);
}

DrmMemoryManager::~DrmMemoryManager() {
    for (auto &memoryForPinBB : memoryForPinBBs) {
        if (memoryForPinBB) {
            MemoryManager::alignedFreeWrapper(memoryForPinBB);
        }
    }
}

void DrmMemoryManager::releaseDeviceSpecificMemResources(uint32_t rootDeviceIndex) {
    return releaseBufferObject(rootDeviceIndex);
}

void DrmMemoryManager::releaseBufferObject(uint32_t rootDeviceIndex) {
    if (auto bo = pinBBs[rootDeviceIndex]) {
        DrmMemoryManager::unreference(bo, true);
        pinBBs[rootDeviceIndex] = nullptr;
    }
}

void DrmMemoryManager::commonCleanup() {
    if (gemCloseWorker) {
        gemCloseWorker->close(true);
    }

    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < pinBBs.size(); ++rootDeviceIndex) {
        releaseBufferObject(rootDeviceIndex);
    }
    pinBBs.clear();
}

void DrmMemoryManager::eraseSharedBufferObject(NEO::BufferObject *bo) {
    auto it = std::find(sharingBufferObjects.begin(), sharingBufferObjects.end(), bo);
    DEBUG_BREAK_IF(it == sharingBufferObjects.end());
    releaseGpuRange(reinterpret_cast<void *>((*it)->peekAddress()), (*it)->peekUnmapSize(), this->getRootDeviceIndex(bo->peekDrm()));
    sharingBufferObjects.erase(it);
}

void DrmMemoryManager::pushSharedBufferObject(NEO::BufferObject *bo) {
    bo->markAsReusableAllocation();
    sharingBufferObjects.push_back(bo);
}

void DrmMemoryManager::unbindSharedBufferObject(NEO::BufferObject *bo) {
    for (auto &engine : getRegisteredEngines(bo->getRootDeviceIndex())) {
        auto deviceBitfield = engine.osContext->getDeviceBitfield();
        for (auto vmHandleId = 0u; vmHandleId < deviceBitfield.size(); vmHandleId++) {
            if (deviceBitfield.test(vmHandleId)) {
                bo->unbind(engine.osContext, vmHandleId);
            }
        }
    }
}

uint32_t DrmMemoryManager::unreference(NEO::BufferObject *bo, bool synchronousDestroy) {
    if (!bo) {
        return -1;
    }

    if (synchronousDestroy) {
        while (bo->getRefCount() > 1) {
            ;
        }
    }

    std::unique_lock<std::mutex> lock(mtx, std::defer_lock);
    if (bo->peekIsReusableAllocation() || bo->isBoHandleShared()) {
        lock.lock();
    }

    uint32_t r = bo->unreference();

    if (r == 1) {
        if (bo->peekIsReusableAllocation()) {
            unbindSharedBufferObject(bo);
            eraseSharedBufferObject(bo);
        }
        auto rootDeviceIndex = bo->getRootDeviceIndex();
        int boHandle = bo->getHandle();
        bo->close();

        if (bo->isBoHandleShared() && bo->getHandle() != boHandle) {
            // Shared BO was closed - handle was invalidated. Remove weak reference from container.
            eraseSharedBoHandleWrapper(boHandle, rootDeviceIndex);
        }

        // Deleting the BO drops its handle ownership, so it stays under the lock taken for the
        // close decision; otherwise two last owners could each see the other and skip the close.
        delete bo;
    }
    return r;
}

uint64_t DrmMemoryManager::acquireGpuRange(size_t &size, uint32_t rootDeviceIndex, HeapIndex heapIndex) {
    auto gfxPartition = getGfxPartition(rootDeviceIndex);
    auto gmmHelper = getGmmHelper(rootDeviceIndex);
    return gmmHelper->canonize(gfxPartition->heapAllocate(heapIndex, size));
}

uint64_t DrmMemoryManager::acquireGpuRangeWithStartAddressHint(const uint64_t requiredStartAddress, size_t &size, uint32_t rootDeviceIndex, HeapIndex heapIndex) {
    auto gfxPartition = getGfxPartition(rootDeviceIndex);
    auto gmmHelper = getGmmHelper(rootDeviceIndex);
    return gmmHelper->canonize(gfxPartition->heapAllocateWithStartAddressHint(gmmHelper->decanonize(requiredStartAddress), heapIndex, size));
}

uint64_t DrmMemoryManager::acquireGpuRangeWithCustomAlignment(size_t &size, uint32_t rootDeviceIndex, HeapIndex heapIndex, size_t alignment) {
    auto gfxPartition = getGfxPartition(rootDeviceIndex);
    auto gmmHelper = getGmmHelper(rootDeviceIndex);
    return gmmHelper->canonize(gfxPartition->heapAllocateWithCustomAlignment(heapIndex, size, alignment));
}

uint64_t DrmMemoryManager::acquireGpuRangeWithCustomAlignmentWithStartAddressHint(const uint64_t requiredStartAddress, size_t &size, uint32_t rootDeviceIndex, HeapIndex heapIndex, size_t alignment) {
    auto gfxPartition = getGfxPartition(rootDeviceIndex);
    auto gmmHelper = getGmmHelper(rootDeviceIndex);
    return gmmHelper->canonize(gfxPartition->heapAllocateWithCustomAlignmentWithStartAddressHint(gmmHelper->decanonize(requiredStartAddress), heapIndex, size, alignment));
}

void DrmMemoryManager::releaseGpuRange(void *address, size_t unmapSize, uint32_t rootDeviceIndex) {
    uint64_t graphicsAddress = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(address));
    auto gmmHelper = getGmmHelper(rootDeviceIndex);
    graphicsAddress = gmmHelper->decanonize(graphicsAddress);
    auto gfxPartition = getGfxPartition(rootDeviceIndex);
    gfxPartition->freeGpuAddressRange(graphicsAddress, unmapSize);
}

bool DrmMemoryManager::hasPageFaultsEnabled(const Device &neoDevice) {
    auto *drm = neoDevice.getRootDeviceEnvironment().osInterface->getDriverModel()->as<Drm>();
    return drm->hasPageFaultSupport();
}

bool DrmMemoryManager::isKmdMigrationAvailable(uint32_t rootDeviceIndex) {
    auto &drm = this->getDrm(rootDeviceIndex);
    return drm.hasKmdMigrationSupport();
}

static SubDeviceIdsVec getSubDeviceIdsFromBitfield(const DeviceBitfield &subDeviceBitfield) {
    SubDeviceIdsVec subDeviceIds;
    for (auto subDeviceId = 0u; subDeviceId < subDeviceBitfield.size(); subDeviceId++) {
        if (subDeviceBitfield.test(subDeviceId)) {
            subDeviceIds.push_back(subDeviceId);
        }
    }
    return subDeviceIds;
}

bool DrmMemoryManager::isSharedSystemAllocEnabledOnAllRootDevices() {
    for (auto rootDeviceIndex = 0u; rootDeviceIndex < executionEnvironment.rootDeviceEnvironments.size(); rootDeviceIndex++) {
        if (!this->getDrm(rootDeviceIndex).isSharedSystemAllocEnabled()) {
            return false;
        }
    }
    return true;
}

bool DrmMemoryManager::isSharedSystemBackedAllocation(const GraphicsAllocation &allocation) {
    const auto &drmAllocation = static_cast<const DrmAllocation &>(allocation);
    const auto &bos = drmAllocation.getBOs();
    return (drmAllocation.getBO() == nullptr) &&
           std::all_of(bos.begin(), bos.end(), [](const BufferObject *bo) { return bo == nullptr; }) &&
           this->getDrm(allocation.getRootDeviceIndex()).isSharedSystemAllocEnabled();
}

bool DrmMemoryManager::setMemAdvise(GraphicsAllocation *gfxAllocation, MemAdviseFlags flags, uint32_t rootDeviceIndex) {
    auto drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);

    return drmAllocation->setMemAdvise(&this->getDrm(rootDeviceIndex), flags);
}

bool DrmMemoryManager::setSharedSystemMemAdvise(const void *ptr, const size_t size, MemAdvise memAdviseOp, Device &callingDevice, Device &targetDevice) {

    bool result = false;
    auto &targetDeviceDrm = this->getDrm(targetDevice.getRootDeviceIndex());
    auto targetDeviceIoctlHelper = targetDeviceDrm.getIoctlHelper();
    auto targetDeviceFd = targetDeviceDrm.getFileDescriptor();

    uint32_t attribute = targetDeviceIoctlHelper->getPreferredLocationAdvise();
    uint64_t param = targetDeviceIoctlHelper->getPreferredLocationArgs(targetDeviceFd, memAdviseOp, targetDeviceDrm.getMemoryInfo()->getDrmRegionInfos());

    auto &callingDeviceDrm = this->getDrm(callingDevice.getRootDeviceIndex());
    auto callingDeviceIoctlHelper = callingDeviceDrm.getIoctlHelper();
    StackVec<uint32_t, 2> vmIds;
    if (targetDevice.getNumSubDevices() == 0) {
        vmIds.push_back(targetDeviceDrm.getVirtualMemoryAddressSpace(NEO::SubDevice::getSubDeviceId(targetDevice)));
        result = callingDeviceIoctlHelper->setVmSharedSystemMemAdvise(reinterpret_cast<uint64_t>(ptr), size, attribute, param, vmIds, 1u);
    } else if (targetDevice.getNumSubDevices() == 2) {
        for (auto &subDevice : targetDevice.getSubDevices()) {
            vmIds.push_back(targetDeviceDrm.getVirtualMemoryAddressSpace(NEO::SubDevice::getSubDeviceId(*subDevice)));
        }
        result = callingDeviceIoctlHelper->setVmSharedSystemMemAdvise(reinterpret_cast<uint64_t>(ptr), size, attribute, param, vmIds, 2u);
    }
    return result;
}

bool DrmMemoryManager::setSharedSystemAtomicAccess(const void *ptr, const size_t size, AtomicAccessMode mode, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) {
    auto &drm = this->getDrm(rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();
    bool result = false;
    uint32_t attribute = ioctlHelper->getAtomicAdvise(false);
    uint64_t param = static_cast<uint64_t>(ioctlHelper->getAtomicAccess(mode));
    StackVec<uint32_t, 2> vmIds;
    if (subDeviceIds.size() == 1) {
        vmIds.push_back(drm.getVirtualMemoryAddressSpace(subDeviceIds[0]));
        result = ioctlHelper->setVmSharedSystemMemAdvise(reinterpret_cast<uint64_t>(ptr), size, attribute, param, vmIds, 1u);
    } else if (subDeviceIds.size() == 2) {
        for (const auto subDeviceId : subDeviceIds) {
            vmIds.push_back(drm.getVirtualMemoryAddressSpace(subDeviceId));
        }
        result = ioctlHelper->setVmSharedSystemMemAdvise(reinterpret_cast<uint64_t>(ptr), size, attribute, param, vmIds, 2u);
    }
    return result;
}

AtomicAccessMode DrmMemoryManager::getSharedSystemAtomicAccess(const void *ptr, const size_t size, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) {

    auto &drm = this->getDrm(rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();

    // Only get the atomic attributes from a single VM since they are replicated in all.
    uint32_t vmId = drm.getVirtualMemoryAddressSpace(subDeviceIds[0]);
    auto result = ioctlHelper->getVmSharedSystemAtomicAttribute(reinterpret_cast<uint64_t>(ptr), size, vmId);

    return result;
}

bool DrmMemoryManager::setAtomicAccess(GraphicsAllocation *gfxAllocation, size_t size, AtomicAccessMode mode, uint32_t rootDeviceIndex) {
    auto drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);
    if (isSharedSystemBackedAllocation(*drmAllocation)) {
        auto subDeviceIds = getSubDeviceIdsFromBitfield(drmAllocation->storageInfo.subDeviceBitfield);
        // host atomics do not forbid device atomics, and the KMD CPU mode faults them, so use the global mode as the BO backed path does
        auto kmdMode = (mode == AtomicAccessMode::host) ? AtomicAccessMode::system : mode;
        return setSharedSystemAtomicAccess(drmAllocation->getUnderlyingBuffer(), drmAllocation->getUnderlyingBufferSize(), kmdMode, subDeviceIds, rootDeviceIndex);
    }
    auto &drm = this->getDrm(rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();

    if (gfxAllocation->getAllocationType() != AllocationType::unifiedSharedMemory || ioctlHelper->getVmAdviseAtomicAttribute().has_value()) {
        return drmAllocation->setAtomicAccess(&drm, size, mode);
    }

    // xe madvise applies to the VMAs in the range, so the BOs must be bound first
    auto osContext = getDefaultOsContext(rootDeviceIndex);
    auto handlerLock = static_cast<DrmMemoryOperationsHandler *>(drm.getRootDeviceEnvironment().memoryOperationsInterface.get())->lockHandlerIfUsed();
    StackVec<uint32_t, 2> vmIds;
    const auto &subDeviceBitfield = drmAllocation->storageInfo.subDeviceBitfield;
    for (auto subDeviceId = 0u; subDeviceId < subDeviceBitfield.size(); subDeviceId++) {
        if (subDeviceBitfield.test(subDeviceId)) {
            if (drmAllocation->bindBOs(osContext, subDeviceId, nullptr, true, false) != 0) {
                return false;
            }
            vmIds.push_back(drm.getVmIdForContext(*osContext, subDeviceId));
        }
    }
    // the KMD keeps the mode on the BO, and a VMA bound later starts as UNDEFINED, whose PTE setup matches
    // GLOBAL; other modes would not survive a rebind, so the modes with host atomics use GLOBAL and the rest the default
    auto kmdMode = (mode == AtomicAccessMode::system || mode == AtomicAccessMode::host) ? AtomicAccessMode::system : AtomicAccessMode::none;
    return ioctlHelper->setVmSharedSystemMemAdvise(castToUint64(drmAllocation->getUnderlyingBuffer()), drmAllocation->getUnderlyingBufferSize(), ioctlHelper->getAtomicAdvise(false), ioctlHelper->getAtomicAccess(kmdMode), vmIds, static_cast<uint32_t>(vmIds.size()));
}

bool DrmMemoryManager::prefetchSharedSystemAlloc(const void *ptr, const size_t size, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) {

    auto &drm = this->getDrm(rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();
    auto memoryClassDevice = ioctlHelper->getDrmParamValue(DrmParam::memoryClassDevice);
    auto region = static_cast<uint32_t>((memoryClassDevice << 16u) | subDeviceIds[0]);
    auto vmId = drm.getVirtualMemoryAddressSpace(subDeviceIds[0]);
    return ioctlHelper->setVmSharedSystemMemPrefetch(reinterpret_cast<uint64_t>(ptr), size, region, vmId);
}

bool DrmMemoryManager::setMemPrefetch(GraphicsAllocation *gfxAllocation, SubDeviceIdsVec &subDeviceIds, uint32_t rootDeviceIndex) {
    auto drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);
    if (isSharedSystemBackedAllocation(*drmAllocation)) {
        return prefetchSharedSystemAlloc(gfxAllocation->getUnderlyingBuffer(), gfxAllocation->getUnderlyingBufferSize(), subDeviceIds, rootDeviceIndex);
    }

    auto osContextLinux = getDefaultOsContext(rootDeviceIndex);

    for (auto subDeviceId : subDeviceIds) {
        auto vmHandleId = subDeviceId;
        auto retVal = drmAllocation->bindBOs(osContextLinux, vmHandleId, nullptr, true, false);
        if (retVal != 0) {
            DEBUG_BREAK_IF(true);
            return false;
        }
    }

    return drmAllocation->setMemPrefetch(&this->getDrm(rootDeviceIndex), subDeviceIds);
}

std::unique_ptr<Gmm> DrmMemoryManager::createUserptrGmm(AllocationType allocationType, size_t size, uint32_t rootDeviceIndex) {
    auto &drm = this->getDrm(rootDeviceIndex);
    const bool forceCoherent = drm.getIoctlHelper()->isUserptrCoherencyRequired();
    const auto usageType = CacheSettingsHelper::getGmmUsageType(allocationType, false, drm.getRootDeviceEnvironment().getProductHelper(), *drm.getHardwareInfo());
    const bool cpuCacheable = forceCoherent || !CacheSettingsHelper::isUncachedType(usageType);
    constexpr bool isSystemMemory = true;
    return drm.createBufferGmm(usageType, cpuCacheable, isSystemMemory, size);
}

uint64_t DrmMemoryManager::queryTemporaryUserptrPatIndex(AllocationType allocationType, size_t size, uint32_t rootDeviceIndex) {
    const auto &drm = this->getDrm(rootDeviceIndex);
    if (!drm.isVmBindPatIndexProgrammingSupported()) {
        return CommonConstants::unsupportedPatIndex;
    }
    return drm.getUserptrPatIndex(*this->createUserptrGmm(allocationType, size, rootDeviceIndex), allocationType);
}

NEO::BufferObject *DrmMemoryManager::allocUserptr(uintptr_t address, size_t size, Gmm &gmm, const AllocationType allocationType, uint32_t rootDeviceIndex) {
    const auto patIndex = this->getDrm(rootDeviceIndex).getUserptrPatIndex(gmm, allocationType);
    return this->allocUserptr(address, size, patIndex, rootDeviceIndex);
}

NEO::BufferObject *DrmMemoryManager::allocUserptr(uintptr_t address, size_t size, uint64_t patIndex, uint32_t rootDeviceIndex) {
    GemUserPtr userptr = {};
    userptr.userPtr = address;
    userptr.userSize = size;

    auto &drm = this->getDrm(rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();

    if (ioctlHelper->ioctl(DrmIoctl::gemUserptr, &userptr) != 0) {
        return nullptr;
    }

    PRINT_STRING(debugManager.flags.PrintBOCreateDestroyResult.get(), stdout, "Created new BO with GEM_USERPTR, handle: BO-%d\n", userptr.handle);

    auto res = new (std::nothrow) BufferObject(rootDeviceIndex, &drm, patIndex, userptr.handle, size, maxOsContextCount);
    if (!res) {
        DEBUG_BREAK_IF(true);
        return nullptr;
    }

    res->setAddress(address);
    res->setUserptr(address);
    return res;
}

void DrmMemoryManager::emitPinningRequest(BufferObject *bo, const AllocationData &allocationData) const {
    auto rootDeviceIndex = allocationData.rootDeviceIndex;
    if (forcePinEnabled && pinBBs.at(rootDeviceIndex) != nullptr && allocationData.flags.forcePin && allocationData.size >= this->pinThreshold) {
        emitPinningRequestForBoContainer(&bo, 1, rootDeviceIndex);
    }
}
SubmissionStatus DrmMemoryManager::emitPinningRequestForBoContainer(BufferObject **bo, uint32_t boCount, uint32_t rootDeviceIndex) const {
    auto ret = pinBBs.at(rootDeviceIndex)->pin(bo, boCount, getDefaultOsContext(rootDeviceIndex), 0, getDefaultDrmContextId(rootDeviceIndex));
    return ret == 0 ? SubmissionStatus::success : SubmissionStatus::outOfMemory;
}

bool DrmMemoryManager::unbindBufferObjectFromDefaultOsContext(BufferObject *bo, uint32_t rootDeviceIndex) {
    auto osContext = getDefaultOsContext(rootDeviceIndex);
    const auto &deviceBitfield = osContext->getDeviceBitfield();
    bool unbound = true;
    for (auto vmHandleId = 0u; vmHandleId < deviceBitfield.size(); vmHandleId++) {
        if (deviceBitfield.test(vmHandleId) && bo->unbind(osContext, vmHandleId) != 0) {
            unbound = false;
        }
    }
    return unbound;
}

StorageInfo DrmMemoryManager::createStorageInfoFromProperties(const AllocationProperties &properties) {

    auto storageInfo{MemoryManager::createStorageInfoFromProperties(properties)};
    auto *memoryInfo = getDrm(properties.rootDeviceIndex).getMemoryInfo();

    if (memoryInfo == nullptr || localMemorySupported[properties.rootDeviceIndex] == false) {
        return storageInfo;
    }

    const auto &localMemoryRegions{memoryInfo->getLocalMemoryRegions()};
    DEBUG_BREAK_IF(localMemoryRegions.empty());

    DeviceBitfield allMemoryBanks{0b0};
    if (storageInfo.tileInstanced) {
        const auto deviceCount = GfxCoreHelper::getSubDevicesCount(executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex]->getHardwareInfo());
        const auto subDevicesMask = executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex]->deviceAffinityMask.to_ulong();
        const DeviceBitfield allTilesValue(properties.subDevicesBitfield.count() == 1 ? maxNBitValue(deviceCount) & subDevicesMask : properties.subDevicesBitfield);

        allMemoryBanks = allTilesValue;
    } else {
        for (auto i = 0u; i < localMemoryRegions.size(); ++i) {
            if ((properties.subDevicesBitfield & localMemoryRegions[i].tilesMask).any()) {
                allMemoryBanks.set(i);
            }
        }
    }
    if (allMemoryBanks.none()) {
        return storageInfo;
    }

    DeviceBitfield preferredMemoryBanks{storageInfo.memoryBanks};
    if (localMemoryRegions.size() == 1u) {
        preferredMemoryBanks = allMemoryBanks;
    }
    storageInfo.memoryBanks = computeStorageInfoMemoryBanks(properties, preferredMemoryBanks, allMemoryBanks);

    return storageInfo;
}

GraphicsAllocation *DrmMemoryManager::createGraphicsAllocation(OsHandleStorage &handleStorage, const AllocationData &allocationData) {
    auto hostPtr = const_cast<void *>(allocationData.hostPtr);
    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedGpuAddress = gmmHelper->canonize(castToUint64(hostPtr));
    auto allocation = std::make_unique<DrmAllocation>(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, nullptr, hostPtr, canonizedGpuAddress, allocationData.size, MemoryPool::system4KBPages);
    allocation->setDefaultGmm(createUserptrGmm(allocationData.type, allocationData.size, allocationData.rootDeviceIndex));
    allocation->fragmentsStorage = std::make_unique<OsHandleStorage>(handleStorage);
    if (!allocation->setCacheRegion(&this->getDrm(allocationData.rootDeviceIndex), static_cast<CacheRegion>(allocationData.cacheRegion))) {
        return nullptr;
    }
    return allocation.release();
}

GraphicsAllocation *DrmMemoryManager::allocateGraphicsMemoryWithAlignment(const AllocationData &allocationData) {
    if (GraphicsAllocation::isDebugSurfaceAllocationType(allocationData.type) &&
        allocationData.storageInfo.subDeviceBitfield.count() > 1) {
        return createMultiHostDebugSurfaceAllocation(allocationData);
    }

    return allocateGraphicsMemoryWithAlignmentImpl(allocationData);
}

DrmAllocation *DrmMemoryManager::allocateGraphicsMemoryWithAlignmentImpl(const AllocationData &allocationData) {
    const size_t minAlignment = getUserptrAlignment();
    size_t cAlignment = alignUp(std::max(allocationData.alignment, minAlignment), minAlignment);
    // When size == 0 allocate allocationAlignment
    // It's needed to prevent overlapping pages with user pointers
    size_t cSize = std::max(alignUp(allocationData.size, minAlignment), minAlignment);

    uint64_t gpuReservationAddress = 0;
    uint64_t alignedGpuAddress = 0;
    size_t alignedStorageSize = cSize;
    size_t alignedVirtualAddressRangeSize = cSize;
    size_t mmapAlignment = cAlignment;
    auto svmCpuAllocation = allocationData.type == AllocationType::svmCpu;
    auto &productHelper = getGmmHelper(allocationData.rootDeviceIndex)->getRootDeviceEnvironment().getHelper<ProductHelper>();
    auto force2MBAlignmentForSharedUsmCpuAllocation = svmCpuAllocation &&
                                                      allocationData.makeGPUVaDifferentThanCPUPtr &&
                                                      (debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.get() ||
                                                       productHelper.is2MBLocalMemAlignmentEnabled());
    auto is2MBSizeAlignmentRequired = getDrm(allocationData.rootDeviceIndex).getIoctlHelper()->is2MBSizeAlignmentRequired(allocationData.type);
    if (svmCpuAllocation || is2MBSizeAlignmentRequired) {
        // add padding in case reserved addr is not aligned

        if ((alignedStorageSize >= 2 * MemoryConstants::megaByte || force2MBAlignmentForSharedUsmCpuAllocation) &&
            cAlignment <= 2 * MemoryConstants::megaByte) {
            alignedStorageSize = alignUp(cSize, MemoryConstants::pageSize2M);
            mmapAlignment = MemoryConstants::pageSize2M;
            if (force2MBAlignmentForSharedUsmCpuAllocation) {
                cAlignment = MemoryConstants::pageSize2M;
            }
        } else {
            alignedStorageSize = alignUp(cSize, cAlignment);
        }

        alignedVirtualAddressRangeSize = alignedStorageSize + cAlignment;
    }

    if (alignedStorageSize >= 2 * MemoryConstants::megaByte && mmapAlignment <= 2 * MemoryConstants::megaByte) {
        mmapAlignment = MemoryConstants::pageSize2M;
    }

    if (svmCpuAllocation && !allocationData.flags.isUSMHostAllocation) {
        gpuReservationAddress = acquireGpuRange(alignedVirtualAddressRangeSize, allocationData.rootDeviceIndex, HeapIndex::heapStandard);
        if (!gpuReservationAddress) {
            return nullptr;
        }

        alignedGpuAddress = alignUp(gpuReservationAddress, cAlignment);
    }

    auto drmAllocation = createAllocWithAlignment(allocationData, cSize, mmapAlignment, alignedStorageSize, alignedGpuAddress);
    if (drmAllocation == nullptr) {
        if (gpuReservationAddress) {
            this->releaseGpuRange(reinterpret_cast<void *>(gpuReservationAddress), alignedVirtualAddressRangeSize, allocationData.rootDeviceIndex);
        }
        return nullptr;
    }
    if (gpuReservationAddress) {
        drmAllocation->setReservedAddressRange(reinterpret_cast<void *>(gpuReservationAddress), alignedVirtualAddressRangeSize);
    }
    drmAllocation->setOsContext(static_cast<OsContextLinux *>(allocationData.osContext));

    return drmAllocation;
}

DrmAllocation *DrmMemoryManager::createAllocWithAlignmentFromUserptr(const AllocationData &allocationData, size_t size, size_t alignment, size_t alignedSVMSize, uint64_t gpuAddress) {
    auto res = alignedMallocWrapper(size, alignment);
    if (!res) {
        return nullptr;
    }

    auto gmm = createUserptrGmm(allocationData.type, size, allocationData.rootDeviceIndex);
    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(allocUserptr(reinterpret_cast<uintptr_t>(res), size, *gmm, allocationData.type, allocationData.rootDeviceIndex));
    if (!bo) {
        alignedFreeWrapper(res);
        return nullptr;
    }

    zeroCpuMemoryIfRequested(allocationData, res, size);
    obtainGpuAddress(allocationData, bo.get(), gpuAddress);

    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedGpuAddress = gmmHelper->canonize(bo->peekAddress());
    auto allocation = std::make_unique<DrmAllocation>(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), res, canonizedGpuAddress, size, MemoryPool::system4KBPages);
    allocation->setDefaultGmm(std::move(gmm));
    allocation->setDriverAllocatedCpuPtr(res);
    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuAddress), alignedSVMSize);
    if (!allocation->setCacheRegion(&this->getDrm(allocationData.rootDeviceIndex), static_cast<CacheRegion>(allocationData.cacheRegion))) {
        alignedFreeWrapper(res);
        return nullptr;
    }

    emitPinningRequest(bo.get(), allocationData);

    bo.release();

    return allocation.release();
}

void DrmMemoryManager::obtainGpuAddress(const AllocationData &allocationData, BufferObject *bo, uint64_t gpuAddress) {
    if (allocationData.type == AllocationType::svmCpu && !allocationData.flags.isUSMHostAllocation) {
        bo->setAddress(gpuAddress);
    }
}

namespace {
constexpr bool userPtrCpuCacheable = true;
constexpr bool userPtrSystemMemory = true;

uint64_t getUserPtrPatIndex(const Drm &drm, Gmm &gmm) {
    const auto &rootDeviceEnvironment = drm.getRootDeviceEnvironment();
    const auto patIndex = rootDeviceEnvironment.getGmmClientContext()->cachePolicyGetPATIndex(*gmm.gmmResourceInfo->peekGmmResourceInfo(), gmm.getResourceUsageType(), false, userPtrCpuCacheable);
    return drm.overrideUserptrPatIndex(patIndex);
}

std::unique_ptr<Gmm> overrideUserPtrPatIndex(const Drm &drm, GmmResourceUsageType usageType, BufferObject &bo) {
    if (usageType == GmmResourceUsageType::oclSystemMemoryBuffer) {
        return nullptr;
    }
    auto gmm = drm.createBufferGmm(usageType, userPtrCpuCacheable, userPtrSystemMemory, bo.peekSize());
    bo.setPatIndex(getUserPtrPatIndex(drm, *gmm));
    return gmm;
}
} // namespace

GraphicsAllocation *DrmMemoryManager::allocateUSMHostGraphicsMemory(const AllocationData &allocationData) {
    const bool usmHostPtrFragmentsEnabled = debugManager.flags.EnableUsmHostPtrFragments.get() == 1;
    const bool gpuAddressEqualsHostPtr = allocationData.type != AllocationType::svmCpu;
    const bool hostPtrRangePageAligned = isAligned<MemoryConstants::pageSize>(allocationData.hostPtr) && isAligned<MemoryConstants::pageSize>(allocationData.size);
    if (usmHostPtrFragmentsEnabled && gpuAddressEqualsHostPtr && !hostPtrRangePageAligned) {
        auto hostPtrManagerLock = hostPtrManager->obtainOwnership();
        const auto importStart = reinterpret_cast<uintptr_t>(allocationData.hostPtr);
        if (overlapsFragmentBackedImport(allocationData.rootDeviceIndex, importStart, allocationData.size)) {
            return nullptr;
        }
        auto allocation = allocateUSMHostGraphicsMemoryFromFragments(allocationData);
        if (allocation) {
            fragmentBackedImportRanges.emplace(std::make_pair(allocationData.rootDeviceIndex, importStart), std::make_pair(importStart + allocationData.size, allocation));
        }
        return allocation;
    }

    const size_t minAlignment = getUserptrAlignment();
    const auto hostPtrAddress = reinterpret_cast<uintptr_t>(allocationData.hostPtr);
    const auto alignedHostPtrAddress = usmHostPtrFragmentsEnabled ? alignDown(hostPtrAddress, minAlignment) : hostPtrAddress;
    const auto offsetInPage = hostPtrAddress - alignedHostPtrAddress;
    // When size == 0 allocate allocationAlignment
    // It's needed to prevent overlapping pages with user pointers
    size_t cSize = std::max(alignUp(allocationData.size + offsetInPage, minAlignment), minAlignment);

    void *bufferPtr = const_cast<void *>(allocationData.hostPtr);
    DEBUG_BREAK_IF(nullptr == bufferPtr);

    auto gmm = createUserptrGmm(allocationData.type, cSize, allocationData.rootDeviceIndex);
    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(allocUserptr(alignedHostPtrAddress,
                                                                         cSize,
                                                                         *gmm,
                                                                         allocationData.type,
                                                                         allocationData.rootDeviceIndex));
    if (!bo) {
        return nullptr;
    }
    if (usmHostPtrFragmentsEnabled) {
        const auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex];
        const auto usageType = CacheSettingsHelper::getGmmUsageTypeForUserPtr(true, allocationData.hostPtr, allocationData.size, *rootDeviceEnvironment.getHardwareInfo(), rootDeviceEnvironment.getReleaseHelper());
        if (auto userPtrGmm = overrideUserPtrPatIndex(getDrm(allocationData.rootDeviceIndex), usageType, *bo)) {
            gmm = std::move(userPtrGmm);
        }
    }

    uint64_t gpuAddress = 0;
    if (allocationData.type == AllocationType::svmCpu) {
        gpuAddress = acquireGpuRange(cSize, allocationData.rootDeviceIndex, HeapIndex::heapStandard);
        if (!gpuAddress) {
            return nullptr;
        }
        bo->setAddress(gpuAddress);
    }

    const auto rootDeviceIndex = allocationData.rootDeviceIndex;
    bo->setAsReadOnly(allocationData.flags.readOnly);
    bool hostPtrValid = true;
    bool gpuRangeUnmapped = true;
    if (validateHostPtrMemory) {
        auto boPtr = bo.get();
        if (getDrm(rootDeviceIndex).isVmBindAvailable()) {
            hostPtrValid = emitPinningRequestForBoContainer(&boPtr, 1, rootDeviceIndex) == SubmissionStatus::success;
            if (!hostPtrValid) {
                gpuRangeUnmapped = unbindBufferObjectFromDefaultOsContext(boPtr, rootDeviceIndex);
            }
        } else {
            hostPtrValid = pinBBs.at(rootDeviceIndex)->validateHostPtr(&boPtr, 1, getDefaultOsContext(rootDeviceIndex), 0, getDefaultDrmContextId(rootDeviceIndex)) == 0;
        }
    } else {
        emitPinningRequest(bo.get(), allocationData);
    }
    if (!hostPtrValid) {
        if (gpuAddress && gpuRangeUnmapped) {
            releaseGpuRange(reinterpret_cast<void *>(gpuAddress), cSize, rootDeviceIndex);
        }
        return nullptr;
    }

    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex,
                                        1u /*num gmms*/,
                                        allocationData.type,
                                        bo.get(),
                                        bufferPtr,
                                        bo->peekAddress(),
                                        cSize - offsetInPage,
                                        MemoryPool::system4KBPages);
    allocation->setDefaultGmm(std::move(gmm));
    allocation->setAllocationOffset(offsetInPage);
    if (debugManager.flags.EnableHostAllocationMemPolicy.get()) {
        allocation->setUsmHostAllocation(true);
    }
    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuAddress), cSize);
    bo.release();

    return allocation;
}

bool DrmMemoryManager::overlapsFragmentBackedImport(uint32_t rootDeviceIndex, uintptr_t start, size_t size) const {
    auto next = fragmentBackedImportRanges.lower_bound(std::make_pair(rootDeviceIndex, start + size));
    if (next == fragmentBackedImportRanges.begin()) {
        return false;
    }
    auto previous = std::prev(next);
    return previous->first.first == rootDeviceIndex && previous->second.first > start;
}

GraphicsAllocation *DrmMemoryManager::allocateUSMHostGraphicsMemoryFromFragments(const AllocationData &allocationData) {
    const auto rootDeviceIndex = allocationData.rootDeviceIndex;
    auto osStorage = hostPtrManager->prepareOsStorageForAllocation(*this, allocationData.size, allocationData.hostPtr, rootDeviceIndex, false);
    if (osStorage.fragmentCount == 0) {
        return nullptr;
    }
    auto fragmentsAllocationData = allocationData;
    fragmentsAllocationData.cacheRegion = static_cast<uint32_t>(CacheRegion::defaultRegion);
    auto allocation = static_cast<DrmAllocation *>(createGraphicsAllocation(osStorage, fragmentsAllocationData));
    if (!validateHostPtrMemory || getDrm(rootDeviceIndex).isVmBindAvailable()) {
        for (auto bo : allocation->getBOsForResidency(0u)) {
            emitPinningRequest(bo, allocationData);
        }
    }
    if (debugManager.flags.EnableHostAllocationMemPolicy.get()) {
        allocation->setUsmHostAllocation(true);
    }
    return allocation;
}

GraphicsAllocation *DrmMemoryManager::allocateGraphicsMemoryWithHostPtr(const AllocationData &allocationData) {
    auto res = static_cast<DrmAllocation *>(MemoryManager::allocateGraphicsMemoryWithHostPtr(allocationData));

    if (res != nullptr && !validateHostPtrMemory) {
        emitPinningRequest(res->getBO(), allocationData);
    }
    return res;
}

GraphicsAllocation *DrmMemoryManager::allocateGraphicsMemoryWithGpuVa(const AllocationData &allocationData) {

    if (allocationData.type == NEO::AllocationType::debugSbaTrackingBuffer &&
        allocationData.storageInfo.subDeviceBitfield.count() > 1) {
        return createMultiHostDebugSurfaceAllocation(allocationData);
    }

    auto osContextLinux = static_cast<OsContextLinux *>(allocationData.osContext);

    const size_t minAlignment = getUserptrAlignment();
    size_t alignedSize = alignUp(allocationData.size, minAlignment);

    auto res = alignedMallocWrapper(alignedSize, minAlignment);
    if (!res) {
        return nullptr;
    }

    auto gmm = createUserptrGmm(allocationData.type, alignedSize, allocationData.rootDeviceIndex);
    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(allocUserptr(reinterpret_cast<uintptr_t>(res), alignedSize, *gmm, allocationData.type, allocationData.rootDeviceIndex));

    if (!bo) {
        alignedFreeWrapper(res);
        return nullptr;
    }

    UNRECOVERABLE_IF(allocationData.gpuAddress == 0);
    bo->setAddress(allocationData.gpuAddress);

    BufferObject *boPtr = bo.get();
    if (forcePinEnabled && pinBBs.at(allocationData.rootDeviceIndex) != nullptr && alignedSize >= this->pinThreshold) {
        pinBBs.at(allocationData.rootDeviceIndex)->pin(&boPtr, 1, osContextLinux, 0, osContextLinux->getDrmContextIds()[0]);
    }

    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), res, bo->peekAddress(), alignedSize, MemoryPool::system4KBPages);
    allocation->setDefaultGmm(std::move(gmm));
    allocation->storageInfo = allocationData.storageInfo;
    allocation->setDriverAllocatedCpuPtr(res);
    allocation->setOsContext(osContextLinux);

    bo.release();

    return allocation;
}

BufferObjects DrmMemoryManager::createBufferObjectsForNonSvmHostPtr(size_t realAllocationSize, const void *alignedPtr, uint64_t gpuVirtualAddress, const AllocationData &allocationData, uint32_t rootDeviceIndex, uint8_t patIndex, size_t alignedSize) {
    BufferObjects bos;
    size_t remainingSize = realAllocationSize;
    uintptr_t currentPtr = reinterpret_cast<uintptr_t>(alignedPtr);
    size_t chunkSize = MemoryConstants::gigaByte * 2;
    uint64_t chunkGpuAddress = gpuVirtualAddress;
    auto ioctlHelper = getDrm(rootDeviceIndex).getIoctlHelper();
    if (debugManager.flags.DoNotUseChunkedBosForHugeHostPtrAllocs.get() ||
        !ioctlHelper->requireBoChunksForLargeHostPtrs()) {
        chunkSize = realAllocationSize;
    }
    while (remainingSize > 0) {
        size_t currentChunkSize = std::min(chunkSize, remainingSize);
        std::unique_ptr<BufferObject, BufferObject::Deleter> bo(ioctlHelper->allocUserptr(*this, allocationData, currentPtr, currentChunkSize, patIndex, rootDeviceIndex));
        if (!bo) {
            releaseGpuRange(reinterpret_cast<void *>(gpuVirtualAddress), alignedSize, rootDeviceIndex);
            for (auto &boToUnreference : bos) {
                unreference(boToUnreference, true);
            }
            bos.clear();
            return bos;
        }

        bo->setAddress(chunkGpuAddress);

        if (validateHostPtrMemory) {
            auto boPtr = bo.get();
            auto vmHandleId = Math::getMinLsbSet(static_cast<uint32_t>(allocationData.storageInfo.subDeviceBitfield.to_ulong()));
            auto defaultContext = getDefaultEngineContext(rootDeviceIndex, allocationData.storageInfo.subDeviceBitfield);

            int result = pinBBs.at(rootDeviceIndex)->validateHostPtr(&boPtr, 1, defaultContext, vmHandleId, static_cast<OsContextLinux *>(defaultContext)->getDrmContextIds()[0]);
            if (result != 0) {
                unreference(bo.release(), true);
                releaseGpuRange(reinterpret_cast<void *>(gpuVirtualAddress), alignedSize, rootDeviceIndex);
                for (auto &boToUnreference : bos) {
                    unreference(boToUnreference, true);
                }
                bos.clear();
                return bos;
            }
        }
        bos.push_back(bo.release());
        remainingSize -= currentChunkSize;
        currentPtr += currentChunkSize;
        chunkGpuAddress += currentChunkSize;
    }
    return bos;
}

GraphicsAllocation *DrmMemoryManager::allocateGraphicsMemoryForNonSvmHostPtr(const AllocationData &allocationData) {
    if (allocationData.size == 0 || !allocationData.hostPtr) {
        return nullptr;
    }
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex].get();
    auto &releaseHelper = rootDeviceEnvironment->getReleaseHelper();
    const auto &hwInfo = *rootDeviceEnvironment->getHardwareInfo();
    auto alignedPtr = alignDown(allocationData.hostPtr, MemoryConstants::pageSize);
    auto alignedSize = alignSizeWholePage(allocationData.hostPtr, allocationData.size);
    auto realAllocationSize = alignedSize;
    auto offsetInPage = ptrDiff(allocationData.hostPtr, alignedPtr);
    auto rootDeviceIndex = allocationData.rootDeviceIndex;
    alignedSize = alignUp(alignedSize, MemoryConstants::pageSize2M);
    auto gpuVirtualAddress = acquireGpuRangeWithCustomAlignment(alignedSize, rootDeviceIndex, HeapIndex::heapStandard, MemoryConstants::pageSize2M);
    if (!gpuVirtualAddress) {
        return nullptr;
    }

    const auto usageType = CacheSettingsHelper::getGmmUsageTypeForUserPtr(allocationData.flags.flushL3, allocationData.hostPtr, allocationData.size, hwInfo, releaseHelper);
    auto gmm = getDrm(rootDeviceIndex).createBufferGmm(usageType, userPtrCpuCacheable, userPtrSystemMemory, realAllocationSize);
    const auto patIndex = static_cast<uint32_t>(getUserPtrPatIndex(getDrm(rootDeviceIndex), *gmm));

    // The IOMMU maps a 2MB page only where the IO address and the physical address share the 2MB offset,
    // and the userptr IO address starts at its first page, so huge pages help only from a 2MB aligned start.
    auto collapseSize = alignDown(realAllocationSize, MemoryConstants::pageSize2M);
    if (allocationData.flags.isImportedHostPtr && debugManager.flags.EnableImportedHostPtrHugePageCollapse.get() != 0 &&
        isAligned<MemoryConstants::pageSize2M>(alignedPtr) && collapseSize > 0) {
        SysCalls::madviseCollapse(const_cast<void *>(alignedPtr), collapseSize);
    }

    auto bos = createBufferObjectsForNonSvmHostPtr(realAllocationSize, alignedPtr, gpuVirtualAddress, allocationData, rootDeviceIndex, patIndex, alignedSize);
    if (bos.empty()) {
        return nullptr;
    }

    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bos, const_cast<void *>(allocationData.hostPtr),
                                        gpuVirtualAddress, allocationData.size, MemoryPool::system4KBPages);
    allocation->setDefaultGmm(std::move(gmm));
    allocation->setAllocationOffset(offsetInPage);

    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuVirtualAddress), alignedSize);
    return allocation;
}

GraphicsAllocation *DrmMemoryManager::allocateGraphicsMemory64kb(const AllocationData &allocationData) {
    return nullptr;
}

// Kernels and command lists may still make a parked mapping resident, which must not bind it at the unmapped VA.
static void resetMappingBufferObjectsPlacement(DrmAllocation &mappedAllocation) {
    const auto &physicalBufferObjects = static_cast<DrmAllocation *>(mappedAllocation.getMappedPhysicalAllocation())->getBOs();
    const auto &mappingBufferObjects = mappedAllocation.getBOs();
    for (size_t boIndex = 0u; boIndex < mappingBufferObjects.size(); boIndex++) {
        if (auto bo = mappingBufferObjects[boIndex]) {
            bo->setAddress(physicalBufferObjects[boIndex]->peekAddress());
            bo->setVirtualMappingSize(0u);
            bo->setPhysicalMemoryOffset(0u);
        }
    }
    mappedAllocation.setVirtualMemoryAccess(false, false);
}

bool DrmMemoryManager::unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) {
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    if (mappedAllocation == nullptr) {
        return false;
    }
    bool result = this->parkPeerMappingAllocations(multiGraphicsAllocation, physicalAllocation->getRootDeviceIndex(), gpuRange, bufferSize);
    auto drmMappedAllocation = static_cast<DrmAllocation *>(mappedAllocation);

    // The eviction below unbinds as well, but returns no per-BO status; this loop surfaces a vm_unbind
    // failure to the caller (result -> ZE_RESULT_ERROR_UNKNOWN from zeVirtualMemUnmap).
    for (auto bufferObject : drmMappedAllocation->getBOs()) {
        if (bufferObject) {
            for (auto drmIterator = 0u; drmIterator < osContext->getDeviceBitfield().size(); drmIterator++) {
                if (bufferObject->unbind(osContext, drmIterator) != 0) {
                    result = false;
                }
            }
        }
    }

    const auto mappedRootDeviceIndex = mappedAllocation->getRootDeviceIndex();
    multiGraphicsAllocation.removeAllocation(mappedRootDeviceIndex);
    auto memoryOperationsInterface = static_cast<DrmMemoryOperationsHandler *>(executionEnvironment.rootDeviceEnvironments[mappedRootDeviceIndex]->memoryOperationsInterface.get());
    for (auto &engine : getRegisteredEngines(mappedRootDeviceIndex)) {
        memoryOperationsInterface->evictWithinOsContext(engine.osContext, *mappedAllocation);
    }
    unregisterAllocation(mappedAllocation);
    if (mappedAllocation->getMappedPhysicalAllocation() != nullptr) {
        resetMappingBufferObjectsPlacement(*drmMappedAllocation);
    }

    const auto release = parkPhysicalMemoryMapping(*mappedAllocation, gpuRange, bufferSize);
    if (release.physicalAllocationToRelease) {
        freeGraphicsMemory(release.physicalAllocationToRelease);
    }
    return result;
}

bool DrmMemoryManager::unMapPhysicalHostMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, bool isSvmReservation) {
    const auto physicalRootDeviceIndex = physicalAllocation->getRootDeviceIndex();
    void *addressToUnmap = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(physicalRootDeviceIndex))->getMmapPtr();
    size_t sizeToUnmap = static_cast<DrmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(physicalRootDeviceIndex))->getMmapSize();

    for (auto allocation : multiGraphicsAllocation.getGraphicsAllocations()) {
        if (allocation == nullptr) {
            continue;
        }

        const bool isLocked = allocation->isLocked();
        if (isLocked) {
            freeAssociatedResourceImpl(*allocation);
        }

        this->evictFromRegisteredContexts(*allocation);

        const auto allocationRootDeviceIndex = allocation->getRootDeviceIndex();
        multiGraphicsAllocation.removeAllocation(allocationRootDeviceIndex);
        DrmAllocation *drmAlloc = static_cast<DrmAllocation *>(allocation);
        if (allocationRootDeviceIndex == physicalRootDeviceIndex) {
            drmAlloc->setMmapPtr(nullptr);
            drmAlloc->setMmapSize(0u);
            freeGraphicsMemory(allocation);
        } else {
            for (auto bo : drmAlloc->getBOs()) {
                unreference(bo, false);
            }
            delete allocation;
        }
    }
    return releaseVirtualMemoryReservationRange(addressToUnmap, sizeToUnmap, isSvmReservation);
}

bool DrmMemoryManager::releaseVirtualMemoryReservationRange(void *address, size_t size, bool keepReservationPlaceholder) {
    // Only an SVM reservation releases this range later, so anywhere else the placeholder would never be reclaimed.
    if (!keepReservationPlaceholder) {
        return this->munmapFunction(address, size) == 0;
    }
    return this->mmapFunction(address, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == address;
}

bool DrmMemoryManager::isPhysicalHostMemoryOffsetFoldRequired(uint32_t rootDeviceIndex) {
    return !getDrm(rootDeviceIndex).getIoctlHelper()->isMmapWindowRelocationSupported();
}

bool DrmMemoryManager::reserveExactCpuAddress(uint64_t requiredStartAddress, size_t size) {
    void *address = addrToPtr(requiredStartAddress);
    return this->mmapFixedNoReplaceFunction(address, size) == address;
}

void DrmMemoryManager::destroyParkedPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation) {
    freeGraphicsMemory(&mappedAllocation);
}

bool DrmMemoryManager::supportsPhysicalDeviceMemoryMultiMapping(uint32_t rootDeviceIndex) const {
    return getDrm(rootDeviceIndex).isVmBindAvailable();
}

bool DrmMemoryManager::appliesVirtualMemoryAccessFlags(const GraphicsAllocation &physicalAllocation) {
    return debugManager.flags.EnforceVirtualMemoryAccessAttributes.get() &&
           physicalAllocation.getAllocationType() == AllocationType::buffer &&
           this->getDrm(physicalAllocation.getRootDeviceIndex()).isVmBindAvailable();
}

bool DrmMemoryManager::allowsPeerImportOfVirtualMemory(const GraphicsAllocation &mappedAllocation, const MemoryFlags &access) {
    return !(access.readOnly || access.noAccess) || !this->appliesVirtualMemoryAccessFlags(mappedAllocation);
}

bool DrmMemoryManager::updatePhysicalDeviceMemoryMappingAccess(GraphicsAllocation &mappedAllocation, uint64_t gpuRange, const MemoryFlags *memoryFlags, size_t offset) {
    auto memoryOperationsInterface = static_cast<DrmMemoryOperationsHandlerBind *>(this->executionEnvironment.rootDeviceEnvironments[mappedAllocation.getRootDeviceIndex()]->memoryOperationsInterface.get());
    return memoryOperationsInterface->changeVirtualMemoryAccess(static_cast<DrmAllocation &>(mappedAllocation), memoryFlags->readOnly, memoryFlags->noAccess) == MemoryOperationsStatus::success;
}

bool DrmMemoryManager::mapPhysicalDeviceMemoryToVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryflags, size_t offset) {
    auto drmPhysicalAllocation = static_cast<DrmAllocation *>(physicalAllocation);
    const auto rootDeviceIndex = drmPhysicalAllocation->getRootDeviceIndex();
    auto &drm = getDrm(rootDeviceIndex);
    const bool vmBindAvailable = drm.isVmBindAvailable();
    const auto &physicalBufferObjects = drmPhysicalAllocation->getBOs();

    size_t boCount = 0u;
    for (auto bufferObject : physicalBufferObjects) {
        if (bufferObject) {
            boCount++;
        }
    }
    // Chunked BOs are each bound at their own peekSize() with no per-bind offset, so a non-zero
    // physical offset cannot be honored on that path.
    const bool multiBo = boCount > 1u;
    if (multiBo && offset != 0u) {
        DEBUG_BREAK_IF(true);
        return false;
    }

    const bool enforceAccess = (memoryflags != nullptr) && this->appliesVirtualMemoryAccessFlags(*physicalAllocation);

    // The BOs are only placed at the reserved VA here; binding is left to makeResident in
    // Context::mapVirtualMem, as a bind issued here would cover a single OS context / vmHandleId only.
    auto placeMappingBufferObjects = [&](const BufferObjects &mappingBufferObjects) {
        for (size_t boIndex = 0u; boIndex < mappingBufferObjects.size(); boIndex++) {
            auto bo = mappingBufferObjects[boIndex];
            if (bo == nullptr) {
                continue;
            }
            auto boCurrentAddress = physicalBufferObjects[boIndex]->peekAddress();
            if (!multiBo) {
                bo->setPhysicalMemoryOffset(offset);
                bo->setVirtualMappingSize(bufferSize);
            }
            if (vmBindAvailable) {
                bo->setAddress(gpuRange + boCurrentAddress);
            } else {
                // Softpin has no per-bind offset, so the placement is biased instead: byte `offset` of
                // the BO then resolves to gpuRange.
                bo->setAddress(gpuRange + boCurrentAddress - offset);
            }
            bo->resetBindInfo();
        }
    };

    // Without vm_bind, new BOs would also let a stale residency put the same GEM handle into one execbuffer twice.
    if (auto parkedAllocation = takeParkedPhysicalMemoryMapping(*physicalAllocation, rootDeviceIndex, gpuRange, bufferSize)) {
        auto drmParkedAllocation = static_cast<DrmAllocation *>(parkedAllocation);
        placeMappingBufferObjects(drmParkedAllocation->getBOs());
        if (enforceAccess) {
            drmParkedAllocation->setVirtualMemoryAccess(memoryflags->readOnly, memoryflags->noAccess);
        }
        drmParkedAllocation->setCpuPtrAndGpuAddress(nullptr, getGmmHelper(rootDeviceIndex)->canonize(gpuRange));
        drmParkedAllocation->setSize(bufferSize);
        const auto registerStatus = drmParkedAllocation->isAllocatedInLocalMemoryPool() ? registerLocalMemAlloc(drmParkedAllocation, rootDeviceIndex) : registerSysMemAlloc(drmParkedAllocation);
        if (registerStatus != AllocationStatus::Success) {
            resetMappingBufferObjectsPlacement(*drmParkedAllocation);
            parkPhysicalMemoryMapping(*parkedAllocation, gpuRange, bufferSize);
            return false;
        }
        multiGraphicsAllocation.addAllocation(parkedAllocation);
        return true;
    }

    BufferObjects mappingBufferObjects{};
    {
        // unreference() takes mtx as well when erasing a shared handle wrapper, and an unmap of a
        // sibling mapping may run concurrently with this map.
        std::lock_guard lock{mtx};
        for (auto physicalBo : physicalBufferObjects) {
            if (physicalBo == nullptr) {
                mappingBufferObjects.push_back(nullptr);
                continue;
            }
            auto boHandleWrapper = tryToGetBoHandleWrapperWithSharedOwnership(physicalBo->peekHandle(), rootDeviceIndex);
            auto bo = new BufferObject(rootDeviceIndex, &drm, physicalBo->peekPatIndex(), std::move(boHandleWrapper), physicalBo->peekSize(), maxOsContextCount);
            bo->markAsSharedBoHandle();
            mappingBufferObjects.push_back(bo);
        }
    }
    placeMappingBufferObjects(mappingBufferObjects);

    auto canonizedGpuAddress = getGmmHelper(rootDeviceIndex)->canonize(gpuRange);
    auto drmAllocation = new DrmAllocation(rootDeviceIndex, physicalAllocation->getNumGmms(), physicalAllocation->getAllocationType(), mappingBufferObjects,
                                           nullptr, canonizedGpuAddress, bufferSize, physicalAllocation->getMemoryPool());
    drmAllocation->storageInfo = drmPhysicalAllocation->storageInfo;
    drmAllocation->setNumHandles(drmPhysicalAllocation->getNumHandles());
    drmAllocation->setSharedPhysicalMemoryMapping(true);
    drmAllocation->setMappedPhysicalAllocation(physicalAllocation);
    if (enforceAccess) {
        drmAllocation->setVirtualMemoryAccess(memoryflags->readOnly, memoryflags->noAccess);
    }
    // gpuRange is owned by the caller's virtual-memory reservation, so it is deliberately not
    // tracked as a reserved address range here.

    multiGraphicsAllocation.addAllocation(drmAllocation);

    // Balances the unregisterAllocation in unMapPhysicalDeviceMemoryFromVirtualMemory.
    const auto registerStatus = drmAllocation->isAllocatedInLocalMemoryPool() ? registerLocalMemAlloc(drmAllocation, rootDeviceIndex) : registerSysMemAlloc(drmAllocation);
    if (registerStatus != AllocationStatus::Success) {
        multiGraphicsAllocation.removeAllocation(drmAllocation->getRootDeviceIndex());
        freeGraphicsMemory(drmAllocation);
        return false;
    }
    registerPhysicalMemoryMapping(*physicalAllocation);

    return true;
}

bool DrmMemoryManager::mapPhysicalHostMemoryToVirtualMemory(RootDeviceIndicesContainer &rootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, size_t offset, bool isSvmReservation) {
    auto drmPhysicalAllocation = static_cast<DrmAllocation *>(physicalAllocation);
    auto &drm = this->getDrm(drmPhysicalAllocation->getRootDeviceIndex());
    BufferObject *physicalBo = drmPhysicalAllocation->getBO();
    const bool vmBindAvailable = drm.isVmBindAvailable();

    // The mmap-offset token must be used exactly, so an offset window cannot be mapped straight at gpuRange.
    const uint64_t baseAddress = vmBindAvailable ? gpuRange : gpuRange - offset;
    const size_t mappedSize = vmBindAvailable ? bufferSize : offset + bufferSize;
    const uint64_t mmapOffset = physicalBo->getMmapOffset();
    const bool relocateWindow = (offset != 0u) && drm.getIoctlHelper()->isMmapWindowRelocationSupported();
    const uint64_t cpuMapAddress = relocateWindow ? gpuRange : gpuRange - offset;
    const size_t cpuMapSize = relocateWindow ? bufferSize : offset + bufferSize;

    void *retPtr = nullptr;
    if (relocateWindow) {
        const size_t wholeSize = offset + bufferSize;
        auto wholeObject = this->mmapFunction(nullptr, wholeSize, PROT_READ | PROT_WRITE, MAP_SHARED, drm.getFileDescriptor(), static_cast<off_t>(mmapOffset));
        if (wholeObject == MAP_FAILED) {
            return false;
        }
        retPtr = this->mremapFixedFunction(ptrOffset(wholeObject, offset), bufferSize, addrToPtr(cpuMapAddress));
        if (retPtr != addrToPtr(cpuMapAddress)) {
            this->munmapFunction(wholeObject, wholeSize);
            return false;
        }
        this->munmapFunction(wholeObject, offset);
    } else {
        retPtr = this->mmapFunction(addrToPtr(cpuMapAddress), cpuMapSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, drm.getFileDescriptor(), static_cast<off_t>(mmapOffset));
    }
    if (retPtr != addrToPtr(cpuMapAddress)) {
        return false;
    }

    int physicalBoHandle = physicalBo->peekHandle();
    auto physicalBoHandleWrapper = [&] {
        std::lock_guard lock{mtx};
        return tryToGetBoHandleWrapperWithSharedOwnership(physicalBoHandle, physicalAllocation->getRootDeviceIndex());
    }();

    auto memoryPool = MemoryPool::system4KBPages;
    const bool isSystemMemory = MemoryPoolHelper::isSystemMemoryPool(memoryPool);
    auto gmm = drm.createBufferGmmIfPatIndexProgrammingSupported(AllocationType::bufferHostMemory, CachePolicy::writeBack, isSystemMemory, mappedSize);
    auto patIndex = drm.getPatIndexIfPatIndexProgrammingSupported(gmm.get(), AllocationType::bufferHostMemory, CachePolicy::writeBack, isSystemMemory);
    auto bo = new BufferObject(physicalAllocation->getRootDeviceIndex(), &drm, patIndex, std::move(physicalBoHandleWrapper), mappedSize, maxOsContextCount);

    bo->setMmapOffset(mmapOffset);
    bo->setAddress(baseAddress);
    bo->setPhysicalMemoryOffset(offset);
    bo->setVirtualMappingSize(bufferSize);

    auto drmAllocation = new DrmAllocation(drmPhysicalAllocation->getRootDeviceIndex(), 1u, AllocationType::bufferHostMemory, bo, addrToPtr(bo->peekAddress()), bo->peekSize(),
                                           Sharing::nonSharedResource, memoryPool, getGmmHelper(drmPhysicalAllocation->getRootDeviceIndex())->canonize(bo->peekAddress()));
    drmAllocation->setDefaultGmm(std::move(gmm));

    if (vmBindAvailable) {
        // vm_bind carries the physical offset/length to the kernel, placing the BO at gpuRange.
        bo->bind(getDefaultOsContext(drmPhysicalAllocation->getRootDeviceIndex()), 0, false);
    }
    // On a non-vmBind system the mapping is softpinned via the legacy execbuffer path. It is made
    // resident on demand by the command list that references the VA (the pointer is resolved to
    // this allocation and added to the per-submission residency container). It must NOT be forced
    // into the persistent global residency here: a single physical BO may back several VAs, and
    // every mapping shares the same GEM handle, so pinning more than one of them globally would put
    // the same handle at conflicting addresses in one execbuffer and the submission would be
    // rejected. Per-command-list residency keeps only the VA actually in use resident.

    drmAllocation->setUsmHostAllocation(true);
    drmAllocation->setShareableHostMemory(true);
    drmAllocation->setMmapPtr(addrToPtr(cpuMapAddress));
    drmAllocation->setMmapSize(cpuMapSize);
    drmAllocation->setCpuPtrAndGpuAddress(addrToPtr(gpuRange), gpuRange);
    drmAllocation->setReservedAddressRange(addrToPtr(cpuMapAddress), cpuMapSize);
    multiGraphicsAllocation.addAllocation(drmAllocation);
    this->registerSysMemAlloc(drmAllocation);

    if (rootDeviceIndices.size() == 1) {
        return true;
    }

    // Imports through a temporary fd, so no mapping owns the fd cached in the physical allocation for its export.
    const int dmaBufFd = this->obtainDmaBufFd(*physicalAllocation);
    bool imported = dmaBufFd >= 0;
    for (size_t i = 0; imported && i < rootDeviceIndices.size(); i++) {
        if (rootDeviceIndices[i] == physicalAllocation->getRootDeviceIndex()) {
            continue;
        }
        PrimeHandle openFd{};
        openFd.fileDescriptor = dmaBufFd;

        auto &drmToImport = this->getDrm(rootDeviceIndices[i]);

        auto ioctlHelper = drmToImport.getIoctlHelper();
        std::lock_guard lock{mtx};
        if (0 != ioctlHelper->ioctl(DrmIoctl::primeFdToHandle, &openFd)) {
            imported = false;
            break;
        }

        auto importedGmm = drmToImport.createBufferGmmIfPatIndexProgrammingSupported(AllocationType::bufferHostMemory, CachePolicy::writeBack, isSystemMemory, mappedSize);
        auto importedPatIndex = drmToImport.getPatIndexIfPatIndexProgrammingSupported(importedGmm.get(), AllocationType::bufferHostMemory, CachePolicy::writeBack, isSystemMemory);
        auto importedHandleWrapper = tryToGetBoHandleWrapperWithSharedOwnership(openFd.handle, rootDeviceIndices[i]);
        auto bo = new BufferObject(rootDeviceIndices[i], &drmToImport, importedPatIndex, std::move(importedHandleWrapper), mappedSize, maxOsContextCount);
        bo->setAddress(baseAddress);
        bo->setPhysicalMemoryOffset(offset);
        bo->setVirtualMappingSize(bufferSize);

        auto canonizedGpuAddress = getGmmHelper(rootDeviceIndices[i])->canonize(bo->peekAddress());
        auto allocation = new DrmAllocation(rootDeviceIndices[i], 1u, AllocationType::bufferHostMemory, bo, addrToPtr(bo->peekAddress()), bo->peekSize(),
                                            Sharing::nonSharedResource, memoryPool, canonizedGpuAddress);
        allocation->setDefaultGmm(std::move(importedGmm));
        allocation->setImportedMmapPtr(addrToPtr(gpuRange));
        registerSharedBoHandleAllocation(allocation);
        multiGraphicsAllocation.addAllocation(allocation);
    }
    if (dmaBufFd >= 0) {
        this->closeFunction(dmaBufFd);
    }

    if (!imported) {
        unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, bufferSize, isSvmReservation);
        return false;
    }
    return true;
}

bool DrmMemoryManager::mapPhysicalDeviceMemoryToPeerVirtualMemory(const RootDeviceIndicesContainer &peerRootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryFlags, size_t offset) {
    const auto drmPhysicalAllocation = static_cast<DrmAllocation *>(physicalAllocation);
    const auto &physicalBufferObjects = drmPhysicalAllocation->getBOs();
    // obtainDmaBufFd exports only the BO in slot 0; peers of any other layout keep importing on demand in getOrImportPeerAllocation
    const auto isBufferObjectPresent = [](const BufferObject *bo) { return bo != nullptr; };
    const bool hasSingleBufferObjectInFirstSlot = physicalBufferObjects[0] != nullptr && std::none_of(physicalBufferObjects.begin() + 1, physicalBufferObjects.end(), isBufferObjectPresent);
    if (!hasSingleBufferObjectInFirstSlot) {
        return true;
    }

    const bool enforceAccess = (memoryFlags != nullptr) && this->appliesVirtualMemoryAccessFlags(*physicalAllocation);
    const auto placePeerMapping = [&](DrmAllocation &peerAllocation) {
        auto bo = peerAllocation.getBO();
        bo->setAddress(gpuRange);
        bo->setPhysicalMemoryOffset(offset);
        bo->setVirtualMappingSize(bufferSize);
        bo->resetBindInfo();
        peerAllocation.setCpuPtrAndGpuAddress(nullptr, this->getGmmHelper(peerAllocation.getRootDeviceIndex())->canonize(gpuRange));
        peerAllocation.setSize(bufferSize);
        if (enforceAccess) {
            peerAllocation.setVirtualMemoryAccess(memoryFlags->readOnly, memoryFlags->noAccess);
        }
        multiGraphicsAllocation.addAllocation(&peerAllocation);
    };

    RootDeviceIndicesContainer importingRootDeviceIndices;
    for (const auto peerRootDeviceIndex : peerRootDeviceIndices) {
        if (!this->getDrm(peerRootDeviceIndex).isVmBindAvailable()) {
            continue;
        }
        if (auto parkedAllocation = this->takeParkedPhysicalMemoryMapping(*physicalAllocation, peerRootDeviceIndex, gpuRange, bufferSize)) {
            placePeerMapping(*static_cast<DrmAllocation *>(parkedAllocation));
        } else {
            importingRootDeviceIndices.pushUnique(peerRootDeviceIndex);
        }
    }
    if (importingRootDeviceIndices.size() == 0u) {
        return true;
    }

    const auto ownerRootDeviceIndex = physicalAllocation->getRootDeviceIndex();
    const int dmaBufFd = this->obtainDmaBufFd(*physicalAllocation);
    if (dmaBufFd < 0) {
        this->parkPeerMappingAllocations(multiGraphicsAllocation, ownerRootDeviceIndex, gpuRange, bufferSize);
        return false;
    }

    const auto physicalBo = drmPhysicalAllocation->getBO();
    constexpr auto peerMemoryPool = MemoryPool::systemCpuInaccessible;
    constexpr bool requiresCoherentPat = true;
    bool imported = true;
    for (const auto peerRootDeviceIndex : importingRootDeviceIndices) {
        auto &peerDrm = this->getDrm(peerRootDeviceIndex);
        auto peerGmm = peerDrm.createBufferGmmIfPatIndexProgrammingSupported(physicalAllocation->getAllocationType(), CachePolicy::writeBack, requiresCoherentPat, physicalBo->peekSize());
        const auto peerPatIndex = peerDrm.getPatIndexIfPatIndexProgrammingSupported(peerGmm.get(), physicalAllocation->getAllocationType(), CachePolicy::writeBack, requiresCoherentPat);

        std::lock_guard lock{this->mtx};
        PrimeHandle openFd{};
        openFd.fileDescriptor = dmaBufFd;
        if (0 != peerDrm.getIoctlHelper()->ioctl(DrmIoctl::primeFdToHandle, &openFd)) {
            imported = false;
            break;
        }
        auto bo = new BufferObject(peerRootDeviceIndex, &peerDrm, peerPatIndex, this->tryToGetBoHandleWrapperWithSharedOwnership(openFd.handle, peerRootDeviceIndex), physicalBo->peekSize(), maxOsContextCount);
        auto allocation = new DrmAllocation(peerRootDeviceIndex, 1u, physicalAllocation->getAllocationType(), bo, nullptr, 0u, bufferSize, peerMemoryPool);
        allocation->setDefaultGmm(std::move(peerGmm));
        allocation->setSharedPhysicalMemoryMapping(true);
        allocation->setMappedPhysicalAllocation(physicalAllocation);
        this->registerSharedBoHandleAllocation(allocation);
        this->registerPhysicalMemoryMapping(*physicalAllocation);
        placePeerMapping(*allocation);
    }
    this->closeFunction(dmaBufFd);
    if (!imported) {
        this->parkPeerMappingAllocations(multiGraphicsAllocation, ownerRootDeviceIndex, gpuRange, bufferSize);
    }
    return imported;
}

bool DrmMemoryManager::parkPeerMappingAllocations(MultiGraphicsAllocation &multiGraphicsAllocation, uint32_t ownerRootDeviceIndex, uint64_t gpuRange, size_t bufferSize) {
    bool evicted = true;
    for (auto allocation : multiGraphicsAllocation.getGraphicsAllocations()) {
        if (allocation == nullptr || allocation->getRootDeviceIndex() == ownerRootDeviceIndex) {
            continue;
        }
        evicted &= this->evictFromRegisteredContexts(*allocation);
        multiGraphicsAllocation.removeAllocation(allocation->getRootDeviceIndex());
        resetMappingBufferObjectsPlacement(*static_cast<DrmAllocation *>(allocation));
        [[maybe_unused]] const auto release = this->parkPhysicalMemoryMapping(*allocation, gpuRange, bufferSize);
        DEBUG_BREAK_IF(release.physicalAllocationToRelease != nullptr);
    }
    return evicted;
}

GraphicsAllocation *DrmMemoryManager::allocatePhysicalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) {
    const auto memoryPool = MemoryPool::systemCpuInaccessible;
    StorageInfo systemMemoryStorageInfo = {};
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;

    auto gmm = std::make_unique<Gmm>(gmmHelper, nullptr,
                                     allocationData.size, 0u, CacheSettingsHelper::getGmmUsageType(allocationData.type, allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()), systemMemoryStorageInfo, gmmRequirements);
    size_t bufferSize = allocationData.size;

    auto &drm = getDrm(allocationData.rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();
    auto patIndex = drm.getPatIndex(*gmm, allocationData.type, CachePolicy::writeBack, MemoryPoolHelper::isSystemMemoryPool(memoryPool));
    auto isCoherent = productHelper.isCoherentAllocation(patIndex);
    uint32_t handle = ioctlHelper->createGem(bufferSize, static_cast<uint32_t>(allocationData.storageInfo.memoryBanks.to_ulong()), isCoherent);

    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(new BufferObject(allocationData.rootDeviceIndex, &drm, patIndex, handle, bufferSize, maxOsContextCount));

    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), nullptr, 0u, bufferSize, memoryPool);
    allocation->setDefaultGmm(std::move(gmm));

    bo.release();
    // Shared ownership lets each virtual-address mapping hold its own BufferObject over this handle
    // without the first one to be released closing it.
    {
        std::lock_guard lock{mtx};
        registerSharedBoHandleAllocation(allocation);
    }
    status = AllocationStatus::Success;
    return allocation;
}

GraphicsAllocation *DrmMemoryManager::createPhysicalGraphicsMemoryFromSharedHandle(const OsHandleData &osHandleData,
                                                                                   const AllocationProperties &properties) {
    std::lock_guard lock{mtx};

    PrimeHandle openFd{};
    openFd.fileDescriptor = osHandleData.handle;

    auto &drm = this->getDrm(properties.rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();

    auto ret = ioctlHelper->ioctl(DrmIoctl::primeFdToHandle, &openFd);
    if (ret != 0) {
        [[maybe_unused]] int err = errno;
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "ioctl(PRIME_FD_TO_HANDLE) failed with %d. errno=%d(%s)\n", ret, err, strerror(err));
        return nullptr;
    }

    auto &productHelper = executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex]->getHelper<ProductHelper>();
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex]->getGmmHelper();
    GmmRequirements gmmRequirements{};

    const bool isDeviceAllocation = properties.flags.isHostInaccessibleAllocation;
    const auto memoryPool = isDeviceAllocation ? MemoryPool::systemCpuInaccessible : MemoryPool::system4KBPages;

    size_t size = SysCalls::lseek(osHandleData.handle, 0, SEEK_END);
    UNRECOVERABLE_IF(size == std::numeric_limits<size_t>::max());

    auto gmm = std::make_unique<Gmm>(gmmHelper, nullptr,
                                     size, 0u, CacheSettingsHelper::getGmmUsageType(properties.allocationType, properties.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()), createStorageInfoFromProperties(properties), gmmRequirements);

    auto patIndex = drm.getPatIndex(*gmm, properties.allocationType, CachePolicy::writeBack, MemoryPoolHelper::isSystemMemoryPool(memoryPool));

    auto boHandleWrapper = tryToGetBoHandleWrapperWithSharedOwnership(static_cast<int>(openFd.handle), properties.rootDeviceIndex);
    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(new BufferObject(properties.rootDeviceIndex, &drm, patIndex, std::move(boHandleWrapper), size, maxOsContextCount));

    if (!isDeviceAllocation) {
        uint64_t offset = 0;
        uint64_t mmapOffsetWb = ioctlHelper->getDrmParamValue(DrmParam::mmapOffsetWb);
        if (!ioctlHelper->retrieveMmapOffsetForBufferObject(*bo, mmapOffsetWb, offset)) {
            return nullptr;
        }
        bo->setMmapOffset(offset);
    }

    auto allocation = new DrmAllocation(properties.rootDeviceIndex, 1u, properties.allocationType, bo.get(),
                                        nullptr, size, osHandleData.handle, memoryPool, 0u);

    allocation->setDefaultGmm(std::move(gmm));
    bo.release();
    registerSharedBoHandleAllocation(allocation);

    return allocation;
}

GraphicsAllocation *DrmMemoryManager::allocateMemoryByKMD(const AllocationData &allocationData) {
    const auto memoryPool = MemoryPool::systemCpuInaccessible;

    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();
    StorageInfo systemMemoryStorageInfo = {};
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = allocationData.flags.preferCompressed;
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper();
    const bool cpuCoherentBuffer = allocationData.type == AllocationType::buffer && allocationData.storageInfo.isLockable && productHelper.isL3FlushAfterPostSyncSupported();
    const auto usageType = cpuCoherentBuffer ? CacheSettingsHelper::getGmmUsageTypeForCpuMappedKmdAllocation(allocationData.type, allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo())
                                             : CacheSettingsHelper::getGmmUsageType(allocationData.type, allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo());
    auto gmm = std::make_unique<Gmm>(gmmHelper, allocationData.hostPtr,
                                     allocationData.size, allocationData.alignment, usageType, systemMemoryStorageInfo, gmmRequirements);
    size_t bufferSize = allocationData.size;
    auto &drm = getDrm(allocationData.rootDeviceIndex);
    auto alignment = allocationData.alignment;
    auto heapIndex = HeapIndex::heapStandard64KB;
    if (bufferSize >= 2 * MemoryConstants::megaByte) {
        alignment = MemoryConstants::pageSize2M;
        heapIndex = HeapIndex::heapStandard2MB;
        if (drm.getIoctlHelper()->is2MBSizeAlignmentRequired(allocationData.type)) {
            bufferSize = alignUp(bufferSize, MemoryConstants::pageSize2M);
        }
    }
    uint64_t gpuRange = acquireGpuRangeWithCustomAlignment(bufferSize, allocationData.rootDeviceIndex, heapIndex, alignment);

    int ret = -1;
    uint32_t handle;
    auto patIndex = drm.getPatIndex(*gmm, allocationData.type, CachePolicy::writeBack, cpuCoherentBuffer);
    bool tryToUseGemCreateExt = productHelper.useGemCreateExtInAllocateMemoryByKMD();
    if (debugManager.flags.UseGemCreateExtInAllocateMemoryByKMD.get() != -1) {
        tryToUseGemCreateExt = debugManager.flags.UseGemCreateExtInAllocateMemoryByKMD.get() == 1;
    }
    BufferObject::BOType boType{};
    if (tryToUseGemCreateExt && drm.getMemoryInfo()) {
        ret = drm.getMemoryInfo()->createGemExtWithSingleRegion(allocationData.storageInfo.memoryBanks, bufferSize, handle, patIndex, -1, allocationData.flags.isUSMHostAllocation);
        boType = getBOTypeFromPatIndex(patIndex, productHelper.isVmBindPatIndexProgrammingSupported());
    }

    if (0 != ret) {
        auto ioctlHelper = drm.getIoctlHelper();
        auto isCoherent = productHelper.isCoherentAllocation(patIndex);
        handle = ioctlHelper->createGem(bufferSize, static_cast<uint32_t>(allocationData.storageInfo.memoryBanks.to_ulong()), isCoherent);
        boType = BufferObject::BOType::legacy;
    }

    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(new BufferObject(allocationData.rootDeviceIndex, &drm, patIndex, handle, bufferSize, maxOsContextCount));
    bo->setAddress(gpuRange);
    bo->setBOType(boType);

    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), nullptr, gpuRange, bufferSize, memoryPool);
    if (!allocation) {
        return nullptr;
    }
    bo.release();

    allocation->setDefaultGmm(std::move(gmm));

    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuRange), bufferSize);

    return allocation;
}

GraphicsAllocation *DrmMemoryManager::allocateGraphicsMemoryForImageImpl(const AllocationData &allocationData, std::unique_ptr<Gmm> gmm) {
    if (allocationData.imgInfo->linearStorage) {
        auto alloc = allocateGraphicsMemoryWithAlignment(allocationData);
        if (alloc) {
            alloc->setDefaultGmm(std::move(gmm));
        }
        return alloc;
    }

    const auto memoryPool = MemoryPool::systemCpuInaccessible;

    uint64_t gpuRange = acquireGpuRange(allocationData.imgInfo->size, allocationData.rootDeviceIndex, HeapIndex::heapStandard);

    auto &drm = this->getDrm(allocationData.rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();
    auto patIndex = drm.getPatIndex(*gmm, allocationData.type, CachePolicy::writeBack, MemoryPoolHelper::isSystemMemoryPool(memoryPool));
    auto &productHelper = drm.getRootDeviceEnvironment().getProductHelper();
    auto isCoherent = productHelper.isCoherentAllocation(patIndex);
    uint32_t handle = ioctlHelper->createGem(allocationData.imgInfo->size, static_cast<uint32_t>(allocationData.storageInfo.memoryBanks.to_ulong()), isCoherent);

    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(new (std::nothrow) BufferObject(allocationData.rootDeviceIndex, &drm, patIndex, handle, allocationData.imgInfo->size, maxOsContextCount));
    if (!bo) {
        return nullptr;
    }
    bo->setAddress(gpuRange);

    [[maybe_unused]] auto ret2 = bo->setTiling(ioctlHelper->getDrmParamValue(DrmParam::tilingY), static_cast<uint32_t>(allocationData.imgInfo->rowPitch));
    DEBUG_BREAK_IF(ret2 != true);

    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), nullptr, gpuRange, allocationData.imgInfo->size, memoryPool);
    allocation->setDefaultGmm(std::move(gmm));

    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuRange), allocationData.imgInfo->size);
    bo.release();
    return allocation;
}

DrmAllocation *DrmMemoryManager::allocateKmdMappedIsaIn32BitHeap(const AllocationData &allocationData, HeapIndex heapIndex) {
    DEBUG_BREAK_IF(!GraphicsAllocation::isKernelIsaAllocationType(allocationData.type));
    DEBUG_BREAK_IF(allocationData.hostPtr != nullptr);

    const auto allocationSize = alignUp(allocationData.size, MemoryConstants::pageSize);
    auto reservedSize = allocationSize;
    auto gfxPartition = getGfxPartition(allocationData.rootDeviceIndex);
    auto gpuVA = gfxPartition->heapAllocate(heapIndex, reservedSize);

    if (!gpuVA) {
        return nullptr;
    }

    const auto memoryPool = MemoryPool::system4KBPagesWith32BitGpuAddressing;
    auto &drm = getDrm(allocationData.rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();
    auto &productHelper = drm.getRootDeviceEnvironment().getProductHelper();
    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto storageInfo = allocationData.storageInfo;
    storageInfo.systemMemoryPlacement = true;

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(gmmHelper,
                                     nullptr,
                                     allocationSize,
                                     0u,
                                     CacheSettingsHelper::getGmmUsageTypeForCpuMappedKmdAllocation(allocationData.type, allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()),
                                     storageInfo,
                                     gmmRequirements);

    auto releaseGpuAddress = [&]() {
        gfxPartition->heapFree(heapIndex, gpuVA, reservedSize);
    };

    const auto patIndex = drm.getPatIndex(*gmm, allocationData.type, CachePolicy::writeBack, true /*isSystemMemory*/);
    // a non coherent pat index would make xe map the BO as write combined and slow down the ISA upload
    DEBUG_BREAK_IF(patIndex != CommonConstants::unsupportedPatIndex && productHelper.isCoherentAllocation(patIndex).value_or(true) == false);
    DEBUG_BREAK_IF(gmm->isCompressionEnabled());

    if (drm.getMemoryInfo() == nullptr) {
        releaseGpuAddress();
        return nullptr;
    }

    // without the hint a KMD allocation would be slower than a userptr, so fall back to it instead
    uint32_t handle = 0;
    auto ret = drm.getMemoryInfo()->createGemExtWithSingleRegion(systemMemoryBitfield, allocationSize, handle, patIndex, -1, allocationData.flags.isUSMHostAllocation,
                                                                 GemCreateExtHint::noCompression);
    if (ret != 0 || handle == 0u) {
        releaseGpuAddress();
        return nullptr;
    }
    const auto boType = getBOTypeFromPatIndex(patIndex, productHelper.isVmBindPatIndexProgrammingSupported());

    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(new (std::nothrow) BufferObject(allocationData.rootDeviceIndex, &drm, patIndex, handle, allocationSize, maxOsContextCount));
    if (!bo) {
        GemClose close{};
        close.handle = handle;
        ioctlHelper->ioctl(DrmIoctl::gemClose, &close);
        releaseGpuAddress();
        return nullptr;
    }

    bo->setAddress(gpuVA);
    bo->setBOType(boType);

    uint64_t offset = 0;
    const auto mmapOffsetWb = ioctlHelper->getDrmParamValue(DrmParam::mmapOffsetWb);
    if (!ioctlHelper->retrieveMmapOffsetForBufferObject(*bo, mmapOffsetWb, offset)) {
        releaseGpuAddress();
        return nullptr;
    }
    bo->setMmapOffset(offset);

    auto cpuPointer = ioctlHelper->mmapFunction(*this, nullptr, allocationSize, PROT_READ | PROT_WRITE, MAP_SHARED, drm.getFileDescriptor(), static_cast<off_t>(offset));
    DEBUG_BREAK_IF(cpuPointer == MAP_FAILED);
    if (cpuPointer == MAP_FAILED) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "mmap return of MAP_FAILED\n");
        releaseGpuAddress();
        return nullptr;
    }

    auto canonizedGpuAddress = gmmHelper->canonize(gpuVA);
    auto allocation = new (std::nothrow) DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), cpuPointer, canonizedGpuAddress, allocationSize, memoryPool);
    if (!allocation) {
        ioctlHelper->munmapFunction(*this, cpuPointer, allocationSize);
        releaseGpuAddress();
        return nullptr;
    }

    allocation->set32BitAllocation(true);
    allocation->setGpuBaseAddress(gmmHelper->canonize(gfxPartition->getHeapBase(heapIndex)));
    allocation->setMmapPtr(cpuPointer);
    allocation->setMmapSize(allocationSize);
    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuVA), reservedSize);
    allocation->setDefaultGmm(std::move(gmm));

    bo.release();
    return allocation;
}

GraphicsAllocation *DrmMemoryManager::allocate32BitGraphicsMemoryImpl(const AllocationData &allocationData) {
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHardwareInfo();
    auto allocatorToUse = heapAssigners[allocationData.rootDeviceIndex]->get32BitHeapIndex(allocationData.type, false, *hwInfo, allocationData.flags.use32BitFrontWindow);

    if (allocationData.hostPtr) {
        uintptr_t inputPtr = reinterpret_cast<uintptr_t>(allocationData.hostPtr);
        auto allocationSize = alignSizeWholePage(allocationData.hostPtr, allocationData.size);
        auto realAllocationSize = allocationSize;
        auto gfxPartition = getGfxPartition(allocationData.rootDeviceIndex);
        auto gpuVirtualAddress = gfxPartition->heapAllocate(allocatorToUse, realAllocationSize);
        if (!gpuVirtualAddress) {
            return nullptr;
        }
        auto alignedUserPointer = reinterpret_cast<uintptr_t>(alignDown(allocationData.hostPtr, MemoryConstants::pageSize));
        auto inputPointerOffset = inputPtr - alignedUserPointer;

        auto gmm = createUserptrGmm(allocationData.type, allocationSize, allocationData.rootDeviceIndex);
        std::unique_ptr<BufferObject, BufferObject::Deleter> bo(allocUserptr(alignedUserPointer, allocationSize, *gmm, allocationData.type, allocationData.rootDeviceIndex));
        if (!bo) {
            gfxPartition->heapFree(allocatorToUse, gpuVirtualAddress, realAllocationSize);
            return nullptr;
        }

        bo->setAddress(gpuVirtualAddress);
        auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
        auto canonizedGpuAddress = gmmHelper->canonize(ptrOffset(gpuVirtualAddress, inputPointerOffset));
        auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), const_cast<void *>(allocationData.hostPtr),
                                            canonizedGpuAddress,
                                            allocationSize, MemoryPool::system4KBPagesWith32BitGpuAddressing);
        allocation->setDefaultGmm(std::move(gmm));
        allocation->set32BitAllocation(true);
        allocation->setGpuBaseAddress(gmmHelper->canonize(gfxPartition->getHeapBase(allocatorToUse)));
        allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuVirtualAddress), realAllocationSize);
        bo.release();
        return allocation;
    }

    if (GraphicsAllocation::isKernelIsaAllocationType(allocationData.type)) {
        auto useKmdAllocationForIsa = getDrm(allocationData.rootDeviceIndex).getIoctlHelper()->useKmdAllocationForIsa();
        if (debugManager.flags.UseKmdAllocationForIsa.get() != -1) {
            useKmdAllocationForIsa = debugManager.flags.UseKmdAllocationForIsa.get() != 0;
        }
        if (useKmdAllocationForIsa) {
            if (auto allocation = allocateKmdMappedIsaIn32BitHeap(allocationData, allocatorToUse)) {
                return allocation;
            }
        }
    }

    size_t alignedAllocationSize = alignUp(allocationData.size, MemoryConstants::pageSize);
    auto allocationSize = alignedAllocationSize;
    auto gfxPartition = getGfxPartition(allocationData.rootDeviceIndex);
    auto gpuVA = gfxPartition->heapAllocate(allocatorToUse, allocationSize);

    if (!gpuVA) {
        return nullptr;
    }

    auto ptrAlloc = alignedMallocWrapper(alignedAllocationSize, getUserptrAlignment());

    if (!ptrAlloc) {
        gfxPartition->heapFree(allocatorToUse, gpuVA, allocationSize);
        return nullptr;
    }

    auto gmm = createUserptrGmm(allocationData.type, alignedAllocationSize, allocationData.rootDeviceIndex);
    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(allocUserptr(reinterpret_cast<uintptr_t>(ptrAlloc), alignedAllocationSize, *gmm, allocationData.type, allocationData.rootDeviceIndex));

    if (!bo) {
        alignedFreeWrapper(ptrAlloc);
        gfxPartition->heapFree(allocatorToUse, gpuVA, allocationSize);
        return nullptr;
    }

    bo->setAddress(gpuVA);
    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);

    auto canonizedGpuAddress = gmmHelper->canonize(gpuVA);
    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), ptrAlloc,
                                        canonizedGpuAddress, alignedAllocationSize,
                                        MemoryPool::system4KBPagesWith32BitGpuAddressing);

    allocation->setDefaultGmm(std::move(gmm));
    allocation->set32BitAllocation(true);
    allocation->setGpuBaseAddress(gmmHelper->canonize(gfxPartition->getHeapBase(allocatorToUse)));
    allocation->setDriverAllocatedCpuPtr(ptrAlloc);
    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuVA), allocationSize);
    bo.release();
    return allocation;
}

BufferObject *DrmMemoryManager::findAndReferenceSharedBufferObject(int boHandle, uint32_t rootDeviceIndex) {
    BufferObject *bo = nullptr;
    for (const auto &i : sharingBufferObjects) {
        if (i->getHandle() == boHandle && i->getRootDeviceIndex() == rootDeviceIndex) {
            bo = i;
            bo->reference();
            break;
        }
    }

    return bo;
}

GraphicsAllocation *DrmMemoryManager::createGraphicsAllocationFromMultipleSharedHandles(const std::vector<osHandle> &handles,
                                                                                        AllocationProperties &properties,
                                                                                        bool requireSpecificBitness,
                                                                                        bool isHostIpcAllocation,
                                                                                        bool reuseSharedAllocation,
                                                                                        void *mapPointer) {
    BufferObjects bos;
    std::vector<size_t> sizes;
    size_t totalSize = 0;
    uint64_t gpuRange = 0;

    std::unique_lock<std::mutex> lock(mtx);

    uint32_t i = 0;

    if (handles.size() != 1) {
        properties.multiStorageResource = true;
    }

    auto &drm = this->getDrm(properties.rootDeviceIndex);

    bool areBosSharedObjects = true;
    auto ioctlHelper = drm.getIoctlHelper();

    const auto memoryPool = MemoryPool::localMemory;
    const auto cachePolicy = properties.flags.uncacheable ? CachePolicy::uncached : CachePolicy::writeBack;

    // Per-handle physical offsets (range IPC import): the usable window of object j is [offset, boSize).
    // vm_bind carries offset/length so the mapped remainders pack contiguously. Legacy softpin can only
    // fold the offset into the reported base (as the single-handle path does), which stays contiguous
    // for a single object; several offset objects would pull unmapped prefixes in, so that is rejected.
    const auto &physicalOffsets = properties.physicalOffsets;
    const bool vmBindAvailable = drm.isVmBindAvailable();
    const bool legacyFold = !vmBindAvailable;
    auto offsetForHandle = [&physicalOffsets](uint32_t idx) -> uint64_t {
        return (idx < physicalOffsets.size()) ? physicalOffsets[idx] : 0u;
    };
    const uint64_t firstPhysicalOffset = offsetForHandle(0);
    bool anyPhysicalOffset = false;
    for (uint32_t idx = 0; idx < handles.size(); idx++) {
        anyPhysicalOffset = anyPhysicalOffset || (offsetForHandle(idx) != 0);
    }
    if (legacyFold && anyPhysicalOffset && handles.size() > 1) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "contiguous multi-object range with a non-zero physical offset requires vm_bind\n");
        return nullptr;
    }

    size_t totalBoSize = 0;
    uint32_t handleIndex = 0;
    // Only the BufferObject closes the GEM handle it was given, so bailing out mid-loop must release
    // the BOs built so far - and, separately, any handle not yet handed to one.
    auto releasePartiallyOpenedChunks = [&]() {
        lock.unlock();
        for (auto *createdBo : bos) {
            unreference(createdBo, createdBo && createdBo->peekIsReusableAllocation() ? false : true);
        }
        bos.clear();
    };
    for (auto handle : handles) {
        PrimeHandle openFd = {0, 0, 0};
        openFd.fileDescriptor = handle;

        auto ret = ioctlHelper->ioctl(DrmIoctl::primeFdToHandle, &openFd);

        if (ret != 0) {
            [[maybe_unused]] int err = errno;
            PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "ioctl(PRIME_FD_TO_HANDLE) failed with %d. errno=%d(%s)\n", ret, err, strerror(err));

            releasePartiallyOpenedChunks();
            return nullptr;
        }

        const uint64_t physicalOffset = offsetForHandle(handleIndex);

        auto boHandle = static_cast<int>(openFd.handle);
        BufferObject *bo = nullptr;
        if (reuseSharedAllocation) {
            bo = findAndReferenceSharedBufferObject(boHandle, properties.rootDeviceIndex);
        }

        size_t mappedSize = 0;
        if (bo == nullptr) {
            areBosSharedObjects = false;

            size_t size = SysCalls::lseek(handle, 0, SEEK_END);
            UNRECOVERABLE_IF(size == std::numeric_limits<size_t>::max());
            if (physicalOffset >= size) {
                GemClose close{};
                close.handle = openFd.handle;
                ioctlHelper->ioctl(DrmIoctl::gemClose, &close);
                releasePartiallyOpenedChunks();
                return nullptr;
            }
            mappedSize = size - static_cast<size_t>(physicalOffset);
            totalSize += mappedSize;
            totalBoSize += size;

            auto boHandleWrapper = reuseSharedAllocation ? BufferObjectHandleWrapper{boHandle, properties.rootDeviceIndex} : tryToGetBoHandleWrapperWithSharedOwnership(boHandle, properties.rootDeviceIndex);

            bo = new (std::nothrow) BufferObject(properties.rootDeviceIndex, &drm, CommonConstants::unsupportedPatIndex, std::move(boHandleWrapper), size, maxOsContextCount);
            i++;
        } else {
            mappedSize = bo->peekSize();
        }
        bos.push_back(bo);
        sizes.push_back(mappedSize);
        handleIndex++;
    }

    // Consumer sees the packed windows (totalSize); legacy additionally reserves the folded prefix.
    const size_t reportedSize = totalSize;
    size_t reserveSize = legacyFold ? totalBoSize : totalSize;

    if (mapPointer) {
        gpuRange = reinterpret_cast<uint64_t>(mapPointer);
    } else {
        auto gfxPartition = getGfxPartition(properties.rootDeviceIndex);
        auto prefer57bitAddressing = (gfxPartition->getHeapLimit(HeapIndex::heapExtended) > 0);
        auto heapIndex = prefer57bitAddressing ? HeapIndex::heapExtended : HeapIndex::heapStandard2MB;
        gpuRange = acquireGpuRange(reserveSize, properties.rootDeviceIndex, heapIndex);
    }

    if (reuseSharedAllocation) {
        lock.unlock();
    }

    AllocationData allocationData;
    properties.size = reportedSize;
    getAllocationData(allocationData, properties, nullptr, createStorageInfoFromProperties(properties));

    // Legacy fold reports the folded base; vm_bind (or no offset) sits at the reserved base.
    const uint64_t reportedGpuAddress = legacyFold ? (gpuRange + firstPhysicalOffset) : gpuRange;

    auto drmAllocation = new DrmAllocation(properties.rootDeviceIndex,
                                           handles.size(),
                                           properties.allocationType,
                                           bos,
                                           nullptr,
                                           reportedGpuAddress,
                                           reportedSize,
                                           memoryPool);
    drmAllocation->storageInfo = allocationData.storageInfo;
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex]->getGmmHelper();
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();
    const auto usageType = CacheSettingsHelper::getGmmUsageType(properties.allocationType, properties.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo());
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    gmmRequirements.overriderCpuCacheable = {true, !CacheSettingsHelper::isUncachedType(usageType)};
    for (i = 0u; i < handles.size(); i++) {
        auto bo = bos[i];
        StorageInfo limitedStorageInfo = allocationData.storageInfo;
        limitedStorageInfo.memoryBanks &= (1u << (i % handles.size()));

        drmAllocation->setGmm(std::make_unique<Gmm>(gmmHelper,
                                                    nullptr,
                                                    bo->peekSize(),
                                                    0u,
                                                    usageType,
                                                    allocationData.storageInfo,
                                                    gmmRequirements),
                              i);

        if (areBosSharedObjects == false) {
            if (!bo->peekIsReusableAllocation()) {
                bo->setPatIndex(drm.getPatIndex(*drmAllocation->getGmm(i), properties.allocationType, cachePolicy, MemoryPoolHelper::isSystemMemoryPool(memoryPool)));
            }
            const uint64_t physicalOffset = offsetForHandle(i);
            const size_t boSize = bo->peekSize();
            bo->setAddress(gpuRange);
            // Recorded in both modes, as for a single handle, so the mapped window of the object stays known.
            if (physicalOffset != 0) {
                bo->setPhysicalMemoryOffset(physicalOffset);
                bo->setVirtualMappingSize(sizes[i]);
            }
            if (legacyFold) {
                // Whole object softpinned; offset already folded into the reported base.
                gpuRange += boSize;
                bo->setUnmapSize(boSize);
            } else {
                // Pack by mapped remainder; the offset (if any) is bound by vm_bind (vmBind.offset/length).
                gpuRange += sizes[i];
                bo->setUnmapSize(sizes[i]);
            }
            pushSharedBufferObject(bo);
        }
        drmAllocation->getBufferObjectToModify(i) = bo;
    }

    if (!reuseSharedAllocation) {
        registerSharedBoHandleAllocation(drmAllocation);
    }

    return drmAllocation;
}

GraphicsAllocation *DrmMemoryManager::createHostAllocationFromMultipleSharedHandles(const std::vector<osHandle> &handles,
                                                                                    AllocationProperties &properties,
                                                                                    const std::vector<uint64_t> &physicalOffsets,
                                                                                    bool reuseSharedAllocation) {
    if (handles.empty()) {
        return nullptr;
    }

    auto &drm = this->getDrm(properties.rootDeviceIndex);
    // Host USM maps through the i915/xe mmap-offset token, which needs memory-info (booMmap) support.
    if (drm.getMemoryInfo() == nullptr) {
        return nullptr;
    }
    auto ioctlHelper = drm.getIoctlHelper();
    const auto memoryPool = MemoryPool::system4KBPages;
    const bool isSystemMemory = MemoryPoolHelper::isSystemMemoryPool(memoryPool);
    // Folding is safe here: the importer reserves the whole object extent itself, but only for one object.
    const bool relocateWindows = ioctlHelper->isMmapWindowRelocationSupported();
    const bool foldOffset = !relocateWindows;

    std::unique_lock<std::mutex> lock(mtx);

    struct HostChunk {
        size_t size;
        size_t mappedSize;
        uint64_t offset;
    };
    // Sizing needs only the dma-buf fds; PRIME_FD_TO_HANDLE is deferred to the BO loop below so that
    // opening a GEM handle and giving it an owner is one step, and no reject here can leak one.
    std::vector<HostChunk> chunks;
    chunks.reserve(handles.size());
    size_t totalMappedSize = 0;
    size_t totalBoSize = 0;
    bool anyOffset = false;
    for (uint32_t idx = 0; idx < handles.size(); idx++) {
        size_t size = SysCalls::lseek(handles[idx], 0, SEEK_END);
        if (size == std::numeric_limits<size_t>::max()) {
            return nullptr;
        }
        const uint64_t offset = (idx < physicalOffsets.size()) ? physicalOffsets[idx] : 0u;
        if (offset >= size) {
            return nullptr;
        }
        const size_t mappedSize = size - static_cast<size_t>(offset);
        totalMappedSize += mappedSize;
        totalBoSize += size;
        anyOffset = anyOffset || (offset != 0);
        chunks.push_back({size, mappedSize, offset});
    }

    if (foldOffset && anyOffset && handles.size() > 1) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "contiguous multi-object host range with a non-zero physical offset needs window relocation\n");
        return nullptr;
    }

    const size_t reportedSize = totalMappedSize;
    const size_t reserveSize = foldOffset ? totalBoSize : totalMappedSize;

    // Reserve one contiguous CPU VA for the whole range; host USM keeps GPU VA == CPU VA.
    void *cpuBase = this->mmapFunction(nullptr, reserveSize, PROT_NONE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (cpuBase == MAP_FAILED) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "mmap return of MAP_FAILED\n");
        return nullptr;
    }
    const uint64_t reportedGpuAddress = foldOffset ? (reinterpret_cast<uint64_t>(cpuBase) + chunks[0].offset) : reinterpret_cast<uint64_t>(cpuBase);

    BufferObjects bos;
    std::vector<std::unique_ptr<Gmm>> gmms;
    gmms.reserve(chunks.size());
    uint64_t runningAddress = reinterpret_cast<uint64_t>(cpuBase);
    bool failed = false;
    // Owns its GEM handle but was never pushed, so it is released with the pushed ones after unlocking.
    BufferObject *pendingBo = nullptr;
    for (uint32_t idx = 0; idx < chunks.size(); idx++) {
        auto &chunk = chunks[idx];

        PrimeHandle openFd{};
        openFd.fileDescriptor = handles[idx];
        if (ioctlHelper->ioctl(DrmIoctl::primeFdToHandle, &openFd) != 0) {
            [[maybe_unused]] int err = errno;
            PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "ioctl(PRIME_FD_TO_HANDLE) failed with errno=%d(%s)\n", err, strerror(err));
            failed = true;
            break;
        }
        const int boHandle = static_cast<int>(openFd.handle);

        auto gmm = drm.createBufferGmmIfPatIndexProgrammingSupported(properties.allocationType, CachePolicy::writeBack, isSystemMemory, chunk.size);
        auto patIndex = drm.getPatIndexIfPatIndexProgrammingSupported(gmm.get(), properties.allocationType, CachePolicy::writeBack, isSystemMemory);
        gmms.push_back(std::move(gmm));
        auto boHandleWrapper = reuseSharedAllocation ? BufferObjectHandleWrapper{boHandle, properties.rootDeviceIndex} : tryToGetBoHandleWrapperWithSharedOwnership(boHandle, properties.rootDeviceIndex);
        auto bo = new (std::nothrow) BufferObject(properties.rootDeviceIndex, &drm, patIndex, std::move(boHandleWrapper), chunk.size, maxOsContextCount);
        if (bo == nullptr) {
            GemClose close{};
            close.handle = openFd.handle;
            ioctlHelper->ioctl(DrmIoctl::gemClose, &close);
            failed = true;
            break;
        }
        bo->setAddress(runningAddress);

        const size_t mapSize = foldOffset ? chunk.size : chunk.mappedSize;
        const uint64_t windowOffset = foldOffset ? 0u : chunk.offset;
        if (!mapImportedHostMemoryForCpu(handles[idx], drm, *bo, addrToPtr(runningAddress), mapSize, windowOffset)) {
            pendingBo = bo;
            failed = true;
            break;
        }
        bo->setUnmapSize(mapSize);
        if (!foldOffset && chunk.offset != 0) {
            bo->setPhysicalMemoryOffset(chunk.offset);
            bo->setVirtualMappingSize(chunk.mappedSize);
        }
        pushSharedBufferObject(bo);
        bos.push_back(bo);
        runningAddress += mapSize;
    }

    if (failed) {
        // unreference() re-locks the non-recursive mtx for the already-pushed reusable BOs; release it first.
        lock.unlock();
        unreference(pendingBo, true);
        for (auto *bo : bos) {
            unreference(bo, true);
        }
        this->munmapFunction(cpuBase, reserveSize);
        return nullptr;
    }

    auto drmAllocation = new DrmAllocation(properties.rootDeviceIndex, bos.size(), AllocationType::bufferHostMemory, bos, addrToPtr(reportedGpuAddress), reportedGpuAddress, reportedSize, memoryPool);
    for (auto handleId = 0u; handleId < gmms.size(); handleId++) {
        drmAllocation->setGmm(std::move(gmms[handleId]), handleId);
    }
    drmAllocation->setCpuPtrAndGpuAddress(addrToPtr(reportedGpuAddress), reportedGpuAddress);
    drmAllocation->setMmapPtr(cpuBase);
    drmAllocation->setMmapSize(reserveSize);
    drmAllocation->setReservedAddressRange(cpuBase, reserveSize);
    drmAllocation->setUsmHostAllocation(true);
    drmAllocation->setShareableHostMemory(true);

    if (!reuseSharedAllocation) {
        registerSharedBoHandleAllocation(drmAllocation);
    }
    makeAllocationResidentIfNeeded(drmAllocation);

    return drmAllocation;
}

void DrmMemoryManager::registerIpcExportedAllocation(GraphicsAllocation *graphicsAllocation) {
    std::lock_guard lock{mtx};
    registerSharedBoHandleAllocation(static_cast<DrmAllocation *>(graphicsAllocation));
}

void DrmMemoryManager::registerSharedBoHandleAllocation(DrmAllocation *drmAllocation) {
    if (!drmAllocation) {
        return;
    }

    auto &bos = drmAllocation->getBOs();
    auto rootDeviceIndex = drmAllocation->getRootDeviceIndex();

    for (auto *bo : bos) {
        if (bo == nullptr) {
            continue;
        }

        auto foundHandleWrapperIt = sharedBoHandles.find(std::pair<int, uint32_t>(bo->getHandle(), rootDeviceIndex));
        if (foundHandleWrapperIt == std::end(sharedBoHandles)) {
            sharedBoHandles.insert({std::make_pair(bo->getHandle(), rootDeviceIndex), bo->acquireWeakOwnershipOfBoHandle()});
        } else {
            bo->markAsSharedBoHandle();
        }
    }
}

BufferObjectHandleWrapper DrmMemoryManager::tryToGetBoHandleWrapperWithSharedOwnership(int boHandle, uint32_t rootDeviceIndex) {
    auto foundHandleWrapperIt = sharedBoHandles.find(std::make_pair(boHandle, rootDeviceIndex));
    if (foundHandleWrapperIt == std::end(sharedBoHandles)) {
        return BufferObjectHandleWrapper{boHandle, rootDeviceIndex};
    }
    return foundHandleWrapperIt->second.acquireSharedOwnership();
}

void DrmMemoryManager::eraseSharedBoHandleWrapper(int boHandle, uint32_t rootDeviceIndex) {
    auto foundHandleWrapperIt = sharedBoHandles.find(std::make_pair(boHandle, rootDeviceIndex));
    if (foundHandleWrapperIt != std::end(sharedBoHandles)) {
        sharedBoHandles.erase(foundHandleWrapperIt);
    }
}

GraphicsAllocation *DrmMemoryManager::createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData,
                                                                               const AllocationProperties &properties,
                                                                               bool requireSpecificBitness,
                                                                               bool isHostIpcAllocation,
                                                                               bool reuseSharedAllocation,
                                                                               void *mapPointer) {
    if (isHostIpcAllocation) {
        return createUSMHostAllocationFromSharedHandle(osHandleData.handle, properties, nullptr, reuseSharedAllocation, true);
    }

    if (reuseSharedAllocation && osHandleData.physicalOffset != 0) {
        return nullptr;
    }

    std::unique_lock<std::mutex> lock(mtx);

    PrimeHandle openFd{};
    uint64_t gpuRange = 0;
    openFd.fileDescriptor = osHandleData.handle;

    auto &drm = this->getDrm(properties.rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();

    auto ret = ioctlHelper->ioctl(DrmIoctl::primeFdToHandle, &openFd);

    if (ret != 0) {
        [[maybe_unused]] int err = errno;
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "ioctl(PRIME_FD_TO_HANDLE) failed with %d. errno=%d(%s)\n", ret, err, strerror(err));

        return nullptr;
    }

    auto boHandle = static_cast<int>(openFd.handle);
    BufferObject *bo = nullptr;
    if (reuseSharedAllocation) {
        bo = findAndReferenceSharedBufferObject(boHandle, properties.rootDeviceIndex);
    }

    const auto memoryPool = MemoryPool::systemCpuInaccessible;

    std::unique_ptr<Gmm> gmm;
    size_t size = SysCalls::lseek(osHandleData.handle, 0, SEEK_END);
    const auto cachePolicy = properties.flags.uncacheable ? CachePolicy::uncached : CachePolicy::writeBack;
    if (properties.imgInfo) {
        GemGetTiling getTiling{};
        getTiling.handle = boHandle;
        ret = ioctlHelper->getGemTiling(&getTiling);

        if (ret) {
            if (getTiling.tilingMode == static_cast<uint32_t>(ioctlHelper->getDrmParamValue(DrmParam::tilingNone))) {
                properties.imgInfo->linearStorage = true;
            }
        }

        gmm = std::make_unique<Gmm>(executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex]->getGmmHelper(), *properties.imgInfo,
                                    createStorageInfoFromProperties(properties), properties.flags.preferCompressed);

        gmm->updateImgInfoAndDesc(*properties.imgInfo, 0, NEO::ImagePlane::noPlane);
        if (bo) {
            bo->setPatIndex(drm.getPatIndex(*gmm, properties.allocationType, cachePolicy, MemoryPoolHelper::isSystemMemoryPool(memoryPool)));
        }
    } else {
        auto gmmHelper = executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex]->getGmmHelper();
        GmmRequirements gmmRequirements{};
        gmmRequirements.preferCompressed = properties.flags.preferCompressed;
        if (!properties.flags.preferCompressed) {
            gmmRequirements.overriderCpuCacheable = {true, true};
        }
        gmm = std::make_unique<Gmm>(gmmHelper, nullptr,
                                    size, 0u, CacheSettingsHelper::getGmmUsageType(properties.allocationType, properties.flags.uncacheable, drm.getRootDeviceEnvironment().getHelper<ProductHelper>(), *gmmHelper->getHardwareInfo()), createStorageInfoFromProperties(properties), gmmRequirements);
    }

    // Address the consumer accesses and the size it may access from there. For a
    // plain import these are just the BO base and size; with a physical offset the
    // accessible window is the remainder of the BO starting at that offset.
    uint64_t reportedAddress = 0;
    size_t reportedSize = 0;

    if (bo == nullptr) {
        UNRECOVERABLE_IF(size == std::numeric_limits<size_t>::max());

        const uint64_t physicalOffset = osHandleData.physicalOffset;
        if (physicalOffset >= size) {
            return nullptr;
        }
        size_t mappedSize = size - static_cast<size_t>(physicalOffset);

        auto patIndex = drm.getPatIndex(*gmm, properties.allocationType, cachePolicy, MemoryPoolHelper::isSystemMemoryPool(memoryPool));
        auto boHandleWrapper = reuseSharedAllocation ? BufferObjectHandleWrapper{boHandle, properties.rootDeviceIndex} : tryToGetBoHandleWrapperWithSharedOwnership(boHandle, properties.rootDeviceIndex);

        bo = new (std::nothrow) BufferObject(properties.rootDeviceIndex, &drm, patIndex, std::move(boHandleWrapper), size, maxOsContextCount);

        if (!bo) {
            return nullptr;
        }

        auto getHeapIndex = [&] {
            auto gfxPartition = getGfxPartition(properties.rootDeviceIndex);
            auto prefer57bitAddressing = (gfxPartition->getHeapLimit(HeapIndex::heapExtended) > 0);
            if (prefer57bitAddressing) {
                return HeapIndex::heapExtended;
            }

            if (isLocalMemorySupported(properties.rootDeviceIndex)) {
                return HeapIndex::heapStandard2MB;
            }

            return HeapIndex::heapStandard;
        };

        const bool vmBindAvailable = drm.isVmBindAvailable();

        if (physicalOffset != 0) {
            // The offset/length are recorded on the BO; VM bind hands them to the
            // kernel so only the mapped remainder is bound. The legacy execbuffer
            // path has no per-bind offset, so the whole BO is placed and the offset
            // is folded into the returned address instead - byte `offset` of the BO
            // then resolves to the reported pointer. (Mirrors mapPhysicalDeviceMemoryToVirtualMemory.)
            bo->setPhysicalMemoryOffset(physicalOffset);
            bo->setVirtualMappingSize(mappedSize);
            if (vmBindAvailable) {
                gpuRange = mapPointer ? reinterpret_cast<uint64_t>(mapPointer) : acquireGpuRange(mappedSize, properties.rootDeviceIndex, getHeapIndex());
                bo->setAddress(gpuRange);
                bo->setUnmapSize(mappedSize);
                reportedAddress = gpuRange;
            } else {
                gpuRange = mapPointer ? reinterpret_cast<uint64_t>(mapPointer) : acquireGpuRange(size, properties.rootDeviceIndex, getHeapIndex());
                bo->setAddress(gpuRange);
                bo->setUnmapSize(size);
                reportedAddress = gpuRange + physicalOffset;
            }
            reportedSize = mappedSize;
        } else {
            gpuRange = mapPointer ? reinterpret_cast<uint64_t>(mapPointer) : acquireGpuRange(size, properties.rootDeviceIndex, getHeapIndex());
            bo->setAddress(gpuRange);
            bo->setUnmapSize(size);
            reportedAddress = bo->peekAddress();
            reportedSize = bo->peekSize();
        }

        PRINT_STRING(debugManager.flags.PrintBOCreateDestroyResult.get(), stdout,
                     "Created BO-%d range: %llx - %llx, size: %lld from PRIME_FD_TO_HANDLE\n",
                     bo->peekHandle(),
                     bo->peekAddress(),
                     ptrOffset(bo->peekAddress(), bo->peekSize()),
                     bo->peekSize());

        pushSharedBufferObject(bo);
    } else {
        reportedAddress = bo->peekAddress();
        reportedSize = bo->peekSize();
    }

    if (reuseSharedAllocation) {
        lock.unlock();
    }

    auto gmmHelper = getGmmHelper(properties.rootDeviceIndex);
    auto canonizedGpuAddress = gmmHelper->canonize(reportedAddress);
    auto drmAllocation = new DrmAllocation(properties.rootDeviceIndex, 1u /*num gmms*/, properties.allocationType, bo, reinterpret_cast<void *>(reportedAddress), reportedSize,
                                           osHandleData.handle, memoryPool, canonizedGpuAddress);

    drmAllocation->setDefaultGmm(std::move(gmm));
    this->makeAllocationResident(drmAllocation);

    if (!reuseSharedAllocation) {
        registerSharedBoHandleAllocation(drmAllocation);
    }

    return drmAllocation;
}

std::unique_ptr<MultiGraphicsAllocation> DrmMemoryManager::createMultiGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, std::span<const AllocationProperties> properties, bool reuseSharedAllocation) {
    if (properties.empty()) {
        return nullptr;
    }

    const auto maxRootDeviceIndex = std::ranges::max(properties | std::views::transform(&AllocationProperties::rootDeviceIndex));
    auto multiGraphicsAllocation = std::make_unique<MultiGraphicsAllocation>(maxRootDeviceIndex);

    for (const auto &propertiesForRootDevice : properties) {
        DEBUG_BREAK_IF(multiGraphicsAllocation->getGraphicsAllocation(propertiesForRootDevice.rootDeviceIndex) != nullptr);

        GraphicsAllocation *graphicsAllocation = nullptr;
        const int duplicateFd = SysCalls::dup(static_cast<int>(osHandleData.handle));

        if (duplicateFd >= 0) {
            OsHandleData duplicateHandleData = osHandleData;
            duplicateHandleData.handle = static_cast<osHandle>(duplicateFd);

            graphicsAllocation = createGraphicsAllocationFromSharedHandle(duplicateHandleData, propertiesForRootDevice, false, false, reuseSharedAllocation, nullptr);
            if (!graphicsAllocation) {
                SysCalls::close(duplicateFd);
            }
        }

        if (!graphicsAllocation) {
            for (auto createdAllocation : multiGraphicsAllocation->getGraphicsAllocations()) {
                freeGraphicsMemory(createdAllocation);
            }
            return nullptr;
        }

        multiGraphicsAllocation->addAllocation(graphicsAllocation);
    }

    return multiGraphicsAllocation;
}

void DrmMemoryManager::closeInternalHandle(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation) {
    if (graphicsAllocation) {
        DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);
        drmAllocation->clearInternalHandle(handleId);
    }
    [[maybe_unused]] auto status = this->closeFunction(static_cast<int>(handle));
    DEBUG_BREAK_IF(status != 0);
}

void DrmMemoryManager::closeSharedHandle(GraphicsAllocation *gfxAllocation) {
    DrmAllocation *drmAllocation = static_cast<DrmAllocation *>(gfxAllocation);
    if (drmAllocation->peekSharedHandle() != Sharing::nonSharedResource) {
        closeFunction(drmAllocation->peekSharedHandle());
        drmAllocation->setSharedHandle(Sharing::nonSharedResource);
    }
}

void DrmMemoryManager::addAllocationToHostPtrManager(GraphicsAllocation *gfxAllocation) {
    DrmAllocation *drmMemory = static_cast<DrmAllocation *>(gfxAllocation);

    FragmentStorage fragment = {};
    fragment.driverAllocation = true;
    fragment.fragmentCpuPointer = gfxAllocation->getUnderlyingBuffer();
    fragment.fragmentSize = alignUp(gfxAllocation->getUnderlyingBufferSize(), MemoryConstants::pageSize);

    auto osHandle = new OsHandleLinux();
    osHandle->bo = drmMemory->getBO();

    fragment.osInternalStorage = osHandle;
    hostPtrManager->storeFragment(gfxAllocation->getRootDeviceIndex(), fragment);
}

void DrmMemoryManager::removeAllocationFromHostPtrManager(GraphicsAllocation *gfxAllocation) {
    auto buffer = gfxAllocation->getUnderlyingBuffer();
    auto fragment = hostPtrManager->getFragment({buffer, gfxAllocation->getRootDeviceIndex()});
    if (fragment && fragment->driverAllocation) {
        OsHandle *osStorageToRelease = fragment->osInternalStorage;
        if (hostPtrManager->releaseHostPtr(gfxAllocation->getRootDeviceIndex(), buffer)) {
            delete osStorageToRelease;
        }
    }
}

void DrmMemoryManager::freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation) {
    freeGraphicsMemoryImpl(gfxAllocation, false);
}

void DrmMemoryManager::freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation, bool isImported) {
    if (debugManager.flags.DoNotFreeResources.get()) {
        return;
    }
    if (gfxAllocation->isView()) {
        DEBUG_BREAK_IF(true);
        return;
    }
    DrmAllocation *drmAlloc = static_cast<DrmAllocation *>(gfxAllocation);
    bool unregister = !isImported && !gfxAllocation->getIsImported() && Sharing::nonSharedResource == gfxAllocation->peekSharedHandle();
    if (isImported || gfxAllocation->getIsImported()) {
        std::lock_guard<std::mutex> lock(allocMutex);
        const auto &allocations = gfxAllocation->isAllocatedInLocalMemoryPool() ? localMemAllocs[gfxAllocation->getRootDeviceIndex()] : sysMemAllocs;
        unregister = std::find(allocations.begin(), allocations.end(), gfxAllocation) != allocations.end();
    }
    if (unregister) {
        this->unregisterAllocation(gfxAllocation);
    }
    drmAlloc->deferSharedBoUnbind();
    auto rootDeviceIndex = gfxAllocation->getRootDeviceIndex();
    for (auto &engine : getRegisteredEngines(rootDeviceIndex)) {
        std::unique_lock<CommandStreamReceiver::MutexType> lock;
        if (engine.osContext->isDirectSubmissionLightActive()) {
            lock = engine.commandStreamReceiver->obtainUniqueOwnership();
            engine.commandStreamReceiver->stopDirectSubmission(true, false);
            handleFenceCompletion(gfxAllocation);
        }

        auto memoryOperationsInterface = static_cast<DrmMemoryOperationsHandler *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get());
        memoryOperationsInterface->evictWithinOsContext(engine.osContext, *gfxAllocation);
    }

    auto ioctlHelper = getDrm(drmAlloc->getRootDeviceIndex()).getIoctlHelper();
    if (drmAlloc->getMmapPtr()) {
        ioctlHelper->munmapFunction(*this, drmAlloc->getMmapPtr(), drmAlloc->getMmapSize());
    }

    if (gfxAllocation->getFragmentCount()) {
        std::unique_lock<std::recursive_mutex> hostPtrManagerLock;
        if (debugManager.flags.EnableUsmHostPtrFragments.get() == 1) {
            hostPtrManagerLock = hostPtrManager->obtainOwnership();
            auto importRange = fragmentBackedImportRanges.find(std::make_pair(rootDeviceIndex, reinterpret_cast<uintptr_t>(gfxAllocation->getUnderlyingBuffer())));
            if (importRange != fragmentBackedImportRanges.end() && importRange->second.second == gfxAllocation) {
                fragmentBackedImportRanges.erase(importRange);
            }
        }
        cleanGraphicsMemoryCreatedFromHostPtr(gfxAllocation);
    } else {
        auto &bos = static_cast<DrmAllocation *>(gfxAllocation)->getBOs();
        for (auto bo : bos) {
            unreference(bo, bo && bo->peekIsReusableAllocation() ? false : true);
        }
        if (isImported == false) {
            closeSharedHandle(gfxAllocation);
        }
    }

    ioctlHelper->syncUserptrAlloc(*this, *gfxAllocation);
    ioctlHelper->releaseGpuRange(*this, gfxAllocation->getReservedAddressPtr(), gfxAllocation->getReservedAddressSize(), gfxAllocation->getRootDeviceIndex(), gfxAllocation->getAllocationType());
    alignedFreeWrapper(gfxAllocation->getDriverAllocatedCpuPtr());

    drmAlloc->freeRegisteredBOBindExtHandles(&getDrm(drmAlloc->getRootDeviceIndex()));

    delete gfxAllocation;
}

void DrmMemoryManager::handleFenceCompletion(GraphicsAllocation *allocation) {
    auto &drm = this->getDrm(allocation->getRootDeviceIndex());
    if (drm.isVmBindAvailable()) {
        if (drm.completionFenceSupport()) {
            waitOnCompletionFence(allocation);
        } else {
            waitForEnginesCompletion(*allocation);
        }
    } else {
        for (auto bo : static_cast<DrmAllocation *>(allocation)->getBOsForResidency(0u)) {
            bo->wait(-1);
        }
    }
}

GraphicsAllocation *DrmMemoryManager::createGraphicsAllocationFromExistingStorage(AllocationProperties &properties, void *ptr, MultiGraphicsAllocation &multiGraphicsAllocation) {
    auto defaultAlloc = multiGraphicsAllocation.getDefaultGraphicsAllocation();
    if (defaultAlloc && static_cast<DrmAllocation *>(defaultAlloc)->getMmapPtr()) {
        properties.size = defaultAlloc->getUnderlyingBufferSize();
        properties.gpuAddress = castToUint64(ptr);

        uint64_t internalHandle = 0;
        int ret = defaultAlloc->peekInternalHandle(this, internalHandle, nullptr);
        if (ret < 0) {
            return nullptr;
        }
        auto result = createUSMHostAllocationFromSharedHandle(static_cast<osHandle>(internalHandle), properties, ptr, true, true);
        static_cast<DrmAllocation *>(defaultAlloc)->clearInternalHandle(0u);
        return result;
    } else {
        return allocateGraphicsMemoryWithProperties(properties, ptr);
    }
}

/**
 * @brief Selects the root device that should create a host allocation shared by several root devices,
 * so that its system memory pages are taken from the NUMA node of the memory policy of the calling thread.
 * The first root device on the policy node is selected. If no root device is on that node, the root device
 * on the node with the smallest NUMA distance to it is selected.
 *
 * @param[in] rootDeviceIndices root devices that share the host allocation
 *
 * @return Index of the selected root device, or std::nullopt if no root device is selected.
 */
std::optional<uint32_t> DrmMemoryManager::getRootDeviceIndexClosestToPreferredNumaNode(const RootDeviceIndicesContainer &rootDeviceIndices) {
    if (rootDeviceIndices.size() < 2 ||
        debugManager.flags.EnableNumaAwareHostUsmPlacement.get() == 0 ||
        debugManager.flags.EnableHostAllocationMemPolicy.get()) {
        return std::nullopt;
    }
    std::call_once(this->numaAwarePlacementInitFlag, [this]() { this->initNumaAwarePlacement(); });
    if (!this->rootDevicesOnMultipleNumaNodes) {
        return std::nullopt;
    }

    const auto preferredNode = Linux::NumaLibrary::getSinglePreferredNode();
    if (!preferredNode) {
        return std::nullopt;
    }

    std::optional<uint32_t> closestRootDeviceIndex;
    int closestDistance = std::numeric_limits<int>::max();
    for (const auto rootDeviceIndex : rootDeviceIndices) {
        const auto deviceNode = getDrm(rootDeviceIndex).getNumaNode();
        if (deviceNode < 0) {
            continue;
        }
        const auto distance = (static_cast<uint32_t>(deviceNode) == *preferredNode) ? 0 : Linux::NumaLibrary::getDistance(*preferredNode, static_cast<uint32_t>(deviceNode));
        if (distance >= 0 && distance < closestDistance) {
            closestDistance = distance;
            closestRootDeviceIndex = rootDeviceIndex;
        }
    }
    return closestRootDeviceIndex;
}

void DrmMemoryManager::initNumaAwarePlacement() {
    std::optional<int> firstKnownNode;
    bool multipleNodes = false;
    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < executionEnvironment.rootDeviceEnvironments.size(); rootDeviceIndex++) {
        const auto deviceNode = getDrm(rootDeviceIndex).getNumaNode();
        if (deviceNode < 0) {
            continue;
        }
        if (!firstKnownNode) {
            firstKnownNode = deviceNode;
        }
        multipleNodes |= (*firstKnownNode != deviceNode);
    }
    this->rootDevicesOnMultipleNumaNodes = multipleNodes && (Linux::NumaLibrary::isLoaded() || Linux::NumaLibrary::init());
}

uint64_t DrmMemoryManager::getSystemSharedMemory(uint32_t rootDeviceIndex) {
    uint64_t hostMemorySize = MemoryConstants::pageSize * static_cast<uint64_t>(SysCalls::sysconf(_SC_PHYS_PAGES));

    uint64_t gpuMemorySize = 0u;

    [[maybe_unused]] auto ret = getDrm(rootDeviceIndex).queryGttSize(gpuMemorySize, false);
    DEBUG_BREAK_IF(ret != 0);

    auto memoryInfo = getDrm(rootDeviceIndex).getMemoryInfo();
    if (memoryInfo) {
        auto systemMemoryRegionSize = memoryInfo->getMemoryRegion(static_cast<uint32_t>(systemMemoryBitfield.to_ulong())).probedSize;
        gpuMemorySize = std::min(gpuMemorySize, systemMemoryRegionSize);
    }

    return std::min(hostMemorySize, gpuMemorySize);
}

double DrmMemoryManager::getPercentOfGlobalMemoryAvailable(uint32_t rootDeviceIndex) {
    if (isLocalMemorySupported(rootDeviceIndex)) {
        return getDrm(rootDeviceIndex).getIoctlHelper()->isLocalMemorySizeNetOfKmdReservations() ? 0.98 : 0.95;
    }
    return 0.94;
}

uint64_t DrmMemoryManager::getCurrentUsedLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) {
    auto memoryInfo = getDrm(rootDeviceIndex).getIoctlHelper()->createMemoryInfo();
    if (!memoryInfo) {
        return 0;
    }

    const auto hwInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    uint32_t subDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);
    constexpr uint32_t maxTiles = DeviceBitfield{}.size();
    subDevicesCount = std::min(subDevicesCount, maxTiles);

    uint64_t usedMemory = 0;
    uint32_t visitedRegionsMask = 0;
    const auto &localRegions = memoryInfo->getLocalMemoryRegions();
    for (uint32_t i = 0; i < subDevicesCount; i++) {
        const auto memoryBank = (1u << i);

        if (deviceBitfield & memoryBank) {
            auto regionIndex = memoryInfo->getLocalMemoryRegionIndex(memoryBank);
            if (regionIndex >= localRegions.size()) {
                regionIndex = static_cast<uint32_t>(localRegions.size() - 1);
            }
            const auto regionBit = (1u << regionIndex);
            if (visitedRegionsMask & regionBit) {
                continue;
            }
            visitedRegionsMask |= regionBit;
            usedMemory += localRegions[regionIndex].probedSize - localRegions[regionIndex].unallocatedSize;
        }
    }

    return usedMemory;
}

static uint64_t getDeferBackedSize(const GraphicsAllocation *allocation) {
    uint64_t deferBackedSize = 0u;
    for (const auto *bo : static_cast<const DrmAllocation *>(allocation)->getBOs()) {
        if (bo != nullptr && bo->isDeferBackingUsed()) {
            deferBackedSize += bo->peekSize();
        }
    }
    return deferBackedSize;
}

bool DrmMemoryManager::isMemoryBackingGuaranteed(const GraphicsAllocation &graphicsAllocation) const {
    return getDeferBackedSize(&graphicsAllocation) == 0u;
}

uint64_t DrmMemoryManager::getCurrentUsedSystemSharedMemorySize(uint32_t rootDeviceIndex) {
    uint64_t totalBytes = 0;
    uint64_t freeBytes = 0;

    if (!getSystemMemoryUsageFromProcMeminfo(totalBytes, freeBytes)) {
        return 0;
    }

    return totalBytes - freeBytes;
}

bool DrmMemoryManager::getSystemMemoryUsageFromProcMeminfo(uint64_t &totalBytes, uint64_t &freeBytes) {
    constexpr const char *procMemInfoPath = "/proc/meminfo";

    int fileDescriptor = SysCalls::open(procMemInfoPath, O_RDONLY);
    if (fileDescriptor < 0) {
        return false;
    }

    std::string content;
    std::array<char, 4096> buffer{};

    ssize_t bytesRead = 0;
    do {
        bytesRead = SysCalls::read(fileDescriptor, buffer.data(), buffer.size());
        if (bytesRead > 0) {
            content.append(buffer.data(), static_cast<size_t>(bytesRead));
        }
    } while (bytesRead > 0);

    SysCalls::close(fileDescriptor);

    if (content.empty()) {
        return false;
    }

    return parseMeminfo(content, totalBytes, freeBytes);
}

bool DrmMemoryManager::parseMeminfo(const std::string &content, uint64_t &totalBytes, uint64_t &freeBytes) {
    constexpr size_t memTotalPrefixLen = 9;      // "MemTotal:"
    constexpr size_t memAvailablePrefixLen = 13; // "MemAvailable:"
    constexpr size_t unitBufferSize = 8;

    bool foundTotal = false;
    bool foundFree = false;
    const char *contentPtr = content.c_str();

    size_t pos = 0;
    while (pos < content.length() && (!foundTotal || !foundFree)) {
        size_t lineEnd = content.find('\n', pos);
        if (lineEnd == std::string::npos) {
            // Handle last line without newline
            lineEnd = content.length();
        }

        const char *lineStart = contentPtr + pos;

        if (strncmp(lineStart, "MemTotal:", memTotalPrefixLen) == 0) {
            unsigned long long valueKb = 0;
            char unit[unitBufferSize] = {};
            if (sscanf(lineStart + memTotalPrefixLen, "%llu %7s", &valueKb, unit) == 2) {
                UNRECOVERABLE_IF(strcmp(unit, "kB") != 0);
                totalBytes = valueKb * 1024;
                foundTotal = true;
            }
        } else if (strncmp(lineStart, "MemAvailable:", memAvailablePrefixLen) == 0) {
            unsigned long long valueKb = 0;
            char unit[unitBufferSize] = {};
            if (sscanf(lineStart + memAvailablePrefixLen, "%llu %7s", &valueKb, unit) == 2) {
                UNRECOVERABLE_IF(strcmp(unit, "kB") != 0);
                freeBytes = valueKb * 1024;
                foundFree = true;
            }
        }

        pos = lineEnd + 1;
    }

    return foundTotal && foundFree;
}

namespace {
class AllocatedFragmentsReleaseGuard : NonCopyableAndNonMovableClass {
  public:
    AllocatedFragmentsReleaseGuard(OsHandleStorage &handleStorage, const uint32_t *fragmentIndexes, const uint32_t &fragmentsCount)
        : handleStorage(handleStorage), fragmentIndexes(fragmentIndexes), fragmentsCount(fragmentsCount) {}

    ~AllocatedFragmentsReleaseGuard() {
        if (this->released) {
            return;
        }
        for (uint32_t i = 0; i < this->fragmentsCount; i++) {
            this->handleStorage.fragmentStorageData[this->fragmentIndexes[i]].freeTheFragment = true;
        }
    }

    void release() {
        this->released = true;
    }

  private:
    OsHandleStorage &handleStorage;
    const uint32_t *fragmentIndexes;
    const uint32_t &fragmentsCount;
    bool released = false;
};

static_assert(NonCopyableAndNonMovable<AllocatedFragmentsReleaseGuard>);
} // namespace

AllocationStatus DrmMemoryManager::populateOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) {
    const bool usmHostPtrFragmentsEnabled = debugManager.flags.EnableUsmHostPtrFragments.get() == 1;
    BufferObject *allocatedBos[maxFragmentsCount];
    uint32_t numberOfBosAllocated = 0;
    uint32_t indexesOfAllocatedBos[maxFragmentsCount] = {};
    AllocatedFragmentsReleaseGuard allocatedFragmentsReleaseGuard(handleStorage, indexesOfAllocatedBos, numberOfBosAllocated);

    for (unsigned int i = 0; i < maxFragmentsCount; i++) {
        // If there is no fragment it means it already exists.
        if (!handleStorage.fragmentStorageData[i].osHandleStorage && handleStorage.fragmentStorageData[i].fragmentSize) {
            auto osHandle = new OsHandleLinux();

            handleStorage.fragmentStorageData[i].osHandleStorage = osHandle;

            const auto fragmentSize = handleStorage.fragmentStorageData[i].fragmentSize;
            const auto patIndex = this->queryTemporaryUserptrPatIndex(AllocationType::externalHostPtr, fragmentSize, rootDeviceIndex);
            osHandle->bo = this->allocUserptr(reinterpret_cast<uintptr_t>(handleStorage.fragmentStorageData[i].cpuPtr), fragmentSize, patIndex, rootDeviceIndex);
            if (!osHandle->bo) {
                handleStorage.fragmentStorageData[i].freeTheFragment = true;
                return AllocationStatus::Error;
            }
            if (usmHostPtrFragmentsEnabled && handleStorage.fragmentStorageData[i].partiallyCoveredByAllocation) {
                const auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex];
                const auto usageType = CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(*rootDeviceEnvironment.getHardwareInfo(), rootDeviceEnvironment.getReleaseHelper());
                overrideUserPtrPatIndex(getDrm(rootDeviceIndex), usageType, *osHandle->bo);
            }

            allocatedBos[numberOfBosAllocated] = osHandle->bo;
            indexesOfAllocatedBos[numberOfBosAllocated] = i;
            numberOfBosAllocated++;
        }
    }

    if (validateHostPtrMemory) {
        int result = pinBBs.at(rootDeviceIndex)->validateHostPtr(allocatedBos, numberOfBosAllocated, getDefaultOsContext(rootDeviceIndex), 0, getDefaultDrmContextId(rootDeviceIndex));

        if (result == EFAULT) {
            return AllocationStatus::InvalidHostPointer;
        } else if (result != 0) {
            return AllocationStatus::Error;
        }
    }

    for (uint32_t i = 0; i < numberOfBosAllocated; i++) {
        hostPtrManager->storeFragment(rootDeviceIndex, handleStorage.fragmentStorageData[indexesOfAllocatedBos[i]]);
    }
    allocatedFragmentsReleaseGuard.release();
    return AllocationStatus::Success;
}

void DrmMemoryManager::cleanOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) {
    for (unsigned int i = 0; i < maxFragmentsCount; i++) {
        if (handleStorage.fragmentStorageData[i].freeTheFragment) {
            auto osHandle = static_cast<OsHandleLinux *>(handleStorage.fragmentStorageData[i].osHandleStorage);
            if (osHandle->bo) {
                BufferObject *search = osHandle->bo;
                search->wait(-1);
                if (debugManager.flags.EnableUsmHostPtrFragments.get() == 1) {
                    for (auto &engine : getRegisteredEngines(rootDeviceIndex)) {
                        const auto &deviceBitfield = engine.osContext->getDeviceBitfield();
                        for (auto vmHandleId = 0u; vmHandleId < deviceBitfield.size(); vmHandleId++) {
                            if (deviceBitfield.test(vmHandleId)) {
                                search->unbind(engine.osContext, vmHandleId);
                            }
                        }
                    }
                }
                [[maybe_unused]] auto refCount = unreference(search, true);
                DEBUG_BREAK_IF(refCount != 1u);
            }
            delete handleStorage.fragmentStorageData[i].osHandleStorage;
            handleStorage.fragmentStorageData[i].osHandleStorage = nullptr;
        }
    }
}

bool DrmMemoryManager::setDomainCpu(GraphicsAllocation &graphicsAllocation, bool writeEnable) {
    DEBUG_BREAK_IF(writeEnable); // unsupported path (for CPU writes call SW_FINISH ioctl in unlockResource)

    auto bo = static_cast<DrmAllocation *>(&graphicsAllocation)->getBO();
    if (bo == nullptr) {
        return false;
    }

    auto &drm = this->getDrm(graphicsAllocation.getRootDeviceIndex());
    auto ioctlHelper = drm.getIoctlHelper();
    return ioctlHelper->setDomainCpu(bo->peekHandle(), writeEnable);
}

void *DrmMemoryManager::lockResourceImpl(GraphicsAllocation &graphicsAllocation) {
    auto cpuPtr = graphicsAllocation.getUnderlyingBuffer();
    if (cpuPtr != nullptr) {
        if (!isSharedSystemBackedAllocation(graphicsAllocation)) {
            [[maybe_unused]] auto success = setDomainCpu(graphicsAllocation, false);
            DEBUG_BREAK_IF(!success);
        }
        return cpuPtr;
    }

    makeAllocationResidentIfNeeded(&graphicsAllocation);

    auto bo = static_cast<DrmAllocation &>(graphicsAllocation).getBO();
    if (graphicsAllocation.getAllocationType() == AllocationType::writeCombined) {
        auto addr = lockBufferObject(bo);
        auto alignedAddr = alignUp(addr, MemoryConstants::pageSize64k);
        auto notUsedSize = ptrDiff(alignedAddr, addr);
        // call unmap to free the unaligned pages preceding the BO allocation and
        // adjust the pointer in the CPU mapping to the beginning of the BO allocation
        munmapFunction(addr, notUsedSize);
        bo->setLockedAddress(alignedAddr);
        return bo->peekLockedAddress();
    }

    return lockBufferObject(bo);
}

void DrmMemoryManager::unlockResourceImpl(GraphicsAllocation &graphicsAllocation) {
    return unlockBufferObject(static_cast<DrmAllocation &>(graphicsAllocation).getBO());
}

bool DrmMemoryManager::isCpuMappingCoherent(const GraphicsAllocation &graphicsAllocation) const {
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[graphicsAllocation.getRootDeviceIndex()]->getHelper<ProductHelper>();
    if (!productHelper.isL3FlushAfterPostSyncSupported()) {
        return true;
    }
    auto bo = static_cast<const DrmAllocation &>(graphicsAllocation).getBO();
    return bo != nullptr && productHelper.isCoherentAllocation(bo->peekPatIndex()).value_or(false);
}

bool DrmMemoryManager::isCachelineMisalignedHostMemoryMappable(uint32_t rootDeviceIndex) const {
    return !executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>().isL3FlushAfterPostSyncSupported();
}

int DrmMemoryManager::obtainFdFromHandle(int boHandle, uint32_t rootDeviceIndex) {
    auto &drm = this->getDrm(rootDeviceIndex);
    auto ioctlHelper = drm.getIoctlHelper();
    PrimeHandle openFd{};

    openFd.flags = ioctlHelper->getFlagsForPrimeHandleToFd();
    openFd.handle = boHandle;

    int ret = ioctlHelper->ioctl(DrmIoctl::primeHandleToFd, &openFd);
    if (ret < 0) {
        return -1;
    }

    return openFd.fileDescriptor;
}

int DrmMemoryManager::obtainDmaBufFd(GraphicsAllocation &graphicsAllocation) {
    auto boHandle = static_cast<DrmAllocation &>(graphicsAllocation).getBO()->peekHandle();
    return this->obtainFdFromHandle(boHandle, graphicsAllocation.getRootDeviceIndex());
}

OsContextLinux *DrmMemoryManager::getDefaultOsContext(uint32_t rootDeviceIndex) const {
    return static_cast<OsContextLinux *>(allRegisteredEngines.at(rootDeviceIndex)[defaultEngineIndex[rootDeviceIndex]].osContext);
}
uint32_t DrmMemoryManager::getDefaultDrmContextId(uint32_t rootDeviceIndex) const {
    auto osContextLinux = getDefaultOsContext(rootDeviceIndex);
    return osContextLinux->getDrmContextIds()[0];
}

size_t DrmMemoryManager::getUserptrAlignment() {
    auto alignment = MemoryConstants::allocationAlignment;

    if (debugManager.flags.ForceUserptrAlignment.get() != -1) {
        alignment = debugManager.flags.ForceUserptrAlignment.get() * MemoryConstants::kiloByte;
    }

    return alignment;
}

Drm &DrmMemoryManager::getDrm(uint32_t rootDeviceIndex) const {
    return *this->executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Drm>();
}

void DrmMemoryManager::makeAllocationResidentInDefaultContext(GraphicsAllocation *allocation) {
    auto rootDeviceIndex = allocation->getRootDeviceIndex();
    auto memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get();
    [[maybe_unused]] auto ret = memoryOperationsInterface->makeResidentWithinOsContext(getDefaultOsContext(rootDeviceIndex), std::span<NEO::GraphicsAllocation *>(&allocation, 1), false, false, true) == MemoryOperationsStatus::success;
    DEBUG_BREAK_IF(!ret);
}

bool DrmMemoryManager::evictFromRegisteredContexts(GraphicsAllocation &allocation) {
    auto rootDeviceIndex = allocation.getRootDeviceIndex();
    auto memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get();
    bool evicted = true;
    for (auto &engine : this->getRegisteredEngines(rootDeviceIndex)) {
        evicted &= (memoryOperationsInterface->evictWithinOsContext(engine.osContext, allocation) == MemoryOperationsStatus::success);
    }
    return evicted;
}

void DrmMemoryManager::makeAllocationResidentIfNeeded(GraphicsAllocation *allocation) {
    auto allocType = allocation->getAllocationType();
    if (GraphicsAllocation::isDebugSurfaceAllocationType(allocType) ||
        allocType == AllocationType::debugModuleArea || allocType == AllocationType::ringBuffer) {
        return;
    }

    // Use the defer-backing decision frozen on the BO at creation; re-evaluating pressure here can
    // diverge from how the GEM was actually created as used-local-memory drifts before the lock.
    auto bo = static_cast<DrmAllocation *>(allocation)->getBO();
    if (bo != nullptr && bo->isDeferBackingUsed()) {
        makeAllocationResidentInDefaultContext(allocation);
    }
}

bool DrmMemoryManager::isDeferBackingMemoryPressureReached(uint32_t rootDeviceIndex, size_t allocationSize, int32_t thresholdPercent) {
    if (rootDeviceIndex == CommonConstants::unspecifiedDeviceIndex) {
        return false;
    }

    // Max local memory is fixed and cached once during initialize() (cacheMaxLocalMemorySize),
    // so the allocation hot path only reads the value here.
    const uint64_t maxLocalMemory = cachedMaxLocalMemory[rootDeviceIndex];
    if (maxLocalMemory == 0u) {
        return false;
    }

    // Best-effort onset detector, not a hard limiter: usage is an unreserved snapshot so concurrent
    // allocations may pick immediate backing together; the sub-capacity threshold and KMD are the backstop.
    const uint64_t projectedLocalMemory = getUsedLocalMemorySize(rootDeviceIndex) + allocationSize;
    const bool pressureReached = (projectedLocalMemory * 100ull) >= (maxLocalMemory * static_cast<uint64_t>(thresholdPercent));

    if (debugManager.flags.PrintDeferBackingLogs.get()) {
        PRINT_STRING(true, stderr, "[DeferBackingPressure] used=%lluMB + req=%lluMB -> proj=%lluMB / max=%lluMB (%llu%%) threshold=%d%% -> deferBacking=%s\n",
                     static_cast<unsigned long long>(getUsedLocalMemorySize(rootDeviceIndex) / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(static_cast<uint64_t>(allocationSize) / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(projectedLocalMemory / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(maxLocalMemory / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(projectedLocalMemory * 100ull / maxLocalMemory),
                     thresholdPercent,
                     pressureReached ? "ON" : "off");
    }

    return pressureReached;
}

bool DrmMemoryManager::isDeferBackingHostMemoryPressureReached(size_t allocationSize, int32_t thresholdPercent) {
    uint64_t totalHostMemory = 0u;
    uint64_t availableHostMemory = 0u;
    if (!getSystemMemoryUsageFromProcMeminfo(totalHostMemory, availableHostMemory) || totalHostMemory == 0u) {
        return false;
    }

    // A defer-backed local memory BO can need a full-size system memory backing (e.g. on dma-buf export).
    const uint64_t usedHostMemory = totalHostMemory - std::min(availableHostMemory, totalHostMemory);
    const uint64_t projectedHostMemory = usedHostMemory + this->deferBackedLocalMemAllocsSize + allocationSize;
    const bool pressureReached = (projectedHostMemory * 100ull) >= (totalHostMemory * static_cast<uint64_t>(thresholdPercent));

    if (debugManager.flags.PrintDeferBackingLogs.get()) {
        PRINT_STRING(true, stderr, "[DeferBackingHostPressure] used=%lluMB + deferred=%lluMB + req=%lluMB -> proj=%lluMB / total=%lluMB (%llu%%) threshold=%d%% -> deferBacking=%s\n",
                     static_cast<unsigned long long>(usedHostMemory / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(this->deferBackedLocalMemAllocsSize / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(static_cast<uint64_t>(allocationSize) / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(projectedHostMemory / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(totalHostMemory / MemoryConstants::megaByte),
                     static_cast<unsigned long long>(projectedHostMemory * 100ull / totalHostMemory),
                     thresholdPercent,
                     pressureReached ? "off" : "ON");
    }

    return pressureReached;
}

uint32_t DrmMemoryManager::getRootDeviceIndex(const Drm *drm) {
    auto rootDeviceCount = this->executionEnvironment.rootDeviceEnvironments.size();

    for (auto rootDeviceIndex = 0u; rootDeviceIndex < rootDeviceCount; rootDeviceIndex++) {
        if (&getDrm(rootDeviceIndex) == drm) {
            return rootDeviceIndex;
        }
    }
    return CommonConstants::unspecifiedDeviceIndex;
}

size_t DrmMemoryManager::selectAlignmentAndHeap(size_t size, HeapIndex *heap) {
    return selectAlignmentAndHeap(0ull, size, heap);
}

size_t DrmMemoryManager::selectAlignmentAndHeap(const uint64_t requiredStartAddress, size_t size, HeapIndex *heap) {

    AlignmentSelector::CandidateAlignment alignmentBase = alignmentSelector.selectAlignment(size);
    *heap = alignmentBase.heap;
    size_t pageSizeAlignment = alignmentBase.alignment;

    // If the user provides a start address, we try to find the heap and page size alignment based on that address.
    if (requiredStartAddress != 0ull) {
        auto rootDeviceIndex = 0u;
        auto gfxPartition = getGfxPartition(rootDeviceIndex);
        if (gfxPartition->getHeapIndexAndPageSizeBasedOnAddress(requiredStartAddress, *heap, pageSizeAlignment)) {
            return pageSizeAlignment;
        }
    }

    // If all devices can support HEAP EXTENDED, then that heap is used.
    bool useExtendedHeap = true;
    auto rootDeviceCount = this->executionEnvironment.rootDeviceEnvironments.size();
    for (auto rootDeviceIndex = 0u; rootDeviceIndex < rootDeviceCount; rootDeviceIndex++) {
        auto gfxPartition = getGfxPartition(rootDeviceIndex);
        if (!(gfxPartition->getHeapLimit(HeapIndex::heapExtended) > 0)) {
            useExtendedHeap = false;
            break;
        }
    }

    if (useExtendedHeap) {
        auto alignSize = size >= 8 * MemoryConstants::gigaByte && Math::isPow2(size);
        if (debugManager.flags.UseHighAlignmentForHeapExtended.get() != -1) {
            alignSize = !!debugManager.flags.UseHighAlignmentForHeapExtended.get();
        }

        if (alignSize) {
            pageSizeAlignment = Math::prevPowerOfTwo(size);
        }

        *heap = HeapIndex::heapExtended;
    }

    return pageSizeAlignment;
}

size_t DrmMemoryManager::getVirtualMemoryGranularity(size_t size) {
    return MemoryConstants::pageSize64k;
}

AddressRange DrmMemoryManager::reserveGpuAddress(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex) {
    return reserveGpuAddressOnHeap(requiredStartAddress, size, rootDeviceIndices, reservedOnRootDeviceIndex, HeapIndex::heapStandard, MemoryConstants::pageSize64k);
}

AddressRange DrmMemoryManager::reserveGpuAddressOnHeap(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex, HeapIndex heap, size_t alignment) {
    uint64_t gpuVa = 0u;
    *reservedOnRootDeviceIndex = 0;

    for (auto rootDeviceIndex : rootDeviceIndices) {
        // bring back this heapExtended check and use the alignment otherwise dont use alignment
        if (heap == HeapIndex::heapExtended) {
            gpuVa = requiredStartAddress == 0 ? acquireGpuRangeWithCustomAlignment(size, rootDeviceIndex, heap, alignment) : acquireGpuRangeWithCustomAlignmentWithStartAddressHint(requiredStartAddress, size, rootDeviceIndex, heap, alignment);
        } else {
            gpuVa = requiredStartAddress == 0 ? acquireGpuRange(size, rootDeviceIndex, heap) : acquireGpuRangeWithStartAddressHint(requiredStartAddress, size, rootDeviceIndex, heap);
        }
        if (gpuVa != 0u) {
            *reservedOnRootDeviceIndex = rootDeviceIndex;
            break;
        }
    }

    return AddressRange{gpuVa, size};
}

void DrmMemoryManager::freeGpuAddress(AddressRange addressRange, uint32_t rootDeviceIndex) {
    releaseGpuRange(reinterpret_cast<void *>(addressRange.address), addressRange.size, rootDeviceIndex);
}

AddressRange DrmMemoryManager::reserveCpuAddress(const uint64_t requiredStartAddress, size_t size) {
    void *ptr = osMemory->osReserveCpuAddressRange(addrToPtr(requiredStartAddress), size, false);
    if (ptr == MAP_FAILED) {
        ptr = nullptr;
    }
    return {castToUint64(ptr), size};
}

void DrmMemoryManager::freeCpuAddress(AddressRange addressRange) {
    osMemory->osReleaseCpuAddressRange(addrToPtr(addressRange.address), addressRange.size);
}

std::unique_lock<std::mutex> DrmMemoryManager::acquireAllocLock() {
    return std::unique_lock<std::mutex>(this->allocMutex);
}

std::vector<GraphicsAllocation *> &DrmMemoryManager::getSysMemAllocs() {
    return this->sysMemAllocs;
}

std::vector<GraphicsAllocation *> &DrmMemoryManager::getLocalMemAllocs(uint32_t rootDeviceIndex) {
    return this->localMemAllocs[rootDeviceIndex];
}

bool DrmMemoryManager::makeAllocationResident(GraphicsAllocation *allocation) {
    auto rootDeviceIndex = allocation->getRootDeviceIndex();
    auto memoryOperationsInterface = static_cast<DrmMemoryOperationsHandler *>(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->memoryOperationsInterface.get());
    const auto &engines = this->getRegisteredEngines(rootDeviceIndex);
    for (const auto &engine : engines) {
        if (engine.osContext->isDirectSubmissionLightActive() &&
            allocation->getAllocationType() != AllocationType::ringBuffer &&
            allocation->getAllocationType() != AllocationType::semaphoreBuffer) {
            memoryOperationsInterface->makeResidentWithinOsContext(engine.osContext, std::span<NEO::GraphicsAllocation *>(&allocation, 1), false, false, true);
        }
    }

    if (debugManager.flags.MakeEachAllocationResident.get() == 1) {
        auto drmAllocation = static_cast<DrmAllocation *>(allocation);
        auto rootDeviceIndex = allocation->getRootDeviceIndex();
        for (uint32_t i = 0; getDrm(rootDeviceIndex).getVirtualMemoryAddressSpace(i) > 0u; i++) {
            if (drmAllocation->makeBOsResident(getDefaultOsContext(rootDeviceIndex), i, nullptr, true, false)) {
                return false;
            }
            getDrm(rootDeviceIndex).waitForBind(i);
        }
    }
    return true;
}

AllocationStatus DrmMemoryManager::registerSysMemAlloc(GraphicsAllocation *allocation) {
    if (!makeAllocationResident(allocation)) {
        return AllocationStatus::Error;
    }
    if (!allocation->isSharedPhysicalMemoryMapping()) {
        this->sysMemAllocsSize += allocation->getUnderlyingBufferSize();
    }
    std::lock_guard<std::mutex> lock(this->allocMutex);
    this->sysMemAllocs.push_back(allocation);
    return AllocationStatus::Success;
}

bool DrmMemoryManager::registerSysMemAllocIfConsumed(std::unique_ptr<DrmAllocation> &allocation, bool consumeFd) {
    if (consumeFd) {
        if (this->registerSysMemAlloc(allocation.get()) != AllocationStatus::Success) {
            allocation->setSharedHandle(std::numeric_limits<osHandle>::max());
            this->freeGraphicsMemory(allocation.release(), true);
            return false;
        }
    }
    return true;
}

AllocationStatus DrmMemoryManager::registerLocalMemAlloc(GraphicsAllocation *allocation, uint32_t rootDeviceIndex) {
    if (isSharedSystemBackedAllocation(*allocation)) {
        return registerSysMemAlloc(allocation);
    }
    if (!makeAllocationResident(allocation)) {
        return AllocationStatus::Error;
    }
    if (!static_cast<DrmAllocation *>(allocation)->isLocalMemoryReserved() && !allocation->isSharedPhysicalMemoryMapping()) {
        this->localMemAllocsSize[rootDeviceIndex] += allocation->getUnderlyingBufferSize();
    }
    this->deferBackedLocalMemAllocsSize += getDeferBackedSize(allocation);
    std::lock_guard<std::mutex> lock(this->allocMutex);
    this->localMemAllocs[rootDeviceIndex].push_back(allocation);
    return AllocationStatus::Success;
}

void DrmMemoryManager::unregisterAllocation(GraphicsAllocation *allocation) {
    if (!allocation->isSharedPhysicalMemoryMapping()) {
        if (allocation->isAllocatedInLocalMemoryPool()) {
            auto drmAllocation = static_cast<DrmAllocation *>(allocation);
            const auto localMemorySize = drmAllocation->isLocalMemoryReserved() ? getLocalMemoryReservationSize(*drmAllocation) : allocation->getUnderlyingBufferSize();
            DEBUG_BREAK_IF(localMemorySize > localMemAllocsSize[allocation->getRootDeviceIndex()]);
            localMemAllocsSize[allocation->getRootDeviceIndex()] -= localMemorySize;
        } else if (MemoryPool::memoryNull != allocation->getMemoryPool()) {
            DEBUG_BREAK_IF(allocation->getUnderlyingBufferSize() > sysMemAllocsSize);
            sysMemAllocsSize -= allocation->getUnderlyingBufferSize();
        }
    }
    std::lock_guard<std::mutex> lock(this->allocMutex);
    std::erase(sysMemAllocs, allocation);
    if (std::erase(localMemAllocs[allocation->getRootDeviceIndex()], allocation) > 0) {
        const auto deferBackedSize = getDeferBackedSize(allocation);
        DEBUG_BREAK_IF(deferBackedSize > this->deferBackedLocalMemAllocsSize);
        this->deferBackedLocalMemAllocsSize -= deferBackedSize;
    }
}

void DrmMemoryManager::registerAllocationInOs(GraphicsAllocation *allocation) {
    if (allocation) {
        auto drmAllocation = static_cast<DrmAllocation *>(allocation);
        auto drm = &getDrm(drmAllocation->getRootDeviceIndex());
        if (drm->getRootDeviceEnvironment().executionEnvironment.isDebuggingEnabled()) {
            drmAllocation->registerBOBindExtHandle(drm);
            if (isAllocationTypeToCapture(drmAllocation->getAllocationType())) {
                drmAllocation->markForCapture();
            }
        }
    }
}

std::unique_ptr<MemoryManager> DrmMemoryManager::create(ExecutionEnvironment &executionEnvironment) {
    bool validateHostPtr = true;

    if (debugManager.flags.EnableHostPtrValidation.get() != -1) {
        validateHostPtr = debugManager.flags.EnableHostPtrValidation.get();
    }

    return std::make_unique<DrmMemoryManager>(GemCloseWorkerMode::gemCloseWorkerActive,
                                              debugManager.flags.EnableForcePin.get(),
                                              validateHostPtr,
                                              executionEnvironment);
}

uint64_t DrmMemoryManager::getLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) {
    auto memoryInfo = getDrm(rootDeviceIndex).getMemoryInfo();
    if (!memoryInfo) {
        return 0;
    }
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    uint32_t subDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);

    auto ioctlHelper = getDrm(rootDeviceIndex).getIoctlHelper();
    return ioctlHelper->getLocalMemoryRegionsSize(memoryInfo, subDevicesCount, deviceBitfield);
}

void DrmMemoryManager::drainGemCloseWorker() const {
    if (this->peekGemCloseWorker()) {
        this->peekGemCloseWorker()->close(true);
    }
}

void DrmMemoryManager::disableForcePin() {
    this->forcePinEnabled = false;
}

bool DrmMemoryManager::copyMemoryToAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy) {
    if (graphicsAllocation->getUnderlyingBuffer() && (graphicsAllocation->storageInfo.getNumBanks() == 1 || GraphicsAllocation::isDebugSurfaceAllocationType(graphicsAllocation->getAllocationType()))) {
        return MemoryManager::copyMemoryToAllocation(graphicsAllocation, destinationOffset, memoryToCopy, sizeToCopy);
    }
    return copyMemoryToAllocationBanks(graphicsAllocation, destinationOffset, memoryToCopy, sizeToCopy, graphicsAllocation->storageInfo.memoryBanks);
}

template <typename Func>
bool DrmMemoryManager::processOverAllocationBanks(GraphicsAllocation *graphicsAllocation, DeviceBitfield handleMask, Func funcToProcess) {
    if (MemoryPoolHelper::isSystemMemoryPool(graphicsAllocation->getMemoryPool())) {
        return false;
    }
    auto drmAllocation = static_cast<DrmAllocation *>(graphicsAllocation);

    BufferObjects bufferObjectsToUse{};
    if (graphicsAllocation->storageInfo.memoryBanks.count() == 0) {
        bufferObjectsToUse.push_back(drmAllocation->getBOs()[0]);
    } else {
        int handleId = -1;
        for (auto bankId = 0u; bankId < graphicsAllocation->storageInfo.memoryBanks.size(); bankId++) {
            if (!graphicsAllocation->storageInfo.memoryBanks.test(bankId)) {
                continue;
            }

            handleId++;
            if (!handleMask.test(bankId)) {
                continue;
            }
            bufferObjectsToUse.push_back(drmAllocation->getBOs()[handleId]);
        }
    }
    for (auto bufferObject : bufferObjectsToUse) {
        auto ptr = lockBufferObject(bufferObject);
        if (!ptr) {
            return false;
        }
        funcToProcess(ptr);
        this->unlockBufferObject(bufferObject);
    }
    return true;
}

bool DrmMemoryManager::copyMemoryToAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy, DeviceBitfield handleMask) {

    return processOverAllocationBanks(graphicsAllocation, handleMask,
                                      [&](void *ptr) { memcpy_s(ptrOffset(ptr, destinationOffset), graphicsAllocation->getUnderlyingBufferSize() - destinationOffset, memoryToCopy, sizeToCopy); });
}

bool DrmMemoryManager::memsetAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet) {
    if (graphicsAllocation->getUnderlyingBuffer() && (graphicsAllocation->storageInfo.getNumBanks() == 1 || GraphicsAllocation::isDebugSurfaceAllocationType(graphicsAllocation->getAllocationType()))) {
        return MemoryManager::memsetAllocation(graphicsAllocation, destinationOffset, value, sizeToSet);
    }
    return memsetAllocationBanks(graphicsAllocation, destinationOffset, value, sizeToSet, graphicsAllocation->storageInfo.memoryBanks);
}

bool DrmMemoryManager::memsetAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet, DeviceBitfield handleMask) {
    return processOverAllocationBanks(graphicsAllocation, handleMask, [&](void *ptr) {
        memset(ptrOffset(ptr, destinationOffset), value, sizeToSet);
    });
}

void DrmMemoryManager::unlockBufferObject(BufferObject *bo) {
    if (bo == nullptr || bo->peekLockedAddress() == nullptr) {
        return;
    }

    releaseReservedCpuAddressRange(bo->peekLockedAddress(), bo->peekSize(), this->getRootDeviceIndex(bo->peekDrm()));

    [[maybe_unused]] auto ret = munmapFunction(bo->peekLockedAddress(), bo->peekSize());
    DEBUG_BREAK_IF(ret != 0);

    bo->setLockedAddress(nullptr);
}

void createColouredGmms(GmmHelper *gmmHelper, DrmAllocation &allocation, bool compression) {
    const StorageInfo &storageInfo = allocation.storageInfo;
    DEBUG_BREAK_IF(storageInfo.colouringPolicy == ColouringPolicy::deviceCountBased && storageInfo.colouringGranularity != MemoryConstants::pageSize64k);

    auto remainingSize = alignUp(allocation.getUnderlyingBufferSize(), storageInfo.colouringGranularity);
    auto handles = storageInfo.getNumBanks();
    auto banksCnt = storageInfo.getTotalBanksCnt();

    if (storageInfo.colouringPolicy == ColouringPolicy::chunkSizeBased) {
        handles = static_cast<uint32_t>(remainingSize / storageInfo.colouringGranularity);
        allocation.resizeGmms(handles);
    }
    /* This logic is to colour resource as equally as possible.
    Divide size by number of devices and align result up to 64kb page, then subtract it from whole size and allocate it on the first tile. First tile has it's chunk.
    In the following iteration divide rest of a size by remaining devices and again subtract it.
    Notice that if allocation size (in pages) is not divisible by 4 then remainder can be equal to 1,2,3 and by using this algorithm it can be spread efficiently.

    For example: 18 pages allocation and 4 devices. Page size is 64kb.
    Divide by 4 and align up to page size and result is 5 pages. After subtract, remaining size is 13 pages.
    Now divide 13 by 3 and align up - result is 5 pages. After subtract, remaining size is 8 pages.
    Divide 8 by 2 - result is 4 pages.
    In last iteration remaining 4 pages go to last tile.
    18 pages is coloured to (5, 5, 4, 4).

    It was tested and doesn't require any debug*/
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = compression;
    for (auto handleId = 0u; handleId < handles; handleId++) {
        auto currentSize = alignUp(remainingSize / (handles - handleId), storageInfo.colouringGranularity);
        remainingSize -= currentSize;
        StorageInfo limitedStorageInfo = storageInfo;
        limitedStorageInfo.memoryBanks &= (1u << (handleId % banksCnt));
        auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();
        allocation.setGmm(std::make_unique<Gmm>(gmmHelper,
                                                nullptr,
                                                currentSize,
                                                0u,
                                                CacheSettingsHelper::getGmmUsageType(allocation.getAllocationType(), false, productHelper, *gmmHelper->getHardwareInfo()),
                                                limitedStorageInfo,
                                                gmmRequirements),
                          handleId);
    }
}

void fillGmmsInAllocation(GmmHelper *gmmHelper, DrmAllocation *allocation) {
    auto alignedSize = alignUp(allocation->getUnderlyingBufferSize(), MemoryConstants::pageSize64k);
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;

    const StorageInfo &storageInfo = allocation->storageInfo;
    for (auto handleId = 0u; handleId < storageInfo.getNumBanks(); handleId++) {
        StorageInfo limitedStorageInfo = storageInfo;
        limitedStorageInfo.memoryBanks &= 1u << handleId;
        limitedStorageInfo.pageTablesVisibility &= 1u << handleId;
        allocation->setGmm(std::make_unique<Gmm>(gmmHelper, nullptr, alignedSize, 0u,
                                                 CacheSettingsHelper::getGmmUsageType(allocation->getAllocationType(), false, productHelper, *gmmHelper->getHardwareInfo()), limitedStorageInfo, gmmRequirements),
                           handleId);
    }
}

inline uint64_t getCanonizedHeapAllocationAddress(HeapIndex heap, GmmHelper *gmmHelper, GfxPartition *gfxPartition, size_t &sizeAllocated, size_t alignment, bool packed) {
    if (const size_t customAlignment = static_cast<size_t>(debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.get());
        customAlignment > 0) {
        alignment = customAlignment;
    }
    auto address = gfxPartition->heapAllocateWithCustomAlignment(heap, sizeAllocated, alignment);
    return gmmHelper->canonize(address);
}

AllocationStatus getGpuAddress(const AlignmentSelector &alignmentSelector, HeapAssigner &heapAssigner, const HardwareInfo &hwInfo,
                               GfxPartition *gfxPartition, const AllocationData &allocationData, size_t &sizeAllocated,
                               GmmHelper *gmmHelper, uint64_t &gpuAddress) {

    auto allocType = allocationData.type;

    switch (allocType) {
    case AllocationType::svmGpu:
        gpuAddress = reinterpret_cast<uint64_t>(allocationData.hostPtr);
        sizeAllocated = 0;
        break;
    case AllocationType::kernelIsa:
    case AllocationType::kernelIsaInternal:
    case AllocationType::internalHeap:
    case AllocationType::debugModuleArea: {
        size_t alignment = 0;
        if (gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>().is2MBLocalMemAlignmentEnabled()) {
            alignment = MemoryConstants::pageSize2M;
        }
        gpuAddress = getCanonizedHeapAllocationAddress(heapAssigner.get32BitHeapIndex(allocType, true, hwInfo, allocationData.flags.use32BitFrontWindow),
                                                       gmmHelper, gfxPartition, sizeAllocated, alignment, false);
        break;
    }
    case AllocationType::writeCombined:
        sizeAllocated = 0;
        break;
    default:
        if (heapAssigner.useExternal32BitHeap(allocType)) {
            auto heapIndex = allocationData.flags.use32BitFrontWindow ? HeapAssigner::mapExternalWindowIndex(HeapIndex::heapExternalDeviceMemory) : HeapIndex::heapExternalDeviceMemory;
            gpuAddress = gmmHelper->canonize(gfxPartition->heapAllocateWithCustomAlignment(heapIndex, sizeAllocated, std::max(allocationData.alignment, MemoryConstants::pageSize64k)));
            break;
        }

        AlignmentSelector::CandidateAlignment alignment = alignmentSelector.selectAlignment(sizeAllocated);
        if (gfxPartition->getHeapLimit(HeapIndex::heapExtended) > 0 && !allocationData.flags.resource48Bit) {
            auto alignSize = sizeAllocated >= 8 * MemoryConstants::gigaByte && Math::isPow2(sizeAllocated);
            if (debugManager.flags.UseHighAlignmentForHeapExtended.get() != -1) {
                alignSize = !!debugManager.flags.UseHighAlignmentForHeapExtended.get();
            }

            if (alignSize) {
                alignment.alignment = Math::prevPowerOfTwo(sizeAllocated);
            }

            alignment.heap = HeapIndex::heapExtended;
        }
        if (alignment.alignment < allocationData.alignment) {
            alignment.alignment = allocationData.alignment;
        }
        gpuAddress = gmmHelper->canonize(gfxPartition->heapAllocateWithCustomAlignment(alignment.heap, sizeAllocated, alignment.alignment));
        if (alignment.heap == HeapIndex::heapExtended) {
            gpuAddress = MemoryManager::adjustToggleBitFlagForGpuVa(allocationData.type, gpuAddress);
        }
        break;
    }

    if (allocType != NEO::AllocationType::writeCombined && gpuAddress == 0llu) {
        return AllocationStatus::Error;
    } else {
        return AllocationStatus::Success;
    }
}

inline std::unique_ptr<Gmm> DrmMemoryManager::makeGmmIfSingleHandle(const AllocationData &allocationData, size_t sizeAligned) {
    if (1 != allocationData.storageInfo.getNumBanks()) {
        return nullptr;
    }
    return this->makeGmm(allocationData, sizeAligned);
}

inline std::unique_ptr<Gmm> DrmMemoryManager::makeGmm(const AllocationData &allocationData, size_t sizeAligned) {
    auto gmmHelper = this->getGmmHelper(allocationData.rootDeviceIndex);
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = allocationData.flags.preferCompressed;

    if (productHelper.overrideAllocationCpuCacheable(allocationData)) {
        gmmRequirements.overriderCpuCacheable.enableOverride = true;
        gmmRequirements.overriderCpuCacheable.value = true;
    }

    return std::make_unique<Gmm>(gmmHelper,
                                 nullptr,
                                 sizeAligned,
                                 0u,
                                 CacheSettingsHelper::getGmmUsageType(allocationData.type, allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()),
                                 allocationData.storageInfo,
                                 gmmRequirements);
}

inline std::unique_ptr<DrmAllocation> DrmMemoryManager::makeDrmAllocation(const AllocationData &allocationData, std::unique_ptr<Gmm> gmm, uint64_t gpuAddress, size_t sizeAligned) {
    auto gmmHelper = this->getGmmHelper(allocationData.rootDeviceIndex);
    bool createSingleHandle = (1 == allocationData.storageInfo.getNumBanks());

    auto allocation = std::make_unique<DrmAllocation>(allocationData.rootDeviceIndex, allocationData.storageInfo.getNumBanks(),
                                                      allocationData.type, nullptr, nullptr, gmmHelper->canonize(gpuAddress),
                                                      sizeAligned, MemoryPool::localMemory);
    allocation->storageInfo = allocationData.storageInfo;

    if (createSingleHandle) {
        allocation->setDefaultGmm(std::move(gmm));
    } else if (allocationData.storageInfo.multiStorage) {
        createColouredGmms(gmmHelper, *allocation, allocationData.flags.preferCompressed);
    } else {
        fillGmmsInAllocation(gmmHelper, allocation.get());
    }

    allocation->setUncacheable(allocationData.flags.uncacheable);
    if (debugManager.flags.EnableHostAllocationMemPolicy.get()) {
        allocation->setUsmHostAllocation(allocationData.flags.isUSMHostAllocation);
    }

    return allocation;
}

GraphicsAllocation *DrmMemoryManager::allocatePhysicalLocalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) {

    size_t sizeAligned = alignUp(allocationData.size, MemoryConstants::pageSize64k);

    auto memoryBanks = static_cast<uint32_t>(allocationData.storageInfo.memoryBanks.to_ulong());
    if (!getDrm(allocationData.rootDeviceIndex).getIoctlHelper()->hasEnoughDeviceMemory(sizeAligned, memoryBanks)) {
        status = AllocationStatus::Error;
        return nullptr;
    }

    auto gmm = this->makeGmmIfSingleHandle(allocationData, sizeAligned);

    auto allocation = this->makeDrmAllocation(allocationData, std::move(gmm), 0u, sizeAligned);
    auto *drmAllocation = static_cast<DrmAllocation *>(allocation.get());

    if (!createDrmAllocation(&getDrm(allocationData.rootDeviceIndex), allocation.get(), 0u, maxOsContextCount, MemoryConstants::pageSize64k)) {
        status = AllocationStatus::Error;
        return nullptr;
    }
    if (!allocation->setCacheRegion(&getDrm(allocationData.rootDeviceIndex), static_cast<CacheRegion>(allocationData.cacheRegion))) {
        for (auto bo : drmAllocation->getBOs()) {
            delete bo;
        }
        status = AllocationStatus::Error;
        return nullptr;
    }

    // Shared ownership lets each virtual-address mapping hold its own BufferObjects over these
    // handles without the first one to be released closing them.
    {
        std::lock_guard lock{mtx};
        registerSharedBoHandleAllocation(drmAllocation);
    }

    status = AllocationStatus::Success;
    return allocation.release();
}

GraphicsAllocation *DrmMemoryManager::allocatePhysicalHostMemory(const AllocationData &allocationData, AllocationStatus &status) {
    const size_t alignedSize = alignUp<size_t>(allocationData.size, MemoryConstants::pageSize);

    auto gmm = this->makeGmm(allocationData, alignedSize);
    const bool deferBacking = this->getDrm(allocationData.rootDeviceIndex).getIoctlHelper()->isDeferBackingEnabledForAllocation(alignedSize, allocationData.type);
    std::unique_ptr<BufferObject, BufferObject::Deleter> bo(this->createBufferObjectInMemoryRegion(allocationData.rootDeviceIndex, *gmm,
                                                                                                   allocationData.type, 0u, alignedSize,
                                                                                                   0u, maxOsContextCount, -1, true, true, deferBacking));
    if (!bo) {
        return nullptr;
    }

    uint64_t offset = 0;
    auto ioctlHelper = this->getDrm(allocationData.rootDeviceIndex).getIoctlHelper();
    uint64_t mmapOffsetWb = ioctlHelper->getDrmParamValue(DrmParam::mmapOffsetWb);
    if (!ioctlHelper->retrieveMmapOffsetForBufferObject(*bo, mmapOffsetWb, offset)) {
        return nullptr;
    }
    bo->setMmapOffset(offset);

    auto allocation = std::make_unique<DrmAllocation>(allocationData.rootDeviceIndex, 1u, allocationData.type, bo.get(),
                                                      nullptr, 0u, alignedSize, MemoryPool::system4KBPages);
    allocation->setMmapPtr(nullptr);
    allocation->setMmapSize(0u);

    {
        std::lock_guard lock{mtx};
        registerSharedBoHandleAllocation(allocation.get());
    }

    bo.release();
    allocation->setDefaultGmm(std::move(gmm));
    allocation->setUsmHostAllocation(true);
    allocation->setShareableHostMemory(true);
    allocation->storageInfo = allocationData.storageInfo;
    status = AllocationStatus::Success;
    return allocation.release();
}

GraphicsAllocation *DrmMemoryManager::allocateGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status) {

    auto cleanupBeforeReturn = [self = this](const AllocationData &allocationData,
                                             GfxPartition *gfxPartition,
                                             DrmAllocation *drmAllocation,
                                             uint64_t &gpuAddress,
                                             size_t &sizeAllocated) {
        self->releaseLocalMemoryReservation(*drmAllocation);
        const bool evicted = self->evictFromRegisteredContexts(*drmAllocation);
        for (auto bo : drmAllocation->getBOs()) {
            delete bo;
        }
        // a range still mapped in the VM must not be reused
        if (evicted) {
            auto gmmHelper = self->getGmmHelper(allocationData.rootDeviceIndex);
            gfxPartition->freeGpuAddressRange(gmmHelper->decanonize(gpuAddress), sizeAllocated);
        }
    };

    status = AllocationStatus::RetryInNonDevicePool;
    if (!this->localMemorySupported[allocationData.rootDeviceIndex] ||
        allocationData.flags.useSystemMemory ||
        allocationData.type == AllocationType::sharedResourceCopy) {
        return nullptr;
    }

    if (allocationData.type == AllocationType::unifiedSharedMemory) {
        auto allocation = this->createSharedUnifiedMemoryAllocation(allocationData);
        status = allocation ? AllocationStatus::Success : AllocationStatus::Error;
        return allocation;
    }

    auto hwInfo = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHardwareInfo();

    std::unique_ptr<Gmm> gmm;
    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();

    size_t baseSize = 0u;
    if (allocationData.type == AllocationType::image) {
        allocationData.imgInfo->useLocalMemory = true;
        gmm = std::make_unique<Gmm>(gmmHelper, *allocationData.imgInfo,
                                    allocationData.storageInfo, allocationData.flags.preferCompressed);

        baseSize = allocationData.imgInfo->size;
    } else if (allocationData.type == AllocationType::writeCombined) {
        baseSize = alignUp(allocationData.size + MemoryConstants::pageSize64k, 2 * MemoryConstants::megaByte) + 2 * MemoryConstants::megaByte;
    } else {
        baseSize = allocationData.size;
    }

    size_t finalAlignment = MemoryConstants::pageSize64k;
    if (debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.get()) {
        finalAlignment = MemoryConstants::pageSize2M;
    } else if (productHelper.is2MBLocalMemAlignmentEnabled()) {
        finalAlignment = MemoryConstants::pageSize2M;
    }

    size_t sizeAligned = alignUp(baseSize, finalAlignment);

    if (allocationData.type != AllocationType::image) {
        gmm = this->makeGmmIfSingleHandle(allocationData, sizeAligned);
    }

    auto sizeAllocated = sizeAligned;
    auto gfxPartition = getGfxPartition(allocationData.rootDeviceIndex);
    uint64_t gpuAddress = 0lu;

    status = getGpuAddress(this->alignmentSelector, *this->heapAssigners[allocationData.rootDeviceIndex], *hwInfo, gfxPartition, allocationData, sizeAllocated, gmmHelper, gpuAddress);
    if (status == AllocationStatus::Error) {
        return nullptr;
    }

    auto allocation = makeDrmAllocation(allocationData, std::move(gmm), gpuAddress, sizeAligned);
    allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuAddress), sizeAllocated);
    auto *drmAllocation = static_cast<DrmAllocation *>(allocation.get());

    const bool localMemoryReservationRequired = isLocalOnlyAllocationMode() && allocationData.storageInfo.localOnlyRequired;
    if ((localMemoryReservationRequired && !reserveLocalMemory(*drmAllocation)) ||
        !createDrmAllocation(&getDrm(allocationData.rootDeviceIndex), allocation.get(), gpuAddress, maxOsContextCount, finalAlignment)) {
        releaseLocalMemoryReservation(*drmAllocation);
        gfxPartition->freeGpuAddressRange(gmmHelper->decanonize(gpuAddress), sizeAllocated);
        status = AllocationStatus::Error;
        return nullptr;
    }
    if (!allocation->setCacheRegion(&getDrm(allocationData.rootDeviceIndex), static_cast<CacheRegion>(allocationData.cacheRegion))) {
        cleanupBeforeReturn(allocationData, gfxPartition, drmAllocation, gpuAddress, sizeAllocated);
        status = AllocationStatus::Error;
        return nullptr;
    }
    if (allocationData.type == AllocationType::writeCombined) {
        auto cpuAddress = lockResource(allocation.get());
        if (!cpuAddress) {
            cleanupBeforeReturn(allocationData, gfxPartition, drmAllocation, gpuAddress, sizeAllocated);
            status = AllocationStatus::Error;
            return nullptr;
        }
        auto alignedCpuAddress = alignDown(cpuAddress, 2 * MemoryConstants::megaByte);
        auto offset = ptrDiff(cpuAddress, alignedCpuAddress);
        auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
        auto canonizedGpuAddress = gmmHelper->canonize(reinterpret_cast<uint64_t>(alignedCpuAddress));

        allocation->setAllocationOffset(offset);
        allocation->setCpuPtrAndGpuAddress(cpuAddress, canonizedGpuAddress);
        DEBUG_BREAK_IF(allocation->storageInfo.multiStorage);
        allocation->getBO()->setAddress(reinterpret_cast<uint64_t>(cpuAddress));
    }
    if (allocationData.flags.requiresCpuAccess) {
        auto cpuAddress = lockResource(allocation.get());
        if (!cpuAddress) {
            cleanupBeforeReturn(allocationData, gfxPartition, drmAllocation, gpuAddress, sizeAllocated);
            status = AllocationStatus::Error;
            return nullptr;
        }
        auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
        auto canonizedGpuAddress = gmmHelper->canonize(gpuAddress);
        allocation->setCpuPtrAndGpuAddress(cpuAddress, canonizedGpuAddress);
    }
    if (heapAssigners[allocationData.rootDeviceIndex]->useInternal32BitHeap(allocationData.type)) {
        allocation->setGpuBaseAddress(gmmHelper->canonize(getInternalHeapBaseAddress(allocationData.rootDeviceIndex, true)));
    } else if (heapAssigners[allocationData.rootDeviceIndex]->useExternal32BitHeap(allocationData.type)) {
        allocation->setGpuBaseAddress(gmmHelper->canonize(getExternalHeapBaseAddress(allocationData.rootDeviceIndex, true)));
    }

    status = AllocationStatus::Success;
    return allocation.release();
}

BufferObject *DrmMemoryManager::createBufferObjectInMemoryRegion(uint32_t rootDeviceIndex, const Gmm &gmm, AllocationType allocationType, uint64_t gpuAddress,
                                                                 size_t size, DeviceBitfield memoryBanks, size_t maxOsContextCount, int32_t pairHandle, bool isSystemMemoryPool, bool isUsmHostAllocation, bool deferBacking) {
    auto drm = &getDrm(rootDeviceIndex);
    auto memoryInfo = drm->getMemoryInfo();
    if (!memoryInfo) {
        return nullptr;
    }

    uint32_t handle = 0;
    int ret = 0;

    auto patIndex = drm->getPatIndex(gmm, allocationType, CachePolicy::writeBack, isSystemMemoryPool);

    if (memoryBanks.count() > 1) {
        ret = memoryInfo->createGemExtWithMultipleRegions(memoryBanks, size, handle, patIndex, isUsmHostAllocation, deferBacking);
    } else {
        ret = memoryInfo->createGemExtWithSingleRegion(memoryBanks, size, handle, patIndex, pairHandle, isUsmHostAllocation, GemCreateExtHint::none, deferBacking);
    }

    if (ret != 0) {
        return nullptr;
    }

    auto bo = new (std::nothrow) BufferObject(rootDeviceIndex, drm, patIndex, handle, size, maxOsContextCount);
    if (!bo) {
        return nullptr;
    }
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
    bo->setBOType(getBOTypeFromPatIndex(patIndex, productHelper.isVmBindPatIndexProgrammingSupported()));
    bo->setAddress(gpuAddress);
    bo->setDeferBackingUsed(deferBacking);

    return bo;
}

size_t DrmMemoryManager::getSizeOfChunk(size_t allocSize) {

    size_t chunkSize = MemoryConstants::chunkThreshold;
    size_t chunkMask = (~(MemoryConstants::chunkThreshold - 1));
    size_t numChunk = debugManager.flags.NumberOfBOChunks.get();
    size_t alignSize = alignUp(allocSize, MemoryConstants::pageSize64k);
    if (debugManager.flags.SetBOChunkingSize.get() != -1) {
        chunkSize = debugManager.flags.SetBOChunkingSize.get() & chunkMask;
        if (chunkSize == 0) {
            chunkSize = MemoryConstants::chunkThreshold;
        }
        numChunk = alignSize / chunkSize;
        if (numChunk < 2) {
            numChunk = 2;
        }
    }
    if (numChunk > 1) {
        chunkSize = (alignSize / numChunk) & chunkMask;
        if (chunkSize == 0) {
            chunkSize = MemoryConstants::chunkThreshold;
        }
        while ((alignSize % chunkSize) && ((alignSize / chunkSize) > 1)) {
            chunkSize += MemoryConstants::chunkThreshold;
        }
        while ((alignSize % chunkSize) && (chunkSize >= (2 * MemoryConstants::chunkThreshold))) {
            chunkSize -= MemoryConstants::chunkThreshold;
        }
    }
    return chunkSize;
}

bool DrmMemoryManager::checkAllocationForChunking(size_t allocSize, size_t minSize, bool subDeviceEnabled, bool debugDisabled, bool modeEnabled, bool bufferEnabled) {
    return ((allocSize >= minSize) && (allocSize >= (2 * MemoryConstants::chunkThreshold)) && ((allocSize % MemoryConstants::chunkThreshold) == 0) &&
            (((allocSize / MemoryConstants::chunkThreshold) % 2) == 0) && subDeviceEnabled && debugDisabled && modeEnabled && bufferEnabled);
}

void DrmMemoryManager::checkUnexpectedGpuPageFault() {
    for (auto &engineContainer : allRegisteredEngines) {
        for (auto &engine : engineContainer) {
            CommandStreamReceiver *csr = engine.commandStreamReceiver;
            Drm &drm = getDrm(csr->getRootDeviceIndex());
            drm.checkResetStatus(*engine.osContext);
        }
    }
}

bool DrmMemoryManager::createDrmChunkedAllocation(Drm *drm, DrmAllocation *allocation, uint64_t boAddress, size_t boSize, size_t maxOsContextCount) {
    auto &storageInfo = allocation->storageInfo;
    auto memoryInfo = drm->getMemoryInfo();
    uint32_t handle = 0;
    auto alignSize = alignUp(boSize, MemoryConstants::pageSize64k);
    uint32_t numOfChunks = static_cast<uint32_t>(alignSize / getSizeOfChunk(alignSize));

    auto patIndex = drm->getPatIndex(*allocation->getGmm(0u), allocation->getAllocationType(), CachePolicy::writeBack, !allocation->isAllocatedInLocalMemoryPool());
    int ret = memoryInfo->createGemExtWithMultipleRegions(storageInfo.memoryBanks, boSize, handle, patIndex, -1, true, numOfChunks, allocation->isUsmHostAllocation());
    if (ret != 0) {
        return false;
    }

    auto bo = new (std::nothrow) BufferObject(allocation->getRootDeviceIndex(), drm, patIndex, handle, boSize, maxOsContextCount);
    UNRECOVERABLE_IF(bo == nullptr);
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocation->getRootDeviceIndex()]->getHelper<ProductHelper>();
    bo->setBOType(getBOTypeFromPatIndex(patIndex, productHelper.isVmBindPatIndexProgrammingSupported()));
    bo->setAddress(boAddress);

    allocation->getBufferObjectToModify(0) = bo;

    bo->setChunked(true);

    storageInfo.isChunked = true;
    storageInfo.numOfChunks = numOfChunks;

    return true;
}

bool DrmMemoryManager::createDrmAllocation(Drm *drm, DrmAllocation *allocation, uint64_t gpuAddress, size_t maxOsContextCount, size_t preferredAlignment) {
    BufferObjects bos{};
    auto &storageInfo = allocation->storageInfo;
    auto boAddress = gpuAddress;
    auto currentBank = 0u;
    auto iterationOffset = 0u;
    auto banksCnt = storageInfo.getTotalBanksCnt();
    auto useKmdMigrationForBuffers = (AllocationType::buffer == allocation->getAllocationType() && (debugManager.flags.UseKmdMigrationForBuffers.get() > 0));

    auto handles = storageInfo.getNumBanks();
    size_t boTotalChunkSize = 0;

    if (checkAllocationForChunking(allocation->getUnderlyingBufferSize(), drm->getMinimalSizeForChunking(),
                                   (allocation->storageInfo.subDeviceBitfield.count() > 1),
                                   (!executionEnvironment.isDebuggingEnabled()), (drm->getChunkingMode() & chunkingModeDevice),
                                   (AllocationType::buffer == allocation->getAllocationType()))) {
        handles = 1;
        allocation->resizeBufferObjects(handles);
        bos.resize(handles);
        boTotalChunkSize = allocation->getUnderlyingBufferSize();
        allocation->setNumHandles(handles);
        return createDrmChunkedAllocation(drm, allocation, gpuAddress, boTotalChunkSize, maxOsContextCount);
    }

    if (storageInfo.colouringPolicy == ColouringPolicy::chunkSizeBased) {
        handles = allocation->getNumGmms();
        allocation->resizeBufferObjects(handles);
    }
    allocation->setNumHandles(handles);
    bos.resize(handles);

    auto getBoSize = [&](uint32_t handleId) {
        return alignUp(allocation->getGmm(handleId)->gmmResourceInfo->getSizeAllocation(), preferredAlignment);
    };
    size_t totalBoSize = 0;
    for (auto handleId = 0u; handleId < handles; handleId++) {
        totalBoSize += getBoSize(handleId);
    }
    const bool deferBacking = drm->getIoctlHelper()->isDeferBackingEnabledForAllocation(totalBoSize, allocation->getAllocationType());

    int32_t pairHandle = -1;
    for (auto handleId = 0u; handleId < handles; handleId++, currentBank++) {
        if (currentBank == banksCnt) {
            currentBank = 0;
            iterationOffset += banksCnt;
        }
        auto memoryBanks = static_cast<uint32_t>(storageInfo.memoryBanks.to_ulong());
        if (!useKmdMigrationForBuffers) {
            if (storageInfo.getNumBanks() > 1) {
                // check if we have this bank, if not move to next one
                // we may have holes in memoryBanks that we need to skip i.e. memoryBanks 1101 and 3 handle allocation
                while (!(memoryBanks & (1u << currentBank))) {
                    currentBank++;
                }
                memoryBanks &= 1u << currentBank;
            }
        }
        auto boSize = getBoSize(handleId);
        bos[handleId] = createBufferObjectInMemoryRegion(allocation->getRootDeviceIndex(), *allocation->getGmm(handleId), allocation->getAllocationType(), boAddress, boSize, memoryBanks, maxOsContextCount, pairHandle,
                                                         !allocation->isAllocatedInLocalMemoryPool(), allocation->isUsmHostAllocation(), deferBacking);
        if (nullptr == bos[handleId]) {
            return false;
        }
        allocation->getBufferObjectToModify(currentBank + iterationOffset) = bos[handleId];
        if (storageInfo.multiStorage) {
            boAddress += boSize;
        }

        // only support pairing of handles with PRELIM_I915_PARAM_SET_PAIR for implicit scaling scenarios, which
        // have 2 handles
        if (AllocationType::buffer == allocation->getAllocationType() && handles == 2 && drm->getSetPairAvailable()) {
            pairHandle = bos[handleId]->peekHandle();
        }
    }

    if (storageInfo.colouringPolicy == ColouringPolicy::mappingBased) {
        auto size = alignUp(allocation->getUnderlyingBufferSize(), storageInfo.colouringGranularity);
        auto chunks = static_cast<uint32_t>(size / storageInfo.colouringGranularity);
        auto granularity = storageInfo.colouringGranularity;

        for (uint32_t boHandle = 0; boHandle < handles; boHandle++) {
            bos[boHandle]->setColourWithBind();
            bos[boHandle]->setColourChunk(granularity);
            bos[boHandle]->reserveAddressVector(alignUp(chunks, handles) / handles);
        }

        auto boHandle = 0u;
        auto colourAddress = gpuAddress;
        for (auto chunk = 0u; chunk < chunks; chunk++) {
            if (boHandle == handles) {
                boHandle = 0u;
            }

            bos[boHandle]->addColouringAddress(colourAddress);
            colourAddress += granularity;

            boHandle++;
        }
    }

    return true;
}

BufferObject::BOType DrmMemoryManager::getBOTypeFromPatIndex(uint64_t patIndex, bool isPatIndexSupported) const {
    if (!isPatIndexSupported) {
        return BufferObject::BOType::legacy;
    }
    if (patIndex < 3) {
        return BufferObject::BOType::nonCoherent;
    } else {
        return BufferObject::BOType::coherent;
    }
}

bool DrmMemoryManager::allocationTypeForCompletionFence(AllocationType allocationType) {
    int32_t overrideAllowAllAllocations = debugManager.flags.UseDrmCompletionFenceForAllAllocations.get();
    bool allowAllAllocations = overrideAllowAllAllocations == -1 ? false : !!overrideAllowAllAllocations;
    if (allowAllAllocations) {
        return true;
    }
    if (allocationType == AllocationType::commandBuffer ||
        allocationType == AllocationType::deferredTasksList ||
        allocationType == AllocationType::ringBuffer ||
        allocationType == AllocationType::semaphoreBuffer ||
        allocationType == AllocationType::tagBuffer) {
        return true;
    }
    return false;
}

void DrmMemoryManager::waitOnCompletionFence(GraphicsAllocation *allocation) {
    auto allocationType = allocation->getAllocationType();
    if (allocationTypeForCompletionFence(allocationType)) {
        for (auto &engine : getRegisteredEngines(allocation->getRootDeviceIndex())) {
            OsContext *osContext = engine.osContext;
            CommandStreamReceiver *csr = engine.commandStreamReceiver;

            auto osContextId = osContext->getContextId();
            auto allocationTaskCount = csr->getCompletionValue(*allocation);
            uint64_t completionFenceAddress = csr->getCompletionAddress();
            if (completionFenceAddress == 0) {
                continue;
            }

            if (allocation->isUsedByOsContext(osContextId)) {
                Drm &drm = getDrm(csr->getRootDeviceIndex());
                drm.waitOnUserFences(static_cast<OsContextLinux &>(*osContext), completionFenceAddress, allocationTaskCount, csr->getActivePartitions(), -1,
                                     csr->getImmWritePostSyncWriteOffset(), false, NEO::InterruptId::notUsed, nullptr);
            }
        }
    } else {
        waitForEnginesCompletion(*allocation);
    }
}

DrmAllocation *DrmMemoryManager::createAllocWithAlignment(const AllocationData &allocationData, size_t size, size_t alignment, size_t alignedSize, uint64_t gpuAddress) {
    auto &drm = this->getDrm(allocationData.rootDeviceIndex);
    bool useBooMmap = drm.getMemoryInfo() && allocationData.useMmapObject;

    if (debugManager.flags.EnableBOMmapCreate.get() != -1) {
        useBooMmap = debugManager.flags.EnableBOMmapCreate.get();
    }

    if (useBooMmap) {
        const auto memoryPool = MemoryPool::system4KBPages;
        auto ioctlHelper = drm.getIoctlHelper();

        auto totalSizeToAlloc = alignedSize + alignment;
        uint64_t preferredAddress = 0;
        auto gfxPartition = getGfxPartition(allocationData.rootDeviceIndex);
        auto canAllocateInHeapExtended = debugManager.flags.AllocateHostAllocationsInHeapExtendedHost.get();
        if (canAllocateInHeapExtended && allocationData.flags.isUSMHostAllocation && gfxPartition->getHeapLimit(HeapIndex::heapExtendedHost) > 0u) {
            preferredAddress = ioctlHelper->acquireGpuRange(*this, totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type, HeapIndex::heapExtendedHost);
        }
        if (0 == preferredAddress) {
            preferredAddress = ioctlHelper->acquireGpuRange(*this, totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type, HeapIndex::totalHeaps);
        }

        auto cpuPointer = ioctlHelper->mmapFunction(*this, reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc, PROT_NONE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (castToUint64(cpuPointer) != preferredAddress) {
            ioctlHelper->releaseGpuRange(*this, reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type);
            preferredAddress = 0;
        }

        auto cpuBasePointer = cpuPointer;
        cpuPointer = alignUp(cpuPointer, alignment);

        auto pointerDiff = ptrDiff(cpuPointer, cpuBasePointer);
        auto releaseReservation = [&]() {
            ioctlHelper->releaseGpuRange(*this, reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type);
            ioctlHelper->munmapFunction(*this, cpuBasePointer, totalSizeToAlloc);
        };
        auto gmm = this->makeGmm(allocationData, alignedSize);
        const bool deferBacking = ioctlHelper->isDeferBackingEnabledForAllocation(alignedSize, allocationData.type);
        std::unique_ptr<BufferObject, BufferObject::Deleter> bo(this->createBufferObjectInMemoryRegion(allocationData.rootDeviceIndex, *gmm, allocationData.type,
                                                                                                       reinterpret_cast<uintptr_t>(cpuPointer), alignedSize, 0u, maxOsContextCount, -1,
                                                                                                       MemoryPoolHelper::isSystemMemoryPool(memoryPool), allocationData.flags.isUSMHostAllocation, deferBacking));

        if (!bo) {
            releaseReservation();
            return nullptr;
        }

        uint64_t offset = 0;
        uint64_t mmapOffsetWb = ioctlHelper->getDrmParamValue(DrmParam::mmapOffsetWb);
        if (!ioctlHelper->retrieveMmapOffsetForBufferObject(*bo, mmapOffsetWb, offset)) {
            releaseReservation();
            return nullptr;
        }

        obtainGpuAddress(allocationData, bo.get(), gpuAddress);

        auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
        auto canonizedGpuAddress = gmmHelper->canonize(bo->peekAddress());
        auto allocation = std::make_unique<DrmAllocation>(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, bo.get(), nullptr, canonizedGpuAddress, alignedSize, memoryPool);

        if (!allocation->setCacheRegion(&drm, static_cast<CacheRegion>(allocationData.cacheRegion))) {
            releaseReservation();
            return nullptr;
        }

        emitPinningRequest(bo.get(), allocationData);
        makeAllocationResidentIfNeeded(allocation.get());

        [[maybe_unused]] auto retPtr = ioctlHelper->mmapFunction(*this, cpuPointer, alignedSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, drm.getFileDescriptor(), static_cast<off_t>(offset));
        DEBUG_BREAK_IF(retPtr != cpuPointer);

        allocation->setCpuPtrAndGpuAddress(cpuPointer, canonizedGpuAddress);
        allocation->setMmapPtr(cpuPointer);
        allocation->setMmapSize(alignedSize);
        if (pointerDiff != 0) {
            ioctlHelper->registerMemoryToUnmap(*allocation.get(), cpuBasePointer, pointerDiff, this->munmapFunction);
        }
        [[maybe_unused]] int retCode = ioctlHelper->munmapFunction(*this, ptrOffset(cpuPointer, alignedSize), alignment - pointerDiff);
        DEBUG_BREAK_IF(retCode != 0);
        if (preferredAddress) {
            allocation->setReservedAddressRange(reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc);
        } else {
            allocation->setReservedAddressRange(reinterpret_cast<void *>(gpuAddress), alignedSize);
        }
        bo.release();
        allocation->setDefaultGmm(std::move(gmm));
        allocation->setShareableHostMemory(true);
        allocation->storageInfo = allocationData.storageInfo;
        return allocation.release();
    } else {
        return createAllocWithAlignmentFromUserptr(allocationData, size, alignment, alignedSize, gpuAddress);
    }
}

void *DrmMemoryManager::lockBufferObject(BufferObject *bo) {
    if (bo == nullptr) {
        return nullptr;
    }

    auto drm = bo->peekDrm();
    auto ioctlHelper = drm->getIoctlHelper();
    uint64_t mmapOffsetWc = ioctlHelper->getDrmParamValue(DrmParam::mmapOffsetWc);
    uint64_t offset = 0;
    if (!ioctlHelper->retrieveMmapOffsetForBufferObject(*bo, mmapOffsetWc, offset)) {
        return nullptr;
    }

    auto addr = mmapFunction(nullptr, bo->peekSize(), PROT_WRITE | PROT_READ, MAP_SHARED, drm->getFileDescriptor(), static_cast<off_t>(offset));
    DEBUG_BREAK_IF(addr == MAP_FAILED);

    if (addr == MAP_FAILED) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "mmap return of MAP_FAILED\n");
        return nullptr;
    }

    bo->setLockedAddress(addr);

    return bo->peekLockedAddress();
}

MemRegionsVec createMemoryRegionsForSharedAllocation(const HardwareInfo &hwInfo, MemoryInfo &memoryInfo, const AllocationData &allocationData, DeviceBitfield memoryBanks) {
    MemRegionsVec memRegions;

    if (allocationData.usmInitialPlacement == GraphicsAllocation::UsmInitialPlacement::CPU) {
        // System memory region
        auto regionClassAndInstance = memoryInfo.getMemoryRegionClassAndInstance(0u, hwInfo);
        memRegions.push_back(regionClassAndInstance);
    }

    // All local memory regions
    size_t currentBank = 0;
    size_t i = 0;

    while (i < memoryBanks.count()) {
        if (memoryBanks.test(currentBank)) {
            auto regionClassAndInstance = memoryInfo.getMemoryRegionClassAndInstance(1u << currentBank, hwInfo);
            memRegions.push_back(regionClassAndInstance);
            i++;
        }
        currentBank++;
    }

    if (allocationData.usmInitialPlacement == GraphicsAllocation::UsmInitialPlacement::GPU) {
        // System memory region
        auto regionClassAndInstance = memoryInfo.getMemoryRegionClassAndInstance(0u, hwInfo);
        memRegions.push_back(regionClassAndInstance);
    }

    return memRegions;
}

GraphicsAllocation *DrmMemoryManager::createSharedSystemBackedUnifiedMemoryAllocation(const AllocationData &allocationData) {
    const auto alignment = std::max(allocationData.alignment, MemoryConstants::pageSize2M);
    const auto alignedSize = alignUp(allocationData.size, MemoryConstants::pageSize2M);
    const auto mmapSize = alignedSize + alignment;

    auto ioctlHelper = this->getDrm(allocationData.rootDeviceIndex).getIoctlHelper();
    auto mmapPointer = ioctlHelper->mmapFunction(*this, nullptr, mmapSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mmapPointer == MAP_FAILED) {
        return nullptr;
    }
    auto cpuPointer = alignUp(mmapPointer, alignment);
    SysCalls::madviseHugePage(cpuPointer, alignedSize);

    // The CPU address mirror maps the range 1:1, and SVMAllocsManager inserts it under the CPU pointer but removes it under the GPU address.
    const auto gpuAddress = castToUint64(cpuPointer);
    auto allocation = new DrmAllocation(allocationData.rootDeviceIndex, 1u /*num gmms*/, allocationData.type, nullptr, cpuPointer, gpuAddress, allocationData.size, MemoryPool::system4KBPages);
    allocation->setMmapPtr(mmapPointer);
    allocation->setMmapSize(mmapSize);
    allocation->storageInfo = allocationData.storageInfo;

    if (allocationData.usmInitialPlacement == GraphicsAllocation::UsmInitialPlacement::GPU) {
        auto subDeviceIds = getSubDeviceIdsFromBitfield(allocationData.storageInfo.subDeviceBitfield);
        [[maybe_unused]] auto success = prefetchSharedSystemAlloc(cpuPointer, alignedSize, subDeviceIds, allocationData.rootDeviceIndex);
        DEBUG_BREAK_IF(!success);
    } else if (allocationData.usmInitialPlacement == GraphicsAllocation::UsmInitialPlacement::CPU) {
        SysCalls::madvisePopulateWrite(cpuPointer, alignedSize);
    }
    return allocation;
}

GraphicsAllocation *DrmMemoryManager::createSharedUnifiedMemoryAllocation(const AllocationData &allocationData) {
    auto &drm = this->getDrm(allocationData.rootDeviceIndex);
    // a peer device accesses a shared system backed allocation through its CPU address, so every root device must support it
    if (isSharedSystemAllocEnabledOnAllRootDevices()) {
        return createSharedSystemBackedUnifiedMemoryAllocation(allocationData);
    }

    auto ioctlHelper = drm.getIoctlHelper();

    const auto vmAdviseAttribute = ioctlHelper->getVmAdviseAtomicAttribute();
    if (vmAdviseAttribute.has_value() && vmAdviseAttribute.value() == 0) {
        return nullptr;
    }

    auto memoryInfo = drm.getMemoryInfo();
    const bool useBooMmap = memoryInfo && allocationData.useMmapObject;

    if (!useBooMmap) {
        return nullptr;
    }

    auto size = allocationData.size;
    auto alignment = allocationData.alignment;

    auto totalSizeToAlloc = size + alignment;

    uint64_t preferredAddress = 0;
    auto gfxPartition = getGfxPartition(allocationData.rootDeviceIndex);
    auto canAllocateInHeapExtended = debugManager.flags.AllocateSharedAllocationsInHeapExtendedHost.get();
    if (canAllocateInHeapExtended && gfxPartition->getHeapLimit(HeapIndex::heapExtendedHost) > 0u && !allocationData.flags.resource48Bit) {
        preferredAddress = ioctlHelper->acquireGpuRange(*this, totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type, HeapIndex::heapExtendedHost);
    }
    if (0 == preferredAddress) {
        preferredAddress = ioctlHelper->acquireGpuRange(*this, totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type, HeapIndex::totalHeaps);
    }

    auto cpuPointer = ioctlHelper->mmapFunction(*this, reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc, PROT_NONE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (castToUint64(cpuPointer) != preferredAddress) {
        ioctlHelper->releaseGpuRange(*this, reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type);
        preferredAddress = 0;
    }

    if (cpuPointer == MAP_FAILED) {
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "mmap return of MAP_FAILED\n");
        return nullptr;
    }

    auto cpuBasePointer = cpuPointer;
    cpuPointer = alignUp(cpuPointer, alignment);

    auto pHwInfo = drm.getRootDeviceEnvironment().getHardwareInfo();

    BufferObjects bos{};
    auto currentAddress = cpuPointer;
    auto remainingSize = size;
    auto alignSize = alignUp(remainingSize, MemoryConstants::pageSize64k);
    auto remainingMemoryBanks = allocationData.storageInfo.memoryBanks;
    auto numHandles = GraphicsAllocation::getNumHandlesForKmdSharedAllocation(allocationData.storageInfo.getNumBanks());
    // Evaluate the defer-backing decision once and reuse it for the gemCreate ioctl flag, the BO's
    // recorded state, the immediate bind, and the always-resident marking so they cannot diverge.
    const bool deferBacking = ioctlHelper->isDeferBackingEnabledForAllocation(size, allocationData.type);

    auto releaseResourcesOnFailure = [&]() {
        ioctlHelper->munmapFunction(*this, cpuBasePointer, totalSizeToAlloc);
        ioctlHelper->releaseGpuRange(*this, reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc, allocationData.rootDeviceIndex, allocationData.type);
        for (auto bo : bos) {
            this->unreference(bo, true);
        }
    };

    bool useChunking = false;
    uint32_t numOfChunks = 0;

    if (checkAllocationForChunking(alignSize, drm.getMinimalSizeForChunking(),
                                   true, (!executionEnvironment.isDebuggingEnabled()),
                                   (drm.getChunkingMode() & chunkingModeShared), true)) {
        numHandles = 1;
        useChunking = true;
        numOfChunks = static_cast<uint32_t>(alignSize / getSizeOfChunk(alignSize));
    }

    const auto memoryPool = MemoryPool::localMemory;
    const bool isSystemMemory = MemoryPoolHelper::isSystemMemoryPool(memoryPool);
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();
    std::vector<std::unique_ptr<Gmm>> gmms;
    for (auto handleId = 0u; handleId < numHandles; handleId++) {
        uint32_t handle = 0;

        auto currentSize = alignUp(remainingSize / (numHandles - handleId), MemoryConstants::pageSize64k);
        if (currentSize == 0) {
            break;
        }

        auto memoryInstance = Math::getMinLsbSet(static_cast<uint32_t>(remainingMemoryBanks.to_ulong()));
        auto memoryBanks = (debugManager.flags.KMDSupportForCrossTileMigrationPolicy.get() > 0 || useChunking) ? allocationData.storageInfo.memoryBanks : DeviceBitfield(1 << memoryInstance);
        auto memRegions = createMemoryRegionsForSharedAllocation(*pHwInfo, *memoryInfo, allocationData, memoryBanks);

        auto gmm = drm.createBufferGmm(allocationData.type, CachePolicy::writeBack, isSystemMemory, currentSize);
        auto patIndex = drm.getPatIndex(*gmm, allocationData.type, CachePolicy::writeBack, isSystemMemory);
        gmms.push_back(std::move(gmm));

        int ret = memoryInfo->createGemExt(memRegions, currentSize, handle, patIndex, {}, -1, useChunking, numOfChunks, allocationData.flags.isUSMHostAllocation, GemCreateExtHint::none, deferBacking);

        if (ret) {
            releaseResourcesOnFailure();
            return nullptr;
        }

        std::unique_ptr<BufferObject, BufferObject::Deleter> bo(new BufferObject(allocationData.rootDeviceIndex, &drm, patIndex, handle, currentSize, maxOsContextCount));

        if (vmAdviseAttribute.has_value() && !ioctlHelper->setVmBoAdvise(bo->peekHandle(), vmAdviseAttribute.value(), nullptr)) {
            releaseResourcesOnFailure();
            return nullptr;
        }

        uint64_t mmapOffsetWb = ioctlHelper->getDrmParamValue(DrmParam::mmapOffsetWb);
        uint64_t offset = 0;
        bo->setBOType(getBOTypeFromPatIndex(patIndex, productHelper.isVmBindPatIndexProgrammingSupported()));
        if (!ioctlHelper->retrieveMmapOffsetForBufferObject(*bo, mmapOffsetWb, offset)) {
            releaseResourcesOnFailure();
            return nullptr;
        }

        bo->setAddress(castToUint64(currentAddress));

        bo->setDeferBackingUsed(deferBacking);

        ioctlHelper->mmapFunction(*this, currentAddress, currentSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, drm.getFileDescriptor(), static_cast<off_t>(offset));

        bo->setChunked(useChunking);

        bos.push_back(bo.release());

        currentAddress = reinterpret_cast<void *>(castToUint64(currentAddress) + currentSize);
        remainingSize -= currentSize;
        remainingMemoryBanks.reset(memoryInstance);
    }

    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedGpuAddress = gmmHelper->canonize(reinterpret_cast<uintptr_t>(cpuPointer));
    auto allocation = std::make_unique<DrmAllocation>(allocationData.rootDeviceIndex, gmms.size(), allocationData.type, bos, cpuPointer, canonizedGpuAddress, size, memoryPool);
    for (auto handleId = 0u; handleId < gmms.size(); handleId++) {
        allocation->setGmm(std::move(gmms[handleId]), handleId);
    }
    allocation->setMmapPtr(cpuBasePointer);
    allocation->setMmapSize(totalSizeToAlloc);
    allocation->setReservedAddressRange(reinterpret_cast<void *>(preferredAddress), totalSizeToAlloc);
    allocation->storageInfo = allocationData.storageInfo;
    allocation->storageInfo.isChunked = useChunking;
    allocation->storageInfo.numOfChunks = numOfChunks;

    if (!allocation->setCacheRegion(&drm, static_cast<CacheRegion>(allocationData.cacheRegion))) {
        releaseResourcesOnFailure();
        return nullptr;
    }

    if (deferBacking) {
        auto osContext = this->getDefaultOsContext(allocationData.rootDeviceIndex);
        for (auto bo : bos) {
            bo->requireImmediateBinding(true);
            [[maybe_unused]] auto ret = bo->bind(osContext, 0, false);
            DEBUG_BREAK_IF(ret != 0);
        }
        allocation->updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, osContext->getContextId());
    }

    PreferredLocation preferredLocation = PreferredLocation::defaultLocation;
    if (NEO::debugManager.flags.CreateContextWithAccessCounters.get() > 0) {
        preferredLocation = PreferredLocation::none;
    }
    [[maybe_unused]] auto success = allocation->setPreferredLocation(&drm, preferredLocation);
    DEBUG_BREAK_IF(!success);

    if (allocationData.usmInitialPlacement == GraphicsAllocation::UsmInitialPlacement::GPU) {
        auto subDeviceIds = getSubDeviceIdsFromBitfield(allocationData.storageInfo.subDeviceBitfield);
        success = setMemPrefetch(allocation.get(), subDeviceIds, allocationData.rootDeviceIndex);
        DEBUG_BREAK_IF(!success);
    }

    return allocation.release();
}

bool DrmMemoryManager::mapImportedHostMemoryForCpu(osHandle handle, Drm &drm, BufferObject &bo, void *cpuPointer, size_t size, uint64_t objectOffset) {
    bool mapThroughDmaBuf = drm.getIoctlHelper()->isDmaBufMmapPreferredForImportedHostMemory();
    if (debugManager.flags.MapImportedHostMemoryThroughDmaBuf.get() != -1) {
        mapThroughDmaBuf = debugManager.flags.MapImportedHostMemoryThroughDmaBuf.get() == 1;
    }

    if (mapThroughDmaBuf) {
        // Map away from the reservation and move it in: a failed MAP_FIXED mmap would already have unmapped the reservation.
        auto dmaBufMapping = this->mmapFunction(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, static_cast<int>(handle), static_cast<off_t>(objectOffset));
        if (dmaBufMapping != MAP_FAILED) {
            if (this->mremapFixedFunction(dmaBufMapping, size, cpuPointer) == cpuPointer) {
                return true;
            }
            this->munmapFunction(dmaBufMapping, size);
        }
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "mmap of dma-buf fd %d failed, mapping through device mmap offset\n", static_cast<int>(handle));
    }

    auto ioctlHelper = drm.getIoctlHelper();
    uint64_t mmapOffset = 0;
    if (!ioctlHelper->retrieveMmapOffsetForBufferObject(bo, ioctlHelper->getDrmParamValue(DrmParam::mmapOffsetWb), mmapOffset)) {
        return false;
    }

    void *retPtr = nullptr;
    if (objectOffset != 0u) {
        const size_t wholeSize = static_cast<size_t>(objectOffset) + size;
        auto wholeObject = this->mmapFunction(nullptr, wholeSize, PROT_READ | PROT_WRITE, MAP_SHARED, drm.getFileDescriptor(), static_cast<off_t>(mmapOffset));
        if (wholeObject != MAP_FAILED) {
            retPtr = this->mremapFixedFunction(ptrOffset(wholeObject, static_cast<size_t>(objectOffset)), size, cpuPointer);
            this->munmapFunction(wholeObject, (retPtr == cpuPointer) ? static_cast<size_t>(objectOffset) : wholeSize);
        }
    } else {
        retPtr = this->mmapFunction(cpuPointer, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, drm.getFileDescriptor(), static_cast<off_t>(mmapOffset));
    }
    if (retPtr == cpuPointer) {
        return true;
    }
    PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "mmap of imported host memory through device mmap offset failed\n");
    return false;
}

DrmAllocation *DrmMemoryManager::createUSMHostAllocationFromSharedHandle(osHandle handle,
                                                                         const AllocationProperties &properties,
                                                                         void *mappedPtr,
                                                                         bool reuseSharedAllocation,
                                                                         bool consumeFd) {
    PrimeHandle openFd{};
    openFd.fileDescriptor = handle;

    auto memoryPool = MemoryPool::systemCpuInaccessible;

    auto &drm = this->getDrm(properties.rootDeviceIndex);
    auto createGmm = [&](size_t size) {
        return drm.createBufferGmmIfPatIndexProgrammingSupported(properties.allocationType, CachePolicy::writeBack, true /*isSystemMemory*/, size);
    };
    auto queryPatIndex = [&](Gmm *gmm) {
        return drm.getPatIndexIfPatIndexProgrammingSupported(gmm, properties.allocationType, CachePolicy::writeBack, true /*isSystemMemory*/);
    };
    auto ioctlHelper = drm.getIoctlHelper();

    auto ret = ioctlHelper->ioctl(DrmIoctl::primeFdToHandle, &openFd);
    if (ret != 0) {
        int err = drm.getErrno();

        CREATE_DEBUG_STRING(str, "ioctl(PRIME_FD_TO_HANDLE) failed with %d. errno=%d(%s)\n", ret, err, strerror(err));
        drm.getRootDeviceEnvironment().executionEnvironment.setErrorDescription(std::string(str.get()));
        PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, str.get());
        DEBUG_BREAK_IF(true);

        if (consumeFd) {
            SysCalls::close(handle);
        }

        return nullptr;
    }

    if (mappedPtr) {
        if (consumeFd) {
            SysCalls::close(handle);
        }
        auto gmm = createGmm(properties.size);
        auto bo = new BufferObject(properties.rootDeviceIndex, &drm, queryPatIndex(gmm.get()), openFd.handle, properties.size, maxOsContextCount);
        bo->setAddress(properties.gpuAddress);
        bo->setAsReadOnly(properties.flags.readOnly);

        auto gmmHelper = getGmmHelper(properties.rootDeviceIndex);
        auto canonizedGpuAddress = gmmHelper->canonize(castToUint64(reinterpret_cast<void *>(bo->peekAddress())));
        auto allocation = new DrmAllocation(properties.rootDeviceIndex, 1u /*num gmms*/, properties.allocationType, bo, reinterpret_cast<void *>(bo->peekAddress()), bo->peekSize(),
                                            consumeFd ? Sharing::nonSharedResource : handle, memoryPool, canonizedGpuAddress);
        allocation->setImportedMmapPtr(mappedPtr);
        if (consumeFd) {
            if (this->registerSysMemAlloc(allocation) != AllocationStatus::Success) {
                unreference(bo, true);
                delete allocation;
                return nullptr;
            }
        }
        allocation->setDefaultGmm(std::move(gmm));
        return allocation;
    }

    auto boHandle = static_cast<int>(openFd.handle);
    auto boHandleWrapper = reuseSharedAllocation ? BufferObjectHandleWrapper{boHandle, properties.rootDeviceIndex} : tryToGetBoHandleWrapperWithSharedOwnership(boHandle, properties.rootDeviceIndex);

    const bool useBooMmap = drm.getMemoryInfo() && properties.useMmapObject;
    if (!useBooMmap) {
        if (consumeFd) {
            SysCalls::close(handle);
        }
        auto gmm = createGmm(properties.size);
        auto bo = new BufferObject(properties.rootDeviceIndex, &drm, queryPatIndex(gmm.get()), std::move(boHandleWrapper), properties.size, maxOsContextCount);
        bo->setAddress(properties.gpuAddress);

        auto gmmHelper = getGmmHelper(properties.rootDeviceIndex);
        auto canonizedGpuAddress = gmmHelper->canonize(castToUint64(reinterpret_cast<void *>(bo->peekAddress())));
        auto drmAllocation = std::make_unique<DrmAllocation>(properties.rootDeviceIndex,
                                                             1u /*num gmms*/,
                                                             properties.allocationType,
                                                             bo,
                                                             reinterpret_cast<void *>(bo->peekAddress()),
                                                             bo->peekSize(),
                                                             consumeFd ? Sharing::nonSharedResource : handle,
                                                             memoryPool,
                                                             canonizedGpuAddress);
        drmAllocation->setDefaultGmm(std::move(gmm));
        if (!reuseSharedAllocation) {
            registerSharedBoHandleAllocation(drmAllocation.get());
        }
        if (!registerSysMemAllocIfConsumed(drmAllocation, consumeFd)) {
            return nullptr;
        }
        return drmAllocation.release();
    }

    BufferObject *bo = nullptr;
    if (reuseSharedAllocation) {
        bo = findAndReferenceSharedBufferObject(boHandle, properties.rootDeviceIndex);
    }

    if (bo == nullptr) {
        void *cpuPointer = nullptr;
        size_t size = SysCalls::lseek(handle, 0, SEEK_END);
        auto closeConsumedFd = [&]() {
            if (consumeFd) {
                SysCalls::close(handle);
            }
        };
        UNRECOVERABLE_IF(size == std::numeric_limits<size_t>::max());

        memoryPool = MemoryPool::system4KBPages;
        auto gmm = createGmm(size);
        bo = new BufferObject(properties.rootDeviceIndex, &drm, queryPatIndex(gmm.get()), std::move(boHandleWrapper), size, maxOsContextCount);

        if (properties.allocationType == AllocationType::gpuTimestampDeviceBuffer) {
            cpuPointer = this->mmapFunction(0, size + MemoryConstants::pageSize64k, PROT_NONE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
            auto alignedAddr = alignUp(cpuPointer, MemoryConstants::pageSize64k);
            auto notUsedSize = ptrDiff(alignedAddr, cpuPointer);
            // call unmap to free the unaligned pages preceding the system allocation and
            // adjust the pointer to the correct aligned Address.
            munmapFunction(cpuPointer, notUsedSize);
            cpuPointer = alignedAddr;
        } else {
            cpuPointer = this->mmapFunction(0, size, PROT_NONE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        }

        if (cpuPointer == MAP_FAILED) {
            PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "%s", "mmap return of MAP_FAILED\n");
            closeConsumedFd();
            delete bo;
            return nullptr;
        }

        bo->setAddress(reinterpret_cast<uintptr_t>(cpuPointer));

        const bool mapped = mapImportedHostMemoryForCpu(handle, drm, *bo, cpuPointer, size, 0u);
        closeConsumedFd();
        if (!mapped) {
            this->munmapFunction(cpuPointer, size);
            delete bo;
            return nullptr;
        }

        AllocationData allocationData = {};
        allocationData.rootDeviceIndex = properties.rootDeviceIndex;
        allocationData.size = size;
        emitPinningRequest(bo, allocationData);

        bo->setUnmapSize(size);

        PRINT_STRING(debugManager.flags.PrintBOCreateDestroyResult.get(), stdout,
                     "Created BO-%d range: %llx - %llx, size: %lld from PRIME_FD_TO_HANDLE\n",
                     bo->peekHandle(),
                     bo->peekAddress(),
                     ptrOffset(bo->peekAddress(), bo->peekSize()),
                     bo->peekSize());

        auto drmAllocation = std::make_unique<DrmAllocation>(properties.rootDeviceIndex, 1u /*num gmms*/, properties.allocationType, bo, nullptr, bo->peekAddress(), bo->peekSize(), memoryPool);
        if (!drmAllocation->setCacheRegion(&drm, static_cast<CacheRegion>(properties.cacheRegion))) {
            this->munmapFunction(cpuPointer, size);
            delete bo;
            return nullptr;
        }
        drmAllocation->setDefaultGmm(std::move(gmm));

        pushSharedBufferObject(bo);

        makeAllocationResidentIfNeeded(drmAllocation.get());

        drmAllocation->setCpuPtrAndGpuAddress(cpuPointer, bo->peekAddress());
        drmAllocation->setMmapPtr(cpuPointer);
        drmAllocation->setMmapSize(size);
        drmAllocation->setReservedAddressRange(reinterpret_cast<void *>(cpuPointer), size);

        if (!reuseSharedAllocation) {
            registerSharedBoHandleAllocation(drmAllocation.get());
        }

        if (!registerSysMemAllocIfConsumed(drmAllocation, true)) {
            return nullptr;
        }

        return drmAllocation.release();
    }

    if (consumeFd) {
        SysCalls::close(handle);
    }
    auto gmmHelper = getGmmHelper(properties.rootDeviceIndex);
    auto canonizedGpuAddress = gmmHelper->canonize(castToUint64(reinterpret_cast<void *>(bo->peekAddress())));
    auto allocation = std::make_unique<DrmAllocation>(properties.rootDeviceIndex, 1u /*num gmms*/, properties.allocationType, bo, reinterpret_cast<void *>(bo->peekAddress()), bo->peekSize(),
                                                      consumeFd ? Sharing::nonSharedResource : handle, memoryPool, canonizedGpuAddress);
    allocation->setDefaultGmm(createGmm(bo->peekSize()));
    if (!registerSysMemAllocIfConsumed(allocation, consumeFd)) {
        return nullptr;
    }
    return allocation.release();
}

DrmAllocation *DrmMemoryManager::createUSMHostAllocationFromSharedHandle(osHandle handle,
                                                                         const AllocationProperties &properties,
                                                                         void *mappedPtr,
                                                                         bool reuseSharedAllocation) {
    return createUSMHostAllocationFromSharedHandle(handle, properties, mappedPtr, reuseSharedAllocation, false);
}

bool DrmMemoryManager::allowIndirectAllocationsAsPack(uint32_t rootDeviceIndex) {
    return this->getDrm(rootDeviceIndex).isVmBindAvailable();
}

bool DrmMemoryManager::isCompressionSupportedForShareable(bool isShareable) {
    // Currently KMD does not support compression with allocation sharing
    return !isShareable;
}

void DrmMemoryManager::getExtraDeviceProperties(uint32_t rootDeviceIndex, uint32_t *moduleId, uint16_t *serverType) {
    getDrm(rootDeviceIndex).getIoctlHelper()->queryDeviceParams(moduleId, serverType);
}

bool DrmMemoryManager::reInitDeviceSpecificGfxPartition(uint32_t rootDeviceIndex) {
    if (gfxPartitions.at(rootDeviceIndex) == nullptr) {
        auto &productHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
        auto gpuAddressSpace = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo()->capabilityTable.gpuAddressSpace;

        gfxPartitions.at(rootDeviceIndex) = std::make_unique<GfxPartition>(reservedCpuAddressRange);

        uint64_t gfxTop{};
        getDrm(rootDeviceIndex).queryGttSize(gfxTop, false);

        if (getGfxPartition(rootDeviceIndex)->init(gpuAddressSpace, getSizeToReserve(), rootDeviceIndex, gfxPartitions.size(), heapAssigners[rootDeviceIndex]->apiAllowExternalHeapForSshAndDsh, DrmMemoryManager::getSystemSharedMemory(rootDeviceIndex), gfxTop, &productHelper)) {
            return true;
        }
    }
    return false;
}

void DrmMemoryManager::releaseDeviceSpecificGfxPartition(uint32_t rootDeviceIndex) {
    gfxPartitions.at(rootDeviceIndex).reset();
}

bool DrmMemoryManager::getLocalOnlyRequired(AllocationType allocationType, const ProductHelper &productHelper, const HardwareInfo &hwInfo, bool preferCompressed) const {
    if (isUsmDeviceAllocationType(allocationType)) {
        return getLocalOnlyFlagForMode(usmDeviceAllocationMode, hwInfo.caps.localOnlyAllowed);
    }

    return MemoryManager::getLocalOnlyRequired(allocationType, productHelper, hwInfo, preferCompressed);
}

size_t DrmMemoryManager::getLocalMemoryReservationSize(const DrmAllocation &allocation) {
    const auto size = allocation.getUnderlyingBufferSize();
    return allocation.storageInfo.tileInstanced ? size * allocation.storageInfo.getNumBanks() : size;
}

bool DrmMemoryManager::reserveLocalMemory(DrmAllocation &allocation) {
    const auto rootDeviceIndex = allocation.getRootDeviceIndex();
    const auto reservationSize = getLocalMemoryReservationSize(allocation);
    auto &usedLocalMemory = localMemAllocsSize[rootDeviceIndex];
    auto used = usedLocalMemory.load();
    do {
        if (static_cast<uint64_t>(used) + reservationSize > cachedMaxLocalMemory[rootDeviceIndex]) {
            return false;
        }
    } while (!usedLocalMemory.compare_exchange_weak(used, used + reservationSize));

    const auto memoryBanks = static_cast<uint32_t>(allocation.storageInfo.memoryBanks.to_ulong());
    if (!getDrm(rootDeviceIndex).getIoctlHelper()->hasEnoughDeviceMemory(allocation.getUnderlyingBufferSize(), memoryBanks)) {
        usedLocalMemory -= reservationSize;
        return false;
    }

    allocation.setLocalMemoryReserved(true);
    return true;
}

void DrmMemoryManager::releaseLocalMemoryReservation(DrmAllocation &allocation) {
    if (allocation.isLocalMemoryReserved()) {
        localMemAllocsSize[allocation.getRootDeviceIndex()] -= getLocalMemoryReservationSize(allocation);
    }
}
} // namespace NEO
