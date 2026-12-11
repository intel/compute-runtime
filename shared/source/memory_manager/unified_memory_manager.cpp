/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/unified_memory_manager.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/device/sub_device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/memory_properties_helpers.h"
#include "shared/source/helpers/sleep.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/compression_selector.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/svm_allocation_cache.h"
#include "shared/source/memory_manager/unified_memory_properties.h"
#include "shared/source/memory_manager/unified_memory_reuse.h"
#include "shared/source/memory_manager/unified_memory_reuse_cleaner.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"
#include "shared/source/release_helpers/release_helper/release_helper.h"
#include "shared/source/utilities/logger.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace NEO {

static bool isAllocatedOnDevice(const SvmAllocationData &svmData, const Device &device) {
    return svmData.device == &device || (svmData.device != nullptr && svmData.device->getRootDevice() == &device);
}

static size_t getRecyclableSize(const MemoryManager &memoryManager, const GraphicsAllocation &graphicsAllocation, size_t size) {
    return memoryManager.isMemoryBackingGuaranteed(graphicsAllocation) ? size : 0u;
}

static bool isUsmCompressionSupported(const Device &device) {
    return CompressionSelector::isUsmCompressionAllowed() &&
           device.getGfxCoreHelper().usmCompressionSupported(device.getHardwareInfo());
}

uint32_t UnifiedMemoryProperties::getRootDeviceIndex() const {
    if (device) {
        return device->getRootDeviceIndex();
    }
    UNRECOVERABLE_IF(rootDeviceIndices.begin() == nullptr);
    return *rootDeviceIndices.begin();
}

void SVMAllocsManager::MapBasedAllocationTracker::insert(const SvmAllocationData &allocationsPair) {
    allocations.emplace(reinterpret_cast<void *>(allocationsPair.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddressWithoutOffset()), allocationsPair);
}

void SVMAllocsManager::MapBasedAllocationTracker::remove(const SvmAllocationData &allocationsPair) {
    SvmAllocationContainer::iterator iter;
    iter = allocations.find(reinterpret_cast<void *>(allocationsPair.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddressWithoutOffset()));
    UNRECOVERABLE_IF(iter == allocations.end());
    allocations.erase(iter);
}

void SVMAllocsManager::MapBasedAllocationTracker::freeAllocations(NEO::MemoryManager &memoryManager) {
    std::unique_lock<NEO::SpinLock> lock(mutex);

    for (auto &allocation : allocations) {
        for (auto &gpuAllocation : allocation.second.gpuAllocations.getGraphicsAllocations()) {
            memoryManager.freeGraphicsMemory(gpuAllocation);
        }
    }
}

SVMAllocsManager::SvmAllocationCache::SvmAllocationCache() {
    this->enablePerformanceLogging = NEO::debugManager.flags.LogUsmReuse.get();
}

UsmReuseInfo &SVMAllocsManager::SvmAllocationCache::getUsmReuseInfo(SvmAllocationData &svmData) {
    if (svmData.device) {
        return usesSharedUsmReuseInfo ? svmData.device->sharedUsmReuseInfo : svmData.device->usmReuseInfo;
    }
    // A device-less allocation (e.g. shared USM allocated with a null device handle) has no per-device
    // reuse budget, so it is accounted against the memory manager budget shared with host USM reuse.
    return memoryManager->usmReuseInfo;
}

bool SVMAllocsManager::SvmAllocationCache::insert(size_t size, void *ptr, SvmAllocationData *svmData, FreePolicyType freePolicy) {
    if (false == sizeAllowed(size) ||
        svmData->isInternalAllocation ||
        svmData->isImportedAllocation ||
        svmData->isExportedAllocation ||
        svmData->isExternalMemmapAllocation ||
        svmData->isAtomicAccessSet ||
        svmData->allocationFlagsProperty.hostptr != 0u) {

        return false;
    }

    svmAllocsManager->applyIndirectAccessTaskCountFloor(svmData);
    if (freePolicy == FreePolicyType::blocking) {
        svmAllocsManager->waitForEnginesCompletion(svmData);
        svmAllocsManager->waitForPeerAllocationsCompletion(ptr);
    }
    std::unique_lock<std::mutex> lock(this->mtx);
    if (this->shouldLimitAllocationsReuse(*svmData)) {
        return false;
    }
    if (svmData->isSavedForReuse) {
        return true;
    }
    bool isSuccess = true;
    {
        auto &usmReuseInfo = getUsmReuseInfo(*svmData);
        auto lock = usmReuseInfo.obtainAllocationsReuseLock();
        if (size + usmReuseInfo.getAllocationsSavedForReuseSize() > usmReuseInfo.getMaxAllocationsSavedForReuseSize()) {
            isSuccess = false;
        } else {
            usmReuseInfo.recordAllocationSaveForReuse(size);
        }
    }
    if (isSuccess) {
        if (requireUpdatingAllocsForIndirectAccess) {
            svmAllocsManager->removeFromAllocsForIndirectAccess(*svmData);
        }
        svmData->isSavedForReuse = true;
        allocations.emplace(std::lower_bound(allocations.begin(), allocations.end(), size), size, ptr, svmData, freePolicy == FreePolicyType::defer);
        empty = false;
        if (auto usmReuseCleaner = this->memoryManager->peekExecutionEnvironment().unifiedMemoryReuseCleaner.get()) {
            lock.unlock();
            usmReuseCleaner->startThread();
            usmReuseCleaner->notifyAllocationCacheUpdate();
        }
    }
    if (enablePerformanceLogging) {
        logCacheOperation({.allocationSize = size,
                           .timePoint = std::chrono::high_resolution_clock::now(),
                           .allocationType = svmData->memoryType,
                           .operationType = CacheOperationType::insert,
                           .isSuccess = isSuccess});
    }

    return isSuccess;
}

bool SVMAllocsManager::SvmAllocationCache::shouldLimitAllocationsReuse(const SvmAllocationData &svmData) const {
    if (nullptr == svmData.device) {
        return this->memoryManager->shouldLimitAllocationsReuse();
    }
    return svmData.device->shouldLimitAllocationsReuse() ||
           (this->usesSharedUsmReuseInfo && this->memoryManager->shouldLimitAllocationsReuse());
}

bool SVMAllocsManager::SvmAllocationCache::allocUtilizationAllows(size_t requestedSize, size_t reuseCandidateSize) {
    if (reuseCandidateSize >= SvmAllocationCache::minimalSizeToCheckUtilization) {
        const auto allocUtilization = static_cast<double>(requestedSize) / reuseCandidateSize;
        return allocUtilization >= SvmAllocationCache::minimalAllocUtilization;
    }
    return true;
}

bool SVMAllocsManager::SvmAllocationCache::alignmentAllows(void *ptr, size_t alignment) {
    return 0u == alignment || isAligned(castToUint64(ptr), alignment);
}

bool SVMAllocsManager::SvmAllocationCache::isInUse(SvmCacheAllocationInfo &cacheAllocInfo) {
    if (!cacheAllocInfo.isInUseCheckRequired) {
        return false;
    }
    if (cacheAllocInfo.svmData->cpuAllocation && memoryManager->allocInUse(*cacheAllocInfo.svmData->cpuAllocation)) {
        return true;
    }
    for (auto &gpuAllocation : cacheAllocInfo.svmData->gpuAllocations.getGraphicsAllocations()) {
        if (gpuAllocation && memoryManager->allocInUse(*gpuAllocation)) {
            return true;
        }
    }
    return svmAllocsManager->isAnyPeerAllocationInUse(cacheAllocInfo.allocation);
}

void *SVMAllocsManager::SvmAllocationCache::get(size_t size, const UnifiedMemoryProperties &unifiedMemoryProperties) {
    return get(size, unifiedMemoryProperties, std::nullopt);
}

void *SVMAllocsManager::SvmAllocationCache::get(size_t size, const UnifiedMemoryProperties &unifiedMemoryProperties, std::optional<uint32_t> storageOwnerRootDeviceIndex) {
    if (false == sizeAllowed(size)) {
        return nullptr;
    }
    if (unifiedMemoryProperties.allocationFlags.hostptr != 0u) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(this->mtx);
    const size_t sizeForReuse = alignUp(size, this->allocationSizeAlignment);
    for (auto allocationIter = std::lower_bound(allocations.begin(), allocations.end(), sizeForReuse);
         allocationIter != allocations.end();
         ++allocationIter) {
        if (false == allocUtilizationAllows(sizeForReuse, allocationIter->allocationSize)) {
            break;
        }
        void *allocationPtr = allocationIter->allocation;
        DEBUG_BREAK_IF(nullptr == allocationIter->svmData);
        auto hasAllRootDeviceMappings = [&]() {
            if (unifiedMemoryProperties.memoryType == InternalMemoryType::deviceUnifiedMemory) {
                return allocationIter->svmData->gpuAllocations.getGraphicsAllocation(unifiedMemoryProperties.getRootDeviceIndex()) != nullptr;
            }
            for (const auto &rootDeviceIndex : unifiedMemoryProperties.rootDeviceIndices) {
                if (allocationIter->svmData->gpuAllocations.getGraphicsAllocation(rootDeviceIndex) == nullptr) {
                    return false;
                }
            }
            return true;
        };
        auto hasStorageOwner = [&]() {
            return !storageOwnerRootDeviceIndex ||
                   allocationIter->svmData->gpuAllocations.getDefaultGraphicsAllocation()->getRootDeviceIndex() == *storageOwnerRootDeviceIndex;
        };
        auto isLockableWhenRequired = [&]() {
            return !unifiedMemoryProperties.makeDeviceBufferLockable ||
                   allocationIter->svmData->gpuAllocations.getDefaultGraphicsAllocation()->storageInfo.isLockable;
        };
        if (allocationIter->svmData->device == unifiedMemoryProperties.device &&
            allocationIter->svmData->allocationFlagsProperty.allFlags == unifiedMemoryProperties.allocationFlags.allFlags &&
            allocationIter->svmData->allocationFlagsProperty.allAllocFlags == unifiedMemoryProperties.allocationFlags.allAllocFlags &&
            alignmentAllows(allocationIter->allocation, unifiedMemoryProperties.alignment) &&
            hasAllRootDeviceMappings() &&
            hasStorageOwner() &&
            isLockableWhenRequired() &&
            false == isInUse(*allocationIter)) {
            {
                auto &usmReuseInfo = getUsmReuseInfo(*allocationIter->svmData);
                auto lock = usmReuseInfo.obtainAllocationsReuseLock();
                usmReuseInfo.recordAllocationGetFromReuse(allocationIter->allocationSize);
            }
            if (enablePerformanceLogging) {
                logCacheOperation({.allocationSize = allocationIter->allocationSize,
                                   .timePoint = std::chrono::high_resolution_clock::now(),
                                   .allocationType = allocationIter->svmData->memoryType,
                                   .operationType = CacheOperationType::get,
                                   .isSuccess = true});
            }
            allocationIter->svmData->size = size;
            allocationIter->svmData->ipcHandleTypeFlags = unifiedMemoryProperties.ipcHandleTypeFlags;
            allocationIter->svmData->isSavedForReuse = false;
            allocationIter->svmData->gpuAllocations.getDefaultGraphicsAllocation()->setAubWritable(true, std::numeric_limits<uint32_t>::max());
            allocationIter->svmData->gpuAllocations.getDefaultGraphicsAllocation()->setTbxWritable(true, std::numeric_limits<uint32_t>::max());
            for (auto gpuAllocation : allocationIter->svmData->gpuAllocations.getGraphicsAllocations()) {
                if (gpuAllocation) {
                    memoryManager->setMemAdvise(gpuAllocation, MemAdviseFlags{}, gpuAllocation->getRootDeviceIndex());
                }
            }
            if (requireUpdatingAllocsForIndirectAccess) {
                allocationIter->svmData->setAllocId(++svmAllocsManager->allocationsCounter);
                svmAllocsManager->reinsertToAllocsForIndirectAccess(*allocationIter->svmData);
            } else {
                svmAllocsManager->reassignAllocIdForIndirectAccess(*allocationIter->svmData);
            }
            allocations.erase(allocationIter);
            empty = allocations.empty();
            return allocationPtr;
        }
    }
    if (enablePerformanceLogging) {
        logCacheOperation({.allocationSize = size,
                           .timePoint = std::chrono::high_resolution_clock::now(),
                           .allocationType = unifiedMemoryProperties.memoryType,
                           .operationType = CacheOperationType::get,
                           .isSuccess = false});
    }
    return nullptr;
}

