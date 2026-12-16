/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/memory_manager.h"

#include "shared/source/ail/ail_configuration.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/csr_definitions.h"
#include "shared/source/command_stream/task_count_helper.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/page_table_mngr.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/app_resource_classification.h"
#include "shared/source/helpers/bindless_heaps_helper.h"
#include "shared/source/helpers/bit_helpers.h"
#include "shared/source/helpers/blit_helper.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/heap_assigner.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/string_helpers.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/allocations_list.h"
#include "shared/source/memory_manager/compression_selector.h"
#include "shared/source/memory_manager/deferrable_allocation_deletion.h"
#include "shared/source/memory_manager/deferred_deleter.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/memory_manager/host_ptr_manager.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/memory_manager/local_memory_usage.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"
#include "shared/source/memory_manager/prefetch_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"
#include "shared/source/utilities/cpu_info.h"
#include "shared/source/utilities/host_clock.h"
#include "shared/source/utilities/logger_neo_only.h"

#include <algorithm>
#include <iostream>
#include <ranges>
#include <set>

namespace NEO {
uint32_t MemoryManager::maxOsContextCount = 0u;

MemoryManager::MemoryManager(ExecutionEnvironment &executionEnvironment) : executionEnvironment(executionEnvironment), hostPtrManager(std::make_unique<HostPtrManager>()),
                                                                           multiContextResourceDestructor(std::make_unique<DeferredDeleter>()) {

    bool anyLocalMemorySupported = false;
    bool sharedSystemUsmSupported = false;
    const auto rootEnvCount = executionEnvironment.rootDeviceEnvironments.size();

    defaultEngineIndex.resize(rootEnvCount);
    checkIsaPlacementOnceFlags = std::make_unique<std::once_flag[]>(rootEnvCount);
    isaInLocalMemory.resize(rootEnvCount);
    allRegisteredEngines.resize(rootEnvCount + 1);
    secondaryEngines.resize(rootEnvCount + 1);
    localMemAllocsSize = std::make_unique<std::atomic<size_t>[]>(rootEnvCount);
    sysMemAllocsSize.store(0u);
    usmDeviceAllocationMode = toLocalMemAllocationMode(debugManager.flags.NEO_LOCAL_MEMORY_ALLOCATION_MODE.get());

    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < rootEnvCount; ++rootDeviceIndex) {
        auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex];
        auto hwInfo = rootDeviceEnvironment.getHardwareInfo();
        auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();
        internalLocalMemoryUsageBankSelector.emplace_back(new LocalMemoryUsageBankSelector(GfxCoreHelper::getSubDevicesCount(hwInfo)));
        externalLocalMemoryUsageBankSelector.emplace_back(new LocalMemoryUsageBankSelector(GfxCoreHelper::getSubDevicesCount(hwInfo)));
        this->localMemorySupported.push_back(gfxCoreHelper.getEnableLocalMemory(*hwInfo));
        this->enable64kbpages.push_back(OSInterface::osEnabled64kbPages && !!debugManager.flags.Enable64kbpages.get());

        gfxPartitions.push_back(std::make_unique<GfxPartition>(reservedCpuAddressRange));

        anyLocalMemorySupported |= this->localMemorySupported[rootDeviceIndex];
        sharedSystemUsmSupported |= Device::areSharedSystemAllocationsAllowed(*hwInfo);
        auto globalHeap = ApiSpecificConfig::getGlobalBindlessHeapConfiguration(*hwInfo);
        heapAssigners.push_back(std::make_unique<HeapAssigner>(globalHeap));
        localMemAllocsSize[rootDeviceIndex].store(0u);
    }

    if (debugManager.isTbxPageFaultManagerEnabled()) {
        initPageFaultManager();
    }

    if (anyLocalMemorySupported || sharedSystemUsmSupported) {
        prefetchManager = PrefetchManager::create();
    }

    if (debugManager.flags.EnableMultiStorageResources.get() != -1) {
        supportsMultiStorageResources = !!debugManager.flags.EnableMultiStorageResources.get();
    }

    temporaryAllocations = std::make_unique<AllocationsList>(AllocationUsage::TEMPORARY_ALLOCATION);
}

void MemoryManager::storeTemporaryAllocation(std::unique_ptr<GraphicsAllocation> &&gfxAllocation, uint32_t osContextId, TaskCountType taskCount) {
    gfxAllocation->updateTaskCount(taskCount, osContextId);
    temporaryAllocations->pushTailOne(*gfxAllocation.release());
}

using CsrLocks = StackVec<std::unique_lock<CommandStreamReceiver::MutexType>, 8>;

static bool isDriverInternalAllocationType(AllocationType allocationType) {
    return !AppResourceClassification::isApplicationResource(allocationType) ||
           GraphicsAllocation::isKernelIsaAllocationType(allocationType);
}

static bool needsCsrLockBeforeFree(const GraphicsAllocation &allocation) {
    const auto allocationType = allocation.getAllocationType();
    return allocationType == AllocationType::externalHostPtr ||
           allocationType == AllocationType::internalHostMemory;
}

static bool tryLockCsrsForAllocation(const GraphicsAllocation &allocation,
                                     const EngineControlContainer &engines,
                                     CsrLocks &csrLocks) {
    const auto numContextsToCheck = allocation.getNumRegisteredContexts();
    uint32_t numContextsMatched = 0;

    for (const auto &engine : engines) {
        if (allocation.isUsedByOsContext(engine.osContext->getContextId())) {
            csrLocks.push_back(engine.commandStreamReceiver->tryObtainUniqueOwnership());
            if (!csrLocks.back().owns_lock()) {
                csrLocks.clear();
                return false;
            }
            if (++numContextsMatched == numContextsToCheck) {
                break;
            }
        }
    }
    return true;
}

void MemoryManager::cleanTemporaryAllocations(const CommandStreamReceiver &csr, TaskCountType waitedTaskCount) {
    if (temporaryAllocations->peekHasNothingToClean()) {
        return;
    }

    auto lock = getHostPtrManager()->obtainOwnership();

    temporaryAllocations->freeOrKeepAllocations(
        [&](GraphicsAllocation &currentAlloc) {
            const auto waitedOsContextId = csr.getOsContext().getContextId();
            bool freeAllocation = false;
            CsrLocks csrLocks;

            if (currentAlloc.getHostPtrTaskCountAssignment() == 0 &&
                (!needsCsrLockBeforeFree(currentAlloc) ||
                 tryLockCsrsForAllocation(currentAlloc, getRegisteredEngines(currentAlloc.getRootDeviceIndex()), csrLocks))) {
                if (currentAlloc.isUsedByOsContext(waitedOsContextId)) {
                    if (currentAlloc.getTaskCount(waitedOsContextId) <= waitedTaskCount) {
                        if (!currentAlloc.isUsedByManyOsContexts() || !allocInUse(currentAlloc)) {
                            freeAllocation = true;
                        }
                    }
                } else if (!allocInUse(currentAlloc)) {
                    freeAllocation = true;
                }
            }

            return freeAllocation;
        },
        [&](GraphicsAllocation *currentAlloc) {
            freeGraphicsMemory(currentAlloc);
        });
}

std::unique_ptr<GraphicsAllocation> MemoryManager::obtainTemporaryAllocationWithPtr(CommandStreamReceiver *csr, size_t requiredSize, const void *requiredPtr, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound, bool writableRequired) {
    return temporaryAllocations->detachAllocation(requiredSize, requiredPtr, false, csr, allocationType, nonUsmHostPtrPartialOverlapFound, writableRequired);
}

std::unique_ptr<GraphicsAllocation> MemoryManager::obtainTemporaryAllocationWithPtr(CommandStreamReceiver *csr, size_t requiredSize, const void *requiredPtr, AllocationType allocationType) {
    return temporaryAllocations->detachAllocation(requiredSize, requiredPtr, csr, allocationType, nullptr);
}

MemoryManager::~MemoryManager() {
    for (auto &engineContainer : secondaryEngines) {
        for (auto &engine : engineContainer) {
            DEBUG_BREAK_IF(true);
            engine.osContext->decRefInternal();
        }
        engineContainer.clear();
    }
    secondaryEngines.clear();

    for (auto &engineContainer : allRegisteredEngines) {
        for (auto &engine : engineContainer) {
            engine.osContext->decRefInternal();
        }
        engineContainer.clear();
    }
    allRegisteredEngines.clear();
}

void *MemoryManager::alignedMallocWrapper(size_t bytes, size_t alignment) {
    return ::alignedMalloc(bytes, alignment);
}

void MemoryManager::alignedFreeWrapper(void *ptr) {
    ::alignedFree(ptr);
}

GmmHelper *MemoryManager::getGmmHelper(uint32_t rootDeviceIndex) {
    return executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getGmmHelper();
}

AddressRange MemoryManager::reserveCpuAddressWithZeroBaseRetry(const uint64_t requiredStartAddress, size_t size) {
    auto addressRange = reserveCpuAddress(requiredStartAddress, size);
    if ((addressRange.address == 0) && (requiredStartAddress != 0)) {
        addressRange = reserveCpuAddress(0, size);
    }
    return addressRange;
}

AddressRange MemoryManager::reserveGpuAddressOnRootDevices(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, RootDeviceIndicesContainer &reservedOnRootDeviceIndices, HeapIndex heap, size_t alignment) {
    uint32_t reservedOnRootDeviceIndex = 0;
    const auto addressRange = this->reserveGpuAddressOnHeap(requiredStartAddress, size, rootDeviceIndices, &reservedOnRootDeviceIndex, heap, alignment);
    if (addressRange.address != 0) {
        reservedOnRootDeviceIndices.pushUnique(reservedOnRootDeviceIndex);
    }
    return addressRange;
}

void MemoryManager::freeGpuAddressOnRootDevices(AddressRange addressRange, const RootDeviceIndicesContainer &rootDeviceIndices) {
    for (const auto rootDeviceIndex : rootDeviceIndices) {
        this->freeGpuAddress(addressRange, rootDeviceIndex);
    }
}

HeapIndex MemoryManager::selectInternalHeap(bool useLocalMemory) {
    return useLocalMemory ? HeapIndex::heapInternalDeviceMemory : HeapIndex::heapInternal;
}
HeapIndex MemoryManager::selectExternalHeap(bool useLocalMemory) {
    return useLocalMemory ? HeapIndex::heapExternalDeviceMemory : HeapIndex::heapExternal;
}

MemoryManager::AllocationStatus MemoryManager::registerSysMemAlloc(GraphicsAllocation *allocation) {
    if (!allocation->isSharedPhysicalMemoryMapping()) {
        this->sysMemAllocsSize += allocation->getUnderlyingBufferSize();
    }
    return AllocationStatus::Success;
}

MemoryManager::AllocationStatus MemoryManager::registerLocalMemAlloc(GraphicsAllocation *allocation, uint32_t rootDeviceIndex) {
    this->localMemAllocsSize[rootDeviceIndex] += allocation->getUnderlyingBufferSize();
    return AllocationStatus::Success;
}

void MemoryManager::zeroCpuMemoryIfRequested(const AllocationData &allocationData, void *cpuPtr, size_t size) {
    if (allocationData.flags.zeroMemory) {
        memset(cpuPtr, 0, size);
    }
}

