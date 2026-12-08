/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/windows/wddm_memory_manager.h"

#include "shared/source/command_stream/command_stream_receiver_hw.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_lib.h"
#include "shared/source/gmm_helper/page_table_mngr.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/deferred_deleter_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/heap_assigner.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/helpers/string.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/deferrable_deletion.h"
#include "shared/source/memory_manager/deferred_deleter.h"
#include "shared/source/memory_manager/external_memory_type.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/memory_manager/host_ptr_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/memory_manager/multi_graphics_allocation.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/os_interface/windows/dxgi_wrapper.h"
#include "shared/source/os_interface/windows/os_context_win.h"
#include "shared/source/os_interface/windows/shared_section.h"
#include "shared/source/os_interface/windows/sys_calls_wrapper.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"
#include "shared/source/os_interface/windows/wddm_allocation.h"
#include "shared/source/os_interface/windows/wddm_residency_allocations_container.h"
#include "shared/source/os_interface/windows/wddm_residency_controller.h"
#include "shared/source/utilities/heap_allocator.h"
#include "shared/source/utilities/logger_neo_only.h"

#include <algorithm>
#include <emmintrin.h>
#if !defined(_WIN32)
#include <x86intrin.h>
#endif

namespace NEO {

using AllocationStatus = MemoryManager::AllocationStatus;

namespace {
bool isMappedPerHandle(const WddmAllocation &allocation) {
    return allocation.getNumGmms() > 1 && allocation.storageInfo.multiStorage;
}

uint32_t getMappedGmmCount(const WddmAllocation &allocation) {
    return isMappedPerHandle(allocation) ? allocation.getNumGmms() : 1u;
}

void freeGpuVirtualAddressMappings(Wddm &wddm, const WddmAllocation &allocation, uint32_t mappedGmmCount) {
    auto gpuAddress = allocation.getGpuAddressWithoutOffset();
    for (auto handleId = 0u; handleId < mappedGmmCount; handleId++) {
        auto gmm = allocation.getGmm(handleId);
        const auto mappedSize = gmm->gmmResourceInfo->getSizeAllocation();
        wddm.freeGmmGpuVirtualAddress(gmm, gpuAddress, mappedSize, false);
        gpuAddress += mappedSize;
    }
}
} // namespace

template bool WddmMemoryManager::adjustGpuPtrToHostAddressSpace<is32bit>(WddmAllocation &wddmAllocation, void *&requiredGpuVa);

WddmMemoryManager::~WddmMemoryManager() = default;

WddmMemoryManager::WddmMemoryManager(ExecutionEnvironment &executionEnvironment) : MemoryManager(executionEnvironment) {
    asyncDeleterEnabled = isDeferredDeleterEnabled();
    if (asyncDeleterEnabled) {
        deferredDeleter = createDeferredDeleter();
    }
    mallocRestrictions.minAddress = 0u;

    for (uint32_t rootDeviceIndex = 0; rootDeviceIndex < gfxPartitions.size(); ++rootDeviceIndex) {
        mallocRestrictions.minAddress = std::max(mallocRestrictions.minAddress, getWddm(rootDeviceIndex).getWddmMinAddress());
        auto &productHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
        getWddm(rootDeviceIndex).initGfxPartition(*getGfxPartition(rootDeviceIndex), rootDeviceIndex, gfxPartitions.size(), heapAssigners[rootDeviceIndex]->apiAllowExternalHeapForSshAndDsh, &productHelper);
        isLocalMemoryUsedForIsa(rootDeviceIndex);
        if (isLocalOnlyAllocationMode()) {
            getGmmHelper(rootDeviceIndex)->setLocalOnlyAllocationMode(true);
        }
    }

    alignmentSelector.addCandidateAlignment(MemoryConstants::pageSize64k, true, AlignmentSelector::anyWastage);
    if (debugManager.flags.AlignLocalMemoryVaTo2MB.get() != 0) {
        constexpr static float maxWastage2Mb = 0.1f;
        alignmentSelector.addCandidateAlignment(MemoryConstants::pageSize2M, false, maxWastage2Mb);
    }
    const size_t customAlignment = static_cast<size_t>(debugManager.flags.ExperimentalEnableCustomLocalMemoryAlignment.get());
    if (customAlignment > 0) {
        alignmentSelector.addCandidateAlignment(customAlignment, false, AlignmentSelector::anyWastage);
    }
    osMemory = OSMemory::create();
    pdhInterface = PdhInterface::create(executionEnvironment);

    initialized = true;
}

GfxMemoryAllocationMethod WddmMemoryManager::getPreferredAllocationMethod(const AllocationProperties &allocationProperties) const {
    if (debugManager.flags.ForcePreferredAllocationMethod.get() != -1) {
        return static_cast<GfxMemoryAllocationMethod>(debugManager.flags.ForcePreferredAllocationMethod.get());
    }
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[allocationProperties.rootDeviceIndex].get();
    UNRECOVERABLE_IF(!rootDeviceEnvironment);
    auto &productHelper = rootDeviceEnvironment->getHelper<ProductHelper>();
    auto preference = productHelper.getPreferredAllocationMethod(allocationProperties.allocationType);
    if (preference) {
        return *preference;
    }

    return preferredAllocationMethod;
}

size_t WddmMemoryManager::getLargeHostAllocationAlignment(uint32_t rootDeviceIndex) const {
    return peek64kbPagesEnabled(rootDeviceIndex) ? MemoryConstants::pageSize64k : MemoryConstants::pageSize2M;
}

bool WddmMemoryManager::unMapPhysicalDeviceMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, OsContext *osContext) {
    auto mappedAllocation = multiGraphicsAllocation.getGraphicsAllocation(physicalAllocation->getRootDeviceIndex());
    if (mappedAllocation == nullptr) {
        return false;
    }

    const auto mappedRootDeviceIndex = mappedAllocation->getRootDeviceIndex();
    multiGraphicsAllocation.removeAllocation(mappedRootDeviceIndex);
    removeAllocationFromResidencyController(*mappedAllocation);

    // The resident container tracks the D3DKMT handles the mappings share, so while siblings remain only
    // this mapping's reference to them is dropped; the last mapping drops every remaining reference.
    auto &memoryOperationsInterface = executionEnvironment.rootDeviceEnvironments[mappedRootDeviceIndex]->memoryOperationsInterface;
    if (memoryOperationsInterface) {
        mappedAllocation->setSharedPhysicalMemoryMapping(!isLastLivePhysicalMemoryMapping(*mappedAllocation->getMappedPhysicalAllocation()));
        memoryOperationsInterface->free(nullptr, *mappedAllocation);
        mappedAllocation->setSharedPhysicalMemoryMapping(true);
        mappedAllocation->setExplicitlyMadeResident(false);
    }
    closeNtSecureHandleOfMapping(*mappedAllocation);

    const auto release = parkPhysicalMemoryMapping(*mappedAllocation, gpuRange, bufferSize);
    if (release.physicalAllocationToRelease) {
        freeGraphicsMemory(release.physicalAllocationToRelease);
    }

    return true;
}

void WddmMemoryManager::removeAllocationFromResidencyController(GraphicsAllocation &allocation) {
    getWddm(allocation.getRootDeviceIndex()).getResidencyController().removeAllocation(&allocation);
}

void WddmMemoryManager::closeNtSecureHandleOfMapping(GraphicsAllocation &mappedAllocation) {
    if (uint64_t ownedHandle = static_cast<WddmAllocation &>(mappedAllocation).getNtSecureHandle(); ownedHandle != 0u) {
        closeInternalHandle(ownedHandle, 0u, &mappedAllocation);
    }
}

// The mapping shares D3DKMT handles with the physical allocation, so it cannot go through
// freeGraphicsMemory, which would close them.
void WddmMemoryManager::destroyParkedPhysicalMemoryMapping(GraphicsAllocation &mappedAllocation) {
    removeAllocationFromResidencyController(mappedAllocation);
    closeNtSecureHandleOfMapping(mappedAllocation);
    MemoryManager::destroyParkedPhysicalMemoryMapping(mappedAllocation);
}

std::pair<D3DGPU_VIRTUAL_ADDRESS, D3DGPU_VIRTUAL_ADDRESS> WddmMemoryManager::getGpuVaLimitsForPhysicalHostMemoryMapping(uint32_t rootDeviceIndex, uint64_t decanonizedGpuAddress) {
    auto heapIndex = HeapIndex::heapStandard64KB;
    const auto standard64KBLimits = this->getGpuVaLimitsOfHeap(rootDeviceIndex, heapIndex);
    if (decanonizedGpuAddress >= standard64KBLimits.first && decanonizedGpuAddress <= standard64KBLimits.second) {
        return standard64KBLimits;
    }
    size_t pageSize = 0u;
    this->getGfxPartition(rootDeviceIndex)->getHeapIndexAndPageSizeBasedOnAddress(decanonizedGpuAddress, heapIndex, pageSize);
    return this->getGpuVaLimitsOfHeap(rootDeviceIndex, heapIndex);
}

std::pair<D3DGPU_VIRTUAL_ADDRESS, D3DGPU_VIRTUAL_ADDRESS> WddmMemoryManager::getGpuVaLimitsOfHeap(uint32_t rootDeviceIndex, HeapIndex heap) {
    if (heap == HeapIndex::heapStandard64KB) {
        const auto &adapterStandard64KB = this->getWddm(rootDeviceIndex).getGfxPartition().Standard64KB;
        return {adapterStandard64KB.Base, adapterStandard64KB.Limit};
    }
    auto *const gfxPartition = this->getGfxPartition(rootDeviceIndex);
    return {gfxPartition->getHeapMinimalAddress(heap), gfxPartition->getHeapLimit(heap)};
}

bool WddmMemoryManager::unMapPhysicalHostMemoryFromVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, bool isSvmReservation) {
    bool success = true;
    for (auto alloc : multiGraphicsAllocation.getGraphicsAllocations()) {
        if (alloc == nullptr) {
            continue;
        }

        auto rootDeviceIndex = alloc->getRootDeviceIndex();
        auto &wddm = getWddm(rootDeviceIndex);

        if (!this->destroyPhysicalHostMemoryMapping(multiGraphicsAllocation, *alloc, bufferSize, isSvmReservation)) {
            success = false;
        }

        if (!isSvmReservation) {
            auto gmmHelper = getGmmHelper(rootDeviceIndex);
            auto requestedGpuAddress = gmmHelper->decanonize(gpuRange);
            const auto [minimumAddress, maximumAddress] = this->getGpuVaLimitsForPhysicalHostMemoryMapping(rootDeviceIndex, requestedGpuAddress);
            uint64_t reservedAddress = 0u;
            auto reserveStatus = wddm.reserveGpuVirtualAddress(requestedGpuAddress, minimumAddress, maximumAddress, bufferSize, &reservedAddress);
            if (reserveStatus != STATUS_SUCCESS) {
                success = false;
            }
        }
    }
    return success;
}

bool WddmMemoryManager::destroyPhysicalHostMemoryMapping(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation &mappedAllocation, size_t size, bool isSvmReservation) {
    const auto rootDeviceIndex = mappedAllocation.getRootDeviceIndex();
    this->unmapPhysicalHostMemoryFromCpuAddress(static_cast<WddmAllocation &>(mappedAllocation));
    // KMD frees the SVM range only as a whole, so a mapping inside it is not freed.
    const bool isGpuVaReleased = isSvmReservation || this->getWddm(rootDeviceIndex).freeGmmGpuVirtualAddress(mappedAllocation.getDefaultGmm(), mappedAllocation.getGpuAddress(), size, true) == STATUS_SUCCESS;
    multiGraphicsAllocation.removeAllocation(rootDeviceIndex);
    this->removeAllocationFromResidencyController(mappedAllocation);
    this->unregisterPhysicalMemoryMapping(mappedAllocation);
    delete &mappedAllocation;
    return isGpuVaReleased;
}

bool WddmMemoryManager::mapPhysicalDeviceMemoryToVirtualMemory(MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryflags, size_t offset) {
    if (auto parkedAllocation = takeParkedPhysicalMemoryMapping(*physicalAllocation, physicalAllocation->getRootDeviceIndex(), gpuRange, bufferSize)) {
        auto parkedWddmAllocation = static_cast<WddmAllocation *>(parkedAllocation);
        // A failed map must not destroy the D3DKMT handles the mapping shares with the physical allocation.
        parkedWddmAllocation->setMappedPhysicalMemoryReservation(true);
        if (!mapPhysicalMemoryToGpuVa(parkedWddmAllocation, gpuRange, bufferSize, memoryflags, offset)) {
            parkPhysicalMemoryMapping(*parkedAllocation, gpuRange, bufferSize);
            return false;
        }
        parkedAllocation->setSize(bufferSize);
        multiGraphicsAllocation.addAllocation(parkedAllocation);
        return true;
    }
    auto physicalWddmAllocation = reinterpret_cast<WddmAllocation *>(physicalAllocation);
    std::unique_ptr<WddmAllocation> mappedAllocation(new WddmAllocation(physicalAllocation->getRootDeviceIndex(),
                                                                        physicalAllocation->getNumGmms(),
                                                                        physicalAllocation->getAllocationType(),
                                                                        nullptr,
                                                                        0,
                                                                        bufferSize,
                                                                        nullptr,
                                                                        physicalAllocation->getMemoryPool(),
                                                                        0u,
                                                                        maxOsContextCount));
    mappedAllocation->storageInfo = physicalWddmAllocation->storageInfo;
    mappedAllocation->setMappedPhysicalMemoryReservation(true);
    mappedAllocation->setSharedPhysicalMemoryMapping(true);
    mappedAllocation->setMappedPhysicalAllocation(physicalAllocation);
    for (uint32_t handleId = 0; handleId < physicalAllocation->getNumGmms(); handleId++) {
        mappedAllocation->setHandle(physicalWddmAllocation->getHandle(handleId), handleId);
    }

    if (!mapPhysicalMemoryToGpuVa(mappedAllocation.get(), gpuRange, bufferSize, memoryflags, offset)) {
        return false;
    }

    registerPhysicalMemoryMapping(*physicalAllocation);
    multiGraphicsAllocation.addAllocation(mappedAllocation.release());

    return true;
}