void SVMAllocsManager::SvmAllocationCache::trim() {
    this->trim(true);
}

void SVMAllocsManager::SvmAllocationCache::trim(bool keepAllocationsWithPeerWorkInUse) {
    std::lock_guard<std::mutex> trimLock(this->trimMtx);
    std::unique_lock<std::mutex> lock(this->mtx);
    std::vector<SvmCacheAllocationInfo> allocationsToFree;
    std::erase_if(this->allocations, [&](SvmCacheAllocationInfo &cachedAllocationInfo) {
        if (keepAllocationsWithPeerWorkInUse && svmAllocsManager->isAnyPeerAllocationInUse(cachedAllocationInfo.allocation)) {
            return false;
        }
        allocationsToFree.push_back(cachedAllocationInfo);
        return true;
    });
    empty = this->allocations.empty();
    for (auto &cachedAllocationInfo : allocationsToFree) {
        DEBUG_BREAK_IF(nullptr == cachedAllocationInfo.svmData);
        {
            auto &usmReuseInfo = getUsmReuseInfo(*cachedAllocationInfo.svmData);
            auto lock = usmReuseInfo.obtainAllocationsReuseLock();
            usmReuseInfo.recordAllocationGetFromReuse(cachedAllocationInfo.allocationSize);
        }
        if (enablePerformanceLogging) {
            logCacheOperation({.allocationSize = cachedAllocationInfo.allocationSize,
                               .timePoint = std::chrono::high_resolution_clock::now(),
                               .allocationType = cachedAllocationInfo.svmData->memoryType,
                               .operationType = CacheOperationType::trim,
                               .isSuccess = true});
        }
    }
    lock.unlock();
    for (auto &cachedAllocationInfo : allocationsToFree) {
        svmAllocsManager->freeSVMAllocImpl(cachedAllocationInfo.allocation, FreePolicyType::blocking, cachedAllocationInfo.svmData);
    }
}

size_t SVMAllocsManager::SvmAllocationCache::getSavedSize(const Device &device) {
    std::lock_guard<std::mutex> lock(this->mtx);
    size_t savedSize = 0u;
    for (const auto &cachedAllocationInfo : this->allocations) {
        if (isAllocatedOnDevice(*cachedAllocationInfo.svmData, device)) {
            savedSize += getRecyclableSize(*this->memoryManager, *cachedAllocationInfo.svmData->gpuAllocations.getDefaultGraphicsAllocation(), cachedAllocationInfo.allocationSize);
        }
    }
    return savedSize;
}

void SVMAllocsManager::SvmAllocationCache::cleanup() {
    DEBUG_BREAK_IF(nullptr == this->memoryManager);
    if (auto usmReuseCleaner = this->memoryManager->peekExecutionEnvironment().unifiedMemoryReuseCleaner.get()) {
        usmReuseCleaner->unregisterAllocationCache(this);
    }
    this->trim(false);
}

void SVMAllocsManager::SvmAllocationCache::logCacheOperation(const SvmAllocationCachePerfInfo &cachePerfEvent) const {
    std::string allocationTypeString, operationTypeString, isSuccessString;
    switch (cachePerfEvent.allocationType) {
    case InternalMemoryType::deviceUnifiedMemory:
        allocationTypeString = "device";
        break;
    case InternalMemoryType::hostUnifiedMemory:
        allocationTypeString = "host";
        break;
    case InternalMemoryType::sharedUnifiedMemory:
        allocationTypeString = "shared";
        break;
    default:
        allocationTypeString = "unknown";
        break;
    }

    switch (cachePerfEvent.operationType) {
    case CacheOperationType::get:
        operationTypeString = "get";
        break;
    case CacheOperationType::insert:
        operationTypeString = "insert";
        break;
    case CacheOperationType::trim:
        operationTypeString = "trim";
        break;
    case CacheOperationType::trimOld:
        operationTypeString = "trim_old";
        break;
    default:
        operationTypeString = "unknown";
        break;
    }
    isSuccessString = cachePerfEvent.isSuccess ? "TRUE" : "FALSE";
    memoryManager->peekExecutionEnvironment().getUsmReusePerfLogger().log(true, ",",
                                                                          cachePerfEvent.timePoint.time_since_epoch().count(), ",",
                                                                          allocationTypeString, ",",
                                                                          operationTypeString, ",",
                                                                          cachePerfEvent.allocationSize, ",",
                                                                          isSuccessString);
}

template <typename ShouldTrimT>
void SVMAllocsManager::SvmAllocationCache::trimOldAllocsIf(std::chrono::high_resolution_clock::time_point trimTimePoint, bool trimAll, const ShouldTrimT &shouldTrim) {
    std::unique_lock<std::mutex> lock(this->mtx);
    std::vector<SvmCacheAllocationInfo> allocationsToFree;
    auto allocCleanCandidateIndex = allocations.size();
    while (0u != allocCleanCandidateIndex) {
        auto &allocCleanCandidate = allocations[--allocCleanCandidateIndex];
        if (allocCleanCandidate.saveTime > trimTimePoint) {
            continue;
        }
        DEBUG_BREAK_IF(nullptr == allocCleanCandidate.svmData);
        if (false == shouldTrim(*allocCleanCandidate.svmData)) {
            continue;
        }
        {
            auto &usmReuseInfo = getUsmReuseInfo(*allocCleanCandidate.svmData);
            auto lock = usmReuseInfo.obtainAllocationsReuseLock();
            usmReuseInfo.recordAllocationGetFromReuse(allocCleanCandidate.allocationSize);
        }
        if (enablePerformanceLogging) {
            logCacheOperation({.allocationSize = allocCleanCandidate.allocationSize,
                               .timePoint = std::chrono::high_resolution_clock::now(),
                               .allocationType = allocCleanCandidate.svmData->memoryType,
                               .operationType = CacheOperationType::trimOld,
                               .isSuccess = true});
        }
        allocationsToFree.push_back(allocCleanCandidate);
        if (trimAll) {
            allocCleanCandidate.markForDelete();
        } else {
            allocations.erase(allocations.begin() + allocCleanCandidateIndex);
            break;
        }
    }
    if (trimAll) {
        std::erase_if(allocations, SvmCacheAllocationInfo::isMarkedForDelete);
    }
    empty = allocations.empty();
    lock.unlock();
    for (auto &allocationToFree : allocationsToFree) {
        svmAllocsManager->freeSVMAllocImpl(allocationToFree.allocation, FreePolicyType::defer, allocationToFree.svmData);
    }
}

void SVMAllocsManager::SvmAllocationCache::trimOldAllocs(std::chrono::high_resolution_clock::time_point trimTimePoint, bool trimAll) {
    this->trimOldAllocsIf(trimTimePoint, trimAll, [](const SvmAllocationData &) { return true; });
}

void SVMAllocsManager::SvmAllocationCache::trimOldAllocsUnderMemoryPressure(std::chrono::high_resolution_clock::time_point trimTimePoint) {
    this->trimOldAllocsIf(trimTimePoint, true, [this](const SvmAllocationData &svmData) { return this->shouldLimitAllocationsReuse(svmData); });
}

SvmAllocationData *SVMAllocsManager::MapBasedAllocationTracker::get(const void *ptr) {
    if (allocations.size() == 0) {
        return nullptr;
    }
    if (!ptr) {
        return nullptr;
    }

    SvmAllocationContainer::iterator iter;
    const SvmAllocationContainer::iterator end = allocations.end();
    SvmAllocationData *svmAllocData;
    // try faster find lookup if pointer is aligned to page
    if (isAligned<MemoryConstants::pageSize>(ptr)) {
        iter = allocations.find(ptr);
        if (iter != end) {
            return &iter->second;
        }
    }
    // do additional check with lower bound as we may deal with pointer offset
    iter = allocations.lower_bound(ptr);
    if (((iter != end) && (iter->first != ptr)) ||
        (iter == end)) {
        if (iter == allocations.begin()) {
            iter = end;
        } else {
            iter--;
        }
    }
    if (iter != end) {
        svmAllocData = &iter->second;
        const char *charPtr = reinterpret_cast<const char *>(iter->first);
        if (ptr < (charPtr + svmAllocData->size)) {
            return svmAllocData;
        }
    }
    return nullptr;
}

void SVMAllocsManager::MapOperationsTracker::insert(SvmMapOperation mapOperation) {
    operations.emplace(mapOperation.regionSvmPtr, mapOperation);
}

void SVMAllocsManager::MapOperationsTracker::remove(const void *regionPtr) {
    SvmMapOperationsContainer::iterator iter;
    iter = operations.find(regionPtr);
    operations.erase(iter);
}

SvmMapOperation *SVMAllocsManager::MapOperationsTracker::get(const void *regionPtr) {
    SvmMapOperationsContainer::iterator iter;
    iter = operations.find(regionPtr);
    if (iter == operations.end()) {
        return nullptr;
    }
    return &iter->second;
}