void *MemoryManager::allocateSystemMemory(size_t size, size_t alignment) {
    // Establish a minimum alignment of 16bytes.
    constexpr size_t minAlignment = 16;
    alignment = std::max(alignment, minAlignment);
    auto restrictions = getAlignedMallocRestrictions();
    void *ptr = alignedMallocWrapper(size, alignment);

    if (restrictions == nullptr || restrictions->minAddress == 0) {
        return ptr;
    }

    if (restrictions->minAddress > reinterpret_cast<uintptr_t>(ptr) && ptr != nullptr) {
        StackVec<void *, 100> invalidMemVector;
        invalidMemVector.push_back(ptr);
        do {
            ptr = alignedMallocWrapper(size, alignment);
            if (restrictions->minAddress > reinterpret_cast<uintptr_t>(ptr) && ptr != nullptr) {
                invalidMemVector.push_back(ptr);
            } else {
                break;
            }
        } while (1);
        for (auto &it : invalidMemVector) {
            alignedFreeWrapper(it);
        }
    }

    return ptr;
}

GraphicsAllocation *MemoryManager::allocateGraphicsMemoryWithHostPtr(const AllocationData &allocationData) {
    if (deferredDeleter) {
        deferredDeleter->drain(true, false);
    }
    GraphicsAllocation *graphicsAllocation = nullptr;
    auto osStorage = hostPtrManager->prepareOsStorageForAllocation(*this, allocationData.size, allocationData.hostPtr, allocationData.rootDeviceIndex, !allocationData.flags.isUSMHostAllocation);
    if (osStorage.fragmentCount > 0) {
        graphicsAllocation = createGraphicsAllocation(osStorage, allocationData);
        if (graphicsAllocation == nullptr) {
            hostPtrManager->releaseHandleStorage(allocationData.rootDeviceIndex, osStorage);
            cleanOsHandles(osStorage, allocationData.rootDeviceIndex);
        }
    }
    return graphicsAllocation;
}

GraphicsAllocation *MemoryManager::allocateGraphicsMemoryForImageFromHostPtr(const AllocationData &allocationData) {
    bool copyRequired = isCopyRequired(*allocationData.imgInfo, allocationData.hostPtr);

    if (allocationData.hostPtr && !copyRequired) {
        return allocateGraphicsMemoryWithHostPtr(allocationData);
    }
    return nullptr;
}

void MemoryManager::cleanGraphicsMemoryCreatedFromHostPtr(GraphicsAllocation *graphicsAllocation) {
    std::unique_lock<std::recursive_mutex> hostPtrManagerLock;
    if (debugManager.flags.EnableUsmHostPtrFragments.get() == 1) {
        hostPtrManagerLock = hostPtrManager->obtainOwnership();
    }
    hostPtrManager->releaseHandleStorage(graphicsAllocation->getRootDeviceIndex(), *graphicsAllocation->fragmentsStorage);
    cleanOsHandles(*graphicsAllocation->fragmentsStorage, graphicsAllocation->getRootDeviceIndex());
}

void *MemoryManager::createMultiGraphicsAllocationInSystemMemoryPool(RootDeviceIndicesContainer &rootDeviceIndices, const AllocationProperties &requestedProperties, MultiGraphicsAllocation &multiGraphicsAllocation, void *ptr) {
    auto properties = requestedProperties;
    auto releaseAllocations = [&]() {
        for (uint32_t index = 0u; index < multiGraphicsAllocation.getGraphicsAllocations().size(); index++) {
            auto graphicsAllocation = multiGraphicsAllocation.getGraphicsAllocation(index);
            multiGraphicsAllocation.removeAllocation(index);
            freeGraphicsMemory(graphicsAllocation);
        }
    };

    properties.flags.forceSystemMemory = true;
    properties.flags.isUSMHostAllocation = true;
    for (auto &rootDeviceIndex : rootDeviceIndices) {
        if (multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndex)) {
            continue;
        }
        properties.rootDeviceIndex = rootDeviceIndex;

        if (!ptr) {
            auto graphicsAllocation = allocateGraphicsMemoryWithProperties(properties);
            if (!graphicsAllocation) {
                releaseAllocations();
                return nullptr;
            }
            multiGraphicsAllocation.addAllocation(graphicsAllocation);
            multiGraphicsAllocation.setStorageOwnerRootDeviceIndex(rootDeviceIndex);
            ptr = reinterpret_cast<void *>(graphicsAllocation->getUnderlyingBuffer());
        } else {
            properties.flags.allocateMemory = false;

            auto graphicsAllocation = createGraphicsAllocationFromExistingStorage(properties, ptr, multiGraphicsAllocation);

            if (!graphicsAllocation) {
                releaseAllocations();
                return nullptr;
            }
            multiGraphicsAllocation.addAllocation(graphicsAllocation);
        }
    }

    return ptr;
}

GraphicsAllocation *MemoryManager::createGraphicsAllocationFromSharedName(const void *name, ExternalMemoryType type, const OsHandleData &osHandleData, const AllocationProperties &properties, bool reuseSharedAllocation, AllocationStatus &status) {
    status = AllocationStatus::InvalidName;
    return nullptr;
}

GraphicsAllocation *MemoryManager::createGraphicsAllocationFromExistingStorage(AllocationProperties &properties, void *ptr, MultiGraphicsAllocation &multiGraphicsAllocation) {
    return allocateGraphicsMemoryWithProperties(properties, ptr);
}

void MemoryManager::freeSystemMemory(void *ptr) {
    ::alignedFree(ptr);
}

void MemoryManager::setNewResourceBoundOnRegisteredEngines(uint32_t rootDeviceIndex) const {
    for (auto &engine : getRegisteredEngines(rootDeviceIndex)) {
        engine.osContext->setNewResourceBound();
    }
}

void MemoryManager::registerPhysicalMemoryMapping(GraphicsAllocation &physicalAllocation) {
    std::lock_guard lock{physicalMemoryMappingsMutex};
    physicalAllocation.getPhysicalMappingsInfo().liveMappingsCount++;
    physicalAllocation.getPhysicalMappingsInfo().handlesSharedWithMappings = true;
}

MemoryManager::PhysicalMappingRelease MemoryManager::parkPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation, uint64_t gpuRange, size_t size) {
    auto physicalAllocation = mappedAllocation.getMappedPhysicalAllocation();
    if (physicalAllocation == nullptr) {
        destroyParkedPhysicalMemoryMapping(mappedAllocation);
        return {};
    }
    std::lock_guard lock{physicalMemoryMappingsMutex};
    auto &physicalMappingsInfo = physicalAllocation->getPhysicalMappingsInfo();
    if (physicalMappingsInfo.parkedMappings.empty()) {
        this->physicalAllocationsWithParkedMappings.push_back(physicalAllocation);
    }
    physicalMappingsInfo.parkedMappings.push_back({&mappedAllocation, gpuRange, size});
    return this->dropLivePhysicalMemoryMappingLocked(*physicalAllocation);
}

void MemoryManager::unregisterPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation) {
    PhysicalMappingRelease release{};
    {
        std::lock_guard lock{physicalMemoryMappingsMutex};
        release = this->dropLivePhysicalMemoryMappingLocked(*mappedAllocation.getMappedPhysicalAllocation());
    }
    if (release.physicalAllocationToRelease) {
        this->freeGraphicsMemory(release.physicalAllocationToRelease);
    }
}

MemoryManager::PhysicalMappingRelease MemoryManager::dropLivePhysicalMemoryMappingLocked(GraphicsAllocation &physicalAllocation) {
    PhysicalMappingRelease release{};
    auto &physicalMappingsInfo = physicalAllocation.getPhysicalMappingsInfo();
    // Read before the count drops: deferReleaseOfMappedPhysicalMemory checks for a zero count without
    // the lock, so from then on the physical allocation may be freed concurrently.
    const bool releasePending = physicalMappingsInfo.releasePending;
    const bool isLastMapping = --physicalMappingsInfo.liveMappingsCount == 0u;
    if (isLastMapping && releasePending) {
        release.physicalAllocationToRelease = &physicalAllocation;
    }
    return release;
}

// Prefers a mapping of rootDeviceIndex parked at the same range and size, but takes any other one of that root device, so the
// parked list never grows past the peak number of live mappings per root device. The caller places a mapping taken from another range at gpuRange.
GraphicsAllocation *MemoryManager::takeParkedPhysicalMemoryMapping(GraphicsAllocation &physicalAllocation, uint32_t rootDeviceIndex, uint64_t gpuRange, size_t size) {
    std::lock_guard lock{physicalMemoryMappingsMutex};
    auto physicalMappingsInfo = physicalAllocation.peekPhysicalMappingsInfo();
    if (physicalMappingsInfo == nullptr) {
        return nullptr;
    }
    auto &parkedMappings = physicalMappingsInfo->parkedMappings;
    const auto isOnRootDevice = [rootDeviceIndex](const auto &parked) { return parked.mappedAllocation->getRootDeviceIndex() == rootDeviceIndex; };
    auto parkedMapping = std::find_if(parkedMappings.begin(), parkedMappings.end(), [&](const auto &parked) {
        return isOnRootDevice(parked) && parked.gpuRange == gpuRange && parked.size == size;
    });
    if (parkedMapping == parkedMappings.end()) {
        parkedMapping = std::find_if(parkedMappings.begin(), parkedMappings.end(), isOnRootDevice);
    }
    if (parkedMapping == parkedMappings.end()) {
        return nullptr;
    }
    auto mappedAllocation = parkedMapping->mappedAllocation;
    parkedMappings.erase(parkedMapping);
    if (parkedMappings.empty()) {
        std::erase(this->physicalAllocationsWithParkedMappings, &physicalAllocation);
    }
    physicalMappingsInfo->liveMappingsCount++;
    return mappedAllocation;
}

bool MemoryManager::isLastLivePhysicalMemoryMapping(GraphicsAllocation &physicalAllocation) {
    std::lock_guard lock{physicalMemoryMappingsMutex};
    return physicalAllocation.getPhysicalMappingsInfo().liveMappingsCount == 1u;
}

void MemoryManager::destroyParkedPhysicalMemoryMappings(GraphicsAllocation &physicalAllocation) {
    std::vector<GraphicsAllocation::ParkedPhysicalMemoryMapping> parkedMappings;
    {
        std::lock_guard lock{physicalMemoryMappingsMutex};
        parkedMappings.swap(physicalAllocation.getPhysicalMappingsInfo().parkedMappings);
        std::erase(this->physicalAllocationsWithParkedMappings, &physicalAllocation);
    }
    for (auto &parked : parkedMappings) {
        destroyParkedPhysicalMemoryMapping(*parked.mappedAllocation);
    }
}

void MemoryManager::releaseParkedPhysicalMemoryMappings(uint64_t rangeStart, uint64_t rangeEnd) {
    std::vector<GraphicsAllocation::ParkedPhysicalMemoryMapping> parkedMappingsInRange;
    {
        std::lock_guard lock{physicalMemoryMappingsMutex};
        auto isInRange = [&](const auto &parked) { return parked.gpuRange >= rangeStart && parked.gpuRange + parked.size <= rangeEnd; };
        std::erase_if(this->physicalAllocationsWithParkedMappings, [&](GraphicsAllocation *physicalAllocation) {
            auto &parkedMappings = physicalAllocation->getPhysicalMappingsInfo().parkedMappings;
            std::copy_if(parkedMappings.begin(), parkedMappings.end(), std::back_inserter(parkedMappingsInRange), isInRange);
            std::erase_if(parkedMappings, isInRange);
            return parkedMappings.empty();
        });
    }
    for (auto &parked : parkedMappingsInRange) {
        destroyParkedPhysicalMemoryMapping(*parked.mappedAllocation);
    }
}

void MemoryManager::destroyParkedPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation) {
    releaseBindlessSlotAndMemoryOperations(mappedAllocation);
    delete &mappedAllocation;
}