bool WddmMemoryManager::mapPhysicalMemoryToGpuVa(WddmAllocation *wddmAllocation, uint64_t gpuRange, size_t bufferSize, const MemoryFlags *memoryFlags, size_t offset) {
    auto decanonizedAddress = getGmmHelper(wddmAllocation->getRootDeviceIndex())->decanonize(gpuRange);
    const bool isMapped = mapGpuVirtualAddress(wddmAllocation, reinterpret_cast<void *>(decanonizedAddress), memoryFlags, offset);
    wddmAllocation->setMappedPhysicalMemoryReservation(isMapped);
    if (!isMapped) {
        return false;
    }

    wddmAllocation->setGpuPtr(gpuRange);
    wddmAllocation->setReservedAddressRange(reinterpret_cast<void *>(gpuRange), bufferSize);
    return true;
}

bool WddmMemoryManager::appliesVirtualMemoryAccessFlags(const GraphicsAllocation &physicalAllocation) {
    return physicalAllocation.getAllocationType() == AllocationType::buffer;
}

bool WddmMemoryManager::updatePhysicalDeviceMemoryMappingAccess(GraphicsAllocation &mappedAllocation, uint64_t gpuRange, const MemoryFlags *memoryFlags, size_t offset) {
    auto &wddmMappedAllocation = static_cast<WddmAllocation &>(mappedAllocation);

    // mapGpuVirtualAddress rather than mapPhysicalMemoryToGpuVa: a failed map must keep the mapping
    // marked as such, or the failure path would destroy the handles it shares with the physical allocation.
    auto decanonizedAddress = getGmmHelper(mappedAllocation.getRootDeviceIndex())->decanonize(gpuRange);
    const bool isMapped = mapGpuVirtualAddress(&wddmMappedAllocation, reinterpret_cast<void *>(decanonizedAddress), memoryFlags, offset);
    wddmMappedAllocation.setGpuPtr(gpuRange);
    return isMapped;
}

bool WddmMemoryManager::mapPhysicalHostMemoryToVirtualMemory(RootDeviceIndicesContainer &rootDeviceIndices, MultiGraphicsAllocation &multiGraphicsAllocation, GraphicsAllocation *physicalAllocation, uint64_t gpuRange, size_t bufferSize, size_t offset, bool isSvmReservation) {
    auto wddmPhysical = static_cast<WddmAllocation *>(physicalAllocation);
    D3DKMT_HANDLE physicalHandle = wddmPhysical->getDefaultHandle();
    Gmm *physicalGmm = wddmPhysical->getDefaultGmm();
    auto cleanupMappedAllocations = [&]() {
        this->unMapPhysicalHostMemoryFromVirtualMemory(multiGraphicsAllocation, physicalAllocation, gpuRange, bufferSize, isSvmReservation);
    };

    for (auto rootDeviceIndex : rootDeviceIndices) {
        auto &wddm = getWddm(rootDeviceIndex);
        auto gmmHelper = getGmmHelper(rootDeviceIndex);
        auto decanonizedAddress = gmmHelper->decanonize(gpuRange);

        const auto [minimumAddress, maximumAddress] = this->getGpuVaLimitsForPhysicalHostMemoryMapping(rootDeviceIndex, decanonizedAddress);
        D3DGPU_SIZE_T offsetInPages = static_cast<D3DGPU_SIZE_T>(offset / MemoryConstants::pageSize);
        D3DGPU_SIZE_T sizeInPages = static_cast<D3DGPU_SIZE_T>(bufferSize / MemoryConstants::pageSize);

        // Build the D3DDDI_MAPGPUVIRTUALADDRESS request directly to control SizeInPages independently of the GMM size
        D3DDDI_MAPGPUVIRTUALADDRESS mapGPUVA = {};
        D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE protectionType = {};
        protectionType.Write = TRUE;

        mapGPUVA.hPagingQueue = wddm.getPagingQueue();
        mapGPUVA.hAllocation = physicalHandle;
        mapGPUVA.Protection = protectionType;
        mapGPUVA.SizeInPages = sizeInPages;
        mapGPUVA.OffsetInPages = offsetInPages;
        mapGPUVA.BaseAddress = decanonizedAddress;
        mapGPUVA.MinimumAddress = minimumAddress;
        mapGPUVA.MaximumAddress = maximumAddress;

        auto baseAddressCanonical = gmmHelper->canonize(mapGPUVA.BaseAddress);
        auto minimumAddressCanonical = gmmHelper->canonize(mapGPUVA.MinimumAddress);
        auto maximumAddressCanonical = gmmHelper->canonize(mapGPUVA.MaximumAddress);
        if (baseAddressCanonical < minimumAddressCanonical || baseAddressCanonical > maximumAddressCanonical) {
            cleanupMappedAllocations();
            return false;
        }

        wddm.applyAdditionalMapGPUVAFields(mapGPUVA, physicalGmm, physicalAllocation->getAllocationType());

        D3DGPU_VIRTUAL_ADDRESS mappedGpuAddress = 0;
        auto mapStatus = wddm.mapGpuVirtualAddressThroughGmm(mapGPUVA, physicalGmm, mappedGpuAddress);

        if (mapStatus == STATUS_PENDING) {
            wddm.updatePagingFenceValue(mapGPUVA.PagingFenceValue);
            mapStatus = STATUS_SUCCESS;
        }

        if (mapStatus != STATUS_SUCCESS) {
            cleanupMappedAllocations();
            return false;
        }

        mappedGpuAddress = gmmHelper->canonize(mapGPUVA.VirtualAddress);

        auto mappingAlloc = std::make_unique<WddmAllocation>(
            rootDeviceIndex, 1u, physicalAllocation->getAllocationType(),
            nullptr, 0, bufferSize, nullptr,
            MemoryPool::system64KBPages, 0u, maxOsContextCount);

        mappingAlloc->setDefaultHandle(physicalHandle);
        mappingAlloc->setCpuPtrAndGpuAddress(static_cast<char *>(physicalAllocation->getUnderlyingBuffer()) + offset, mappedGpuAddress);
        mappingAlloc->setReservedAddressRange(reinterpret_cast<void *>(mappedGpuAddress), bufferSize);
        mappingAlloc->setMappedPhysicalMemoryReservation(true);
        mappingAlloc->setSharedPhysicalMemoryMapping(true);
        mappingAlloc->setMappedPhysicalAllocation(physicalAllocation);

        this->registerPhysicalMemoryMapping(*physicalAllocation);
        multiGraphicsAllocation.addAllocation(mappingAlloc.release());

        if (!wddm.mapGpuVirtualAddressOnPeerAdapters(mapGPUVA, physicalGmm)) {
            cleanupMappedAllocations();
            return false;
        }
    }

    if (isSvmReservation) {
        auto cpuViewOwner = static_cast<WddmAllocation *>(multiGraphicsAllocation.getGraphicsAllocation(rootDeviceIndices[0]));
        if (!this->mapPhysicalHostMemoryToCpuAddress(*wddmPhysical, *cpuViewOwner, offset)) {
            cleanupMappedAllocations();
            return false;
        }
    }

    return true;
}

GraphicsAllocation *WddmMemoryManager::allocatePhysicalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) {
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper()->getHardwareInfo();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    auto gmm = std::make_unique<Gmm>(executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper(), nullptr, allocationData.size, 0u,
                                     CacheSettingsHelper::getGmmUsageType(allocationData.type, !!allocationData.flags.uncacheable, productHelper, *hwInfo), allocationData.storageInfo, gmmRequirements);
    auto allocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex,
                                                       1u, // numGmms
                                                       allocationData.type, nullptr, 0, allocationData.size, nullptr,
                                                       MemoryPool::systemCpuInaccessible, allocationData.flags.shareable, maxOsContextCount);
    allocation->setipcSupportedAllocationByDefault(allocationData.flags.ipcSupportedAllocationByDefault);
    allocation->setDefaultGmm(std::move(gmm));
    allocation->storageInfo = allocationData.storageInfo;
    if (!createPhysicalAllocation(allocation.get())) {
        return nullptr;
    }

    status = AllocationStatus::Success;
    return allocation.release();
}

GraphicsAllocation *WddmMemoryManager::allocateMemoryByKMD(const AllocationData &allocationData) {
    if (allocationData.size > getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, false)) {
        return allocateHugeGraphicsMemory(allocationData, false);
    }

    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper()->getHardwareInfo();
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = allocationData.flags.preferCompressed;
    auto gmm = std::make_unique<Gmm>(executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper(), allocationData.hostPtr, allocationData.size, allocationData.alignment,
                                     CacheSettingsHelper::getGmmUsageType(allocationData.type, !!allocationData.flags.uncacheable, productHelper, *hwInfo), allocationData.storageInfo, gmmRequirements);
    auto allocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex,
                                                       1u, // numGmms
                                                       allocationData.type, nullptr, 0, allocationData.size, nullptr,
                                                       MemoryPool::systemCpuInaccessible, allocationData.flags.shareable, maxOsContextCount);
    allocation->setipcSupportedAllocationByDefault(allocationData.flags.ipcSupportedAllocationByDefault);
    allocation->setDefaultGmm(std::move(gmm));
    allocation->storageInfo = allocationData.storageInfo;
    void *requiredGpuVa = nullptr;
    if (!adjustGpuPtrToHostAddressSpace(*allocation.get(), requiredGpuVa)) {
        return nullptr;
    }
    if (!createWddmAllocation(allocation.get(), requiredGpuVa)) {
        return nullptr;
    }

    return allocation.release();
}

GraphicsAllocation *WddmMemoryManager::allocateGraphicsMemoryForImageImpl(const AllocationData &allocationData, std::unique_ptr<Gmm> gmm) {
    auto allocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex,
                                                       1u, // numGmms
                                                       allocationData.type, nullptr, 0, allocationData.imgInfo->size,
                                                       nullptr, MemoryPool::systemCpuInaccessible,
                                                       0u, // shareable
                                                       maxOsContextCount);
    allocation->setDefaultGmm(std::move(gmm));
    if (!createWddmAllocation(allocation.get(), nullptr)) {
        return nullptr;
    }

    return allocation.release();
}

GraphicsAllocation *WddmMemoryManager::allocateGraphicsMemory64kb(const AllocationData &allocationData) {
    if (allocationData.type == AllocationType::bufferHostMemory && allocationData.alignment > MemoryConstants::pageSize64k && !allocationData.flags.shareable) {
        return allocateGraphicsMemoryWithAlignment(allocationData);
    }
    AllocationData allocationData64KbAlignment = allocationData;
    allocationData64KbAlignment.alignment = MemoryConstants::pageSize64k > allocationData64KbAlignment.alignment ? MemoryConstants::pageSize64k : allocationData64KbAlignment.alignment;
    return allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocationData64KbAlignment, true);
}

GraphicsAllocation *WddmMemoryManager::allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(const AllocationData &allocationData, bool allowLargePages) {
    if (allocationData.alignment < MemoryConstants::pageSize64k) {
        allowLargePages = false;
    }

    size_t sizeAligned = alignUp(allocationData.size, allowLargePages ? MemoryConstants::pageSize64k : MemoryConstants::pageSize);
    if (sizeAligned > getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, false)) {
        const bool isBufferHostMemory = allocationData.type == NEO::AllocationType::bufferHostMemory;
        return allocateHugeGraphicsMemory(allocationData, isBufferHostMemory);
    }

    // align gpu address of device part of usm shared allocation to 64kb for WSL2
    auto alignGpuAddressTo64KB = allocationData.allocationMethod == GfxMemoryAllocationMethod::allocateByKmd && allocationData.makeGPUVaDifferentThanCPUPtr;

    if (alignGpuAddressTo64KB) {
        sizeAligned = sizeAligned + allocationData.alignment;
    }

    auto wddmAllocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex,
                                                           1u, // numGmms
                                                           allocationData.type, nullptr, 0,
                                                           sizeAligned, nullptr, allowLargePages ? MemoryPool::system64KBPages : MemoryPool::system4KBPages,
                                                           allocationData.flags.shareable,
                                                           maxOsContextCount);
    wddmAllocation->setipcSupportedAllocationByDefault(allocationData.flags.ipcSupportedAllocationByDefault);

    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper()->getHardwareInfo();
    auto storageInfo = allocationData.storageInfo;

    if (!allocationData.flags.preferCompressed) {
        storageInfo.isLockable = true;
    }

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = allowLargePages;
    gmmRequirements.preferCompressed = allocationData.flags.preferCompressed;
    if (productHelper.overrideAllocationCpuCacheable(allocationData)) {
        gmmRequirements.overriderCpuCacheable.enableOverride = true;
        gmmRequirements.overriderCpuCacheable.value = true;
    }

    wddmAllocation->setDefaultGmm(std::make_unique<Gmm>(executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getGmmHelper(), nullptr,
                                                        sizeAligned, allocationData.alignment,
                                                        CacheSettingsHelper::getGmmUsageType(wddmAllocation->getAllocationType(), !!allocationData.flags.uncacheable, productHelper, *hwInfo),
                                                        storageInfo,
                                                        gmmRequirements));
    wddmAllocation->storageInfo = storageInfo;

    if (!createGpuAllocationsWithRetry(wddmAllocation.get())) {
        return nullptr;
    }

    auto cpuPtr = wddmAllocation->getDefaultGmm()->isCompressionEnabled() ? nullptr : lockResource(wddmAllocation.get());

    auto status = true;

    if (!alignGpuAddressTo64KB || is32bit) {
        void *requiredGpuVa = cpuPtr;
        if (!cpuPtr) {
            if (!adjustGpuPtrToHostAddressSpace(*wddmAllocation.get(), requiredGpuVa)) {
                destroyAllocationHandles(*wddmAllocation);
                return nullptr;
            }
        }
        status = mapGpuVirtualAddress(wddmAllocation.get(), requiredGpuVa, nullptr, 0u);
    } else {
        status = mapGpuVirtualAddress(wddmAllocation.get(), nullptr, nullptr, 0u);

        void *tempCPUPtr = cpuPtr;
        cpuPtr = alignUp(cpuPtr, std::max(allocationData.alignment, MemoryConstants::pageSize64k));
        wddmAllocation->setGpuAddress(wddmAllocation->getGpuAddress() + ptrDiff(cpuPtr, tempCPUPtr));
    }
    if (!status) {
        if (wddmAllocation->getReservedAddressPtr()) {
            releaseReservedCpuAddressRange(wddmAllocation->getReservedAddressPtr(), wddmAllocation->getReservedAddressSize(), wddmAllocation->getRootDeviceIndex());
        }
        return nullptr;
    }
    wddmAllocation->setCpuAddress(cpuPtr);
    return wddmAllocation.release();
}