void SVMAllocsManager::addInternalAllocationsToResidencyContainer(uint32_t rootDeviceIndex,
                                                                  ResidencyContainer &residencyContainer,
                                                                  uint32_t requestedTypesMask) {
    ContainerReadLockType lock(mtx);
    for (auto &allocation : this->svmAllocs.allocations) {
        if (rootDeviceIndex >= allocation.second->gpuAllocations.getGraphicsAllocations().size()) {
            continue;
        }

        if (!(static_cast<uint32_t>(allocation.second->memoryType) & requestedTypesMask) ||
            (nullptr == allocation.second->gpuAllocations.getGraphicsAllocation(rootDeviceIndex))) {
            continue;
        }

        auto alloc = allocation.second->gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
        residencyContainer.push_back(alloc);
    }
}

void SVMAllocsManager::makeInternalAllocationsResident(CommandStreamReceiver &commandStreamReceiver, uint32_t requestedTypesMask) {
    ContainerReadLockType lock(mtx);
    for (auto &allocation : this->svmAllocs.allocations) {
        if (static_cast<uint32_t>(allocation.second->memoryType) & requestedTypesMask) {
            auto gpuAllocation = allocation.second->gpuAllocations.getGraphicsAllocation(commandStreamReceiver.getRootDeviceIndex());
            if (gpuAllocation == nullptr) {
                continue;
            }
            commandStreamReceiver.makeResident(*gpuAllocation);
        }
    }
}

SVMAllocsManager::SVMAllocsManager(MemoryManager *memoryManager)
    : memoryManager(memoryManager) {
    this->usmDeviceAllocationsCaches.resize(memoryManager->peekExecutionEnvironment().rootDeviceEnvironments.size());
}

SVMAllocsManager::~SVMAllocsManager() = default;

void *SVMAllocsManager::createSVMAlloc(size_t size, const SvmAllocationProperties svmProperties,
                                       const RootDeviceIndicesContainer &rootDeviceIndices,
                                       const std::map<uint32_t, DeviceBitfield> &subdeviceBitfields) {
    if (size == 0) {
        return nullptr;
    }

    if (rootDeviceIndices.size() > 1) {
        return createZeroCopySvmAllocation(size, svmProperties, rootDeviceIndices, subdeviceBitfields);
    }
    if (!memoryManager->isLocalMemorySupported(*rootDeviceIndices.begin())) {
        return createZeroCopySvmAllocation(size, svmProperties, rootDeviceIndices, subdeviceBitfields);
    } else {
        UnifiedMemoryProperties unifiedMemoryProperties(InternalMemoryType::notSpecified, 1, rootDeviceIndices, subdeviceBitfields);
        return createUnifiedAllocationWithDeviceStorage(size, svmProperties, unifiedMemoryProperties);
    }
}

void *SVMAllocsManager::createHostUnifiedMemoryAllocation(size_t size,
                                                          const UnifiedMemoryProperties &memoryProperties) {
    bool isDiscrete = false;
    if (size >= MemoryConstants::pageSize2M && !debugManager.flags.NEO_CAL_ENABLED.get()) {
        for (const auto rootDeviceIndex : memoryProperties.rootDeviceIndices) {
            isDiscrete |= !this->memoryManager->peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo()->capabilityTable.isIntegratedDevice;
            if (isDiscrete) {
                break;
            }
        }
    }
    auto externalPtr = reinterpret_cast<void *>(memoryProperties.allocationFlags.hostptr);
    bool useExternalHostPtrForCpu = externalPtr != nullptr;

    bool compressionEnabled = false;
    AllocationType allocationType = getGraphicsAllocationTypeAndCompressionPreference(memoryProperties, compressionEnabled);

    RootDeviceIndicesContainer rootDeviceIndicesVector(memoryProperties.rootDeviceIndices);
    std::optional<uint32_t> numaRootDeviceIndex;
    if (!useExternalHostPtrForCpu) {
        numaRootDeviceIndex = this->memoryManager->getRootDeviceIndexClosestToPreferredNumaNode(rootDeviceIndicesVector);
    }
    if (numaRootDeviceIndex) {
        auto numaRootDeviceIndexIt = std::find(rootDeviceIndicesVector.begin(), rootDeviceIndicesVector.end(), *numaRootDeviceIndex);
        std::rotate(rootDeviceIndicesVector.begin(), numaRootDeviceIndexIt, numaRootDeviceIndexIt + 1);
    }

    uint32_t rootDeviceIndex = rootDeviceIndicesVector.at(0);
    auto &deviceBitfield = memoryProperties.subdeviceBitfields.at(rootDeviceIndex);
    const size_t pageSizeForAlignment = (isDiscrete && !useExternalHostPtrForCpu) ? this->memoryManager->getLargeHostAllocationAlignment(rootDeviceIndex) : MemoryConstants::pageSize;
    const size_t alignedSize = useExternalHostPtrForCpu ? size : alignUp<size_t>(size, pageSizeForAlignment);

    AllocationProperties unifiedMemoryProperties{rootDeviceIndex,
                                                 !useExternalHostPtrForCpu,
                                                 alignedSize,
                                                 allocationType,
                                                 false,
                                                 (deviceBitfield.count() > 1),
                                                 deviceBitfield};
    unifiedMemoryProperties.alignment = alignUpNonZero<size_t>(memoryProperties.alignment, pageSizeForAlignment);
    unifiedMemoryProperties.flags.uncacheable = memoryProperties.allocationFlags.flags.locallyUncachedResource;
    unifiedMemoryProperties.flags.preferCompressed = compressionEnabled;
    unifiedMemoryProperties.flags.shareable = memoryProperties.allocationFlags.flags.shareable;
    unifiedMemoryProperties.flags.ipcSupportedAllocationByDefault = memoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault;
    unifiedMemoryProperties.flags.isUSMHostAllocation = true;
    unifiedMemoryProperties.flags.isHostInaccessibleAllocation = false;
    unifiedMemoryProperties.flags.readOnly = memoryProperties.allocationFlags.flags.readOnly;
    unifiedMemoryProperties.cacheRegion = MemoryPropertiesHelper::getCacheRegion(memoryProperties.allocationFlags);

    if (this->usmHostAllocationsCache) {
        void *allocationFromCache = this->usmHostAllocationsCache->get(size, memoryProperties, numaRootDeviceIndex);
        if (allocationFromCache) {
            return allocationFromCache;
        }
    }

    auto maxRootDeviceIndex = *std::max_element(rootDeviceIndicesVector.begin(), rootDeviceIndicesVector.end(), std::less<uint32_t const>());
    SvmAllocationData allocData(maxRootDeviceIndex);

    void *usmPtr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndicesVector, unifiedMemoryProperties, allocData.gpuAllocations, externalPtr);
    if (!usmPtr) {
        if (this->usmHostAllocationsCache) {
            this->trimUSMHostAllocCache();
            usmPtr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndicesVector, unifiedMemoryProperties, allocData.gpuAllocations, externalPtr);
        }
        if (!usmPtr) {
            return nullptr;
        }
    }

    allocData.cpuAllocation = nullptr;
    allocData.size = size;
    allocData.memoryType = memoryProperties.memoryType;
    allocData.allocationFlagsProperty = memoryProperties.allocationFlags;
    allocData.device = nullptr;
    allocData.pageSizeForAlignment = pageSizeForAlignment;
    allocData.setAllocId(++this->allocationsCounter);
    allocData.ipcHandleTypeFlags = memoryProperties.ipcHandleTypeFlags;

    insertSVMAlloc(usmPtr, allocData);

    return usmPtr;
}