void MemoryManager::releaseBindlessSlotAndMemoryOperations(GraphicsAllocation &allocation) {
    if (executionEnvironment.rootDeviceEnvironments.size() == 0) {
        return;
    }
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[allocation.getRootDeviceIndex()];
    if (rootDeviceEnvironment.getBindlessHeapsHelper() != nullptr) {
        rootDeviceEnvironment.getBindlessHeapsHelper()->releaseSSToReusePool(allocation.getBindlessInfo());
    }
    if (rootDeviceEnvironment.memoryOperationsInterface) {
        rootDeviceEnvironment.memoryOperationsInterface->free(nullptr, allocation);
    }
}

bool MemoryManager::deferReleaseOfMappedPhysicalMemory(GraphicsAllocation &physicalAllocation) {
    auto physicalMappingsInfo = physicalAllocation.peekPhysicalMappingsInfo();
    if (physicalMappingsInfo == nullptr || physicalMappingsInfo->liveMappingsCount == 0u) {
        return false;
    }
    std::lock_guard lock{physicalMemoryMappingsMutex};
    physicalMappingsInfo->releasePending = physicalMappingsInfo->liveMappingsCount != 0u;
    return physicalMappingsInfo->releasePending;
}

void MemoryManager::freeGraphicsMemory(GraphicsAllocation *gfxAllocation) {
    freeGraphicsMemory(gfxAllocation, false);
}

void MemoryManager::freeGraphicsMemory(GraphicsAllocation *gfxAllocation, bool isImportedAllocation) {
    if (!gfxAllocation) {
        return;
    }

    if (gfxAllocation->isView()) {
        DEBUG_BREAK_IF(true);
        return;
    }

    if (deferReleaseOfMappedPhysicalMemory(*gfxAllocation)) {
        return;
    }
    if (auto physicalMappingsInfo = gfxAllocation->peekPhysicalMappingsInfo(); physicalMappingsInfo != nullptr && !physicalMappingsInfo->parkedMappings.empty()) {
        destroyParkedPhysicalMemoryMappings(*gfxAllocation);
    }

    uint32_t rootDevIdx = gfxAllocation->getRootDeviceIndex();
    releaseBindlessSlotAndMemoryOperations(*gfxAllocation);

    const bool hasFragments = gfxAllocation->getFragmentCount() != 0;
    const bool isLocked = gfxAllocation->isLocked();
    DEBUG_BREAK_IF(hasFragments && isLocked);

    if (!hasFragments || debugManager.flags.EnableUsmHostPtrFragments.get() == 1) {
        handleFenceCompletion(gfxAllocation);
    }
    if (isLocked) {
        freeAssociatedResourceImpl(*gfxAllocation);
    }
    DBG_LOG(ResidencyDebugEnable, "Residency:", NEO_FUNCTION_NAME, "Free allocation, gpu address = ", std::hex, gfxAllocation->getGpuAddress());

    logFreeAllocation(allocationLoggerInstance(), gfxAllocation);
    if (!gfxAllocation->isSharedPhysicalMemoryMapping()) {
        getLocalMemoryUsageBankSelector(gfxAllocation->getAllocationType(), rootDevIdx)->freeOnBanks(gfxAllocation->storageInfo.getMemoryBanks(), gfxAllocation->getUnderlyingBufferSize());
    }
    freeGraphicsMemoryImpl(gfxAllocation, isImportedAllocation);
}

// if not in use destroy in place
// if in use pass to temporary allocation list that is cleaned on blocking calls
void MemoryManager::checkGpuUsageAndDestroyGraphicsAllocations(GraphicsAllocation *gfxAllocation) {
    if (gfxAllocation->isUsed()) {
        if (gfxAllocation->isUsedByManyOsContexts()) {
            multiContextResourceDestructor->deferDeletion(new DeferrableAllocationDeletion{*this, *gfxAllocation});
            multiContextResourceDestructor->drain(false, false);
            return;
        }
        for (auto &engine : getRegisteredEngines(gfxAllocation->getRootDeviceIndex())) {
            auto osContextId = engine.osContext->getContextId();
            auto allocationTaskCount = gfxAllocation->getTaskCount(osContextId);
            if (gfxAllocation->isUsedByOsContext(osContextId) &&
                engine.commandStreamReceiver->getTagAllocation() != nullptr &&
                !TaskCountHelper::isReady(engine.commandStreamReceiver->getTagAddress(), allocationTaskCount, 1u, 0u)) {
                engine.commandStreamReceiver->getInternalAllocationStorage()->storeAllocation(std::unique_ptr<GraphicsAllocation>(gfxAllocation),
                                                                                              DEFERRED_DEALLOCATION);
                return;
            }
        }
    }
    freeGraphicsMemory(gfxAllocation);
}

uint64_t MemoryManager::getInternalHeapBaseAddress(uint32_t rootDeviceIndex, bool useLocalMemory) {
    return getGfxPartition(rootDeviceIndex)->getHeapBase(selectInternalHeap(useLocalMemory));
}
uint64_t MemoryManager::getExternalHeapBaseAddress(uint32_t rootDeviceIndex, bool useLocalMemory) {
    return getGfxPartition(rootDeviceIndex)->getHeapBase(selectExternalHeap(useLocalMemory));
}

void MemoryManager::initPageFaultManager() {
    if (pageFaultManager) {
        return;
    }

    static std::mutex pfMtx;
    std::lock_guard<std::mutex> lock(pfMtx);

    if (pageFaultManager) {
        return;
    }

    pageFaultManager = CpuPageFaultManager::create();
}

void MemoryManager::waitForDeletions() {
    if (deferredDeleter) {
        deferredDeleter->drain(false, false);
    }
    deferredDeleter.reset(nullptr);
}

void MemoryManager::freeRemainingAllocations() {
    this->multiContextResourceDestructor->drain(false, false);
    this->temporaryAllocations->freeOrKeepAllocations([](GraphicsAllocation &) { return true; },
                                                      [this](GraphicsAllocation *allocation) { this->freeGraphicsMemory(allocation); });
}

bool MemoryManager::isAsyncDeleterEnabled() const {
    return asyncDeleterEnabled;
}

bool MemoryManager::isLocalMemorySupported(uint32_t rootDeviceIndex) const {
    return localMemorySupported[rootDeviceIndex];
}

bool MemoryManager::peek64kbPagesEnabled(uint32_t rootDeviceIndex) const {
    return enable64kbpages[rootDeviceIndex];
}

bool MemoryManager::isMemoryBudgetExhausted() const {
    return false;
}

void MemoryManager::updateLatestContextIdForRootDevice(uint32_t rootDeviceIndex) {
    // rootDeviceIndexToContextId map would contain the first entry for context for each rootDevice
    auto entry = rootDeviceIndexToContextId.emplace(rootDeviceIndex, latestContextId);
    if (entry.second == false) {
        if (latestContextId == std::numeric_limits<uint32_t>::max()) {
            // If we are here, it means we are reinitializing the contextId.
            latestContextId = entry.first->second;
        }
    }
}

uint32_t MemoryManager::getFirstContextIdForRootDevice(uint32_t rootDeviceIndex) {
    auto entry = rootDeviceIndexToContextId.find(rootDeviceIndex);
    if (entry != rootDeviceIndexToContextId.end()) {
        return entry->second + 1;
    }
    return 0;
}

void MemoryManager::initUsmReuseLimits() {
    const auto systemSharedMemorySize = this->getSystemSharedMemory(0u);
    auto fractionOfTotalMemoryForReuse = 0.02;
    if (debugManager.flags.ExperimentalEnableHostAllocationCache.get() != -1) {
        fractionOfTotalMemoryForReuse = 0.01 * std::min(100, debugManager.flags.ExperimentalEnableHostAllocationCache.get());
    }
    auto maxAllocationsSavedForReuseSize = static_cast<uint64_t>(fractionOfTotalMemoryForReuse * systemSharedMemorySize);

    auto limitAllocationsReuseThreshold = static_cast<uint64_t>(0.8 * systemSharedMemorySize);
    const auto limitFlagValue = debugManager.flags.ExperimentalUSMAllocationReuseLimitThreshold.get();
    if (limitFlagValue != -1) {
        if (limitFlagValue == 0) {
            limitAllocationsReuseThreshold = UsmReuseInfo::notLimited;
        } else {
            const auto fractionOfTotalMemoryToLimitReuse = limitFlagValue / 100.0;
            limitAllocationsReuseThreshold = static_cast<uint64_t>(fractionOfTotalMemoryToLimitReuse * systemSharedMemorySize);
        }
    }
    this->usmReuseInfo.init(maxAllocationsSavedForReuseSize, limitAllocationsReuseThreshold);
}

OsContext *MemoryManager::createAndRegisterOsContext(CommandStreamReceiver *commandStreamReceiver,
                                                     const EngineDescriptor &engineDescriptor) {
    auto rootDeviceIndex = commandStreamReceiver->getRootDeviceIndex();
    updateLatestContextIdForRootDevice(rootDeviceIndex);

    auto contextId = ++latestContextId;
    auto osContext = OsContext::create(peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->osInterface.get(), rootDeviceIndex, contextId, engineDescriptor);
    osContext->incRefInternal();
    osContext->adjustSettings(peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->getProductHelper());

    UNRECOVERABLE_IF(rootDeviceIndex != osContext->getRootDeviceIndex());

    auto hwInfo = peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    auto defaultEngineType = getChosenEngineType(*hwInfo);

    osContext->setDefaultContextIfApplicable(defaultEngineType);
    osContext->setCommandStreamReceiver(*commandStreamReceiver);

    allRegisteredEngines[rootDeviceIndex].emplace_back(commandStreamReceiver, osContext);

    return osContext;
}

OsContext *MemoryManager::createAndRegisterSecondaryOsContext(const OsContext *primaryContext, CommandStreamReceiver *commandStreamReceiver,
                                                              const EngineDescriptor &engineDescriptor) {
    auto rootDeviceIndex = commandStreamReceiver->getRootDeviceIndex();

    updateLatestContextIdForRootDevice(rootDeviceIndex);

    auto contextId = ++latestContextId;
    auto osContext = OsContext::create(peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->osInterface.get(), rootDeviceIndex, contextId, engineDescriptor);
    osContext->incRefInternal();

    osContext->setPrimaryContext(primaryContext);
    osContext->adjustSettings(peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->getProductHelper());

    UNRECOVERABLE_IF(rootDeviceIndex != osContext->getRootDeviceIndex());

    auto hwInfo = peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    auto defaultEngineType = getChosenEngineType(*hwInfo);

    osContext->setDefaultContextIfApplicable(defaultEngineType);

    secondaryEngines[rootDeviceIndex].emplace_back(commandStreamReceiver, osContext);
    allRegisteredEngines[rootDeviceIndex].emplace_back(commandStreamReceiver, osContext);

    return osContext;
}

void MemoryManager::releaseSecondaryOsContexts(uint32_t rootDeviceIndex) {

    auto &engineContainer = secondaryEngines[rootDeviceIndex];

    for (auto &engine : engineContainer) {
        engine.osContext->decRefInternal();
    }
    engineContainer.clear();
}