NTSTATUS WddmMemoryManager::createInternalNTHandle(D3DKMT_HANDLE *resourceHandle, HANDLE *ntHandle, uint32_t rootDeviceIndex) {
    return getWddm(rootDeviceIndex).createNTHandle(resourceHandle, ntHandle);
}

GraphicsAllocation *WddmMemoryManager::allocateHugeGraphicsMemory(const AllocationData &allocationData, bool sharedVirtualAddress) {
    void *hostPtr = nullptr, *alignedPtr = nullptr;
    size_t alignedSize = 0;
    bool uncacheable = allocationData.flags.uncacheable;
    auto memoryPool = MemoryPool::system64KBPages;

    if (allocationData.hostPtr) {
        hostPtr = const_cast<void *>(allocationData.hostPtr);
        alignedSize = alignSizeWholePage(hostPtr, allocationData.size);
        alignedPtr = alignDown(hostPtr, MemoryConstants::pageSize);
        memoryPool = MemoryPool::system4KBPages;
    } else {
        alignedSize = alignUp(allocationData.size, MemoryConstants::pageSize64k);
        uncacheable = false;
        hostPtr = alignedPtr = allocateSystemMemory(alignedSize, std::max(MemoryConstants::pageSize2M, allocationData.alignment));
        if (nullptr == hostPtr) {
            return nullptr;
        }
    }

    auto chunkSize = getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::useUmdSystemPtr, false);
    auto numGmms = (alignedSize + chunkSize - 1) / chunkSize;
    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(hostPtr)));
    auto wddmAllocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex, numGmms,
                                                           allocationData.type, hostPtr, canonizedAddress, allocationData.size,
                                                           nullptr, memoryPool,
                                                           0u, // shareable
                                                           maxOsContextCount);

    if (allocationData.hostPtr) {
        wddmAllocation->setAllocationOffset(ptrDiff(hostPtr, alignedPtr));
    } else {
        wddmAllocation->setSize(alignedSize);
        wddmAllocation->setDriverAllocatedCpuPtr(hostPtr);
    }

    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();
    auto sizeRemaining = alignedSize;
    for (auto gmmId = 0u; gmmId < numGmms; ++gmmId) {
        auto size = sizeRemaining > chunkSize ? chunkSize : sizeRemaining;
        GmmRequirements gmmRequirements{};
        gmmRequirements.allowLargePages = true;
        gmmRequirements.preferCompressed = false;
        wddmAllocation->setGmm(std::make_unique<Gmm>(gmmHelper,
                                                     static_cast<char *>(alignedPtr) + gmmId * chunkSize, size, 0u,
                                                     CacheSettingsHelper::getGmmUsageType(wddmAllocation->getAllocationType(), !!uncacheable, productHelper, *gmmHelper->getHardwareInfo()), allocationData.storageInfo, gmmRequirements),
                               gmmId);
        sizeRemaining -= size;
    }

    wddmAllocation->storageInfo = allocationData.storageInfo;
    wddmAllocation->storageInfo.multiStorage = true;
    auto wddmAllocGpuPtr = sharedVirtualAddress ? hostPtr : nullptr;

    void *mapPtr = wddmAllocation->getAlignedCpuPtr();
    if (allocationData.type == AllocationType::svmCpu) {
        // add  padding in case mapPtr is not aligned
        size_t reserveSizeAligned = alignedSize + allocationData.alignment;
        bool ret = getWddm(wddmAllocation->getRootDeviceIndex()).reserveValidAddressRange(reserveSizeAligned, mapPtr);
        if (!ret) {
            freeSystemMemory(wddmAllocation->getDriverAllocatedCpuPtr());
            return nullptr;
        }
        wddmAllocation->setReservedAddressRange(mapPtr, reserveSizeAligned);
        size_t newAlignment = allocationData.alignment ? alignUp(allocationData.alignment, MemoryConstants::pageSize64k) : MemoryConstants::pageSize64k;
        mapPtr = alignUp(mapPtr, newAlignment);
        wddmAllocGpuPtr = mapPtr;
    }

    if (!createWddmAllocation(wddmAllocation.get(), wddmAllocGpuPtr)) {
        freeSystemMemory(wddmAllocation->getDriverAllocatedCpuPtr());
        return nullptr;
    }

    return wddmAllocation.release();
}

GraphicsAllocation *WddmMemoryManager::allocateUSMHostGraphicsMemory(const AllocationData &allocationData) {
    return allocateGraphicsMemoryWithHostPtr(allocationData);
}

GraphicsAllocation *WddmMemoryManager::allocateGraphicsMemoryWithAlignment(const AllocationData &allocationData) {
    auto pageSize = NEO::OSInterface::osEnabled64kbPages ? MemoryConstants::pageSize64k : MemoryConstants::pageSize;
    bool requiresNonStandardAlignment = allocationData.alignment > pageSize;
    if ((allocationData.allocationMethod == GfxMemoryAllocationMethod::useUmdSystemPtr) || (requiresNonStandardAlignment && allocationData.forceKMDAllocation == false)) {
        return allocateSystemMemoryAndCreateGraphicsAllocationFromIt(allocationData);
    } else {
        return allocateGraphicsMemoryUsingKmdAndMapItToCpuVA(allocationData, NEO::OSInterface::osEnabled64kbPages);
    }
}

GraphicsAllocation *WddmMemoryManager::allocateSystemMemoryAndCreateGraphicsAllocationFromIt(const AllocationData &allocationData) {
    size_t newAlignment = allocationData.alignment ? alignUp(allocationData.alignment, MemoryConstants::pageSize) : MemoryConstants::pageSize;
    size_t sizeAligned = allocationData.size ? alignUp(allocationData.size, MemoryConstants::pageSize) : MemoryConstants::pageSize;
    if (sizeAligned > getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::useUmdSystemPtr, false)) {
        return allocateHugeGraphicsMemory(allocationData, true);
    }
    void *pSysMem = allocateSystemMemory(sizeAligned, newAlignment);
    zeroCpuMemoryIfRequested(allocationData, pSysMem, sizeAligned);

    if (pSysMem == nullptr) {
        return nullptr;
    }

    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedAddress = gmmHelper->canonize(castToUint64(pSysMem));
    auto wddmAllocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex,
                                                           1u, // numGmms
                                                           allocationData.type, pSysMem, canonizedAddress, sizeAligned,
                                                           nullptr, MemoryPool::system4KBPages,
                                                           0u, // shareable
                                                           maxOsContextCount);
    wddmAllocation->setDriverAllocatedCpuPtr(pSysMem);
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = allocationData.flags.preferCompressed;

    wddmAllocation->setDefaultGmm(std::make_unique<Gmm>(gmmHelper, pSysMem, sizeAligned, 0u,
                                                        CacheSettingsHelper::getGmmUsageType(wddmAllocation->getAllocationType(), !!allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()),
                                                        allocationData.storageInfo, gmmRequirements));
    void *mapPtr = wddmAllocation->getAlignedCpuPtr();
    if (allocationData.type == AllocationType::svmCpu) {
        // add  padding in case mapPtr is not aligned
        size_t reserveSizeAligned = sizeAligned + allocationData.alignment;
        bool ret = getWddm(wddmAllocation->getRootDeviceIndex()).reserveValidAddressRange(reserveSizeAligned, mapPtr);
        if (!ret) {
            freeSystemMemory(pSysMem);
            return nullptr;
        }
        wddmAllocation->setReservedAddressRange(mapPtr, reserveSizeAligned);
        mapPtr = alignUp(mapPtr, newAlignment);
    }

    if (!createWddmAllocation(wddmAllocation.get(), mapPtr)) {
        freeSystemMemory(pSysMem);
        return nullptr;
    }

    return wddmAllocation.release();
}

GraphicsAllocation *WddmMemoryManager::allocateGraphicsMemoryForNonSvmHostPtr(const AllocationData &allocationData) {
    auto alignedSize = alignSizeWholePage(allocationData.hostPtr, allocationData.size);
    if (alignedSize > getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::useUmdSystemPtr, false)) {
        return allocateHugeGraphicsMemory(allocationData, false);
    }

    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex];
    auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();
    auto &releaseHelper = rootDeviceEnvironment.getReleaseHelper();
    const auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();

    auto alignedPtr = alignDown(allocationData.hostPtr, MemoryConstants::pageSize);
    auto usageType = CacheSettingsHelper::getGmmUsageTypeForUserPtr(allocationData.flags.flushL3, allocationData.hostPtr, allocationData.size, hwInfo, releaseHelper);
    // Only the first and last page can share a cacheline with memory outside the buffer.
    // Imported host pointers are mapped once, so only they can afford the extra mappings.
    const bool mapInnerPagesCached = allocationData.flags.isImportedHostPtr && CacheSettingsHelper::isUncachedType(usageType) && alignedSize > 2 * MemoryConstants::pageSize;

    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(allocationData.hostPtr)));
    auto wddmAllocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex,
                                                           mapInnerPagesCached ? 3u : 1u, // numGmms
                                                           allocationData.type, const_cast<void *>(allocationData.hostPtr), canonizedAddress,
                                                           allocationData.size, nullptr, MemoryPool::system4KBPages,
                                                           0u, // shareable
                                                           maxOsContextCount);
    wddmAllocation->setAllocationOffset(ptrDiff(allocationData.hostPtr, alignedPtr));
    wddmAllocation->storageInfo = allocationData.storageInfo;

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    if (productHelper.overrideAllocationCpuCacheable(allocationData)) {
        gmmRequirements.overriderCpuCacheable.enableOverride = true;
        gmmRequirements.overriderCpuCacheable.value = true;
    }
    auto createGmm = [&](const void *ptr, size_t size, GmmResourceUsageType usage) {
        return std::make_unique<Gmm>(rootDeviceEnvironment.getGmmHelper(), ptr, size, 0u, usage, allocationData.storageInfo, gmmRequirements);
    };

    if (mapInnerPagesCached) {
        auto innerPtr = ptrOffset(alignedPtr, MemoryConstants::pageSize);
        auto innerSize = alignedSize - 2 * MemoryConstants::pageSize;
        auto innerUsageType = CacheSettingsHelper::getGmmUsageTypeForUserPtr(allocationData.flags.flushL3, innerPtr, innerSize, hwInfo, releaseHelper);
        wddmAllocation->setGmm(createGmm(alignedPtr, MemoryConstants::pageSize, usageType), 0u);
        wddmAllocation->setGmm(createGmm(innerPtr, innerSize, innerUsageType), 1u);
        wddmAllocation->setGmm(createGmm(ptrOffset(innerPtr, innerSize), MemoryConstants::pageSize, usageType), 2u);
        wddmAllocation->storageInfo.multiStorage = true;
    } else {
        wddmAllocation->setDefaultGmm(createGmm(alignedPtr, alignedSize, usageType));
    }

    if (!createWddmAllocation(wddmAllocation.get(), nullptr)) {
        return nullptr;
    }

    return wddmAllocation.release();
}

GraphicsAllocation *WddmMemoryManager::allocateGraphicsMemoryWithHostPtr(const AllocationData &allocationData) {
    if (allocationData.size > getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::useUmdSystemPtr, false)) {
        bool isUSMHostAllocation = allocationData.flags.isUSMHostAllocation;
        return allocateHugeGraphicsMemory(allocationData, isUSMHostAllocation);
    }

    if (mallocRestrictions.minAddress > reinterpret_cast<uintptr_t>(allocationData.hostPtr)) {
        auto inputPtr = allocationData.hostPtr;
        void *reserve = nullptr;
        auto ptrAligned = alignDown(inputPtr, MemoryConstants::allocationAlignment);
        size_t sizeAligned = alignSizeWholePage(inputPtr, allocationData.size);
        size_t offset = ptrDiff(inputPtr, ptrAligned);

        if (!getWddm(allocationData.rootDeviceIndex).reserveValidAddressRange(sizeAligned, reserve)) {
            return nullptr;
        }

        auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
        auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(inputPtr)));
        auto allocation = new WddmAllocation(allocationData.rootDeviceIndex,
                                             1u, // numGmms
                                             allocationData.type,
                                             const_cast<void *>(inputPtr),
                                             canonizedAddress,
                                             allocationData.size,
                                             reserve, MemoryPool::system4KBPages,
                                             0u, // shareable
                                             maxOsContextCount);
        allocation->setAllocationOffset(offset);

        auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();

        GmmRequirements gmmRequirements{};
        gmmRequirements.allowLargePages = true;
        gmmRequirements.preferCompressed = false;

        allocation->setDefaultGmm(std::make_unique<Gmm>(gmmHelper, ptrAligned, sizeAligned, 0u,
                                                        CacheSettingsHelper::getGmmUsageType(allocation->getAllocationType(), !!allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()), allocationData.storageInfo, gmmRequirements));
        allocation->storageInfo = allocationData.storageInfo;
        if (createWddmAllocation(allocation, reserve)) {
            return allocation;
        }
        freeGraphicsMemoryImpl(allocation);
        return nullptr;
    }
    return MemoryManager::allocateGraphicsMemoryWithHostPtr(allocationData);
}