void *SVMAllocsManager::createUnifiedMemoryAllocation(size_t size,
                                                      const UnifiedMemoryProperties &memoryProperties) {
    auto rootDeviceIndex = memoryProperties.getRootDeviceIndex();
    DeviceBitfield deviceBitfield = memoryProperties.subdeviceBitfields.at(rootDeviceIndex);

    auto externalPtr = reinterpret_cast<void *>(memoryProperties.allocationFlags.hostptr);
    bool useExternalHostPtrForCpu = externalPtr != nullptr;
    const size_t pageSizeForAlignment = useExternalHostPtrForCpu ? MemoryConstants::pageSize : MemoryConstants::pageSize64k;
    const size_t alignedSize = useExternalHostPtrForCpu && debugManager.flags.EnableUsmHostPtrFragments.get() == 1 ? size : alignUp<size_t>(size, pageSizeForAlignment);

    bool compressionEnabled = false;
    AllocationType allocationType = getGraphicsAllocationTypeAndCompressionPreference(memoryProperties, compressionEnabled);

    bool preferCompressed = true;
    if (compressionEnabled && memoryProperties.device && !memoryProperties.allocationFlags.flags.compressedHint) {
        const auto executionEnvironment = memoryProperties.device->getExecutionEnvironment();
        const auto peerAccess = memoryProperties.device->hasAnyPeerAccess();
        // Devices hidden by the affinity mask may belong to other processes that import this allocation through IPC.
        const bool peerAccessPossible = peerAccess.value_or(false) ||
                                        (peerAccess.has_value() && executionEnvironment->isResourceDecompressionSupportQueried() &&
                                         executionEnvironment->areRootDevicesHiddenByAffinityMask());
        if (not executionEnvironment->isResourceDecompressionEnabled() && peerAccessPossible) {
            preferCompressed = false;
        }
    }

    bool multiStorageAllocation = (deviceBitfield.count() > 1);

    AllocationProperties unifiedMemoryProperties{rootDeviceIndex,
                                                 !useExternalHostPtrForCpu, // allocateMemory
                                                 alignedSize,
                                                 allocationType,
                                                 false,
                                                 multiStorageAllocation,
                                                 deviceBitfield};
    unifiedMemoryProperties.alignment = alignUpNonZero<size_t>(memoryProperties.alignment, pageSizeForAlignment);
    unifiedMemoryProperties.flags.isHostInaccessibleAllocation = false;
    unifiedMemoryProperties.flags.shareable = memoryProperties.allocationFlags.flags.shareable;
    unifiedMemoryProperties.flags.ipcSupportedAllocationByDefault = memoryProperties.allocationFlags.flags.ipcSupportedAllocationByDefault;
    unifiedMemoryProperties.cacheRegion = MemoryPropertiesHelper::getCacheRegion(memoryProperties.allocationFlags);
    unifiedMemoryProperties.flags.uncacheable = memoryProperties.allocationFlags.flags.locallyUncachedResource;
    unifiedMemoryProperties.flags.preferCompressed = compressionEnabled || memoryProperties.allocationFlags.flags.compressedHint;
    unifiedMemoryProperties.flags.preferCompressed &= CompressionSelector::isUsmCompressionAllowed();
    unifiedMemoryProperties.flags.preferCompressed &= memoryManager->isCompressionSupportedForShareable(memoryProperties.allocationFlags.flags.shareable);
    unifiedMemoryProperties.flags.preferCompressed &= preferCompressed;
    unifiedMemoryProperties.flags.resource48Bit = memoryProperties.allocationFlags.flags.resource48Bit;
    unifiedMemoryProperties.flags.readOnly = memoryProperties.allocationFlags.flags.readOnly;
    unifiedMemoryProperties.ipcHandleTypeFlags = memoryProperties.ipcHandleTypeFlags;
    unifiedMemoryProperties.makeDeviceBufferLockable = memoryProperties.makeDeviceBufferLockable;

    auto usmDeviceAllocationsCache = this->usmDeviceAllocationsCaches[rootDeviceIndex].get();
    if (memoryProperties.memoryType == InternalMemoryType::deviceUnifiedMemory) {
        unifiedMemoryProperties.flags.isHostInaccessibleAllocation = true;
        if (usmDeviceAllocationsCache &&
            false == memoryProperties.isInternalAllocation) {
            void *allocationFromCache = usmDeviceAllocationsCache->get(size, memoryProperties);
            if (allocationFromCache) {
                return allocationFromCache;
            }
            if (memoryProperties.device->shouldLimitAllocationsReuse(alignedSize)) {
                usmDeviceAllocationsCache->trimOldAllocs(std::chrono::high_resolution_clock::now(), true);
            }
        }
    } else if (memoryProperties.memoryType == InternalMemoryType::hostUnifiedMemory) {
        unifiedMemoryProperties.flags.isUSMHostAllocation = true;
    } else {
        unifiedMemoryProperties.flags.isUSMHostAllocation = useExternalHostPtrForCpu;
    }

    GraphicsAllocation *unifiedMemoryAllocation = memoryManager->allocateGraphicsMemoryWithProperties(unifiedMemoryProperties, externalPtr);
    if (!unifiedMemoryAllocation) {
        if (memoryProperties.memoryType == InternalMemoryType::deviceUnifiedMemory &&
            usmDeviceAllocationsCache) {
            usmDeviceAllocationsCache->trim();
            unifiedMemoryAllocation = memoryManager->allocateGraphicsMemoryWithProperties(unifiedMemoryProperties, externalPtr);
        }
        if (!unifiedMemoryAllocation) {
            return nullptr;
        }
    }
    SvmAllocationProperties svmProperties{};
    svmProperties.readOnly = memoryProperties.allocationFlags.flags.readOnly;
    setUnifiedAllocationProperties(unifiedMemoryAllocation, svmProperties);

    SvmAllocationData allocData(rootDeviceIndex);
    allocData.gpuAllocations.addAllocation(unifiedMemoryAllocation);
    allocData.cpuAllocation = nullptr;
    allocData.size = size;
    allocData.pageSizeForAlignment = pageSizeForAlignment;
    allocData.memoryType = memoryProperties.memoryType;
    allocData.allocationFlagsProperty = memoryProperties.allocationFlags;
    allocData.device = memoryProperties.device;
    allocData.setAllocId(++this->allocationsCounter);
    allocData.isInternalAllocation = memoryProperties.isInternalAllocation;
    allocData.isExternalMemmapAllocation = memoryProperties.isExternalMemmapAllocation;
    allocData.ipcHandleTypeFlags = memoryProperties.ipcHandleTypeFlags;

    auto retPtr = reinterpret_cast<void *>(unifiedMemoryAllocation->getGpuAddress());
    insertSVMAlloc(retPtr, allocData);
    UNRECOVERABLE_IF(useExternalHostPtrForCpu && (externalPtr != retPtr));

    return retPtr;
}

void *SVMAllocsManager::createSharedUnifiedMemoryAllocation(size_t size,
                                                            const UnifiedMemoryProperties &memoryProperties,
                                                            void *cmdQ) {
    if (memoryProperties.rootDeviceIndices.size() > 1 && memoryProperties.device == nullptr) {
        return createHostUnifiedMemoryAllocation(size, memoryProperties);
    }

    auto rootDeviceIndex = memoryProperties.getRootDeviceIndex();

    auto supportDualStorageSharedMemory = memoryManager->isLocalMemorySupported(rootDeviceIndex);

    if (debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.get() != -1) {
        supportDualStorageSharedMemory = !!debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.get();
    }

    if (supportDualStorageSharedMemory) {
        bool useKmdMigration = memoryManager->isKmdMigrationAvailable(rootDeviceIndex);
        void *unifiedMemoryPointer = nullptr;

        if (useKmdMigration) {
            if (this->usmSharedAllocationsCache) {
                if (void *allocationFromCache = this->usmSharedAllocationsCache->get(size, memoryProperties)) {
                    return allocationFromCache;
                }
            }
            unifiedMemoryPointer = createUnifiedKmdMigratedAllocation(size, {}, memoryProperties);
            if (!unifiedMemoryPointer && this->usmSharedAllocationsCache) {
                this->trimUSMSharedAllocCache();
                unifiedMemoryPointer = createUnifiedKmdMigratedAllocation(size, {}, memoryProperties);
            }
            if (!unifiedMemoryPointer) {
                return nullptr;
            }
        } else {
            if (this->usmSharedAllocationsCache) {
                if (void *allocationFromCache = this->usmSharedAllocationsCache->get(size, memoryProperties)) {
                    if (auto cachedSvmData = this->getSVMAlloc(allocationFromCache); cachedSvmData && cachedSvmData->cpuAllocation) {
                        if (auto pageFaultManager = this->memoryManager->getPageFaultManager()) {
                            UNRECOVERABLE_IF(cmdQ == nullptr);
                            pageFaultManager->insertAllocation(allocationFromCache, size, this, cmdQ, memoryProperties.allocationFlags);
                        }
                    }
                    return allocationFromCache;
                }
            }
            unifiedMemoryPointer = createUnifiedAllocationWithDeviceStorage(size, {}, memoryProperties);
            if (!unifiedMemoryPointer && this->usmSharedAllocationsCache) {
                this->trimUSMSharedAllocCache();
                unifiedMemoryPointer = createUnifiedAllocationWithDeviceStorage(size, {}, memoryProperties);
            }
            if (!unifiedMemoryPointer) {
                return nullptr;
            }

            UNRECOVERABLE_IF(cmdQ == nullptr);
            auto pageFaultManager = this->memoryManager->getPageFaultManager();
            pageFaultManager->insertAllocation(unifiedMemoryPointer, size, this, cmdQ, memoryProperties.allocationFlags);
        }

        auto unifiedMemoryAllocation = this->getSVMAlloc(unifiedMemoryPointer);
        unifiedMemoryAllocation->memoryType = memoryProperties.memoryType;
        unifiedMemoryAllocation->allocationFlagsProperty = memoryProperties.allocationFlags;

        return unifiedMemoryPointer;
    }

    if (this->usmSharedAllocationsCache) {
        if (void *allocationFromCache = this->usmSharedAllocationsCache->get(size, memoryProperties)) {
            return allocationFromCache;
        }
    }
    void *unifiedMemoryPointer = createUnifiedMemoryAllocation(size, memoryProperties);
    if (!unifiedMemoryPointer && this->usmSharedAllocationsCache) {
        this->trimUSMSharedAllocCache();
        unifiedMemoryPointer = createUnifiedMemoryAllocation(size, memoryProperties);
    }
    return unifiedMemoryPointer;
}

void *SVMAllocsManager::createUnifiedKmdMigratedAllocation(size_t size, const SvmAllocationProperties &svmProperties, const UnifiedMemoryProperties &unifiedMemoryProperties) {

    auto rootDeviceIndex = unifiedMemoryProperties.getRootDeviceIndex();
    auto &deviceBitfield = unifiedMemoryProperties.subdeviceBitfields.at(rootDeviceIndex);
    constexpr size_t pageSizeForAlignment = MemoryConstants::pageSize2M;
    const size_t alignedSize = alignUp<size_t>(size, pageSizeForAlignment);
    AllocationProperties gpuProperties{rootDeviceIndex,
                                       true,
                                       alignedSize,
                                       AllocationType::unifiedSharedMemory,
                                       false,
                                       false,
                                       deviceBitfield};

    gpuProperties.alignment = alignUpNonZero<size_t>(unifiedMemoryProperties.alignment, pageSizeForAlignment);
    gpuProperties.flags.resource48Bit = unifiedMemoryProperties.allocationFlags.flags.resource48Bit;
    auto cacheRegion = MemoryPropertiesHelper::getCacheRegion(unifiedMemoryProperties.allocationFlags);
    MemoryPropertiesHelper::fillCachePolicyInProperties(gpuProperties, false, svmProperties.readOnly, false, cacheRegion);
    auto initialPlacement = MemoryPropertiesHelper::getUSMInitialPlacement(unifiedMemoryProperties.allocationFlags);
    MemoryPropertiesHelper::setUSMInitialPlacement(gpuProperties, initialPlacement);
    GraphicsAllocation *allocationGpu = memoryManager->allocateGraphicsMemoryWithProperties(gpuProperties);
    if (!allocationGpu) {
        return nullptr;
    }
    setUnifiedAllocationProperties(allocationGpu, svmProperties);

    SvmAllocationData allocData(rootDeviceIndex);
    allocData.gpuAllocations.addAllocation(allocationGpu);
    allocData.cpuAllocation = nullptr;
    allocData.device = unifiedMemoryProperties.device;
    allocData.size = size;
    allocData.pageSizeForAlignment = pageSizeForAlignment;
    allocData.setAllocId(++this->allocationsCounter);
    allocData.ipcHandleTypeFlags = unifiedMemoryProperties.ipcHandleTypeFlags;

    auto retPtr = allocationGpu->getUnderlyingBuffer();
    insertSVMAlloc(retPtr, allocData);
    return retPtr;
}

void SVMAllocsManager::setUnifiedAllocationProperties(GraphicsAllocation *allocation, const SvmAllocationProperties &svmProperties) {
    allocation->setMemObjectsAllocationWithWritableFlags(!svmProperties.readOnly && !svmProperties.hostPtrReadOnly);
    allocation->setCoherent(svmProperties.coherent);
}

void SVMAllocsManager::reinsertToAllocsForIndirectAccess(SvmAllocationData &svmData) {
    std::unique_lock<std::mutex> lockForIndirect(mtxForIndirectAccess);
    ContainerReadWriteLockType lock(mtx);
    for (auto alloc : svmData.gpuAllocations.getGraphicsAllocations()) {
        if (alloc != nullptr) {
            internalAllocationsMap.emplace(svmData.getAllocId(), alloc);
        }
    }
}