bool MemoryManager::getAllocationData(AllocationData &allocationData, const AllocationProperties &properties, const void *hostPtr, const StorageInfo &storageInfo) {
    UNRECOVERABLE_IF(hostPtr == nullptr && !properties.flags.allocateMemory);
    UNRECOVERABLE_IF(properties.allocationType == AllocationType::unknown);

    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex];
    auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();
    auto &helper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();

    if (storageInfo.getMemoryBanks() == 0) {
        allocationData.flags.useSystemMemory = true;
    }

    bool allow64KbPages = false;
    bool allow32Bit = false;
    bool forcePin = properties.flags.forcePin;
    bool mayRequireL3Flush = false;

    switch (properties.allocationType) {
    case AllocationType::buffer:
    case AllocationType::bufferHostMemory:
    case AllocationType::constantSurface:
    case AllocationType::globalSurface:
    case AllocationType::printfSurface:
    case AllocationType::privateSurface:
    case AllocationType::scratchSurface:
    case AllocationType::workPartitionSurface:
    case AllocationType::writeCombined:
    case AllocationType::assertBuffer:
        allow64KbPages = true;
        allow32Bit = true;
    default:
        break;
    }

    switch (properties.allocationType) {
    case AllocationType::svmGpu:
    case AllocationType::svmZeroCopy:
    case AllocationType::gpuTimestampDeviceBuffer:
    case AllocationType::preemption:
    case AllocationType::syncDispatchToken:
        allow64KbPages = true;
    default:
        break;
    }

    switch (properties.allocationType) {
    case AllocationType::buffer:
    case AllocationType::bufferHostMemory:
    case AllocationType::writeCombined:
        forcePin = true;
    default:
        break;
    }

    switch (properties.allocationType) {
    case AllocationType::buffer:
    case AllocationType::bufferHostMemory:
    case AllocationType::externalHostPtr:
    case AllocationType::globalSurface:
    case AllocationType::image:
    case AllocationType::mapAllocation:
    case AllocationType::sharedBuffer:
    case AllocationType::sharedImage:
    case AllocationType::sharedResourceCopy:
    case AllocationType::svmCpu:
    case AllocationType::svmGpu:
    case AllocationType::svmZeroCopy:
    case AllocationType::writeCombined:
        mayRequireL3Flush = true;
    default:
        break;
    }

    switch (properties.allocationType) {
    case AllocationType::commandBuffer:
    case AllocationType::ringBuffer:
    case AllocationType::semaphoreBuffer:
    case AllocationType::bufferHostMemory:
    case AllocationType::externalHostPtr:
    case AllocationType::fillPattern:
    case AllocationType::mapAllocation:
    case AllocationType::mcs:
    case AllocationType::profilingTagBuffer:
    case AllocationType::svmCpu:
    case AllocationType::svmZeroCopy:
    case AllocationType::tagBuffer:
    case AllocationType::globalFence:
    case AllocationType::internalHostMemory:
    case AllocationType::debugContextSaveArea:
    case AllocationType::debugSbaTrackingBuffer:
    case AllocationType::swTagBuffer:
    case AllocationType::hostFunction:
        allocationData.flags.useSystemMemory = true;
    default:
        break;
    }

    if (GraphicsAllocation::isIsaAllocationType(properties.allocationType)) {
        allocationData.flags.useSystemMemory = helper.useSystemMemoryPlacementForISA(hwInfo);
    }

    switch (properties.allocationType) {
    case AllocationType::commandBuffer:
    case AllocationType::ringBuffer:
        allocationData.flags.resource48Bit = helper.is48ResourceNeededForCmdBuffer();
        break;
    case AllocationType::deferredTasksList:
    case AllocationType::image:
    case AllocationType::indirectObjectHeap:
    case AllocationType::instructionHeap:
    case AllocationType::internalHeap:
    case AllocationType::kernelIsa:
    case AllocationType::kernelIsaInternal:
    case AllocationType::linearStream:
    case AllocationType::mcs:
    case AllocationType::preemption:
    case AllocationType::scratchSurface:
    case AllocationType::workPartitionSurface:
    case AllocationType::sharedImage:
    case AllocationType::sharedResourceCopy:
    case AllocationType::surfaceStateHeap:
    case AllocationType::timestampPacketTagBuffer:
    case AllocationType::debugModuleArea:
    case AllocationType::gpuTimestampDeviceBuffer:
    case AllocationType::semaphoreBuffer:
    case AllocationType::syncDispatchToken:
        allocationData.flags.resource48Bit = true;
        break;
    default:
        allocationData.flags.resource48Bit = properties.flags.resource48Bit;
    }
    allocationData.forceKMDAllocation = properties.forceKMDAllocation;
    allocationData.makeGPUVaDifferentThanCPUPtr = properties.makeGPUVaDifferentThanCPUPtr;
    allocationData.flags.shareable = properties.flags.shareable;
    allocationData.flags.ipcSupportedAllocationByDefault = properties.flags.ipcSupportedAllocationByDefault;
    allocationData.flags.isImportedHostPtr = properties.flags.isImportedHostPtr;
    allocationData.flags.hostCopySource = properties.flags.hostCopySource;
    allocationData.flags.readOnly = properties.flags.readOnly;
    allocationData.flags.isHostInaccessibleAllocation = properties.flags.isHostInaccessibleAllocation;
    allocationData.flags.requiresCpuAccess = GraphicsAllocation::isCpuAccessRequired(properties.allocationType);
    allocationData.flags.allocateMemory = properties.flags.allocateMemory;
    allocationData.flags.allow32Bit = allow32Bit;
    allocationData.flags.allow64kbPages = allow64KbPages;
    allocationData.flags.forcePin = forcePin;
    allocationData.flags.uncacheable = properties.flags.uncacheable;
    allocationData.flags.flushL3 =
        (mayRequireL3Flush ? properties.flags.flushL3RequiredForRead | properties.flags.flushL3RequiredForWrite : 0u);
    allocationData.flags.preferCompressed = properties.flags.preferCompressed;
    allocationData.flags.preferCompressed |= CompressionSelector::preferCompressedAllocation(properties);
    allocationData.flags.multiOsContextCapable = properties.flags.multiOsContextCapable;
    allocationData.flags.cantBeReadOnly = properties.flags.cantBeReadOnly;
    allocationData.usmInitialPlacement = properties.usmInitialPlacement;

    if (properties.allocationType == AllocationType::commandBuffer) {
        if (executionEnvironment.isDebuggingEnabled()) {
            auto &compilerProductHelper = rootDeviceEnvironment.getHelper<CompilerProductHelper>();
            allocationData.flags.cantBeReadOnly = !compilerProductHelper.isHeaplessModeEnabled(hwInfo);
        }
        if (rootDeviceEnvironment.debugger.get()) {
            allocationData.flags.cantBeReadOnly |= rootDeviceEnvironment.debugger->getSingleAddressSpaceSbaTracking();
        }
    }

    if (GraphicsAllocation::isDebugSurfaceAllocationType(properties.allocationType) ||
        GraphicsAllocation::isConstantOrGlobalSurfaceAllocationType(properties.allocationType)) {
        allocationData.flags.zeroMemory = 1;
    }

    if (properties.allocationType == AllocationType::debugModuleArea) {
        allocationData.flags.use32BitFrontWindow = true;
    } else {
        allocationData.flags.use32BitFrontWindow = properties.flags.use32BitFrontWindow;
    }

    allocationData.hostPtr = hostPtr;
    if (GraphicsAllocation::isKernelIsaAllocationType(properties.allocationType) &&
        !properties.isaPaddingIncluded) {
        allocationData.size = properties.size + helper.getPaddingForISAAllocation();
    } else {
        allocationData.size = properties.size;
    }
    allocationData.type = properties.allocationType;
    allocationData.storageInfo = storageInfo;
    allocationData.alignment = properties.alignment ? properties.alignment : MemoryConstants::preferredAlignment;
    allocationData.imgInfo = properties.imgInfo;

    if (allocationData.flags.allocateMemory) {
        allocationData.hostPtr = nullptr;
    }

    allocationData.gpuAddress = properties.gpuAddress;
    allocationData.osContext = properties.osContext;
    allocationData.rootDeviceIndex = properties.rootDeviceIndex;
    allocationData.useMmapObject = properties.useMmapObject;

    helper.setExtraAllocationData(allocationData, properties, rootDeviceEnvironment);
    allocationData.flags.useSystemMemory |= properties.flags.forceSystemMemory;

    overrideAllocationData(allocationData, properties);
    allocationData.flags.isUSMHostAllocation = properties.flags.isUSMHostAllocation;

    allocationData.storageInfo.systemMemoryPlacement = allocationData.flags.useSystemMemory;
    allocationData.storageInfo.systemMemoryForced = properties.flags.forceSystemMemory;
    allocationData.allocationMethod = getPreferredAllocationMethod(properties);

    bool useLocalPreferredForCacheableBuffers = hwInfo.caps.useLocalPreferredForCacheableBuffers;
    if (debugManager.flags.UseLocalPreferredForCacheableBuffers.get() != -1) {
        useLocalPreferredForCacheableBuffers = debugManager.flags.UseLocalPreferredForCacheableBuffers.get() == 1;
    }

    switch (properties.allocationType) {
    case AllocationType::buffer:
    case AllocationType::svmGpu:
    case AllocationType::image:
        if (false == allocationData.flags.uncacheable && useLocalPreferredForCacheableBuffers) {
            if ((usmDeviceAllocationMode == LocalMemAllocationMode::hwDefault) && !allocationData.flags.preferCompressed) {
                allocationData.storageInfo.localOnlyRequired = false;
            }
            allocationData.storageInfo.systemMemoryPlacement = false;
        }
        break;
    default:
        break;
    }

    if (isLocalOnlyAllocationMode() && !allocationData.flags.useSystemMemory && isDriverInternalAllocationType(properties.allocationType)) {
        allocationData.storageInfo.localOnlyRequired = true;
    }

    return true;
}

GfxMemoryAllocationMethod MemoryManager::getPreferredAllocationMethod(const AllocationProperties &allocationProperties) const {
    return GfxMemoryAllocationMethod::notDefined;
}

GraphicsAllocation *MemoryManager::allocatePhysicalGraphicsMemory(const AllocationProperties &properties) {
    AllocationData allocationData;
    GraphicsAllocation *allocation = nullptr;
    getAllocationData(allocationData, properties, nullptr, createStorageInfoFromProperties(properties));

    AllocationStatus status = AllocationStatus::Error;
    if (allocationData.flags.isHostInaccessibleAllocation) {
        if (this->localMemorySupported[allocationData.rootDeviceIndex]) {
            allocation = allocatePhysicalLocalDeviceMemory(allocationData, status);
            if (allocation) {
                getLocalMemoryUsageBankSelector(properties.allocationType, properties.rootDeviceIndex)->reserveOnBanks(allocationData.storageInfo.getMemoryBanks(), allocation->getUnderlyingBufferSize());
                status = this->registerLocalMemAlloc(allocation, properties.rootDeviceIndex);
            }
        } else {
            allocation = allocatePhysicalDeviceMemory(allocationData, status);
            if (allocation) {
                status = this->registerSysMemAlloc(allocation);
            }
        }
    } else {
        allocation = allocatePhysicalHostMemory(allocationData, status);
        if (allocation) {
            status = this->registerSysMemAlloc(allocation);
        }
    }
    if (allocation && status != AllocationStatus::Success) {
        freeGraphicsMemory(allocation);
        allocation = nullptr;
    }
    if (!allocation) {
        return nullptr;
    }

    logAllocation(allocationLoggerInstance(), allocation, this);
    registerAllocationInOs(allocation);
    return allocation;
}