GraphicsAllocation *WddmMemoryManager::allocate32BitGraphicsMemoryImpl(const AllocationData &allocationData) {
    const void *ptrAligned = nullptr;
    size_t sizeAligned = allocationData.size;
    void *pSysMem = nullptr;
    size_t offset = 0;

    if (allocationData.hostPtr) {
        ptrAligned = alignDown(allocationData.hostPtr, MemoryConstants::allocationAlignment);
        sizeAligned = alignSizeWholePage(allocationData.hostPtr, sizeAligned);
        offset = ptrDiff(allocationData.hostPtr, ptrAligned);
    } else if (allocationData.allocationMethod == GfxMemoryAllocationMethod::useUmdSystemPtr) {
        sizeAligned = alignUp(sizeAligned, MemoryConstants::allocationAlignment);
        pSysMem = allocateSystemMemory(sizeAligned, MemoryConstants::allocationAlignment);
        if (pSysMem == nullptr) {
            return nullptr;
        }
        ptrAligned = pSysMem;
    } else {
        sizeAligned = alignUp(sizeAligned, MemoryConstants::allocationAlignment);
    }

    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(ptrAligned)));
    auto wddmAllocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex,
                                                           1u, // numGmms
                                                           allocationData.type, const_cast<void *>(ptrAligned), canonizedAddress,
                                                           sizeAligned, nullptr,
                                                           MemoryPool::system4KBPagesWith32BitGpuAddressing,
                                                           0u, // shareable
                                                           maxOsContextCount);
    wddmAllocation->setDriverAllocatedCpuPtr(pSysMem);
    wddmAllocation->set32BitAllocation(true);
    wddmAllocation->setAllocationOffset(offset);
    wddmAllocation->setAllocInFrontWindowPool(allocationData.flags.use32BitFrontWindow);
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHelper<ProductHelper>();

    auto hwInfo = executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex]->getHardwareInfo();

    StorageInfo storageInfo = allocationData.storageInfo;
    storageInfo.isLockable = allocationData.allocationMethod != GfxMemoryAllocationMethod::useUmdSystemPtr;

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;

    wddmAllocation->setDefaultGmm(std::make_unique<Gmm>(gmmHelper, ptrAligned, sizeAligned, 0u,
                                                        CacheSettingsHelper::getGmmUsageType(wddmAllocation->getAllocationType(), !!allocationData.flags.uncacheable, productHelper, *hwInfo), storageInfo, gmmRequirements));
    wddmAllocation->storageInfo = storageInfo;

    if (!createWddmAllocation(wddmAllocation.get(), nullptr)) {
        freeSystemMemory(pSysMem);
        return nullptr;
    }
    [[maybe_unused]] auto baseAddress = getGfxPartition(allocationData.rootDeviceIndex)->getHeapBase(heapAssigners[allocationData.rootDeviceIndex]->get32BitHeapIndex(allocationData.type, false, *hwInfo, allocationData.flags.use32BitFrontWindow));
    DEBUG_BREAK_IF(gmmHelper->canonize(baseAddress) != wddmAllocation->getGpuBaseAddress());

    if (storageInfo.isLockable) {
        auto lockedPtr = lockResource(wddmAllocation.get());
        wddmAllocation->setCpuAddress(lockedPtr);
    }

    return wddmAllocation.release();
}

bool WddmMemoryManager::verifyHandle(osHandle handle, uint32_t rootDeviceIndex, bool ntHandle) {
    bool status = ntHandle ? getWddm(rootDeviceIndex).verifyNTHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handle)))
                           : getWddm(rootDeviceIndex).verifySharedHandle(handle);
    return status;
}

bool WddmMemoryManager::isNTHandle(osHandle handle, uint32_t rootDeviceIndex) {
    bool status = getWddm(rootDeviceIndex).verifyNTHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handle)));
    return status;
}

uint64_t WddmMemoryManager::getCurrentUsedLocalMemorySize(uint32_t rootDeviceIndex, [[maybe_unused]] uint32_t deviceBitfield) {
    if (!pdhInterface) {
        return 0;
    }
    return pdhInterface->getCurrentMemoryUsage(rootDeviceIndex, true);
}

uint64_t WddmMemoryManager::getCurrentUsedSystemSharedMemorySize(uint32_t rootDeviceIndex) {
    if (!pdhInterface) {
        return 0;
    }
    return pdhInterface->getCurrentMemoryUsage(rootDeviceIndex, false);
}

GraphicsAllocation *WddmMemoryManager::createGraphicsAllocationFromSharedName(const void *name, ExternalMemoryType type, const OsHandleData &osHandleData, const AllocationProperties &properties, bool reuseSharedAllocation, AllocationStatus &status) {
    auto &wddm = getWddm(properties.rootDeviceIndex);
    auto handle = wddm.openNTHandleFromName(name, type == ExternalMemoryType::opaqueWin32);
    if (handle == nullptr) {
        HANDLE sectionHandle = nullptr;
        if (type == ExternalMemoryType::opaqueWin32) {
            sectionHandle = SysCalls::openFileMapping(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, static_cast<const wchar_t *>(name));
        }
        if (sectionHandle == nullptr) {
            status = AllocationStatus::InvalidName;
            return nullptr;
        }
        auto allocation = createGraphicsAllocationFromSectionHandle(sectionHandle, properties);
        [[maybe_unused]] auto closeSectionStatus = SysCalls::closeHandle(sectionHandle);
        DEBUG_BREAK_IF(!closeSectionStatus);
        status = allocation != nullptr ? AllocationStatus::Success : AllocationStatus::Error;
        return allocation;
    }

    OsHandleData namedOsHandleData = osHandleData;
    namedOsHandleData.handle = toOsHandle(handle);

    auto allocation = createGraphicsAllocationFromSharedHandle(namedOsHandleData, properties, false, false, reuseSharedAllocation, nullptr);
    [[maybe_unused]] auto closeStatus = SysCalls::closeHandle(handle);
    DEBUG_BREAK_IF(!closeStatus);

    status = allocation != nullptr ? AllocationStatus::Success : AllocationStatus::Error;
    return allocation;
}

GraphicsAllocation *WddmMemoryManager::createGraphicsAllocationFromSharedHandle(const OsHandleData &osHandleData, const AllocationProperties &properties, bool requireSpecificBitness, bool isHostIpcAllocation, bool reuseSharedAllocation, void *mapPointer) {
    auto &wddm = getWddm(properties.rootDeviceIndex);
    bool isSharedHandle = verifyHandle(osHandleData.handle, properties.rootDeviceIndex, false);
    auto ntHandle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(osHandleData.handle));
    if (!isSharedHandle && osHandleData.parentProcessId == 0u && SharedSection::isSection(ntHandle)) {
        return createGraphicsAllocationFromSectionHandle(ntHandle, properties);
    }

    auto allocation = std::make_unique<WddmAllocation>(properties.rootDeviceIndex, 1u /*num gmms*/, properties.allocationType, nullptr, 0, osHandleData.handle, MemoryPool::systemCpuInaccessible, maxOsContextCount, 0llu);
    bool status;
    if (isSharedHandle) {
        status = wddm.openSharedHandle(osHandleData, allocation.get());
    } else {
        status = wddm.openNTHandle(osHandleData, allocation.get());
    }

    if (!status) {
        return nullptr;
    }

    // Shared objects are passed without size
    size_t size = allocation->getDefaultGmm()->gmmResourceInfo->getSizeAllocation();
    allocation->setSize(size);
    this->registerSysMemAlloc(allocation.get());

    if (mapPointer == nullptr) {
        if (is32bit) {
            void *ptr = nullptr;
            if (!getWddm(properties.rootDeviceIndex).reserveValidAddressRange(size, ptr)) {
                freeGraphicsMemoryImpl(allocation.release());
                return nullptr;
            }
            allocation->setReservedAddressRange(ptr, size);
        }
        status = mapGpuVirtualAddress(allocation.get(), allocation->getReservedAddressPtr(), nullptr, 0u);
    } else {
        status = mapPhysicalMemoryToGpuVa(allocation.get(), reinterpret_cast<uint64_t>(mapPointer), size, nullptr, static_cast<size_t>(osHandleData.physicalOffset));
    }
    DEBUG_BREAK_IF(!status);
    if (!status) {
        freeGraphicsMemoryImpl(allocation.release());
        return nullptr;
    }

    logAllocation(allocationLoggerInstance(), allocation.get(), this);
    return allocation.release();
}

GraphicsAllocation *WddmMemoryManager::createGraphicsAllocationFromSectionHandle(HANDLE handle, const AllocationProperties &properties) {
    bool isImage = properties.allocationType == AllocationType::sharedImage;
    if (!isImage && properties.allocationType != AllocationType::buffer && properties.allocationType != AllocationType::bufferHostMemory) {
        return nullptr;
    }

    auto view = SysCalls::mapViewOfFile(handle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
    if (view == nullptr) {
        return nullptr;
    }

    SharedSection section(view);
    WddmAllocation *allocation = nullptr;
    if (section.initialize()) {
        allocation = static_cast<WddmAllocation *>(isImage ? createImageAllocationFromSection(section, properties)
                                                           : createBufferAllocationFromSection(section, properties));
    }
    if (allocation == nullptr) {
        [[maybe_unused]] auto unmapStatus = SysCalls::unmapViewOfFile(view);
        DEBUG_BREAK_IF(!unmapStatus);
        return nullptr;
    }

    allocation->setSectionView(view);
    return allocation;
}

GraphicsAllocation *WddmMemoryManager::createBufferAllocationFromSection(const SharedSection &section, const AllocationProperties &properties) {
    if (properties.size == 0u || properties.size > section.getUsableSize()) {
        return nullptr;
    }

    AllocationProperties viewProperties{properties.rootDeviceIndex, false, properties.size, AllocationType::bufferHostMemory, false, properties.subDevicesBitfield};
    viewProperties.flags.isUSMHostAllocation = true;
    return allocateGraphicsMemoryWithProperties(viewProperties, section.getView());
}

GraphicsAllocation *WddmMemoryManager::createImageAllocationFromSection(const SharedSection &section, const AllocationProperties &properties) {
    auto gmmParams = section.getGmmParams();
    bool isImage = gmmParams.Type == RESOURCE_1D || gmmParams.Type == RESOURCE_2D || gmmParams.Type == RESOURCE_3D;
    if (!isImage || !gmmParams.Flags.Info.Linear) {
        return nullptr;
    }

    auto view = section.getView();
    auto gmmHelper = getGmmHelper(properties.rootDeviceIndex);
    std::unique_ptr<GmmResourceInfo> resourceInfo(GmmResourceInfo::create(gmmHelper->getClientContext(), &gmmParams));
    auto gmm = std::make_unique<Gmm>(gmmHelper, resourceInfo.get());

    auto size = gmm->gmmResourceInfo->getSizeAllocation();
    if (size > section.getUsableSize()) {
        return nullptr;
    }
    auto allocation = std::make_unique<WddmAllocation>(properties.rootDeviceIndex,
                                                       1u, // numGmms
                                                       properties.allocationType, view, gmmHelper->canonize(castToUint64(view)),
                                                       size, nullptr, MemoryPool::system4KBPages,
                                                       0u, // shareable
                                                       maxOsContextCount);
    allocation->setDefaultGmm(std::move(gmm));
    if (!createWddmAllocation(allocation.get(), nullptr)) {
        return nullptr;
    }

    this->registerSysMemAlloc(allocation.get());
    logAllocation(allocationLoggerInstance(), allocation.get(), this);
    return allocation.release();
}

void WddmMemoryManager::addAllocationToHostPtrManager(GraphicsAllocation *gfxAllocation) {
    WddmAllocation *wddmMemory = static_cast<WddmAllocation *>(gfxAllocation);
    FragmentStorage fragment = {};
    fragment.driverAllocation = true;
    fragment.fragmentCpuPointer = gfxAllocation->getUnderlyingBuffer();
    fragment.fragmentSize = alignUp(gfxAllocation->getUnderlyingBufferSize(), MemoryConstants::pageSize);

    auto osHandle = new OsHandleWin();
    osHandle->gpuPtr = gfxAllocation->getGpuAddress();
    osHandle->handle = wddmMemory->getDefaultHandle();
    osHandle->gmm = gfxAllocation->getDefaultGmm();

    fragment.osInternalStorage = osHandle;
    fragment.residency = &wddmMemory->getResidencyData();
    hostPtrManager->storeFragment(gfxAllocation->getRootDeviceIndex(), fragment);
}

void WddmMemoryManager::removeAllocationFromHostPtrManager(GraphicsAllocation *gfxAllocation) {
    auto buffer = gfxAllocation->getUnderlyingBuffer();
    auto fragment = hostPtrManager->getFragment({buffer, gfxAllocation->getRootDeviceIndex()});
    if (fragment && fragment->driverAllocation) {
        OsHandle *osStorageToRelease = fragment->osInternalStorage;
        if (hostPtrManager->releaseHostPtr(gfxAllocation->getRootDeviceIndex(), buffer)) {
            delete osStorageToRelease;
        }
    }
}

void *WddmMemoryManager::lockResourceImpl(GraphicsAllocation &graphicsAllocation) {
    auto &wddmAllocation = static_cast<WddmAllocation &>(graphicsAllocation);
    if (wddmAllocation.getMemoryPool() == MemoryPool::localMemory && wddmAllocation.getNumGmms() > 1 && wddmAllocation.storageInfo.multiStorage) {
        return nullptr;
    }
    auto makeResidentPriorToLockRequired = this->peekExecutionEnvironment().rootDeviceEnvironments[wddmAllocation.getRootDeviceIndex()]->getHelper<GfxCoreHelper>().makeResidentBeforeLockNeeded(wddmAllocation.needsMakeResidentBeforeLock());
    if (makeResidentPriorToLockRequired) {
        wddmAllocation.setMakeResidentBeforeLockRequired(true);
    }

    return getWddm(graphicsAllocation.getRootDeviceIndex()).lockResource(wddmAllocation.getDefaultHandle(), makeResidentPriorToLockRequired, wddmAllocation.getAlignedSize());
}
void WddmMemoryManager::unlockResourceImpl(GraphicsAllocation &graphicsAllocation) {
    auto &wddmAllocation = static_cast<WddmAllocation &>(graphicsAllocation);
    getWddm(graphicsAllocation.getRootDeviceIndex()).unlockResource(wddmAllocation.getDefaultHandle(), wddmAllocation.needsMakeResidentBeforeLock());
}
void WddmMemoryManager::freeAssociatedResourceImpl(GraphicsAllocation &graphicsAllocation) {
    auto &wddmAllocation = static_cast<WddmAllocation &>(graphicsAllocation);
    if (wddmAllocation.needsMakeResidentBeforeLock()) {
        for (auto i = 0u; i < wddmAllocation.getNumGmms(); i++) {
            getWddm(graphicsAllocation.getRootDeviceIndex()).getTemporaryResourcesContainer()->removeResource(wddmAllocation.getHandles()[i]);
        }
    }
}

void WddmMemoryManager::freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation, bool isImportedAllocation) {
    return freeGraphicsMemoryImpl(gfxAllocation);
}