void SVMAllocsManager::removeFromAllocsForIndirectAccess(SvmAllocationData &svmData) {
    std::unique_lock<std::mutex> lockForIndirect(mtxForIndirectAccess);
    ContainerReadWriteLockType lock(mtx);
    internalAllocationsMap.erase(svmData.getAllocId());
}

void SVMAllocsManager::reassignAllocIdForIndirectAccess(SvmAllocationData &svmData) {
    if (false == this->isAllocIdScannedForIndirectAccess(svmData.getAllocId())) {
        return;
    }
    std::unique_lock<std::mutex> lockForIndirect(mtxForIndirectAccess);
    ContainerReadWriteLockType lock(mtx);
    const auto previousAllocId = svmData.getAllocId();
    svmData.setAllocId(++this->allocationsCounter);
    while (auto node = internalAllocationsMap.extract(previousAllocId)) {
        node.key() = svmData.getAllocId();
        internalAllocationsMap.insert(std::move(node));
    }
}

void SVMAllocsManager::insertSVMAlloc(const SvmAllocationData &svmAllocData) {
    insertSVMAlloc(reinterpret_cast<void *>(svmAllocData.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddressWithoutOffset()), svmAllocData);
}

void SVMAllocsManager::removeFromSvmAllocs(const SvmAllocationData &svmAllocData) {
    auto graphicsAllocation = svmAllocData.gpuAllocations.getDefaultGraphicsAllocation();
    const auto removed = svmAllocs.remove(reinterpret_cast<void *>(graphicsAllocation->getGpuAddressWithoutOffset()));
    if (0u != graphicsAllocation->getAllocationOffset() && !removed) {
        svmAllocs.remove(reinterpret_cast<void *>(graphicsAllocation->getGpuAddress()));
    }
}

void SVMAllocsManager::removeSVMAlloc(const SvmAllocationData &svmAllocData) {
    ContainerReadWriteLockType lock(mtx);
    internalAllocationsMap.erase(svmAllocData.getAllocId());
    removeFromSvmAllocs(svmAllocData);
    ++this->freedAllocationsCounter;
}

bool SVMAllocsManager::freeSVMAlloc(void *ptr, bool blocking) {
    if (getNumClaimableDeferFreeAllocs() > 0) {
        this->freeSVMAllocDeferImpl();
    }
    SvmAllocationData *svmData = getSVMAlloc(ptr);
    if (svmData) {
        const auto freePolicy = blocking ? FreePolicyType::blocking : FreePolicyType::none;
        if (this->tryFreeViaReuseCache(ptr, *svmData, freePolicy)) {
            return true;
        }
        this->freeSVMAllocImpl(ptr, freePolicy, svmData);
        return true;
    }
    return false;
}

bool SVMAllocsManager::tryFreeViaReuseCache(void *ptr, SvmAllocationData &svmData, FreePolicyType policy) {
    SvmAllocationCache *cache = nullptr;
    if (InternalMemoryType::deviceUnifiedMemory == svmData.memoryType) {
        DEBUG_BREAK_IF(nullptr == svmData.device);
        cache = this->usmDeviceAllocationsCaches[svmData.device->getRootDeviceIndex()].get();
    } else if (InternalMemoryType::hostUnifiedMemory == svmData.memoryType) {
        cache = this->usmHostAllocationsCache.get();
    } else if (InternalMemoryType::sharedUnifiedMemory == svmData.memoryType) {
        cache = this->usmSharedAllocationsCache.get();
        if (auto pageFaultManager = this->memoryManager->getPageFaultManager();
            cache && svmData.cpuAllocation && pageFaultManager) {
            pageFaultManager->removeAllocation(ptr);
        }
    }
    if (nullptr == cache) {
        return false;
    }
    return cache->insert(svmData.gpuAllocations.getDefaultGraphicsAllocation()->getUnderlyingBufferSize(), ptr, &svmData, policy);
}

void SVMAllocsManager::setPeerAllocationsCallbacks(PeerAllocationsFn peerAllocationsFn, ReleasePeerAllocationsFn releasePeerAllocationsFn) {
    this->peerAllocationsFn = std::move(peerAllocationsFn);
    this->releasePeerAllocationsFn = std::move(releasePeerAllocationsFn);
}

bool SVMAllocsManager::isAnyPeerAllocationInUse(const void *ptr) {
    if (this->peerAllocationsFn) {
        for (auto peerAllocation : this->peerAllocationsFn(ptr)) {
            if (this->memoryManager->allocInUse(*peerAllocation)) {
                return true;
            }
        }
    }
    return false;
}

void SVMAllocsManager::waitForPeerAllocationsCompletion(const void *ptr) {
    if (this->peerAllocationsFn) {
        for (auto peerAllocation : this->peerAllocationsFn(ptr)) {
            this->memoryManager->waitForEnginesCompletion(*peerAllocation);
        }
    }
}

bool SVMAllocsManager::freeSVMAllocDefer(void *ptr) {

    if (getNumClaimableDeferFreeAllocs() > 0) {
        this->freeSVMAllocDeferImpl();
    }

    SvmAllocationData *svmData = getSVMAlloc(ptr);
    if (svmData) {
        if (this->tryFreeViaReuseCache(ptr, *svmData, FreePolicyType::defer)) {
            return true;
        }
        this->freeSVMAllocImpl(ptr, FreePolicyType::defer, svmData);
        return true;
    }
    return false;
}

void SVMAllocsManager::waitForEnginesCompletion(SvmAllocationData *allocationData) {
    if (allocationData->cpuAllocation) {
        this->memoryManager->waitForEnginesCompletion(*allocationData->cpuAllocation);
    }

    for (auto &gpuAllocation : allocationData->gpuAllocations.getGraphicsAllocations()) {
        if (gpuAllocation) {
            this->memoryManager->waitForEnginesCompletion(*gpuAllocation);
        }
    }
}

namespace {
// An allocation reachable through indirect access is made resident once per csr and then
// left always resident, so its task count stops advancing while later submissions can still
// access it. For such an allocation the csr's latestSentTaskCount is the only current bound.
GraphicsAllocation *getAllocationKeptResidentForIndirectAccess(SvmAllocationData *allocationData, CommandStreamReceiver *commandStreamReceiver) {
    auto gpuAllocation = allocationData->gpuAllocations.getGraphicsAllocation(commandStreamReceiver->getRootDeviceIndex());
    if (nullptr == gpuAllocation ||
        false == gpuAllocation->isAlwaysResident(commandStreamReceiver->getOsContext().getContextId())) {
        return nullptr;
    }
    return gpuAllocation;
}
} // namespace

void SVMAllocsManager::captureEngineCompletionSnapshot(SvmAllocationData *allocationData, EngineCompletionSnapshot &snapshot) {
    if (allocationData->cpuAllocation) {
        this->memoryManager->captureEngineCompletionSnapshot(*allocationData->cpuAllocation, snapshot);
    }

    for (auto &gpuAllocation : allocationData->gpuAllocations.getGraphicsAllocations()) {
        if (gpuAllocation) {
            this->memoryManager->captureEngineCompletionSnapshot(*gpuAllocation, snapshot);
        }
    }

    ContainerReadLockType lock(mtx);
    for (auto &[commandStreamReceiver, tracker] : this->indirectAllocationsResidency) {
        if (nullptr == getAllocationKeptResidentForIndirectAccess(allocationData, commandStreamReceiver)) {
            continue;
        }
        auto snapshotEntry = std::find_if(snapshot.begin(), snapshot.end(), [&commandStreamReceiver](const auto &entry) {
            return entry.first == commandStreamReceiver;
        });
        if (snapshotEntry == snapshot.end()) {
            snapshot.push_back({commandStreamReceiver, tracker.latestSentTaskCount});
        } else {
            snapshotEntry->second = std::max(snapshotEntry->second, tracker.latestSentTaskCount);
        }
    }
}

void SVMAllocsManager::applyIndirectAccessTaskCountFloor(SvmAllocationData *allocationData) {
    // Read lock covers the residency map; it is written only under the write lock. The task
    // count write races with CommandStreamReceiver::makeResident the same way
    // prepareIndirectAllocationForDestruction does - both writers are monotonic towards
    // latestSentTaskCount. Kept separate from that function because the pool allocation
    // survives the chunk free and must stay always resident.
    if (false == this->isAllocIdScannedForIndirectAccess(allocationData->getAllocId())) {
        return;
    }
    ContainerReadLockType lock(mtx);
    for (auto &[commandStreamReceiver, tracker] : this->indirectAllocationsResidency) {
        auto gpuAllocation = getAllocationKeptResidentForIndirectAccess(allocationData, commandStreamReceiver);
        if (nullptr == gpuAllocation) {
            continue;
        }
        const auto osContextId = commandStreamReceiver->getOsContext().getContextId();
        if (gpuAllocation->getTaskCount(osContextId) < tracker.latestSentTaskCount) {
            gpuAllocation->updateTaskCount(tracker.latestSentTaskCount, osContextId);
        }
    }
}

void SVMAllocsManager::freeSVMAllocImpl(void *ptr, FreePolicyType policy, SvmAllocationData *svmData) {
    auto isOwnTaskCountFinal = policy == FreePolicyType::none || svmData->isSavedForReuse;
    this->prepareIndirectAllocationForDestruction(svmData, isOwnTaskCountFinal);

    if (policy == FreePolicyType::blocking) {
        this->waitForEnginesCompletion(svmData);
        this->waitForPeerAllocationsCompletion(ptr);
    } else if (policy == FreePolicyType::defer) {
        if (svmData->cpuAllocation) {
            if (this->memoryManager->allocInUse(*svmData->cpuAllocation)) {
                std::lock_guard<ContainerMutexType> lock(mtx);
                if (svmDeferFreeAllocs.get(ptr) == nullptr) {
                    this->svmDeferFreeAllocs.insert(*svmData);
                }
                return;
            }
        }
        for (auto &gpuAllocation : svmData->gpuAllocations.getGraphicsAllocations()) {
            if (gpuAllocation) {
                if (this->memoryManager->allocInUse(*gpuAllocation)) {
                    std::lock_guard<ContainerMutexType> lock(mtx);
                    if (svmDeferFreeAllocs.get(ptr) == nullptr) {
                        this->svmDeferFreeAllocs.insert(*svmData);
                    }
                    return;
                }
            }
        }
        if (this->isAnyPeerAllocationInUse(ptr)) {
            std::lock_guard<ContainerMutexType> lock(mtx);
            if (svmDeferFreeAllocs.get(ptr) == nullptr) {
                this->svmDeferFreeAllocs.insert(*svmData);
            }
            return;
        }
    }
    if (this->releasePeerAllocationsFn) {
        this->releasePeerAllocationsFn(ptr);
    }
    auto pageFaultManager = this->memoryManager->getPageFaultManager();
    if (svmData->cpuAllocation && pageFaultManager) {
        pageFaultManager->removeAllocation(svmData->cpuAllocation->getUnderlyingBuffer());
    }
    if (svmData->gpuAllocations.getAllocationType() == AllocationType::svmZeroCopy) {
        freeZeroCopySvmAllocation(svmData);
    } else {
        freeSvmAllocationWithDeviceStorage(svmData);
    }
}