GraphicsAllocation *MemoryManager::allocateGraphicsMemoryInPreferredPool(const AllocationProperties &properties, const void *hostPtr) {
    AllocationData allocationData;
    getAllocationData(allocationData, properties, hostPtr, createStorageInfoFromProperties(properties));

    AllocationStatus status = AllocationStatus::Error;
    GraphicsAllocation *allocation = allocateGraphicsMemoryInDevicePool(allocationData, status);
    if (allocation) {
        getLocalMemoryUsageBankSelector(properties.allocationType, properties.rootDeviceIndex)->reserveOnBanks(allocationData.storageInfo.getMemoryBanks(), allocation->getUnderlyingBufferSize());
        status = this->registerLocalMemAlloc(allocation, properties.rootDeviceIndex);
    }
    if (!allocation && status == AllocationStatus::RetryInNonDevicePool) {
        allocation = allocateGraphicsMemory(allocationData);
        if (allocation) {
            status = this->registerSysMemAlloc(allocation);
        }
    }
    if (allocation && status != AllocationStatus::Success) {
        freeGraphicsMemory(allocation);
        allocation = nullptr;
    }
    if (!allocation) {
        return nullptr;
    }
    allocation->checkAllocationTypeReadOnlyRestrictions(allocationData);

    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[properties.rootDeviceIndex];
    auto &productHelper = rootDeviceEnvironment.getProductHelper();

    const auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();
    bool readOnlyAllocationsSupported = hwInfo.caps.readOnlyAllocationsSupported;
    if (debugManager.flags.EnableReadOnlyAllocations.get() != -1) {
        readOnlyAllocationsSupported = !!debugManager.flags.EnableReadOnlyAllocations.get();
    }

    bool isReadOnly = properties.flags.readOnly ||
                      (readOnlyAllocationsSupported &&
                       !productHelper.isBlitCopyRequiredForLocalMemory(rootDeviceEnvironment, *allocation) &&
                       allocation->canBeReadOnly());

    if (isReadOnly) {
        allocation->setAsReadOnly();
    }

    allocation->setQualifiesFor2MBPages(
        allocation->isAllocatedInLocalMemoryPool() &&
        productHelper.is2MBLocalMemAlignmentEnabled() &&
        isAligned(allocation->getGpuAddress(), MemoryConstants::pageSize2M) &&
        isAligned(allocation->getUnderlyingBufferSize(), MemoryConstants::pageSize2M));

    logAllocation(allocationLoggerInstance(), allocation, this);
    registerAllocationInOs(allocation);
    return allocation;
}

GraphicsAllocation *MemoryManager::allocateInternalGraphicsMemoryWithHostCopy(uint32_t rootDeviceIndex,
                                                                              DeviceBitfield bitField,
                                                                              const void *ptr,
                                                                              size_t size) {
    if (!isValidCpuVirtualAddressRange(ptr, size)) {
        return nullptr;
    }
    NEO::AllocationProperties copyProperties{rootDeviceIndex,
                                             size,
                                             NEO::AllocationType::internalHostMemory,
                                             bitField};
    copyProperties.alignment = MemoryConstants::pageSize;
    auto allocation = this->allocateGraphicsMemoryWithProperties(copyProperties);
    if (allocation) {
        memcpy_s(allocation->getUnderlyingBuffer(), allocation->getUnderlyingBufferSize(), ptr, size);
    }
    return allocation;
}

bool MemoryManager::mapAuxGpuVA(GraphicsAllocation *graphicsAllocation) {
    bool ret = false;
    for (auto &engine : getRegisteredEngines(graphicsAllocation->getRootDeviceIndex())) {
        if (engine.commandStreamReceiver->pageTableManager.get()) {
            ret = engine.commandStreamReceiver->pageTableManager->updateAuxTable(graphicsAllocation->getGpuAddress(), graphicsAllocation->getDefaultGmm(), true);
            if (!ret) {
                break;
            }
        }
    }
    return ret;
}

GraphicsAllocation *MemoryManager::allocateGraphicsMemory(const AllocationData &allocationData) {
    auto ail = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getAILConfigurationHelper();

    if (allocationData.type == AllocationType::externalHostPtr &&
        allocationData.hostPtr &&
        this->getDeferredDeleter() &&
        (!ail || ail->drainHostptrs())) {
        this->getDeferredDeleter()->drain(true, true);
    }

    if (allocationData.type == AllocationType::image || allocationData.type == AllocationType::sharedResourceCopy) {
        UNRECOVERABLE_IF(allocationData.imgInfo == nullptr);
        return allocateGraphicsMemoryForImage(allocationData);
    }
    if ((allocationData.flags.shareable && !allocationData.flags.isUSMHostAllocation) || allocationData.flags.isHostInaccessibleAllocation) {
        return allocateMemoryByKMD(allocationData);
    }
    if (useNonSvmHostPtrAlloc(allocationData)) {
        return allocateGraphicsMemoryForNonSvmHostPtr(allocationData);
    }
    bool use32Allocator = heapAssigners[allocationData.rootDeviceIndex]->use32BitHeap(allocationData.type);
    if (use32Allocator) {
        return allocate32BitGraphicsMemoryImpl(allocationData);
    }
    if (allocationData.flags.isUSMHostAllocation && allocationData.hostPtr) {
        return allocateUSMHostGraphicsMemory(allocationData);
    }
    if (allocationData.hostPtr) {
        return allocateGraphicsMemoryWithHostPtr(allocationData);
    }
    if (allocationData.gpuAddress) {
        return allocateGraphicsMemoryWithGpuVa(allocationData);
    }
    if (peek64kbPagesEnabled(allocationData.rootDeviceIndex) && allocationData.flags.allow64kbPages) {
        return allocateGraphicsMemory64kb(allocationData);
    }
    return allocateGraphicsMemoryWithAlignment(allocationData);
}

GraphicsAllocation *MemoryManager::allocateGraphicsMemoryForImage(const AllocationData &allocationData) {
    auto gmm = std::make_unique<Gmm>(executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper(), *allocationData.imgInfo,
                                     allocationData.storageInfo, allocationData.flags.preferCompressed);

    // AllocationData needs to be reconfigured for System Memory paths
    AllocationData allocationDataWithSize = allocationData;
    allocationDataWithSize.size = allocationData.imgInfo->size;

    auto hostPtrAllocation = allocateGraphicsMemoryForImageFromHostPtr(allocationDataWithSize);

    if (hostPtrAllocation) {
        hostPtrAllocation->setDefaultGmm(std::move(gmm));
        return hostPtrAllocation;
    }

    return allocateGraphicsMemoryForImageImpl(allocationDataWithSize, std::move(gmm));
}

bool MemoryManager::isExternalAllocation(AllocationType allocationType) {
    if (allocationType == AllocationType::buffer ||
        allocationType == AllocationType::bufferHostMemory ||
        allocationType == AllocationType::externalHostPtr ||
        allocationType == AllocationType::fillPattern ||
        allocationType == AllocationType::image ||
        allocationType == AllocationType::mapAllocation ||
        allocationType == AllocationType::sharedBuffer ||
        allocationType == AllocationType::sharedImage ||
        allocationType == AllocationType::sharedResourceCopy ||
        allocationType == AllocationType::svmCpu ||
        allocationType == AllocationType::svmGpu ||
        allocationType == AllocationType::svmZeroCopy ||
        allocationType == AllocationType::unifiedSharedMemory ||
        allocationType == AllocationType::writeCombined) {
        return true;
    }
    return false;
}

LocalMemoryUsageBankSelector *MemoryManager::getLocalMemoryUsageBankSelector(AllocationType allocationType, uint32_t rootDeviceIndex) {
    if (isExternalAllocation(allocationType)) {
        return externalLocalMemoryUsageBankSelector[rootDeviceIndex].get();
    }
    return internalLocalMemoryUsageBankSelector[rootDeviceIndex].get();
}

const EngineControl *MemoryManager::getRegisteredEngineForCsr(CommandStreamReceiver *commandStreamReceiver) {
    const EngineControl *engineCtrl = nullptr;
    for (auto &engine : getRegisteredEngines(commandStreamReceiver->getRootDeviceIndex())) {
        if (engine.commandStreamReceiver == commandStreamReceiver) {
            engineCtrl = &engine;
            break;
        }
    }
    return engineCtrl;
}

void MemoryManager::unregisterEngineForCsr(CommandStreamReceiver *commandStreamReceiver) {
    auto &registeredEngines = allRegisteredEngines[commandStreamReceiver->getRootDeviceIndex()];
    auto numRegisteredEngines = registeredEngines.size();
    for (auto i = 0u; i < numRegisteredEngines; i++) {
        if (registeredEngines[i].commandStreamReceiver == commandStreamReceiver) {
            registeredEngines[i].osContext->decRefInternal();
            std::swap(registeredEngines[i], registeredEngines[numRegisteredEngines - 1]);
            registeredEngines.pop_back();
            return;
        }
    }
}

void MemoryManager::registerInstructionCacheFlushForAllocation(uint32_t rootDeviceIndex, const GraphicsAllocation &allocation) {
    const auto &registeredEngines = getRegisteredEngines(rootDeviceIndex);
    std::set<const OsContext *> affectedComputeGroups;

    auto getPrimaryContext = [](const OsContext *osContext) -> const OsContext * {
        auto primaryContext = osContext->getPrimaryContext();
        return primaryContext != nullptr ? primaryContext : osContext;
    };

    for (const auto &engine : registeredEngines) {
        auto osContext = engine.osContext;
        if (!allocation.isUsedByOsContext(osContext->getContextId())) {
            continue;
        }

        if (osContext->isPartOfContextGroup() &&
            EngineHelpers::isCcs(osContext->getEngineType())) {
            affectedComputeGroups.insert(getPrimaryContext(osContext));
        } else {
            engine.commandStreamReceiver->registerInstructionCacheFlush();
        }
    }

    if (affectedComputeGroups.empty()) {
        return;
    }

    for (const auto &engine : registeredEngines) {
        auto osContext = engine.osContext;
        if (osContext->isPartOfContextGroup() &&
            EngineHelpers::isCcs(osContext->getEngineType()) &&
            affectedComputeGroups.contains(getPrimaryContext(osContext))) {
            engine.commandStreamReceiver->registerInstructionCacheFlush();
        }
    }
}

void *MemoryManager::lockResource(GraphicsAllocation *graphicsAllocation) {
    if (!graphicsAllocation) {
        return nullptr;
    }
    if (graphicsAllocation->isLocked()) {
        return graphicsAllocation->getLockedPtr();
    }
    auto retVal = lockResourceImpl(*graphicsAllocation);

    if (!retVal) {
        return nullptr;
    }

    graphicsAllocation->lock(retVal);
    return retVal;
}

void MemoryManager::unlockResource(GraphicsAllocation *graphicsAllocation) {
    if (!graphicsAllocation) {
        return;
    }
    DEBUG_BREAK_IF(!graphicsAllocation->isLocked());
    unlockResourceImpl(*graphicsAllocation);
    graphicsAllocation->unlock();
}

HeapIndex MemoryManager::selectHeap(const GraphicsAllocation *allocation, bool hasPointer, bool useFrontWindow) {
    if (allocation) {
        if (heapAssigners[allocation->getRootDeviceIndex()]->useInternal32BitHeap(allocation->getAllocationType())) {
            return useFrontWindow ? HeapAssigner::mapInternalWindowIndex(selectInternalHeap(allocation->isAllocatedInLocalMemoryPool())) : selectInternalHeap(allocation->isAllocatedInLocalMemoryPool());
        }
        if (allocation->is32BitAllocation() || heapAssigners[allocation->getRootDeviceIndex()]->useExternal32BitHeap(allocation->getAllocationType())) {
            return useFrontWindow ? HeapAssigner::mapExternalWindowIndex(selectExternalHeap(allocation->isAllocatedInLocalMemoryPool()))
                                  : selectExternalHeap(allocation->isAllocatedInLocalMemoryPool());
        }
    }
    if (hasPointer) {
        return HeapIndex::heapSvm;
    }
    if (allocation && allocation->getDefaultGmm()->gmmResourceInfo->is64KBPageSuitable()) {
        return HeapIndex::heapStandard64KB;
    }
    return HeapIndex::heapStandard;
}