void WddmMemoryManager::closeInternalHandle(uint64_t &handle, uint32_t handleId, GraphicsAllocation *graphicsAllocation) {
    if (graphicsAllocation) {
        WddmAllocation *wddmAllocation = static_cast<WddmAllocation *>(graphicsAllocation);
        wddmAllocation->clearInternalHandle(handleId);
    }
    [[maybe_unused]] auto status = SysCalls::closeHandle(reinterpret_cast<void *>(reinterpret_cast<uintptr_t *>(handle)));
    DEBUG_BREAK_IF(!status);
}

void WddmMemoryManager::freeGraphicsMemoryImpl(GraphicsAllocation *gfxAllocation) {
    if (gfxAllocation->isView()) {
        DEBUG_BREAK_IF(true);
        return;
    }
    WddmAllocation *input = static_cast<WddmAllocation *>(gfxAllocation);

    if (gfxAllocation->isExplicitlyMadeResident()) {
        freeAssociatedResourceImpl(*gfxAllocation);
    }

    removeAllocationFromResidencyController(*gfxAllocation);

    auto &registeredEngines = getRegisteredEngines(gfxAllocation->getRootDeviceIndex());
    const bool isCreatedFromHostPtrFragments = input->peekSharedHandle() == false &&
                                               input->getDriverAllocatedCpuPtr() == nullptr &&
                                               input->getFragmentCount() > 0;
    const bool hasGpuVirtualAddress = input->getGpuAddress() != 0u && !isCreatedFromHostPtrFragments;
    auto defaultGmm = gfxAllocation->getDefaultGmm();
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[gfxAllocation->getRootDeviceIndex()]->getHardwareInfo();
    auto &productHelper = executionEnvironment.rootDeviceEnvironments[gfxAllocation->getRootDeviceIndex()]->getHelper<ProductHelper>();
    if (hasGpuVirtualAddress && gfxAllocation->isCompressionEnabled() && productHelper.isPageTableManagerSupported(*hwInfo)) {
        for (auto &engine : registeredEngines) {
            auto pageTableManager = engine.commandStreamReceiver->pageTableManager.get();
            UNRECOVERABLE_IF(pageTableManager == nullptr);
            if (engine.commandStreamReceiver->isAnyDirectSubmissionEnabled()) {
                engine.commandStreamReceiver->stopDirectSubmission(true, true);
            }
            [[maybe_unused]] auto status = pageTableManager->updateAuxTable(input->getGpuAddress(), defaultGmm, false);
            DEBUG_BREAK_IF(!status);
        }
    }
    if (hasGpuVirtualAddress) {
        freeGpuVirtualAddressMappings(this->getWddm(gfxAllocation->getRootDeviceIndex()), *input, getMappedGmmCount(*input));
    }
    uint64_t handle = 0;
    if (input->peekInternalHandle(nullptr, handle, nullptr) == 0) {
        closeInternalHandle(handle, 0u, input);
    }

    if (isCreatedFromHostPtrFragments) {
        cleanGraphicsMemoryCreatedFromHostPtr(gfxAllocation);
    } else {
        if (input->getResourceHandle() != 0) {
            [[maybe_unused]] auto status = tryDeferDeletions(nullptr, 0, input->getResourceHandle(), gfxAllocation->getRootDeviceIndex(), gfxAllocation->getAllocationType());
            DEBUG_BREAK_IF(!status);
        } else if (input->getDefaultHandle() != 0) {
            [[maybe_unused]] auto status = tryDeferDeletions(input->getHandles().data(), static_cast<uint32_t>(input->getHandles().size()), 0, gfxAllocation->getRootDeviceIndex(), gfxAllocation->getAllocationType());
            DEBUG_BREAK_IF(!status);
        }

        alignedFreeWrapper(input->getDriverAllocatedCpuPtr());
    }
    if (input->getReservedAddressPtr()) {
        releaseReservedCpuAddressRange(input->getReservedAddressPtr(), input->getReservedAddressSize(), gfxAllocation->getRootDeviceIndex());
    }
    if (input->getReservedGpuVirtualAddress()) {
        getWddm(gfxAllocation->getRootDeviceIndex()).freeGpuVirtualAddress(input->getReservedGpuVirtualAddressToModify(), input->getReservedSizeForGpuVirtualAddress());
    }

    if (input->isAllocInFrontWindowPool()) {
        auto heapIndex = selectHeap(input, false, input->isAllocInFrontWindowPool());
        auto alignedSize = input->getAlignedSize();
        auto gfxPartition = getGfxPartition(input->getRootDeviceIndex());
        gfxPartition->heapFree(heapIndex, input->getGpuAddress(), alignedSize);
    }

    if (input->isMemoryUsageRegistered()) {
        if (gfxAllocation->isAllocatedInLocalMemoryPool()) {
            DEBUG_BREAK_IF(gfxAllocation->getUnderlyingBufferSize() > localMemAllocsSize[gfxAllocation->getRootDeviceIndex()]);
            localMemAllocsSize[gfxAllocation->getRootDeviceIndex()] -= gfxAllocation->getUnderlyingBufferSize();
        } else if (MemoryPool::memoryNull != gfxAllocation->getMemoryPool()) {
            DEBUG_BREAK_IF(gfxAllocation->getUnderlyingBufferSize() > sysMemAllocsSize);
            sysMemAllocsSize -= gfxAllocation->getUnderlyingBufferSize();
        }
    }

    if (input->getSectionView()) {
        [[maybe_unused]] auto unmapStatus = SysCalls::unmapViewOfFile(input->getSectionView());
        DEBUG_BREAK_IF(!unmapStatus);
    }
    if (input->getSectionHandle()) {
        SysCalls::closeHandle(input->getSectionHandle());
    }

    delete gfxAllocation;
}

MemoryManager::AllocationStatus WddmMemoryManager::registerSysMemAlloc(GraphicsAllocation *allocation) {
    static_cast<WddmAllocation *>(allocation)->setMemoryUsageRegistered();
    return MemoryManager::registerSysMemAlloc(allocation);
}

MemoryManager::AllocationStatus WddmMemoryManager::registerLocalMemAlloc(GraphicsAllocation *allocation, uint32_t rootDeviceIndex) {
    static_cast<WddmAllocation *>(allocation)->setMemoryUsageRegistered();
    return MemoryManager::registerLocalMemAlloc(allocation, rootDeviceIndex);
}

void WddmMemoryManager::handleFenceCompletion(GraphicsAllocation *allocation) {
    auto wddmAllocation = static_cast<WddmAllocation *>(allocation);
    for (auto &engine : getRegisteredEngines(allocation->getRootDeviceIndex())) {
        const auto lastFenceValue = wddmAllocation->getResidencyData().getFenceValueForContextId(engine.osContext->getContextId());
        if (lastFenceValue != 0u) {
            const auto &monitoredFence = static_cast<OsContextWin *>(engine.osContext)->getMonitoredFence();
            const auto wddm = static_cast<OsContextWin *>(engine.osContext)->getWddm();
            wddm->waitFromCpu(lastFenceValue, monitoredFence, engine.commandStreamReceiver->isAnyDirectSubmissionEnabled());
        }
    }
}

bool WddmMemoryManager::tryDeferDeletions(const D3DKMT_HANDLE *handles, uint32_t allocationCount, D3DKMT_HANDLE resourceHandle, uint32_t rootDeviceIndex, AllocationType type) {
    if (deferredDeleter) {
        std::unique_ptr<DeferrableDeletion> deletion(DeferrableDeletion::create(&getWddm(rootDeviceIndex), handles, allocationCount, resourceHandle, type));
        if (deferredDeleter->deferDeletionIfHasClients(deletion)) {
            return true;
        }
    }
    return getWddm(rootDeviceIndex).destroyAllocations(handles, allocationCount, resourceHandle);
}

bool WddmMemoryManager::isMemoryBudgetExhausted() const {
    for (auto rootDeviceIndex = 0u; rootDeviceIndex < allRegisteredEngines.size(); rootDeviceIndex++) {
        if (!allRegisteredEngines[rootDeviceIndex].empty() && getWddm(rootDeviceIndex).getResidencyController().isMemoryBudgetExhausted()) {
            return true;
        }
    }
    return false;
}

MemoryManager::AllocationStatus WddmMemoryManager::populateOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) {
    uint32_t allocatedFragmentIndexes[maxFragmentsCount];
    uint32_t allocatedFragmentsCounter = 0;

    auto &productHelper = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHelper<ProductHelper>();
    auto hwInfo = getGmmHelper(rootDeviceIndex)->getHardwareInfo();

    for (unsigned int i = 0; i < maxFragmentsCount; i++) {
        // If no fragment is present it means it already exists.
        if (!handleStorage.fragmentStorageData[i].osHandleStorage && handleStorage.fragmentStorageData[i].cpuPtr) {
            auto osHandle = new OsHandleWin();

            handleStorage.fragmentStorageData[i].osHandleStorage = osHandle;
            handleStorage.fragmentStorageData[i].residency = new ResidencyData(maxOsContextCount);

            GmmRequirements gmmRequirements{};
            gmmRequirements.allowLargePages = true;
            gmmRequirements.preferCompressed = false;

            osHandle->gmm = new Gmm(executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getGmmHelper(), handleStorage.fragmentStorageData[i].cpuPtr,
                                    handleStorage.fragmentStorageData[i].fragmentSize, 0u,
                                    CacheSettingsHelper::getGmmUsageType(AllocationType::externalHostPtr, false, productHelper, *hwInfo), {}, gmmRequirements);
            allocatedFragmentIndexes[allocatedFragmentsCounter] = i;
            allocatedFragmentsCounter++;
        }
    }
    auto result = getWddm(rootDeviceIndex).createAllocationsAndMapGpuVa(handleStorage);

    if (result == STATUS_GRAPHICS_NO_VIDEO_MEMORY) {
        for (uint32_t i = 0; i < allocatedFragmentsCounter; i++) {
            handleStorage.fragmentStorageData[allocatedFragmentIndexes[i]].freeTheFragment = true;
        }
        return AllocationStatus::InvalidHostPointer;
    }

    UNRECOVERABLE_IF(result != STATUS_SUCCESS);

    for (uint32_t i = 0; i < allocatedFragmentsCounter; i++) {
        hostPtrManager->storeFragment(rootDeviceIndex, handleStorage.fragmentStorageData[allocatedFragmentIndexes[i]]);
    }

    return AllocationStatus::Success;
}

void WddmMemoryManager::cleanOsHandles(OsHandleStorage &handleStorage, uint32_t rootDeviceIndex) {

    D3DKMT_HANDLE handles[maxFragmentsCount] = {0};
    auto allocationCount = 0;

    for (unsigned int i = 0; i < maxFragmentsCount; i++) {
        if (handleStorage.fragmentStorageData[i].freeTheFragment) {
            auto handle = static_cast<OsHandleWin *>(handleStorage.fragmentStorageData[i].osHandleStorage)->handle;
            if (handle) {
                handles[allocationCount++] = handle;
            }
            handleStorage.fragmentStorageData[i].residency->resident = false;
        }
    }

    bool success = tryDeferDeletions(handles, allocationCount, 0, rootDeviceIndex, AllocationType::unknown);

    for (unsigned int i = 0; i < maxFragmentsCount; i++) {
        if (handleStorage.fragmentStorageData[i].freeTheFragment) {
            auto osHandle = static_cast<OsHandleWin *>(handleStorage.fragmentStorageData[i].osHandleStorage);
            if (success) {
                osHandle->handle = 0;
            }
            delete osHandle->gmm;
            delete osHandle;
            delete handleStorage.fragmentStorageData[i].residency;
        }
    }
}