SVMAllocsManager::MapBasedAllocationTracker::SvmAllocationContainer SVMAllocsManager::claimQueuedDeferFreeAllocsAsInFlight() {
    MapBasedAllocationTracker::SvmAllocationContainer claimedAllocs;

    ContainerReadWriteLockType lock(mtx);
    deferFreeInFlight.fetch_add(svmDeferFreeAllocs.allocations.size());
    claimedAllocs.swap(svmDeferFreeAllocs.allocations);

    return claimedAllocs;
}

void SVMAllocsManager::freeSVMAllocDeferImpl(FreePolicyType policy) {
    auto claimedAllocs = this->claimQueuedDeferFreeAllocsAsInFlight();

    for (const auto &claimedAlloc : claimedAllocs) {
        void *ptr = reinterpret_cast<void *>(claimedAlloc.second.gpuAllocations.getDefaultGraphicsAllocation()->getGpuAddress());
        auto *svmData = this->getSVMAlloc(ptr);
        if (svmData != nullptr) {
            this->freeSVMAllocImpl(ptr, policy, svmData);
        }
        deferFreeInFlight.fetch_sub(1u);
    }
}

void SVMAllocsManager::drainAllDeferFreeAllocsBlocking() {
    constexpr uint32_t yieldsBeforeSleeping = 64u;
    constexpr auto sleepDuration = std::chrono::microseconds(100);
    uint32_t yieldsSpent = 0u;

    while (true) {
        const auto counts = this->getDeferFreeAllocCounts();
        if (0u == counts.outstanding()) {
            return;
        }
        if (counts.claimable > 0u) {
            this->freeSVMAllocDeferImplBlocking();
            yieldsSpent = 0u;
            continue;
        }
        if (yieldsSpent < yieldsBeforeSleeping) {
            yieldsSpent++;
            std::this_thread::yield();
        } else {
            NEO::sleep(sleepDuration);
        }
    }
}

void SVMAllocsManager::cleanupUSMAllocCaches() {
    for (auto &usmDeviceAllocationsCache : this->usmDeviceAllocationsCaches) {
        if (usmDeviceAllocationsCache) {
            usmDeviceAllocationsCache->cleanup();
            usmDeviceAllocationsCache.reset(nullptr);
        }
    }
    if (this->usmHostAllocationsCache) {
        this->usmHostAllocationsCache->cleanup();
        this->usmHostAllocationsCache.reset(nullptr);
    }
    if (this->usmSharedAllocationsCache) {
        this->usmSharedAllocationsCache->cleanup();
        this->usmSharedAllocationsCache.reset(nullptr);
    }
}

void SVMAllocsManager::trimUSMAllocCaches() {
    for (auto &usmDeviceAllocationsCache : this->usmDeviceAllocationsCaches) {
        if (usmDeviceAllocationsCache) {
            usmDeviceAllocationsCache->trim();
        }
    }
    if (this->usmHostAllocationsCache) {
        this->usmHostAllocationsCache->trim();
    }
    if (this->usmSharedAllocationsCache) {
        this->usmSharedAllocationsCache->trim();
    }
}

void SVMAllocsManager::trimUSMDeviceAllocCacheOfRootDevice(uint32_t rootDeviceIndex) {
    if (auto usmDeviceAllocationsCache = this->usmDeviceAllocationsCaches[rootDeviceIndex].get()) {
        usmDeviceAllocationsCache->trimOldAllocs(std::chrono::high_resolution_clock::now(), true);
    }
}

size_t SVMAllocsManager::getRecycledDeviceMemorySize(const Device &device) {
    auto usmDeviceAllocationsCache = this->usmDeviceAllocationsCaches[device.getRootDeviceIndex()].get();
    size_t recycledSize = usmDeviceAllocationsCache ? usmDeviceAllocationsCache->getSavedSize(device) : 0u;
    ContainerReadLockType lock(mtx);
    for (const auto &[_, svmData] : svmDeferFreeAllocs.allocations) {
        if (svmData.memoryType == InternalMemoryType::deviceUnifiedMemory && !svmData.isImportedAllocation && isAllocatedOnDevice(svmData, device)) {
            const auto &graphicsAllocation = *svmData.gpuAllocations.getDefaultGraphicsAllocation();
            recycledSize += getRecyclableSize(*this->memoryManager, graphicsAllocation, graphicsAllocation.getUnderlyingBufferSize());
        }
    }
    return recycledSize;
}

void SVMAllocsManager::trimUSMHostAllocCache() {
    this->usmHostAllocationsCache->trim();
}

void SVMAllocsManager::trimUSMSharedAllocCache() {
    this->usmSharedAllocationsCache->trim();
}

void *SVMAllocsManager::createZeroCopySvmAllocation(size_t size, const SvmAllocationProperties &svmProperties,
                                                    const RootDeviceIndicesContainer &rootDeviceIndices,
                                                    const std::map<uint32_t, DeviceBitfield> &subdeviceBitfields) {

    auto rootDeviceIndex = *rootDeviceIndices.begin();
    auto &deviceBitfield = subdeviceBitfields.at(rootDeviceIndex);
    AllocationProperties properties{rootDeviceIndex,
                                    true, // allocateMemory
                                    size,
                                    AllocationType::svmZeroCopy,
                                    false, // isMultiStorageAllocation
                                    deviceBitfield};
    MemoryPropertiesHelper::fillCachePolicyInProperties(properties, false, svmProperties.readOnly, false, properties.cacheRegion);

    RootDeviceIndicesContainer rootDeviceIndicesVector(rootDeviceIndices);

    auto maxRootDeviceIndex = *std::max_element(rootDeviceIndices.begin(), rootDeviceIndices.end(), std::less<uint32_t const>());
    SvmAllocationData allocData(maxRootDeviceIndex);

    void *usmPtr = memoryManager->createMultiGraphicsAllocationInSystemMemoryPool(rootDeviceIndicesVector, properties, allocData.gpuAllocations);
    if (!usmPtr) {
        return nullptr;
    }
    for (const auto &rootDeviceIndex : rootDeviceIndices) {
        auto allocation = allocData.gpuAllocations.getGraphicsAllocation(rootDeviceIndex);
        allocation->setMemObjectsAllocationWithWritableFlags(!svmProperties.readOnly && !svmProperties.hostPtrReadOnly);
        allocation->setCoherent(svmProperties.coherent);
    }
    allocData.size = size;
    allocData.setAllocId(++this->allocationsCounter);

    insertSVMAlloc(usmPtr, allocData);
    return usmPtr;
}

void *SVMAllocsManager::createUnifiedAllocationWithDeviceStorage(size_t size, const SvmAllocationProperties &svmProperties, const UnifiedMemoryProperties &unifiedMemoryProperties) {
    memoryManager->initPageFaultManager();

    auto rootDeviceIndex = unifiedMemoryProperties.getRootDeviceIndex();
    auto externalPtr = reinterpret_cast<void *>(unifiedMemoryProperties.allocationFlags.hostptr);
    bool useExternalHostPtrForCpu = externalPtr != nullptr;
    const auto &hwInfo = *memoryManager->peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    const size_t svmCpuAlignment = hwInfo.caps.svmCpuAlignment;

    auto minCpuAlignment = (debugManager.flags.AlignLocalMemoryVaTo2MB.get() == 1) ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;

    const size_t effectiveSvmCpuAlignment = std::max(minCpuAlignment, svmCpuAlignment);
    const size_t alignment = alignUpNonZero<size_t>(unifiedMemoryProperties.alignment, effectiveSvmCpuAlignment);
    const size_t alignedCpuSize = alignUp<size_t>(size, alignment);
    DeviceBitfield subDevices = unifiedMemoryProperties.subdeviceBitfields.at(rootDeviceIndex);
    AllocationProperties cpuProperties{rootDeviceIndex,
                                       !useExternalHostPtrForCpu, // allocateMemory
                                       alignedCpuSize, AllocationType::svmCpu,
                                       false, // isMultiStorageAllocation
                                       subDevices};
    cpuProperties.alignment = alignment;
    cpuProperties.flags.isUSMHostAllocation = useExternalHostPtrForCpu;
    cpuProperties.forceKMDAllocation = true;
    cpuProperties.makeGPUVaDifferentThanCPUPtr = true;
    auto cacheRegion = MemoryPropertiesHelper::getCacheRegion(unifiedMemoryProperties.allocationFlags);
    MemoryPropertiesHelper::fillCachePolicyInProperties(cpuProperties, false, svmProperties.readOnly, false, cacheRegion);
    GraphicsAllocation *allocationCpu = memoryManager->allocateGraphicsMemoryWithProperties(cpuProperties, externalPtr);
    if (!allocationCpu) {
        return nullptr;
    }
    setUnifiedAllocationProperties(allocationCpu, svmProperties);
    void *svmPtr = allocationCpu->getUnderlyingBuffer();
    UNRECOVERABLE_IF(useExternalHostPtrForCpu && (externalPtr != svmPtr));

    const size_t alignedGpuSize = alignUp<size_t>(size, MemoryConstants::pageSize64k);
    AllocationProperties gpuProperties{rootDeviceIndex,
                                       false,
                                       alignedGpuSize,
                                       AllocationType::svmGpu,
                                       false,
                                       subDevices.count() > 1,
                                       subDevices};

    gpuProperties.alignment = alignment;
    auto compressionSupported = false;
    if (unifiedMemoryProperties.device) {
        compressionSupported = isUsmCompressionSupported(*unifiedMemoryProperties.device);
        compressionSupported &= memoryManager->isCompressionSupportedForShareable(unifiedMemoryProperties.allocationFlags.flags.shareable);
    }
    gpuProperties.flags.preferCompressed = compressionSupported;

    MemoryPropertiesHelper::fillCachePolicyInProperties(gpuProperties, false, svmProperties.readOnly, false, cacheRegion);
    GraphicsAllocation *allocationGpu = memoryManager->allocateGraphicsMemoryWithProperties(gpuProperties, svmPtr);
    if (!allocationGpu) {
        memoryManager->freeGraphicsMemory(allocationCpu);
        return nullptr;
    }
    setUnifiedAllocationProperties(allocationGpu, svmProperties);

    SvmAllocationData allocData(rootDeviceIndex);
    allocData.gpuAllocations.addAllocation(allocationGpu);
    allocData.cpuAllocation = allocationCpu;
    allocData.device = unifiedMemoryProperties.device;
    allocData.pageSizeForAlignment = effectiveSvmCpuAlignment;
    allocData.size = size;
    allocData.setAllocId(++this->allocationsCounter);
    allocData.ipcHandleTypeFlags = unifiedMemoryProperties.ipcHandleTypeFlags;

    insertSVMAlloc(svmPtr, allocData);
    return svmPtr;
}