bool MemoryManager::copyMemoryToAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy) {
    if (!graphicsAllocation->getUnderlyingBuffer()) {
        return false;
    }

    for (auto i = 0u; i < graphicsAllocation->storageInfo.getNumBanks(); ++i) {
        memcpy_s(ptrOffset(static_cast<uint8_t *>(graphicsAllocation->getUnderlyingBuffer()) + i * graphicsAllocation->getUnderlyingBufferSize(), destinationOffset),
                 (graphicsAllocation->getUnderlyingBufferSize() - destinationOffset), memoryToCopy, sizeToCopy);
        if (!GraphicsAllocation::isDebugSurfaceAllocationType(graphicsAllocation->getAllocationType())) {
            break;
        }
    }
    return true;
}

bool MemoryManager::copyMemoryToAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy, DeviceBitfield handleMask) {
    DEBUG_BREAK_IF(graphicsAllocation->storageInfo.getNumBanks() > 1 && handleMask.count() > 0);

    memcpy_s(ptrOffset(static_cast<uint8_t *>(graphicsAllocation->getUnderlyingBuffer()), destinationOffset),
             (graphicsAllocation->getUnderlyingBufferSize() - destinationOffset), memoryToCopy, sizeToCopy);
    return true;
}

bool MemoryManager::memsetAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet) {
    if (!graphicsAllocation->getUnderlyingBuffer()) {
        return false;
    }

    DEBUG_BREAK_IF(graphicsAllocation->storageInfo.getNumBanks() > 1 &&
                   !GraphicsAllocation::isDebugSurfaceAllocationType(graphicsAllocation->getAllocationType()));

    for (auto i = 0u; i < graphicsAllocation->storageInfo.getNumBanks(); ++i) {
        memset(ptrOffset(static_cast<uint8_t *>(graphicsAllocation->getUnderlyingBuffer()) + i * graphicsAllocation->getUnderlyingBufferSize(),
                         destinationOffset),
               value, sizeToSet);
        if (!GraphicsAllocation::isDebugSurfaceAllocationType(graphicsAllocation->getAllocationType())) {
            break;
        }
    }
    return true;
}

bool MemoryManager::memsetAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet, DeviceBitfield handleMask) {
    DEBUG_BREAK_IF(graphicsAllocation->storageInfo.getNumBanks() > 1 && handleMask.count() > 0);

    memset(ptrOffset(static_cast<uint8_t *>(graphicsAllocation->getUnderlyingBuffer()), destinationOffset), value, sizeToSet);
    return true;
}

namespace {
template <typename EngineUsingAllocationFunctionT>
void forEachEngineUsingAllocation(const EngineControlContainer &registeredEngines, const GraphicsAllocation &graphicsAllocation, EngineUsingAllocationFunctionT &&engineUsingAllocationFunction) {
    if (graphicsAllocation.getNumRegisteredContexts() == 0) {
        return;
    }

    for (const auto &engine : registeredEngines) {
        const auto osContextId = engine.osContext->getContextId();
        if (graphicsAllocation.isUsedByOsContext(osContextId)) {
            engineUsingAllocationFunction(engine, graphicsAllocation.getTaskCount(osContextId));
        }
    }
}
} // namespace

void MemoryManager::waitForEnginesCompletion(GraphicsAllocation &graphicsAllocation) {
    forEachEngineUsingAllocation(getRegisteredEngines(graphicsAllocation.getRootDeviceIndex()), graphicsAllocation, [](const EngineControl &engine, TaskCountType allocationTaskCount) {
        if (engine.commandStreamReceiver->getTagAllocation() != nullptr &&
            !TaskCountHelper::isReady(engine.commandStreamReceiver->getTagAddress(), allocationTaskCount, 1u, 0u)) {
            engine.commandStreamReceiver->waitForCompletionWithTimeout(WaitParams{false, false, false, TimeoutControls::maxTimeout}, allocationTaskCount);
        }
    });
}

bool MemoryManager::allocInUse(GraphicsAllocation &graphicsAllocation) {
    uint32_t numEnginesChecked = 0;
    const uint32_t numContextsToCheck = graphicsAllocation.getNumRegisteredContexts();

    static CommandStreamReceiver::TimeType lastGpuHangCheck = HostClock::getCurrentTimeInNs();

    for (auto &engine : getRegisteredEngines(graphicsAllocation.getRootDeviceIndex())) {
        auto osContextId = engine.osContext->getContextId();
        auto allocationTaskCount = graphicsAllocation.getTaskCount(osContextId);

        if (graphicsAllocation.isUsedByOsContext(osContextId)) {
            numEnginesChecked++;
            if (engine.commandStreamReceiver->checkGpuHangDetected(HostClock::getCurrentTimeInNs(), lastGpuHangCheck)) {
                return false;
            }
            if (engine.commandStreamReceiver->getTagAddress() &&
                !TaskCountHelper::isReady(engine.commandStreamReceiver->getTagAddress(), allocationTaskCount, 1u, 0u)) {
                return true;
            }
        }

        if (numEnginesChecked == numContextsToCheck) {
            return false;
        }
    }
    return false;
}

void MemoryManager::captureEngineCompletionSnapshot(GraphicsAllocation &graphicsAllocation, EngineCompletionSnapshot &snapshot) {
    forEachEngineUsingAllocation(getRegisteredEngines(graphicsAllocation.getRootDeviceIndex()), graphicsAllocation, [&snapshot](const EngineControl &engine, TaskCountType allocationTaskCount) {
        snapshot.push_back({engine.commandStreamReceiver, allocationTaskCount});
    });
}

void MemoryManager::cleanTemporaryAllocationListOnAllEngines(bool waitForCompletion) {
    for (auto &engineContainer : allRegisteredEngines) {
        for (auto &engine : engineContainer) {
            auto csr = engine.commandStreamReceiver;

            if (waitForCompletion) {
                csr->waitForCompletionWithTimeout(WaitParams{false, false, false, 0}, csr->peekLatestSentTaskCount());
            }
            csr->getInternalAllocationStorage()->cleanAllocationList(*csr->getTagAddress(), AllocationUsage::TEMPORARY_ALLOCATION);

            if (temporaryAllocations->peekIsEmpty() || !waitForCompletion) {
                return;
            }
        }
    }
}

bool MemoryManager::isHostPointerTrackingEnabled(uint32_t rootDeviceIndex) {
    if (debugManager.flags.EnableHostPtrTracking.get() != -1) {
        return !!debugManager.flags.EnableHostPtrTracking.get();
    }
    return is32bit;
}

bool MemoryManager::useNonSvmHostPtrAlloc(const AllocationData &allocationData) {
    if (allocationData.flags.isUSMHostAllocation && allocationData.hostPtr) {
        return false;
    }
    if (forceNonSvmForExternalHostPtr && allocationData.type == AllocationType::externalHostPtr) {
        return true;
    }
    if (isHostPointerTrackingEnabled(allocationData.rootDeviceIndex)) {
        return false;
    }
    switch (allocationData.type) {
    case AllocationType::externalHostPtr:
    case AllocationType::mapAllocation:
        return !is32bit;
    case AllocationType::bufferHostMemory:
        return allocationData.hostPtr != nullptr;
    default:
        return false;
    }
}

bool MemoryManager::isCopyRequired(ImageInfo &imgInfo, const void *hostPtr) {
    if (!hostPtr) {
        return false;
    }

    size_t imageWidth = imgInfo.imgDesc.imageWidth;
    size_t imageHeight = 1;
    size_t imageDepth = 1;
    size_t imageCount = 1;

    switch (imgInfo.imgDesc.imageType) {
    case ImageType::image3D:
        imageDepth = imgInfo.imgDesc.imageDepth;
        [[fallthrough]];
    case ImageType::image2D:
    case ImageType::image2DArray:
        imageHeight = imgInfo.imgDesc.imageHeight;
        break;
    default:
        break;
    }

    auto hostPtrRowPitch = imgInfo.imgDesc.imageRowPitch ? imgInfo.imgDesc.imageRowPitch : imageWidth * imgInfo.surfaceFormat->imageElementSizeInBytes;
    auto hostPtrSlicePitch = imgInfo.imgDesc.imageSlicePitch ? imgInfo.imgDesc.imageSlicePitch : hostPtrRowPitch * imgInfo.imgDesc.imageHeight;

    size_t pointerPassedSize = hostPtrRowPitch * imageHeight * imageDepth * imageCount;
    auto alignedSizePassedPointer = alignSizeWholePage(const_cast<void *>(hostPtr), pointerPassedSize);
    auto alignedSizeRequiredForAllocation = alignSizeWholePage(const_cast<void *>(hostPtr), imgInfo.size);

    // Passed pointer doesn't have enough memory, copy is needed
    bool copyRequired = (alignedSizeRequiredForAllocation > alignedSizePassedPointer) |
                        (imgInfo.rowPitch != hostPtrRowPitch) |
                        (imgInfo.slicePitch != hostPtrSlicePitch) |
                        ((reinterpret_cast<uintptr_t>(hostPtr) & (MemoryConstants::cacheLineSize - 1)) != 0) |
                        !imgInfo.linearStorage;

    return copyRequired;
}

void MemoryManager::overrideAllocationData(AllocationData &allocationData, const AllocationProperties &properties) {
    if (debugManager.flags.ForceSystemMemoryPlacement.get()) {
        UNRECOVERABLE_IF(properties.allocationType == AllocationType::unknown);
        if ((1llu << (static_cast<int64_t>(properties.allocationType) - 1)) & debugManager.flags.ForceSystemMemoryPlacement.get()) {
            allocationData.flags.useSystemMemory = true;
        }
    }

    if (debugManager.flags.ForceNonSystemMemoryPlacement.get()) {
        UNRECOVERABLE_IF(properties.allocationType == AllocationType::unknown);
        if ((1llu << (static_cast<int64_t>(properties.allocationType) - 1)) & debugManager.flags.ForceNonSystemMemoryPlacement.get()) {
            allocationData.flags.useSystemMemory = false;
        }
    }

    int32_t directRingPlacement = debugManager.flags.DirectSubmissionBufferPlacement.get();
    int32_t directRingAddressing = debugManager.flags.DirectSubmissionBufferAddressing.get();
    if (properties.allocationType == AllocationType::ringBuffer) {
        if (directRingPlacement != -1) {
            if (directRingPlacement == 0) {
                allocationData.flags.requiresCpuAccess = true;
                allocationData.flags.useSystemMemory = false;
            } else {
                allocationData.flags.requiresCpuAccess = false;
                allocationData.flags.useSystemMemory = true;
            }
        }

        if (directRingAddressing != -1) {
            if (directRingAddressing == 0) {
                allocationData.flags.resource48Bit = false;
            } else {
                allocationData.flags.resource48Bit = true;
            }
        }
    }
    int32_t directSemaphorePlacement = debugManager.flags.DirectSubmissionSemaphorePlacement.get();
    int32_t directSemaphoreAddressing = debugManager.flags.DirectSubmissionSemaphoreAddressing.get();
    if (properties.allocationType == AllocationType::semaphoreBuffer) {
        if (directSemaphorePlacement != -1) {
            if (directSemaphorePlacement == 0) {
                allocationData.flags.requiresCpuAccess = true;
                allocationData.flags.useSystemMemory = false;
            } else {
                allocationData.flags.requiresCpuAccess = false;
                allocationData.flags.useSystemMemory = true;
            }
        }
        if (directSemaphoreAddressing != -1) {
            if (directSemaphoreAddressing == 0) {
                allocationData.flags.resource48Bit = false;
            } else {
                allocationData.flags.resource48Bit = true;
            }
        }
    }
}

bool MemoryManager::isAllocationTypeToCapture(AllocationType type) const {
    switch (type) {
    case AllocationType::scratchSurface:
    case AllocationType::privateSurface:
    case AllocationType::linearStream:
    case AllocationType::internalHeap:
        return true;
    default:
        break;
    }
    return false;
}