GraphicsAllocation *WddmMemoryManager::createGraphicsAllocation(OsHandleStorage &handleStorage, const AllocationData &allocationData) {
    auto gmmHelper = getGmmHelper(allocationData.rootDeviceIndex);
    auto canonizedAddress = gmmHelper->canonize(castToUint64(const_cast<void *>(allocationData.hostPtr)));
    auto allocation = new WddmAllocation(allocationData.rootDeviceIndex,
                                         1u, // numGmms
                                         allocationData.type,
                                         const_cast<void *>(allocationData.hostPtr),
                                         canonizedAddress,
                                         allocationData.size, nullptr, MemoryPool::system4KBPages,
                                         0u, // shareable
                                         maxOsContextCount);
    constexpr bool forceUncached = false;
    constexpr bool isSystemMemory = true;
    allocation->setDefaultGmm(gmmHelper->createBufferGmm(allocationData.type, forceUncached, isSystemMemory, allocationData.size));
    allocation->fragmentsStorage = std::make_unique<OsHandleStorage>(handleStorage);
    return allocation;
}

uint64_t WddmMemoryManager::getSystemSharedMemory(uint32_t rootDeviceIndex) {
    return getWddm(rootDeviceIndex).getSystemSharedMemory();
}

double WddmMemoryManager::getPercentOfGlobalMemoryAvailable(uint32_t rootDeviceIndex) {
    if (isLocalMemorySupported(rootDeviceIndex)) {
        return 0.98;
    }
    return 0.94;
}

AlignedMallocRestrictions *WddmMemoryManager::getAlignedMallocRestrictions() {
    return &mallocRestrictions;
}

bool WddmMemoryManager::createPhysicalAllocation(WddmAllocation *allocation) {
    auto status = createGpuAllocationsWithRetry(allocation);
    if (!status) {
        return false;
    }
    allocation->setPhysicalMemoryReservation(true);
    return true;
}

bool WddmMemoryManager::createWddmAllocation(WddmAllocation *allocation, void *requiredGpuPtr) {
    auto status = createGpuAllocationsWithRetry(allocation);
    if (!status) {
        return false;
    }
    return mapGpuVirtualAddress(allocation, requiredGpuPtr, nullptr, 0u);
}

size_t WddmMemoryManager::selectAlignmentAndHeap(size_t size, HeapIndex *heap) {
    return selectAlignmentAndHeap(0ull, size, heap);
}

size_t WddmMemoryManager::selectAlignmentAndHeap(const uint64_t requiredStartAddress, size_t size, HeapIndex *heap) {

    AlignmentSelector::CandidateAlignment alignmentBase = alignmentSelector.selectAlignment(size);
    *heap = HeapIndex::heapStandard64KB;
    size_t pageSizeAlignment = alignmentBase.alignment;

    // If the user provides a start address, we try to find the heap and page size alignment based on that address.
    if (requiredStartAddress != 0ull) {
        auto rootDeviceIndex = 0u;
        auto gfxPartition = getGfxPartition(rootDeviceIndex);
        const auto [adapterStandard64KBMinimum, adapterStandard64KBMaximum] = this->getGpuVaLimitsOfHeap(rootDeviceIndex, HeapIndex::heapStandard64KB);
        const bool isInAdapterStandard64KB = requiredStartAddress >= adapterStandard64KBMinimum && requiredStartAddress <= adapterStandard64KBMaximum;
        if (isInAdapterStandard64KB && !gfxPartition->isAddressInHeapRange(HeapIndex::heapStandard64KB, requiredStartAddress)) {
            return pageSizeAlignment;
        }
        if (gfxPartition->getHeapIndexAndPageSizeBasedOnAddress(requiredStartAddress, *heap, pageSizeAlignment)) {
            return pageSizeAlignment;
        }
    }

    return pageSizeAlignment;
}

AddressRange WddmMemoryManager::reserveGpuAddress(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex) {
    return reserveGpuAddressOnHeap(requiredStartAddress, size, rootDeviceIndices, reservedOnRootDeviceIndex, HeapIndex::heapStandard64KB, MemoryConstants::pageSize64k);
}

AddressRange WddmMemoryManager::reserveGpuAddressOnHeap(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, uint32_t *reservedOnRootDeviceIndex, HeapIndex heap, size_t /* alignment */) {
    uint64_t gpuVa = 0u;
    *reservedOnRootDeviceIndex = 0;
    size_t reservedSize = 0;
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    auto gmmHelper = executionEnvironment.rootDeviceEnvironments[*reservedOnRootDeviceIndex]->getGmmHelper();
    for (auto rootDeviceIndex : rootDeviceIndices) {
        auto gfxPartition = getGfxPartition(rootDeviceIndex);
        status = getWddm(rootDeviceIndex).reserveGpuVirtualAddress(gmmHelper->decanonize(requiredStartAddress), gfxPartition->getHeapMinimalAddress(heap), gfxPartition->getHeapLimit(heap), size, &gpuVa);
        if (requiredStartAddress != 0ull && status != STATUS_SUCCESS) {
            status = getWddm(rootDeviceIndex).reserveGpuVirtualAddress(0ull, gfxPartition->getHeapMinimalAddress(heap), gfxPartition->getHeapLimit(heap), size, &gpuVa);
        }
        if (status == STATUS_SUCCESS) {
            *reservedOnRootDeviceIndex = rootDeviceIndex;
            reservedSize = size;
            break;
        }
    }
    if (status != STATUS_SUCCESS) {
        return AddressRange{0u, 0};
    }
    gpuVa = gmmHelper->canonize(gpuVa);
    return AddressRange{gpuVa, reservedSize};
}

AddressRange WddmMemoryManager::reserveGpuAddressOnRootDevices(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, RootDeviceIndicesContainer &reservedOnRootDeviceIndices, HeapIndex heap, size_t alignment) {
    const auto addressRange = this->reserveSameGpuAddressOnRootDevices(requiredStartAddress, size, rootDeviceIndices, reservedOnRootDeviceIndices, heap, alignment);
    if (addressRange.address != 0u || requiredStartAddress == 0u) {
        return addressRange;
    }
    return this->reserveSameGpuAddressOnRootDevices(0u, size, rootDeviceIndices, reservedOnRootDeviceIndices, HeapIndex::heapStandard64KB, alignment);
}

AddressRange WddmMemoryManager::reserveSameGpuAddressOnRootDevices(const uint64_t requiredStartAddress, size_t size, const RootDeviceIndicesContainer &rootDeviceIndices, RootDeviceIndicesContainer &reservedOnRootDeviceIndices, HeapIndex heap, size_t alignment) {
    const auto addressRange = MemoryManager::reserveGpuAddressOnRootDevices(requiredStartAddress, size, rootDeviceIndices, reservedOnRootDeviceIndices, heap, alignment);
    if (addressRange.address == 0u) {
        return addressRange;
    }
    const auto firstRootDeviceIndex = reservedOnRootDeviceIndices[0];
    const auto decanonizedAddress = this->getGmmHelper(firstRootDeviceIndex)->decanonize(addressRange.address);
    for (const auto rootDeviceIndex : rootDeviceIndices) {
        if (rootDeviceIndex == firstRootDeviceIndex) {
            continue;
        }
        const auto [minimumAddress, maximumAddress] = this->getGpuVaLimitsOfHeap(rootDeviceIndex, heap);
        D3DGPU_VIRTUAL_ADDRESS reservedAddress = 0u;
        if (this->getWddm(rootDeviceIndex).reserveGpuVirtualAddress(decanonizedAddress, minimumAddress, maximumAddress, addressRange.size, &reservedAddress) != STATUS_SUCCESS) {
            this->freeGpuAddressOnRootDevices(addressRange, reservedOnRootDeviceIndices);
            reservedOnRootDeviceIndices = RootDeviceIndicesContainer{};
            return AddressRange{0u, 0u};
        }
        reservedOnRootDeviceIndices.pushUnique(rootDeviceIndex);
    }
    return addressRange;
}

void WddmMemoryManager::freeGpuAddress(AddressRange addressRange, uint32_t rootDeviceIndex) {
    getWddm(rootDeviceIndex).freeGpuVirtualAddress(addressRange.address, addressRange.size);
}

void WddmMemoryManager::destroyAllocationHandles(WddmAllocation &allocation) {
    if (allocation.isLocked()) {
        freeAssociatedResourceImpl(allocation);
        allocation.unlock();
    }
    uint64_t ntHandle = 0;
    if (allocation.peekInternalHandle(nullptr, ntHandle, nullptr) == 0) {
        closeInternalHandle(ntHandle, 0u, &allocation);
    }
    if (!getWddm(allocation.getRootDeviceIndex()).destroyAllocations(allocation.getHandles().data(), allocation.getNumGmms(), allocation.getResourceHandle())) {
        return;
    }
    for (auto handleId = 0u; handleId < allocation.getNumGmms(); handleId++) {
        allocation.getHandleToModify(handleId) = 0;
    }
    allocation.setResourceHandle(0);
}

bool WddmMemoryManager::mapGpuVaForOneHandleAllocation(WddmAllocation *allocation, const void *preferredGpuVirtualAddress, const MemoryFlags *flags, size_t offset) {
    D3DGPU_VIRTUAL_ADDRESS addressToMap = castToUint64(preferredGpuVirtualAddress);
    auto heapIndex = selectHeap(allocation, preferredGpuVirtualAddress != nullptr, allocation->isAllocInFrontWindowPool());
    if (allocation->getReservedGpuVirtualAddress()) {
        addressToMap = allocation->getReservedGpuVirtualAddress();
    }

    auto customHeapAllocatorCfg = getCustomHeapAllocatorConfig(
        allocation->getAllocationType(),
        allocation->isAllocInFrontWindowPool(),
        allocation->getRootDeviceIndex());

    auto gfxPartition = getGfxPartition(allocation->getRootDeviceIndex());
    auto alignedSize = allocation->getAlignedSize();

    if (customHeapAllocatorCfg.has_value()) {
        auto &customRange = customHeapAllocatorCfg.value().get();
        addressToMap = customRange.allocator->allocateWithCustomAlignment(alignedSize, MemoryConstants::pageSize64k);
    } else if (allocation->isAllocInFrontWindowPool()) {
        addressToMap = gfxPartition->heapAllocate(heapIndex, alignedSize);
    }

    D3DGPU_VIRTUAL_ADDRESS minimumAddress = gfxPartition->getHeapMinimalAddress(heapIndex);
    D3DGPU_VIRTUAL_ADDRESS maximumAddress = gfxPartition->getHeapLimit(heapIndex);

    // addressToMap is requested but not within gfxPartition heap range
    DEBUG_BREAK_IF(addressToMap != 0 && !(minimumAddress <= addressToMap && addressToMap <= maximumAddress));

    D3DGPU_SIZE_T offsetInPages = offset / MemoryConstants::pageSize;
    auto status = getWddm(allocation->getRootDeviceIndex()).mapGpuVirtualAddress(allocation->getDefaultGmm(), allocation->getDefaultHandle(), minimumAddress, maximumAddress, addressToMap, allocation->getGpuAddressToModify(), allocation->getAllocationType(), flags, offsetInPages);

    if (!status && deferredDeleter) {
        deferredDeleter->drain(true, false);
        status = getWddm(allocation->getRootDeviceIndex()).mapGpuVirtualAddress(allocation->getDefaultGmm(), allocation->getDefaultHandle(), minimumAddress, maximumAddress, addressToMap, allocation->getGpuAddressToModify(), allocation->getAllocationType(), flags, offsetInPages);
    }
    if (!status) {
        if (allocation->getReservedGpuVirtualAddress()) {
            getWddm(allocation->getRootDeviceIndex()).freeGpuVirtualAddress(allocation->getReservedGpuVirtualAddressToModify(), allocation->getReservedSizeForGpuVirtualAddress());
        }
        // A physical allocation outlives a failed map and keeps owning its handles, also those its mappings share.
        if (!allocation->isPhysicalMemoryReservation() && !allocation->isMappedPhysicalMemoryReservation()) {
            destroyAllocationHandles(*allocation);
        }
        return false;
    }

    if (auto config = customHeapAllocatorCfg; config.has_value() && config->get().gpuVaBase != std::numeric_limits<uint64_t>::max()) {
        auto gmmHelper = getGmmHelper(allocation->getRootDeviceIndex());
        allocation->setGpuBaseAddress(gmmHelper->canonize(config->get().gpuVaBase));
    } else if (GfxPartition::isAnyHeap32(heapIndex)) {
        auto gmmHelper = getGmmHelper(allocation->getRootDeviceIndex());
        allocation->setGpuBaseAddress(gmmHelper->canonize(gfxPartition->getHeapBase(heapIndex)));
    }

    return true;
}