void SVMAllocsManager::freeSVMData(SvmAllocationData *svmData) {
    std::unique_lock<std::mutex> lockForIndirect(mtxForIndirectAccess);
    ContainerReadWriteLockType lock(mtx);
    internalAllocationsMap.erase(svmData->getAllocId());
    removeFromSvmAllocs(*svmData);
    ++this->freedAllocationsCounter;
}

void SVMAllocsManager::freeZeroCopySvmAllocation(SvmAllocationData *svmData) {
    auto gpuAllocations = svmData->gpuAllocations;
    freeSVMData(svmData);
    for (const auto &graphicsAllocation : gpuAllocations.getGraphicsAllocations()) {
        memoryManager->freeGraphicsMemory(graphicsAllocation);
    }
}

void SVMAllocsManager::initUsmDeviceAllocationsCache(Device &device) {
    auto &usmDeviceAllocationsCache = this->usmDeviceAllocationsCaches[device.getRootDeviceIndex()];
    usmDeviceAllocationsCache.reset(new SvmAllocationCache);
    usmDeviceAllocationsCache->allocations.reserve(128u);
    usmDeviceAllocationsCache->svmAllocsManager = this;
    usmDeviceAllocationsCache->memoryManager = memoryManager;
    if (auto usmReuseCleaner = device.getExecutionEnvironment()->unifiedMemoryReuseCleaner.get()) {
        usmReuseCleaner->registerAllocationCache(usmDeviceAllocationsCache.get());
    }
}

void SVMAllocsManager::initUsmHostAllocationsCache() {
    this->usmHostAllocationsCache.reset(new SvmAllocationCache);
    this->usmHostAllocationsCache->allocations.reserve(128u);
    this->usmHostAllocationsCache->svmAllocsManager = this;
    this->usmHostAllocationsCache->memoryManager = memoryManager;
    if (auto usmReuseCleaner = this->memoryManager->peekExecutionEnvironment().unifiedMemoryReuseCleaner.get()) {
        usmReuseCleaner->registerAllocationCache(this->usmHostAllocationsCache.get());
    }
}

void SVMAllocsManager::initUsmSharedAllocationsCache(Device &device) {
    this->usmSharedAllocationsCache.reset(new SvmAllocationCache);
    this->usmSharedAllocationsCache->allocations.reserve(128u);
    this->usmSharedAllocationsCache->svmAllocsManager = this;
    this->usmSharedAllocationsCache->memoryManager = memoryManager;
    this->usmSharedAllocationsCache->usesSharedUsmReuseInfo = true;
    const auto rootDeviceIndex = device.getRootDeviceIndex();
    const bool roundTo2MB = memoryManager->isKmdMigrationAvailable(rootDeviceIndex) ||
                            debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.get() ||
                            device.getProductHelper().is2MBLocalMemAlignmentEnabled();
    this->usmSharedAllocationsCache->allocationSizeAlignment =
        roundTo2MB ? MemoryConstants::pageSize2M : MemoryConstants::pageSize64k;
    if (auto usmReuseCleaner = device.getExecutionEnvironment()->unifiedMemoryReuseCleaner.get()) {
        usmReuseCleaner->registerAllocationCache(this->usmSharedAllocationsCache.get());
    }
}

void SVMAllocsManager::initUsmAllocationsCaches(const std::vector<Device *> &rootDevices) {
    const bool isHwModeSelected = NEO::DeviceFactory::isHwModeSelected();
    const bool requireUpdatingAllocsForIndirectAccess = debugManager.flags.SetCommandStreamReceiver.get() > 0;
    bool anyDebuggerEnabled = false;
    bool hostUsmReuseSupported = true;
    bool sharedUsmReuseSupported = true;
    bool sharedUsmReuseBudgetAvailable = false;
    for (auto rootDevice : rootDevices) {
        anyDebuggerEnabled |= nullptr != rootDevice->getDebugger();
        hostUsmReuseSupported &= rootDevice->getProductHelper().isHostUsmAllocationReuseSupported();
        sharedUsmReuseSupported &= rootDevice->getHardwareInfo().caps.sharedUsmAllocationReuseSupported;
        sharedUsmReuseBudgetAvailable |= rootDevice->sharedUsmReuseInfo.getMaxAllocationsSavedForReuseSize() > 0u;
        bool usmDeviceAllocationsCacheEnabled = NEO::ApiSpecificConfig::isDeviceAllocationCacheEnabled() &&
                                                rootDevice->getProductHelper().isDeviceUsmAllocationReuseSupported() &&
                                                nullptr == rootDevice->getDebugger() &&
                                                isHwModeSelected;
        if (debugManager.flags.ExperimentalEnableDeviceAllocationCache.get() != -1) {
            usmDeviceAllocationsCacheEnabled = !!debugManager.flags.ExperimentalEnableDeviceAllocationCache.get();
        }
        if (usmDeviceAllocationsCacheEnabled && rootDevice->usmReuseInfo.getMaxAllocationsSavedForReuseSize() > 0u) {
            rootDevice->getExecutionEnvironment()->initializeUnifiedMemoryReuseCleaner(rootDevice->isAnyDirectSubmissionLightEnabled());
            this->initUsmDeviceAllocationsCache(*rootDevice);
            this->usmDeviceAllocationsCaches[rootDevice->getRootDeviceIndex()]->requireUpdatingAllocsForIndirectAccess = requireUpdatingAllocsForIndirectAccess;
        }
    }

    auto &firstDevice = *rootDevices[0];
    bool usmHostAllocationsCacheEnabled = NEO::ApiSpecificConfig::isHostAllocationCacheEnabled() &&
                                          hostUsmReuseSupported &&
                                          !anyDebuggerEnabled &&
                                          isHwModeSelected;
    if (debugManager.flags.ExperimentalEnableHostAllocationCache.get() != -1) {
        usmHostAllocationsCacheEnabled = !!debugManager.flags.ExperimentalEnableHostAllocationCache.get();
    }
    if (usmHostAllocationsCacheEnabled && this->memoryManager->usmReuseInfo.getMaxAllocationsSavedForReuseSize() > 0u) {
        firstDevice.getExecutionEnvironment()->initializeUnifiedMemoryReuseCleaner(firstDevice.isAnyDirectSubmissionLightEnabled());
        this->initUsmHostAllocationsCache();
        this->usmHostAllocationsCache->requireUpdatingAllocsForIndirectAccess = requireUpdatingAllocsForIndirectAccess;
    }

    bool usmSharedAllocationsCacheEnabled = sharedUsmReuseSupported &&
                                            !anyDebuggerEnabled &&
                                            isHwModeSelected;
    if (debugManager.flags.ExperimentalEnableSharedAllocationCache.get() != -1) {
        usmSharedAllocationsCacheEnabled = !!debugManager.flags.ExperimentalEnableSharedAllocationCache.get();
    }
    if (usmSharedAllocationsCacheEnabled && sharedUsmReuseBudgetAvailable) {
        firstDevice.getExecutionEnvironment()->initializeUnifiedMemoryReuseCleaner(firstDevice.isAnyDirectSubmissionLightEnabled());
        this->initUsmSharedAllocationsCache(firstDevice);
        this->usmSharedAllocationsCache->requireUpdatingAllocsForIndirectAccess = requireUpdatingAllocsForIndirectAccess;
    }
}

void SVMAllocsManager::freeSvmAllocationWithDeviceStorage(SvmAllocationData *svmData) {
    auto graphicsAllocations = svmData->gpuAllocations.getGraphicsAllocations();
    GraphicsAllocation *cpuAllocation = svmData->cpuAllocation;
    bool isImportedAllocation = svmData->isImportedAllocation;
    freeSVMData(svmData);
    for (auto gpuAllocation : graphicsAllocations) {
        memoryManager->freeGraphicsMemory(gpuAllocation, isImportedAllocation);
    }
    memoryManager->freeGraphicsMemory(cpuAllocation, isImportedAllocation);
}

bool SVMAllocsManager::hasHostAllocations() {
    ContainerReadLockType lock(mtx);
    for (auto &allocation : this->svmAllocs.allocations) {
        if (allocation.second->memoryType == InternalMemoryType::hostUnifiedMemory) {
            return true;
        }
    }
    return false;
}

void SVMAllocsManager::makeIndirectAllocationsResident(CommandStreamReceiver &commandStreamReceiver, TaskCountType taskCount) {
    ContainerReadWriteLockType lock(mtx);
    bool parseAllAllocations = false;
    auto entry = indirectAllocationsResidency.find(&commandStreamReceiver);
    TaskCountType previousCounter = 0;
    if (entry == indirectAllocationsResidency.end()) {
        parseAllAllocations = true;

        InternalAllocationsTracker tracker = {};
        tracker.latestResidentObjectId = this->allocationsCounter;
        tracker.latestSentTaskCount = taskCount;
        this->maxLatestResidentObjectId = static_cast<uint32_t>(tracker.latestResidentObjectId);

        this->indirectAllocationsResidency.emplace(&commandStreamReceiver, tracker);
    } else {
        if (this->allocationsCounter > entry->second.latestResidentObjectId) {
            parseAllAllocations = true;
            previousCounter = entry->second.latestResidentObjectId;
            entry->second.latestResidentObjectId = this->allocationsCounter;
            this->maxLatestResidentObjectId = static_cast<uint32_t>(entry->second.latestResidentObjectId);
        }
        entry->second.latestSentTaskCount = taskCount;
    }
    if (parseAllAllocations) {
        auto currentCounter = this->allocationsCounter.load();
        for (auto allocationId = static_cast<uint32_t>(previousCounter + 1); allocationId <= currentCounter; allocationId++) {
            makeResidentForAllocationsWithId(allocationId, commandStreamReceiver);
        }
    }
}