bool MemoryManager::isSystemMemoryPreferred(const AllocationProperties &properties) {
    AllocationData allocationData;
    this->getAllocationData(allocationData, properties, nullptr, this->createStorageInfoFromProperties(properties));
    return allocationData.flags.useSystemMemory;
}

bool MemoryManager::isLocalMemoryUsedForIsa(uint32_t rootDeviceIndex) {
    std::call_once(checkIsaPlacementOnceFlags[rootDeviceIndex], [&] {
        AllocationProperties properties = {rootDeviceIndex, 0x1000, AllocationType::kernelIsa, 1};
        AllocationData data;
        getAllocationData(data, properties, nullptr, createStorageInfoFromProperties(properties));
        isaInLocalMemory[rootDeviceIndex] = !data.flags.useSystemMemory;
    });

    return isaInLocalMemory[rootDeviceIndex];
}

void MemoryManager::bindAllocationsInDefaultContext(uint32_t rootDeviceIndex, std::span<GraphicsAllocation *> allocations) {}

bool MemoryManager::isKernelBinaryReuseEnabled() {
    auto reuseBinaries = false;

    if (debugManager.flags.ReuseKernelBinaries.get() != -1) {
        reuseBinaries = debugManager.flags.ReuseKernelBinaries.get();
    }

    return reuseBinaries;
}

OsContext *MemoryManager::getDefaultEngineContext(uint32_t rootDeviceIndex, DeviceBitfield subdevicesBitfield) {
    OsContext *defaultContext = nullptr;
    for (auto &engine : getRegisteredEngines(rootDeviceIndex)) {
        auto osContext = engine.osContext;
        if (osContext->isDefaultContext() && osContext->getDeviceBitfield() == subdevicesBitfield) {
            defaultContext = osContext;
            break;
        }
    }
    if (!defaultContext && peekExecutionEnvironment().rootDeviceEnvironments[rootDeviceIndex]->isExposeSingleDeviceMode()) {
        auto findContext = [&](auto &&predicate) -> OsContext * {
            for (auto &engine : getRegisteredEngines(rootDeviceIndex)) {
                if (engine.osContext->getDeviceBitfield() == subdevicesBitfield && predicate(*engine.osContext)) {
                    return engine.osContext;
                }
            }
            return nullptr;
        };
        defaultContext = findContext([](const OsContext &osContext) {
            return osContext.isInternalEngine() || (osContext.isReservedForInternalEngine() && osContext.isInitialized());
        });
        if (!defaultContext) {
            defaultContext = findContext([](const OsContext &osContext) {
                return osContext.isPartOfContextGroup() && osContext.getIsPrimaryEngine() && osContext.isInitialized();
            });
        }
    }
    if (!defaultContext) {
        defaultContext = getRegisteredEngines(rootDeviceIndex)[defaultEngineIndex[rootDeviceIndex]].osContext;
    }
    return defaultContext;
}

bool MemoryManager::allocateBindlessSlot(GraphicsAllocation *allocation) {
    auto bindlessHelper = peekExecutionEnvironment().rootDeviceEnvironments[allocation->getRootDeviceIndex()]->getBindlessHeapsHelper();

    if (bindlessHelper && allocation->getBindlessOffset() == std::numeric_limits<uint64_t>::max()) {
        auto &gfxCoreHelper = peekExecutionEnvironment().rootDeviceEnvironments[allocation->getRootDeviceIndex()]->getHelper<GfxCoreHelper>();
        const auto isImage = allocation->getAllocationType() == AllocationType::image || allocation->getAllocationType() == AllocationType::sharedImage || allocation->getAllocationType() == AllocationType::sharedResourceCopy;
        auto surfStateCount = isImage ? NEO::BindlessImageSlot::max : 1;
        auto surfaceStateSize = surfStateCount * gfxCoreHelper.getRenderSurfaceStateSize(*peekExecutionEnvironment().rootDeviceEnvironments[allocation->getRootDeviceIndex()]);

        auto surfaceStateInfo = bindlessHelper->allocateSSInHeap(surfaceStateSize, allocation, NEO::BindlessHeapsHelper::globalSsh);
        if (surfaceStateInfo.heapAllocation == nullptr) {
            return false;
        }
        allocation->setBindlessInfo(surfaceStateInfo);
    }
    return true;
}

bool MemoryTransferHelper::transferMemoryToAllocation(bool useBlitter, const Device &device, GraphicsAllocation *dstAllocation, size_t dstOffset, const void *srcMemory, size_t srcSize) {
    if (useBlitter) {
        if (BlitHelperFunctions::blitMemoryToAllocation(device, dstAllocation, dstOffset, srcMemory, {srcSize, 1, 1}) == BlitOperationResult::success) {
            return true;
        }
    }
    return device.getMemoryManager()->copyMemoryToAllocation(dstAllocation, dstOffset, srcMemory, srcSize);
}
bool MemoryTransferHelper::transferMemoryFromAllocation(bool useBlitter, const Device &device, GraphicsAllocation *srcAllocation, size_t srcOffset, void *dstMemory, size_t size) {
    if (useBlitter) {
        if (BlitHelper::blitMemoryFromAllocation(device, srcAllocation, srcOffset, dstMemory, {size, 1, 1}) == BlitOperationResult::success) {
            return true;
        }
    }

    auto srcMemory = srcAllocation->getUnderlyingBuffer();
    if (srcMemory == nullptr) {
        // keep the allocation locked, it may be shared (e.g. an ISA pool) and is unlocked when it is freed
        srcMemory = device.getMemoryManager()->lockResource(srcAllocation);
    }
    if (srcMemory == nullptr) {
        return false;
    }

    memcpy_s(dstMemory, size, ptrOffset(srcMemory, srcOffset), size);
    return true;
}

bool MemoryTransferHelper::transferMemoryToAllocationBanks(bool useBlitter, const Device &device, GraphicsAllocation *dstAllocation, size_t dstOffset, const void *srcMemory,
                                                           size_t srcSize, DeviceBitfield dstMemoryBanks) {
    auto blitSuccess = false;

    if (useBlitter) {
        blitSuccess = BlitHelper::blitMemoryToAllocationBanks(device, dstAllocation, dstOffset, srcMemory, {srcSize, 1, 1}, dstMemoryBanks) == BlitOperationResult::success;
    }
    if (!blitSuccess) {
        return device.getMemoryManager()->copyMemoryToAllocationBanks(dstAllocation, dstOffset, srcMemory, srcSize, dstMemoryBanks);
    }
    return true;
}

bool MemoryTransferHelper::memsetAllocation(bool useBlitter, const Device &device, GraphicsAllocation *dstAllocation,
                                            size_t dstOffset, int value, size_t size) {
    auto blitSuccess = false;

    if (useBlitter) {
        blitSuccess = BlitHelperFunctions::blitMemsetAllocation(device, dstAllocation, dstOffset, value, size) == BlitOperationResult::success;
    }

    if (!blitSuccess) {
        return device.getMemoryManager()->memsetAllocation(dstAllocation, dstOffset, value, size);
    }
    return true;
}

uint64_t MemoryManager::adjustToggleBitFlagForGpuVa(AllocationType inputAllocationType, uint64_t gpuAddress) {
    if (debugManager.flags.ToggleBitIn57GpuVa.get() != "unk") {
        auto toggleBitIn57GpuVaEntries = StringHelpers::split(debugManager.flags.ToggleBitIn57GpuVa.get(), ",");

        for (const auto &entry : toggleBitIn57GpuVaEntries) {
            auto subEntries = StringHelpers::split(entry, ":");
            UNRECOVERABLE_IF(subEntries.size() < 2u);
            uint32_t allocationType = StringHelpers::toUint32t(subEntries[0]);
            uint32_t bitNumber = StringHelpers::toUint32t(subEntries[1]);

            UNRECOVERABLE_IF(allocationType >= static_cast<uint32_t>(AllocationType::count));
            UNRECOVERABLE_IF(bitNumber >= 56);
            if (allocationType == static_cast<uint32_t>(inputAllocationType)) {
                if (isBitSet(gpuAddress, bitNumber)) {
                    gpuAddress &= ~(1ull << bitNumber);
                } else {
                    gpuAddress |= 1ull << bitNumber;
                }
            }
        }
    }
    return gpuAddress;
}

void MemoryManager::addCustomHeapAllocatorConfig(AllocationType allocationType, bool isFrontWindowPool, uint32_t rootDeviceIndex,
                                                 const CustomHeapAllocatorConfig &config) {
    customHeapAllocators[{allocationType, isFrontWindowPool, rootDeviceIndex}] = config;
}

std::optional<std::reference_wrapper<CustomHeapAllocatorConfig>>
MemoryManager::getCustomHeapAllocatorConfig(AllocationType allocationType, bool isFrontWindowPool, uint32_t rootDeviceIndex) {
    auto it = customHeapAllocators.find({allocationType, isFrontWindowPool, rootDeviceIndex});
    if (it != customHeapAllocators.end()) {
        return it->second;
    }
    return std::nullopt;
}

void MemoryManager::removeCustomHeapAllocatorConfig(AllocationType allocationType, bool isFrontWindowPool, uint32_t rootDeviceIndex) {
    customHeapAllocators.erase({allocationType, isFrontWindowPool, rootDeviceIndex});
}

bool MemoryManager::getLocalOnlyRequired(AllocationType allocationType, const ProductHelper &productHelper, const HardwareInfo &hwInfo, bool preferCompressed) const {
    if (isUsmDeviceAllocationType(allocationType)) {
        return productHelper.getStorageInfoLocalOnlyFlag(usmDeviceAllocationMode, hwInfo.caps.localOnlyAllowed);
    }
    return (preferCompressed ? hwInfo.caps.localOnlyAllowed : false);
}

void MemoryManager::destroyPageFaultManager() {
    pageFaultManager.reset();
}

bool MemoryManager::isRemoteResourceNeeded(const SvmAllocationData &allocData, Device *device) const {
    return allocData.gpuAllocations.getGraphicsAllocation(device->getRootDeviceIndex()) == nullptr;
}