bool WddmMemoryManager::mapMultiHandleAllocationWithRetry(WddmAllocation *allocation, const void *preferredGpuVirtualAddress, const MemoryFlags *flags) {
    Wddm &wddm = getWddm(allocation->getRootDeviceIndex());
    auto gfxPartition = getGfxPartition(allocation->getRootDeviceIndex());

    auto alignedSize = allocation->getAlignedSize();
    uint64_t addressToMap = 0;
    HeapIndex heapIndex = HeapIndex::heapSvm;

    if (preferredGpuVirtualAddress) {
        addressToMap = castToUint64(preferredGpuVirtualAddress);
        allocation->getGpuAddressToModify() = addressToMap;
    } else {
        heapIndex = allocation->getMemoryPool() == MemoryPool::system4KBPages ? HeapIndex::heapStandard : HeapIndex::heapStandard64KB;
        allocation->setReservedSizeForGpuVirtualAddress(alignUp(alignedSize, MemoryConstants::pageSize64k));
        auto status = wddm.reserveGpuVirtualAddress(0ull, gfxPartition->getHeapMinimalAddress(heapIndex), gfxPartition->getHeapLimit(heapIndex),
                                                    allocation->getReservedSizeForGpuVirtualAddress(), &allocation->getReservedGpuVirtualAddressToModify());
        if (status != STATUS_SUCCESS) {
            if (!allocation->isPhysicalMemoryReservation() && !allocation->isMappedPhysicalMemoryReservation()) {
                destroyAllocationHandles(*allocation);
            }
            return false;
        }
        auto gmmHelper = getGmmHelper(allocation->getRootDeviceIndex());
        allocation->getGpuAddressToModify() = gmmHelper->canonize(allocation->getReservedGpuVirtualAddress());
        addressToMap = allocation->getReservedGpuVirtualAddress();
    }

    for (auto currentHandle = 0u; currentHandle < allocation->getNumGmms(); currentHandle++) {
        uint64_t gpuAddress = 0;
        auto status = wddm.mapGpuVirtualAddress(allocation->getGmm(currentHandle), allocation->getHandles()[currentHandle],
                                                gfxPartition->getHeapMinimalAddress(heapIndex), gfxPartition->getHeapLimit(heapIndex), addressToMap, gpuAddress, allocation->getAllocationType(), flags, 0u);

        if (!status && deferredDeleter) {
            deferredDeleter->drain(true, false);
            status = wddm.mapGpuVirtualAddress(allocation->getGmm(currentHandle), allocation->getHandles()[currentHandle],
                                               gfxPartition->getHeapMinimalAddress(heapIndex), gfxPartition->getHeapLimit(heapIndex), addressToMap, gpuAddress, allocation->getAllocationType(), flags, 0u);
        }
        if (!status) {
            const bool handlesSharedWithPhysicalAllocation = allocation->isPhysicalMemoryReservation() || allocation->isMappedPhysicalMemoryReservation();
            if (!handlesSharedWithPhysicalAllocation) {
                freeGpuVirtualAddressMappings(wddm, *allocation, currentHandle);
            }
            if (allocation->getReservedGpuVirtualAddress()) {
                wddm.freeGpuVirtualAddress(allocation->getReservedGpuVirtualAddressToModify(), allocation->getReservedSizeForGpuVirtualAddress());
            }
            if (!handlesSharedWithPhysicalAllocation) {
                destroyAllocationHandles(*allocation);
            }
            return false;
        }
        addressToMap += allocation->getGmm(currentHandle)->gmmResourceInfo->getSizeAllocation();
    }
    return true;
}

bool WddmMemoryManager::createGpuAllocationsWithRetry(WddmAllocation *allocation) {
    for (auto handleId = 0u; handleId < allocation->getNumGmms(); handleId++) {
        auto gmm = allocation->getGmm(handleId);
        bool createNTHandle = allocation->isShareable() && !allocation->isipcSupportedAllocationByDefault();
        auto status = getWddm(allocation->getRootDeviceIndex()).createAllocation(allocation->getUnderlyingBuffer(), gmm, allocation->getHandleToModify(handleId), allocation->getResourceHandleToModify(), allocation->getSharedHandleToModify(), createNTHandle);
        if (status == STATUS_GRAPHICS_NO_VIDEO_MEMORY && deferredDeleter) {
            deferredDeleter->drain(true, false);
            status = getWddm(allocation->getRootDeviceIndex()).createAllocation(allocation->getUnderlyingBuffer(), gmm, allocation->getHandleToModify(handleId), allocation->getResourceHandleToModify(), allocation->getSharedHandleToModify(), createNTHandle);
        }
        if (status != STATUS_SUCCESS) {
            getWddm(allocation->getRootDeviceIndex()).destroyAllocations(&allocation->getHandles()[0], handleId, allocation->getResourceHandle());
            return false;
        }
    }
    return true;
}

Wddm &WddmMemoryManager::getWddm(uint32_t rootDeviceIndex) const {
    return *this->executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Wddm>();
}

void *WddmMemoryManager::reserveCpuAddressRange(size_t size, uint32_t rootDeviceIndex) {
    void *reservePtr = nullptr;
    auto ret = getWddm(rootDeviceIndex).reserveValidAddressRange(size, reservePtr);
    UNRECOVERABLE_IF(!ret && reservePtr);
    return reservePtr;
}

void WddmMemoryManager::releaseReservedCpuAddressRange(void *reserved, size_t size, uint32_t rootDeviceIndex) {
    getWddm(rootDeviceIndex).releaseReservedAddress(reserved);
}

bool WddmMemoryManager::isCpuCopyRequired(const void *ptr) {
    // check if any device support local memory
    if (std::all_of(this->localMemorySupported.begin(), this->localMemorySupported.end(), [](bool value) { return !value; })) {
        return false;
    }

    // function checks what is the delta between reading from cachead memory
    // compare to reading from provided pointer
    // if value is above threshold, it means that pointer is uncached.
    constexpr auto slownessFactor = 50u;
    static int64_t meassurmentOverhead = std::numeric_limits<int64_t>::max();
    static int64_t fastestLocalRead = std::numeric_limits<int64_t>::max();

    // local variable that we will read for comparison
    int cacheable = 1;
    volatile int *localVariablePointer = &cacheable;
    volatile const int *volatileInputPtr = static_cast<volatile const int *>(ptr);

    int64_t timestamp0, timestamp1, localVariableReadDelta, inputPointerReadDelta;

    // compute timing overhead
    _mm_lfence();
    timestamp0 = __rdtsc();
    _mm_lfence();
    timestamp1 = __rdtsc();
    _mm_lfence();

    if (timestamp1 - timestamp0 < meassurmentOverhead) {
        meassurmentOverhead = timestamp1 - timestamp0;
    }

    // dummy read
    cacheable = *localVariablePointer;

    _mm_lfence();
    timestamp0 = __rdtsc();
    _mm_lfence();
    // do read
    cacheable = *localVariablePointer;
    _mm_lfence();
    timestamp1 = __rdtsc();
    _mm_lfence();
    localVariableReadDelta = timestamp1 - timestamp0 - meassurmentOverhead;
    if (localVariableReadDelta <= 0) {
        localVariableReadDelta = 1;
    }
    if (localVariableReadDelta < fastestLocalRead) {
        fastestLocalRead = localVariableReadDelta;
    }
    // dummy read
    cacheable = *volatileInputPtr;

    _mm_lfence();
    timestamp0 = __rdtsc();
    _mm_lfence();
    cacheable = *volatileInputPtr;
    _mm_lfence();
    timestamp1 = __rdtsc();
    _mm_lfence();
    inputPointerReadDelta = timestamp1 - timestamp0 - meassurmentOverhead;
    if (inputPointerReadDelta <= 0) {
        inputPointerReadDelta = 1;
    }
    return inputPointerReadDelta > slownessFactor * fastestLocalRead;
}

bool WddmMemoryManager::copyMemoryToAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy) {
    if (graphicsAllocation->getUnderlyingBuffer() && (graphicsAllocation->storageInfo.getNumBanks() == 1 || GraphicsAllocation::isDebugSurfaceAllocationType(graphicsAllocation->getAllocationType()))) {
        return MemoryManager::copyMemoryToAllocation(graphicsAllocation, destinationOffset, memoryToCopy, sizeToCopy);
    }
    return copyMemoryToAllocationBanks(graphicsAllocation, destinationOffset, memoryToCopy, sizeToCopy, maxNBitValue(graphicsAllocation->storageInfo.getNumBanks()));
}

bool WddmMemoryManager::copyMemoryToAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, const void *memoryToCopy, size_t sizeToCopy, DeviceBitfield handleMask) {
    if (MemoryPoolHelper::isSystemMemoryPool(graphicsAllocation->getMemoryPool())) {
        return false;
    }
    auto &wddm = getWddm(graphicsAllocation->getRootDeviceIndex());
    auto wddmAllocation = static_cast<WddmAllocation *>(graphicsAllocation);
    for (auto handleId = 0u; handleId < graphicsAllocation->storageInfo.getNumBanks(); handleId++) {
        if (!handleMask.test(handleId)) {
            continue;
        }
        auto ptr = wddm.lockResource(wddmAllocation->getHandles()[handleId], wddmAllocation->needsMakeResidentBeforeLock(), wddmAllocation->getAlignedSize());
        if (!ptr) {
            return false;
        }
        memcpy_s(ptrOffset(ptr, destinationOffset), graphicsAllocation->getUnderlyingBufferSize() - destinationOffset, memoryToCopy, sizeToCopy);
        wddm.unlockResource(wddmAllocation->getHandles()[handleId], wddmAllocation->needsMakeResidentBeforeLock());
    }
    wddmAllocation->setExplicitlyMadeResident(wddmAllocation->needsMakeResidentBeforeLock());
    return true;
}

bool WddmMemoryManager::memsetAllocation(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet) {
    if (graphicsAllocation->getUnderlyingBuffer() && (graphicsAllocation->storageInfo.getNumBanks() == 1 || GraphicsAllocation::isDebugSurfaceAllocationType(graphicsAllocation->getAllocationType()))) {
        return MemoryManager::memsetAllocation(graphicsAllocation, destinationOffset, value, sizeToSet);
    }
    return memsetAllocationBanks(graphicsAllocation, destinationOffset, value, sizeToSet, maxNBitValue(graphicsAllocation->storageInfo.getNumBanks()));
}

bool WddmMemoryManager::memsetAllocationBanks(GraphicsAllocation *graphicsAllocation, size_t destinationOffset, int value, size_t sizeToSet, DeviceBitfield handleMask) {
    if (MemoryPoolHelper::isSystemMemoryPool(graphicsAllocation->getMemoryPool())) {
        return false;
    }
    auto &wddm = getWddm(graphicsAllocation->getRootDeviceIndex());
    auto wddmAllocation = static_cast<WddmAllocation *>(graphicsAllocation);
    for (auto handleId = 0u; handleId < graphicsAllocation->storageInfo.getNumBanks(); handleId++) {
        if (!handleMask.test(handleId)) {
            continue;
        }
        auto ptr = wddm.lockResource(wddmAllocation->getHandles()[handleId], wddmAllocation->needsMakeResidentBeforeLock(), wddmAllocation->getAlignedSize());
        if (!ptr) {
            return false;
        }
        memset(ptrOffset(ptr, destinationOffset), value, sizeToSet);
        wddm.unlockResource(wddmAllocation->getHandles()[handleId], wddmAllocation->needsMakeResidentBeforeLock());
    }
    wddmAllocation->setExplicitlyMadeResident(wddmAllocation->needsMakeResidentBeforeLock());
    return true;
}

void createColouredGmms(GmmHelper *gmmHelper, WddmAllocation &allocation, const StorageInfo &storageInfo, bool compression) {
    auto remainingSize = allocation.getAlignedSize();
    auto handles = storageInfo.getNumBanks();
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
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = compression;

    for (auto handleId = 0u; handleId < handles; handleId++) {
        auto currentSize = alignUp(remainingSize / (handles - handleId), MemoryConstants::pageSize64k);
        remainingSize -= currentSize;
        StorageInfo limitedStorageInfo = storageInfo;
        limitedStorageInfo.memoryBanks &= static_cast<uint32_t>(1u << handleId);
        allocation.setGmm(std::make_unique<Gmm>(gmmHelper,
                                                nullptr,
                                                currentSize,
                                                0u,
                                                CacheSettingsHelper::getGmmUsageType(allocation.getAllocationType(), false, productHelper, *gmmHelper->getHardwareInfo()),
                                                limitedStorageInfo, gmmRequirements),
                          handleId);
    }
}

void fillGmmsInAllocation(GmmHelper *gmmHelper, WddmAllocation *allocation, const StorageInfo &storageInfo, bool preferCompressed) {
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = preferCompressed;

    for (auto handleId = 0u; handleId < storageInfo.getNumBanks(); handleId++) {
        StorageInfo limitedStorageInfo = storageInfo;
        limitedStorageInfo.memoryBanks &= static_cast<uint32_t>(1u << handleId);
        limitedStorageInfo.pageTablesVisibility &= static_cast<uint32_t>(1u << handleId);
        allocation->setGmm(std::make_unique<Gmm>(gmmHelper, nullptr, allocation->getAlignedSize(), 0u,
                                                 CacheSettingsHelper::getGmmUsageType(allocation->getAllocationType(), false, productHelper, *gmmHelper->getHardwareInfo()), limitedStorageInfo, gmmRequirements),
                           handleId);
    }
}

void splitGmmsInAllocation(GmmHelper *gmmHelper, WddmAllocation *wddmAllocation, size_t alignment, size_t chunkSize, StorageInfo &storageInfo, bool preferCompressed) {
    auto sizeRemaining = wddmAllocation->getAlignedSize();
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = preferCompressed;

    for (auto gmmId = 0u; gmmId < wddmAllocation->getNumGmms(); ++gmmId) {
        auto size = sizeRemaining > chunkSize ? chunkSize : sizeRemaining;
        wddmAllocation->setGmm(std::make_unique<Gmm>(gmmHelper, nullptr, size, alignment,
                                                     CacheSettingsHelper::getGmmUsageType(wddmAllocation->getAllocationType(), false, productHelper, *gmmHelper->getHardwareInfo()), storageInfo, gmmRequirements),
                               gmmId);
        sizeRemaining -= size;
    }
    storageInfo.multiStorage = true;
}