void SVMAllocsManager::prepareIndirectAllocationForDestruction(SvmAllocationData *allocationData, bool isOwnTaskCountFinal) {
    ContainerReadWriteLockType lock(mtx);
    if (this->indirectAllocationsResidency.size() > 0u) {
        for (auto &internalAllocationsHandling : this->indirectAllocationsResidency) {
            auto commandStreamReceiver = internalAllocationsHandling.first;
            auto gpuAllocation = allocationData->gpuAllocations.getGraphicsAllocation(commandStreamReceiver->getRootDeviceIndex());
            if (gpuAllocation == nullptr) {
                continue;
            }

            // Own task count bounds every legal use after a non-blocking free (application guarantee) or a cache insert (task count floor).
            TaskCountType desiredTaskCount = std::max(internalAllocationsHandling.second.latestSentTaskCount, gpuAllocation->getTaskCount(commandStreamReceiver->getOsContext().getContextId()));
            if (isOwnTaskCountFinal) {
                desiredTaskCount = gpuAllocation->getTaskCount(commandStreamReceiver->getOsContext().getContextId());
            }
            if (gpuAllocation->isAlwaysResident(commandStreamReceiver->getOsContext().getContextId())) {
                gpuAllocation->updateResidencyTaskCount(GraphicsAllocation::objectNotResident, commandStreamReceiver->getOsContext().getContextId());
                gpuAllocation->updateResidencyTaskCount(desiredTaskCount, commandStreamReceiver->getOsContext().getContextId());
                gpuAllocation->updateTaskCount(desiredTaskCount, commandStreamReceiver->getOsContext().getContextId());
            }
        }
    }
}

SvmMapOperation *SVMAllocsManager::getSvmMapOperation(const void *ptr) {
    ContainerReadLockType lock(mtx);
    return svmMapOperations.get(ptr);
}

void SVMAllocsManager::insertSvmMapOperation(void *regionSvmPtr, size_t regionSize, void *baseSvmPtr, size_t offset, bool readOnlyMap) {
    SvmMapOperation svmMapOperation;
    svmMapOperation.regionSvmPtr = regionSvmPtr;
    svmMapOperation.baseSvmPtr = baseSvmPtr;
    svmMapOperation.offset = offset;
    svmMapOperation.regionSize = regionSize;
    svmMapOperation.readOnlyMap = readOnlyMap;
    ContainerReadWriteLockType lock(mtx);
    svmMapOperations.insert(svmMapOperation);
}

void SVMAllocsManager::removeSvmMapOperation(const void *regionSvmPtr) {
    ContainerReadWriteLockType lock(mtx);
    svmMapOperations.remove(regionSvmPtr);
}

AllocationType SVMAllocsManager::getGraphicsAllocationTypeAndCompressionPreference(const UnifiedMemoryProperties &unifiedMemoryProperties, bool &compressionEnabled) const {
    compressionEnabled = false;

    AllocationType allocationType = AllocationType::bufferHostMemory;
    if (unifiedMemoryProperties.memoryType == InternalMemoryType::deviceUnifiedMemory) {
        if (unifiedMemoryProperties.allocationFlags.allocFlags.allocWriteCombined) {
            allocationType = AllocationType::writeCombined;
        } else {
            UNRECOVERABLE_IF(nullptr == unifiedMemoryProperties.device);
            if (isUsmCompressionSupported(*unifiedMemoryProperties.device) && !unifiedMemoryProperties.allocationFlags.allocFlags.rtAllocation &&
                !unifiedMemoryProperties.allocationFlags.flags.uncompressedHint) {
                compressionEnabled = true;
            }
            if (unifiedMemoryProperties.requestedAllocationType != AllocationType::unknown) {
                allocationType = unifiedMemoryProperties.requestedAllocationType;
            } else {
                allocationType = AllocationType::buffer;
            }
        }
    }
    return allocationType;
}

static uint32_t getSubDeviceId(Device &device) {
    if (!device.isSubDevice()) {
        uint32_t deviceBitField = static_cast<uint32_t>(device.getDeviceBitfield().to_ulong());
        if (device.getDeviceBitfield().count() > 1) {
            deviceBitField &= ~deviceBitField + 1;
        }
        return Math::log2(deviceBitField);
    }
    return static_cast<NEO::SubDevice *>(&device)->getSubDeviceIndex();
};

static NEO::SubDeviceIdsVec getSubDeviceIds(CommandStreamReceiver &csr) {
    SubDeviceIdsVec subDeviceIds;
    for (auto subDeviceId = 0u; subDeviceId < csr.getOsContext().getDeviceBitfield().size(); subDeviceId++) {
        if (csr.getOsContext().getDeviceBitfield().test(subDeviceId)) {
            subDeviceIds.push_back(subDeviceId);
        }
    }
    return subDeviceIds;
};

bool SVMAllocsManager::sharedSystemMemAdvise(Device &callingDevice, Device &targetDevice, MemAdvise memAdviseOp, const void *ptr, const size_t size) {

    return (memoryManager->setSharedSystemMemAdvise(ptr, size, memAdviseOp, callingDevice, targetDevice));
}

void SVMAllocsManager::prefetchMemory(Device &device, CommandStreamReceiver &commandStreamReceiver, const void *ptr, const size_t size) {

    auto svmData = getSVMAlloc(ptr);

    if (!svmData) {
        if (device.areSharedSystemAllocationsAllowed()) {
            // Single vm_id for shared system USM allocation
            auto subDeviceIds = SubDeviceIdsVec{getSubDeviceId(device)};
            memoryManager->prefetchSharedSystemAlloc(ptr, size, subDeviceIds, device.getRootDeviceIndex());
        }
        return;
    }

    if ((memoryManager->isKmdMigrationAvailable(device.getRootDeviceIndex()) &&
         (svmData->memoryType == InternalMemoryType::sharedUnifiedMemory))) {
        auto gfxAllocation = svmData->gpuAllocations.getGraphicsAllocation(device.getRootDeviceIndex());
        auto subDeviceIds = commandStreamReceiver.getActivePartitions() > 1 ? getSubDeviceIds(commandStreamReceiver) : SubDeviceIdsVec{getSubDeviceId(device)};
        if (gfxAllocation == nullptr) {
            if (memoryManager->isSharedSystemBackedAllocation(*svmData->gpuAllocations.getDefaultGraphicsAllocation())) {
                memoryManager->prefetchSharedSystemAlloc(ptr, size, subDeviceIds, device.getRootDeviceIndex());
            }
            return;
        }
        memoryManager->setMemPrefetch(gfxAllocation, subDeviceIds, device.getRootDeviceIndex());
    }
}

void SVMAllocsManager::prefetchSVMAllocs(Device &device, CommandStreamReceiver &commandStreamReceiver) {
    ContainerReadLockType lock(mtx);

    auto subDeviceIds = commandStreamReceiver.getActivePartitions() > 1 ? getSubDeviceIds(commandStreamReceiver) : SubDeviceIdsVec{getSubDeviceId(device)};
    if (memoryManager->isKmdMigrationAvailable(device.getRootDeviceIndex())) {
        for (auto &allocation : this->svmAllocs.allocations) {
            NEO::SvmAllocationData svmData = *allocation.second;

            if (svmData.memoryType == InternalMemoryType::sharedUnifiedMemory) {
                auto gfxAllocation = svmData.gpuAllocations.getGraphicsAllocation(device.getRootDeviceIndex());
                if (gfxAllocation == nullptr) {
                    continue;
                }
                memoryManager->setMemPrefetch(gfxAllocation, subDeviceIds, device.getRootDeviceIndex());
            }
        }
    }
}

bool SVMAllocsManager::sharedSystemAtomicAccess(Device &device, AtomicAccessMode mode, const void *ptr, const size_t size) {

    // All vm_ids on a single device for shared system USM allocation
    auto subDeviceIds = NEO::SubDevice::getSubDeviceIdsFromDevice(device);

    return memoryManager->setSharedSystemAtomicAccess(ptr, size, mode, subDeviceIds, device.getRootDeviceIndex());
}

AtomicAccessMode SVMAllocsManager::getSharedSystemAtomicAccess(Device &device, const void *ptr, const size_t size) {
    // All vm_ids on a single device for shared system USM allocation
    auto subDeviceIds = NEO::SubDevice::getSubDeviceIdsFromDevice(device);

    return memoryManager->getSharedSystemAtomicAccess(ptr, size, subDeviceIds, device.getRootDeviceIndex());
}

std::unique_lock<std::mutex> SVMAllocsManager::obtainOwnership() {
    return std::unique_lock<std::mutex>(mtxForIndirectAccess);
}

SVMAllocsManager::ContainerReadLockTypeRAIIHelper SVMAllocsManager::obtainReadContainerLock() {
    return ContainerReadLockTypeRAIIHelper(*this);
}

void SVMAllocsManager::insertSVMAlloc(void *svmPtr, const SvmAllocationData &allocData) {
    ContainerReadWriteLockType lock(mtx);
    this->svmAllocs.insert(svmPtr, allocData);
    UNRECOVERABLE_IF(internalAllocationsMap.contains(allocData.getAllocId()));
    for (auto alloc : allocData.gpuAllocations.getGraphicsAllocations()) {
        if (alloc != nullptr) {
            internalAllocationsMap.emplace(allocData.getAllocId(), alloc);
        }
    }
}

/**
 * @brief This method calls makeResident for allocation with specific allocId.
 * Since single allocation id might be shared for different allocations in multi gpu scenario,
 * this method iterates over all of these allocations and selects correct one based on device index
 *
 * @param[in] allocationId id of the allocation which should be resident
 * @param[in] csr command stream receiver which will make allocation resident
 */
void SVMAllocsManager::makeResidentForAllocationsWithId(uint32_t allocationId, CommandStreamReceiver &csr) {
    for (auto [iter, rangeEnd] = internalAllocationsMap.equal_range(allocationId); iter != rangeEnd; ++iter) {
        auto gpuAllocation = iter->second;
        if (gpuAllocation->getRootDeviceIndex() != csr.getRootDeviceIndex()) {
            continue;
        }
        csr.makeResident(*gpuAllocation);
        gpuAllocation->updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, csr.getOsContext().getContextId());
        gpuAllocation->setEvictable(false);
    }
}

bool SVMAllocsManager::submitIndirectAllocationsAsPack(CommandStreamReceiver &csr) {
    auto submitAsPack = memoryManager->allowIndirectAllocationsAsPack(csr.getRootDeviceIndex()) && !csr.isTbxMode();
    if (debugManager.flags.MakeIndirectAllocationsResidentAsPack.get() != -1) {
        submitAsPack = !!NEO::debugManager.flags.MakeIndirectAllocationsResidentAsPack.get();
    }

    if (submitAsPack) {
        makeIndirectAllocationsResident(csr, csr.peekTaskCount() + 1u);
    }
    return submitAsPack;
}
} // namespace NEO