std::unique_ptr<MultiGraphicsAllocation> MemoryManager::createMultiGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, std::span<const AllocationProperties> properties, bool reuseSharedAllocation) {
    if (properties.empty()) {
        return nullptr;
    }

    const auto maxRootDeviceIndex = std::ranges::max(properties | std::views::transform(&AllocationProperties::rootDeviceIndex));
    auto multiGraphicsAllocation = std::make_unique<MultiGraphicsAllocation>(maxRootDeviceIndex);

    for (const auto &propertiesForRootDevice : properties) {
        DEBUG_BREAK_IF(multiGraphicsAllocation->getGraphicsAllocation(propertiesForRootDevice.rootDeviceIndex) != nullptr);

        auto graphicsAllocation = createGraphicsAllocationFromSharedHandle(osHandleData, propertiesForRootDevice, false, false, reuseSharedAllocation, nullptr);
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

void *MemoryManager::importFdHandle(Device *neoDevice,
                                    SVMAllocsManager *svmAllocsManager,
                                    uint64_t handle,
                                    AllocationType allocationType,
                                    bool isHostIpcAllocation,
                                    void *basePointer,
                                    GraphicsAllocation **pAlloc,
                                    SvmAllocationData &importedAllocData,
                                    bool compressedMemory,
                                    bool uncachedBias,
                                    uint64_t physicalOffset) {
    MemoryManager::OsHandleData osHandleData{handle};
    osHandleData.physicalOffset = physicalOffset;
    AllocationProperties unifiedMemoryProperties{neoDevice->getRootDeviceIndex(),
                                                 MemoryConstants::pageSize,
                                                 allocationType,
                                                 neoDevice->getDeviceBitfield()};
    unifiedMemoryProperties.subDevicesBitfield = neoDevice->getDeviceBitfield();
    unifiedMemoryProperties.flags.preferCompressed = compressedMemory;
    unifiedMemoryProperties.flags.uncacheable = uncachedBias;
    GraphicsAllocation *alloc = this->createGraphicsAllocationFromSharedHandle(osHandleData,
                                                                               unifiedMemoryProperties,
                                                                               false,
                                                                               isHostIpcAllocation,
                                                                               false,
                                                                               basePointer);
    if (alloc == nullptr) {
        return nullptr;
    }

    importedAllocData.mappedAllocData = (basePointer != nullptr);
    importedAllocData.gpuAllocations.addAllocation(alloc);
    importedAllocData.cpuAllocation = nullptr;
    importedAllocData.size = alloc->getUnderlyingBufferSize();
    importedAllocData.memoryType =
        isHostIpcAllocation ? InternalMemoryType::hostUnifiedMemory : InternalMemoryType::deviceUnifiedMemory;
    importedAllocData.device = neoDevice;
    importedAllocData.isImportedAllocation = true;
    alloc->setIsImported();
    importedAllocData.setAllocId(++svmAllocsManager->allocationsCounter);
    if (uncachedBias) {
        importedAllocData.allocationFlagsProperty.flags.locallyUncachedResource = 1;
    }

    if (pAlloc) {
        *pAlloc = alloc;
    }

    return reinterpret_cast<void *>(alloc->getGpuAddress());
}

void *MemoryManager::importFdHandles(Device *neoDevice,
                                     SVMAllocsManager *svmAllocsManager,
                                     const std::vector<osHandle> &handles,
                                     void *basePtr,
                                     GraphicsAllocation **pAlloc,
                                     SvmAllocationData &importedAllocData,
                                     bool compressedMemory,
                                     bool uncachedBias,
                                     const std::vector<uint64_t> &physicalOffsets) {
    AllocationProperties unifiedMemoryProperties{neoDevice->getRootDeviceIndex(),
                                                 MemoryConstants::pageSize,
                                                 AllocationType::buffer,
                                                 neoDevice->getDeviceBitfield()};
    unifiedMemoryProperties.subDevicesBitfield = neoDevice->getDeviceBitfield();
    unifiedMemoryProperties.flags.preferCompressed = compressedMemory;
    unifiedMemoryProperties.flags.uncacheable = uncachedBias;
    unifiedMemoryProperties.physicalOffsets = physicalOffsets;
    GraphicsAllocation *alloc = this->createGraphicsAllocationFromMultipleSharedHandles(handles,
                                                                                        unifiedMemoryProperties,
                                                                                        false,
                                                                                        false,
                                                                                        false,
                                                                                        basePtr);
    if (alloc == nullptr) {
        return nullptr;
    }

    importedAllocData.mappedAllocData = (basePtr != nullptr);
    importedAllocData.gpuAllocations.addAllocation(alloc);
    importedAllocData.cpuAllocation = nullptr;
    importedAllocData.size = alloc->getUnderlyingBufferSize();
    importedAllocData.memoryType = InternalMemoryType::deviceUnifiedMemory;
    importedAllocData.device = neoDevice;
    importedAllocData.isImportedAllocation = true;
    alloc->setIsImported();

    importedAllocData.setAllocId(++svmAllocsManager->allocationsCounter);

    if (uncachedBias) {
        importedAllocData.allocationFlagsProperty.flags.locallyUncachedResource = 1;
    }

    if (pAlloc) {
        *pAlloc = alloc;
    }

    return reinterpret_cast<void *>(alloc->getGpuAddress());
}

GraphicsAllocation *MemoryManager::getOrImportPeerAllocation(Device *device,
                                                             SVMAllocsManager *svmAllocsManager,
                                                             SVMAllocsManager::MapBasedAllocationTracker &storage,
                                                             SvmAllocationData *allocData,
                                                             void *basePtr,
                                                             uintptr_t *peerGpuAddress,
                                                             SvmAllocationData **peerAllocData,
                                                             bool decompressP2PAllocation,
                                                             const PeerAllocationDeps &deps) {
    GraphicsAllocation *alloc = nullptr;
    void *peerMapAddress = basePtr;
    void *peerPtr = nullptr;

    SvmAllocationData *peerAllocDataInternal = nullptr;

    std::unique_lock<SpinLock> lock(storage.mutex);

    auto iter = storage.allocations.find(basePtr);
    const bool isCachedImport = iter != storage.allocations.end();
    if (isCachedImport) {
        peerAllocDataInternal = &iter->second;
        alloc = peerAllocDataInternal->gpuAllocations.getDefaultGraphicsAllocation();
        UNRECOVERABLE_IF(alloc == nullptr);
        peerPtr = reinterpret_cast<void *>(alloc->getGpuAddress());
    } else {
        alloc = allocData->gpuAllocations.getDefaultGraphicsAllocation();
        UNRECOVERABLE_IF(alloc == nullptr);
        // A peer import binds the physical memory again in the peer VM with full access.
        if (alloc->isVirtualMemoryAccessRestricted()) {
            return nullptr;
        }
        // Decompress before the import: the import can pin the memory, after which the kernel
        // cannot decompress it, and another device cannot read the memory while it is compressed.
        if (deps.decompressP2P && alloc->getRootDeviceIndex() != device->getRootDeviceIndex() &&
            !deps.decompressP2P(alloc)) {
            return nullptr;
        }
        uint32_t numHandles = alloc->getNumHandles();

        if (allocData->memoryType == InternalMemoryType::reservedDeviceMemory) {
            auto physicalAllocation = alloc->getMappedPhysicalAllocation();
            bool mapAtSameAddress = allocData->virtualReservationData->isSvmReservation &&
                                    (physicalAllocation->getUnderlyingBufferSize() == allocData->size);
            if (!mapAtSameAddress) {
                peerMapAddress = nullptr;
            }
        }

        uint32_t peerAllocRootDeviceIndex = device->getRootDeviceIndex();
        if (numHandles > 1) {
            peerAllocRootDeviceIndex = device->getRootDevice()->getRootDeviceIndex();
        }

        SvmAllocationData allocDataInternal(peerAllocRootDeviceIndex);
        GraphicsAllocation *originalAlloc = alloc;

        constexpr size_t reservedHandleDataSize = 32u;
        if (numHandles > 1) {
            UNRECOVERABLE_IF(numHandles == 0);
            std::vector<osHandle> handles;
            std::vector<bool> handlesExportedBeforeImport;
            std::vector<uint8_t> reservedHandleDataStorage;
            if (deps.reservedHandleDataAvailable) {
                reservedHandleDataStorage.resize(numHandles * reservedHandleDataSize, 0u);
            }
            auto closeImportedHandles = [&]() {
                for (uint32_t handleId = 0; handleId < handles.size(); handleId++) {
                    if (handlesExportedBeforeImport[handleId]) {
                        continue;
                    }
                    uint64_t handle = handles[handleId];
                    this->closeInternalHandle(handle, handleId, originalAlloc);
                }
            };
            for (uint32_t i = 0; i < numHandles; i++) {
                uint64_t handle = 0;
                void *reservedHandleData = deps.reservedHandleDataAvailable
                                               ? reservedHandleDataStorage.data() + i * reservedHandleDataSize
                                               : nullptr;
                const bool handleExportedBeforeImport = alloc->hasInternalHandle(i);
                int ret = alloc->peekInternalHandle(this, i, handle, reservedHandleData);
                if (ret < 0) {
                    closeImportedHandles();
                    return nullptr;
                }
                handles.push_back(static_cast<osHandle>(handle));
                handlesExportedBeforeImport.push_back(handleExportedBeforeImport);
            }
            auto neoDevice = device->getRootDevice();
            // Prefer the fd handles; fall back to the reserved handle data only if the fd import fails.
            peerPtr = deps.importFds(neoDevice, handles, peerMapAddress, &alloc, allocDataInternal, false);
            if (peerPtr == nullptr && deps.reservedHandleDataAvailable) {
                std::vector<osHandle> reservedHandles;
                reservedHandles.reserve(numHandles);
                bool allReservedHandlesResolved = true;
                for (uint32_t i = 0; i < numHandles; i++) {
                    int importHandleFromReserved = this->getImportHandleFromReservedHandleData(
                        reservedHandleDataStorage.data() + i * reservedHandleDataSize, device->getRootDevice()->getRootDeviceIndex());
                    if (importHandleFromReserved < 0) {
                        allReservedHandlesResolved = false;
                        break;
                    }
                    reservedHandles.push_back(static_cast<osHandle>(importHandleFromReserved));
                }
                if (allReservedHandlesResolved) {
                    alloc = originalAlloc;
                    peerPtr = deps.importFds(neoDevice, reservedHandles, peerMapAddress, &alloc, allocDataInternal, false);
                }
                for (uint32_t handleId = 0; handleId < reservedHandles.size(); handleId++) {
                    uint64_t reservedHandle = reservedHandles[handleId];
                    this->closeInternalHandle(reservedHandle, handleId, originalAlloc);
                }
            }
            closeImportedHandles();
        } else {
            uint64_t handle = 0;
            uint8_t reservedHandleDataStorage[reservedHandleDataSize] = {0};
            void *reservedHandleData = nullptr;
            if (deps.reservedHandleDataAvailable) {
                reservedHandleData = reservedHandleDataStorage;
            }
            const bool handleExportedBeforeImport = alloc->hasInternalHandle(0u);
            int ret = alloc->peekInternalHandle(this, handle, reservedHandleData);
            if (ret < 0) {
                return nullptr;
            }
            // Prefer the fd handle; fall back to the reserved handle data only if the fd import fails.
            peerPtr = deps.importFd(device, handle, AllocationType::buffer, peerMapAddress, &alloc, allocDataInternal, false);
            if (peerPtr == nullptr && deps.reservedHandleDataAvailable) {
                int importHandleFromReserved = this->getImportHandleFromReservedHandleData(reservedHandleData, device->getRootDeviceIndex());
                if (importHandleFromReserved >= 0) {
                    uint64_t reservedHandle = static_cast<uint64_t>(importHandleFromReserved);
                    alloc = originalAlloc;
                    peerPtr = deps.importFd(device, reservedHandle, AllocationType::buffer, peerMapAddress, &alloc, allocDataInternal, false);
                    this->closeInternalHandle(reservedHandle, 0u, originalAlloc);
                }
            }
            if (alloc != originalAlloc) {
                alloc->setSharedHandle(std::numeric_limits<osHandle>::max());
            }
            if (!handleExportedBeforeImport) {
                this->closeInternalHandle(handle, 0u, originalAlloc);
            }
        }

        if (peerPtr == nullptr) {
            return nullptr;
        }

        peerAllocDataInternal = &allocDataInternal;
        if (peerMapAddress == nullptr) {
            svmAllocsManager->insertSVMAlloc(allocDataInternal);
            peerAllocDataInternal = svmAllocsManager->getSVMAlloc(peerPtr);
        }
        storage.allocations.emplace(basePtr, *peerAllocDataInternal);
        if (peerMapAddress) {
            peerAllocDataInternal = &storage.allocations.at(basePtr);
        }
    }

    if (isCachedImport && decompressP2PAllocation && deps.decompressP2P) {
        const auto sourceAlloc = allocData->gpuAllocations.getDefaultGraphicsAllocation();
        if (sourceAlloc && (sourceAlloc->getRootDeviceIndex() != device->getRootDeviceIndex()) &&
            !deps.decompressP2P(sourceAlloc)) {
            return nullptr;
        }
    }

    if (peerAllocData) {
        *peerAllocData = peerAllocDataInternal;
    }

    if (peerGpuAddress) {
        *peerGpuAddress = reinterpret_cast<uintptr_t>(peerPtr);
    }

    return alloc;
}

} // namespace NEO