uint32_t getPriorityForAllocation(AllocationType allocationType) {
    if (GraphicsAllocation::isIsaAllocationType(allocationType) ||
        allocationType == AllocationType::commandBuffer ||
        allocationType == AllocationType::internalHeap ||
        allocationType == AllocationType::linearStream) {
        return DXGI_RESOURCE_PRIORITY_HIGH;
    }
    return DXGI_RESOURCE_PRIORITY_NORMAL;
}

GraphicsAllocation *WddmMemoryManager::allocatePhysicalLocalDeviceMemory(const AllocationData &allocationData, AllocationStatus &status) {
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex];
    auto gmmHelper = rootDeviceEnvironment.getGmmHelper();

    std::unique_ptr<Gmm> gmm;
    size_t sizeAligned = 0;
    size_t alignment = 0;
    auto numBanks = allocationData.storageInfo.getNumBanks();
    bool singleBankAllocation = numBanks == 1;
    alignment = alignmentSelector.selectAlignment(allocationData.size).alignment;
    sizeAligned = alignUp(allocationData.size, alignment);

    if (singleBankAllocation) {
        auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();

        GmmRequirements gmmRequirements{};
        gmmRequirements.allowLargePages = true;
        gmmRequirements.preferCompressed = allocationData.flags.preferCompressed;

        gmm = std::make_unique<Gmm>(gmmHelper,
                                    nullptr,
                                    sizeAligned,
                                    alignment,
                                    CacheSettingsHelper::getGmmUsageType(allocationData.type, !!allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()),
                                    allocationData.storageInfo,
                                    gmmRequirements);
    }

    const auto chunkSize = alignDown(getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, true), alignment);
    const size_t numGmms = static_cast<size_t>((static_cast<uint64_t>(sizeAligned) + chunkSize - 1) / chunkSize);

    auto wddmAllocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex, singleBankAllocation ? numGmms : numBanks,
                                                           allocationData.type, nullptr, 0, sizeAligned, nullptr, MemoryPool::localMemory, allocationData.flags.shareable, maxOsContextCount);
    wddmAllocation->setipcSupportedAllocationByDefault(allocationData.flags.ipcSupportedAllocationByDefault);
    if (singleBankAllocation) {
        if (numGmms > 1) {
            splitGmmsInAllocation(gmmHelper, wddmAllocation.get(), alignment, chunkSize, const_cast<StorageInfo &>(allocationData.storageInfo), allocationData.flags.preferCompressed);
        } else {
            wddmAllocation->setDefaultGmm(std::move(gmm));
        }
    } else if (allocationData.storageInfo.multiStorage) {
        createColouredGmms(gmmHelper, *wddmAllocation, allocationData.storageInfo, allocationData.flags.preferCompressed);
    } else {
        fillGmmsInAllocation(gmmHelper, wddmAllocation.get(), allocationData.storageInfo, allocationData.flags.preferCompressed);
    }
    wddmAllocation->storageInfo = allocationData.storageInfo;
    wddmAllocation->setMakeResidentBeforeLockRequired(true);

    auto &wddm = getWddm(allocationData.rootDeviceIndex);

    if (!createPhysicalAllocation(wddmAllocation.get())) {
        status = AllocationStatus::Error;
        return nullptr;
    }

    auto handles = wddmAllocation->getHandles();

    if (!wddm.setAllocationPriority(handles.data(), static_cast<UINT>(handles.size()), getPriorityForAllocation(allocationData.type))) {
        freeGraphicsMemoryImpl(wddmAllocation.release());
        status = AllocationStatus::Error;
        return nullptr;
    }

    status = AllocationStatus::Success;
    return wddmAllocation.release();
}

std::unique_ptr<WddmAllocation> WddmMemoryManager::createPhysicalHostAllocation(const AllocationData &allocationData, void *systemMemory) {
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex];
    auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();
    auto gmmHelper = rootDeviceEnvironment.getGmmHelper();

    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;

    StorageInfo storageInfo{};
    storageInfo.isLockable = true;

    auto gmm = std::make_unique<Gmm>(gmmHelper, systemMemory, allocationData.size, allocationData.alignment,
                                     CacheSettingsHelper::getGmmUsageType(allocationData.type, !!allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()),
                                     storageInfo, gmmRequirements);

    auto allocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex, 1u, allocationData.type,
                                                       systemMemory, 0, allocationData.size, nullptr,
                                                       MemoryPool::system64KBPages, 0u, maxOsContextCount);
    allocation->setDefaultGmm(std::move(gmm));
    allocation->storageInfo = storageInfo;

    if (!createPhysicalAllocation(allocation.get())) {
        return nullptr;
    }
    return allocation;
}

GraphicsAllocation *WddmMemoryManager::allocateGraphicsMemoryInDevicePool(const AllocationData &allocationData, AllocationStatus &status) {
    status = AllocationStatus::RetryInNonDevicePool;

    if (!this->localMemorySupported[allocationData.rootDeviceIndex] ||
        allocationData.flags.useSystemMemory) {
        return nullptr;
    }

    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[allocationData.rootDeviceIndex];
    auto gmmHelper = rootDeviceEnvironment.getGmmHelper();

    std::unique_ptr<Gmm> gmm;
    size_t sizeAligned = 0;
    size_t alignment = 0;
    auto numBanks = allocationData.storageInfo.getNumBanks();
    bool singleBankAllocation = numBanks == 1;
    bool isSplitAllowed = false;
    if (allocationData.type == AllocationType::image ||
        allocationData.type == AllocationType::sharedResourceCopy) {
        allocationData.imgInfo->useLocalMemory = true;
        gmm = std::make_unique<Gmm>(gmmHelper, *allocationData.imgInfo, allocationData.storageInfo, allocationData.flags.preferCompressed);
        alignment = MemoryConstants::pageSize64k;
        sizeAligned = allocationData.imgInfo->size;
    } else {
        alignment = alignmentSelector.selectAlignment(allocationData.size, allocationData.type == AllocationType::svmGpu ? allocationData.alignment : std::numeric_limits<size_t>::max()).alignment;
        if (allocationData.alignment != 0) {
            alignment = std::max(alignment, allocationData.alignment);
        }
        sizeAligned = alignUp(allocationData.size, alignment);
        isSplitAllowed = true;
        if (debugManager.flags.ExperimentalAlignLocalMemorySizeTo2MB.get()) {
            alignment = alignUp(alignment, MemoryConstants::pageSize2M);
            sizeAligned = alignUp(sizeAligned, MemoryConstants::pageSize2M);
        }

        if (singleBankAllocation) {
            auto &productHelper = rootDeviceEnvironment.getHelper<ProductHelper>();

            GmmRequirements gmmRequirements{};
            gmmRequirements.allowLargePages = true;
            gmmRequirements.preferCompressed = allocationData.flags.preferCompressed;

            gmm = std::make_unique<Gmm>(gmmHelper,
                                        nullptr,
                                        sizeAligned,
                                        alignment,
                                        CacheSettingsHelper::getGmmUsageType(allocationData.type, !!allocationData.flags.uncacheable, productHelper, *gmmHelper->getHardwareInfo()),
                                        allocationData.storageInfo,
                                        gmmRequirements);
        }
    }

    const bool useLocalMemoryChunkSize = !allocationData.storageInfo.isLockable;
    const auto chunkSize = alignDown(getHugeGfxMemoryChunkSize(GfxMemoryAllocationMethod::allocateByKmd, useLocalMemoryChunkSize), alignment);
    const size_t numGmms = isSplitAllowed ? static_cast<size_t>((static_cast<uint64_t>(sizeAligned) + chunkSize - 1) / chunkSize) : 1;

    auto wddmAllocation = std::make_unique<WddmAllocation>(allocationData.rootDeviceIndex, singleBankAllocation ? numGmms : numBanks,
                                                           allocationData.type, nullptr, 0, sizeAligned, nullptr, MemoryPool::localMemory, allocationData.flags.shareable, maxOsContextCount);
    wddmAllocation->setipcSupportedAllocationByDefault(allocationData.flags.ipcSupportedAllocationByDefault);
    if (singleBankAllocation) {
        if (numGmms > 1) {
            splitGmmsInAllocation(gmmHelper, wddmAllocation.get(), alignment, chunkSize, const_cast<StorageInfo &>(allocationData.storageInfo), allocationData.flags.preferCompressed);
        } else {
            wddmAllocation->setDefaultGmm(std::move(gmm));
        }
    } else if (allocationData.storageInfo.multiStorage) {
        createColouredGmms(gmmHelper, *wddmAllocation, allocationData.storageInfo, allocationData.flags.preferCompressed);
    } else {
        fillGmmsInAllocation(gmmHelper, wddmAllocation.get(), allocationData.storageInfo, allocationData.flags.preferCompressed);
    }
    wddmAllocation->storageInfo = allocationData.storageInfo;
    wddmAllocation->setMakeResidentBeforeLockRequired(true);
    if (heapAssigners[allocationData.rootDeviceIndex]->use32BitHeap(allocationData.type)) {
        wddmAllocation->setAllocInFrontWindowPool(allocationData.flags.use32BitFrontWindow);
    }

    void *requiredGpuVa = nullptr;
    if (allocationData.type == AllocationType::svmGpu) {
        requiredGpuVa = const_cast<void *>(allocationData.hostPtr);
    }

    auto &wddm = getWddm(allocationData.rootDeviceIndex);

    if (!heapAssigners[allocationData.rootDeviceIndex]->use32BitHeap(allocationData.type)) {
        if (!adjustGpuPtrToHostAddressSpace(*wddmAllocation.get(), requiredGpuVa)) {
            status = AllocationStatus::Error;
            return nullptr;
        }
    }

    if (!createWddmAllocation(wddmAllocation.get(), requiredGpuVa)) {
        status = AllocationStatus::Error;
        return nullptr;
    }

    auto handles = wddmAllocation->getHandles();

    if (!wddm.setAllocationPriority(handles.data(), static_cast<UINT>(handles.size()), getPriorityForAllocation(allocationData.type))) {
        freeGraphicsMemoryImpl(wddmAllocation.release());
        status = AllocationStatus::Error;
        return nullptr;
    }
    if (allocationData.flags.requiresCpuAccess) {
        wddmAllocation->setCpuAddress(lockResource(wddmAllocation.get()));
    }

    status = AllocationStatus::Success;
    return wddmAllocation.release();
}

bool WddmMemoryManager::mapGpuVirtualAddress(WddmAllocation *allocation, const void *requiredPtr, const MemoryFlags *flags, size_t offset) {
    if (isMappedPerHandle(*allocation)) {
        // The multi-handle path spreads the allocation across several GMMs/chunks and has
        // no per-handle offset, so a non-zero offset cannot be honored here. Reject it
        // explicitly rather than silently mapping the whole allocation at offset 0.
        if (offset != 0u) {
            DEBUG_BREAK_IF(true);
            return false;
        }
        return mapMultiHandleAllocationWithRetry(allocation, requiredPtr, flags);
    } else if (allocation->getAllocationType() == AllocationType::writeCombined) {
        requiredPtr = lockResource(allocation);
        allocation->setCpuAddress(const_cast<void *>(requiredPtr));
    }
    return mapGpuVaForOneHandleAllocation(allocation, requiredPtr, flags, offset);
}

uint64_t WddmMemoryManager::getLocalMemorySize(uint32_t rootDeviceIndex, uint32_t deviceBitfield) {
    auto hwInfo = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->getHardwareInfo();
    uint64_t subDevicesCount = GfxCoreHelper::getSubDevicesCount(hwInfo);

    auto singleRegionSize = getWddm(rootDeviceIndex).getDedicatedVideoMemory() / subDevicesCount;

    return singleRegionSize * DeviceBitfield(deviceBitfield).count();
}

void WddmMemoryManager::registerAllocationInOs(GraphicsAllocation *allocation) {
    auto rootDeviceEnvironment = executionEnvironment.rootDeviceEnvironments[allocation->getRootDeviceIndex()].get();
    auto debuggerL0 = static_cast<DebuggerL0 *>(rootDeviceEnvironment->debugger.get());

    if (debuggerL0) {
        debuggerL0->registerAllocationType(allocation);
    }
}

bool WddmMemoryManager::isStatelessAccessRequired(AllocationType type) {
    if (type == AllocationType::buffer ||
        type == AllocationType::sharedBuffer ||
        type == AllocationType::scratchSurface ||
        type == AllocationType::linearStream ||
        type == AllocationType::privateSurface ||
        type == AllocationType::constantSurface ||
        type == AllocationType::globalSurface ||
        type == AllocationType::printfSurface) {
        return true;
    }
    return false;
}

template <bool is32Bit>
bool WddmMemoryManager::adjustGpuPtrToHostAddressSpace(WddmAllocation &wddmAllocation, void *&requiredGpuVa) {
    if constexpr (is32Bit) {
        if (isStatelessAccessRequired(wddmAllocation.getAllocationType())) {
            size_t reserveSizeAligned = wddmAllocation.getUnderlyingBufferSize();
            auto isLocalMemory = wddmAllocation.getMemoryPool() == MemoryPool::localMemory;
            if (isLocalMemory) {
                // add 2MB padding to make sure there are no overlaps between system and local memory
                reserveSizeAligned += 2 * MemoryConstants::megaByte;
            }
            auto &wddm = getWddm(wddmAllocation.getRootDeviceIndex());
            if (!wddm.reserveValidAddressRange(reserveSizeAligned, requiredGpuVa)) {
                return false;
            }
            wddmAllocation.setReservedAddressRange(requiredGpuVa, reserveSizeAligned);
            requiredGpuVa = isLocalMemory ? alignUp(requiredGpuVa, 2 * MemoryConstants::megaByte) : requiredGpuVa;
        }
    }
    return true;
}

} // namespace NEO
