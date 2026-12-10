/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/bindless_heaps_helper.h"

#include "shared/source/device/device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/string.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/gfx_partition.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/utilities/heap_allocator.h"

namespace NEO {

constexpr size_t globalSshAllocationSize = 4 * MemoryConstants::pageSize64k;
constexpr size_t borderColorAlphaOffset = alignUp(4 * sizeof(float), MemoryConstants::cacheLineSize);

constexpr HeapIndex heapIndexForPoolReservedRange = HeapIndex::heapStandard;
constexpr size_t reservedRangeSize = static_cast<size_t>(4 * MemoryConstants::gigaByte);

/*
 *       __________________________________ STANDARD __________________________________
 *      /                                                                              \
 *     /             ____________________ Reserved 4GB _____________________            \
 *    /             /                                                       \            \
 *   /             /                                                         \            \
 *   |_____________|_________________|_______________________________________|____________|
 *   |             |                 |                                       |            |
 *                   heapFrontWindow                heapRegular
 *                 ^
 *          reservedRangeBase
 */

using BindlesHeapType = BindlessHeapsHelper::BindlesHeapType;

BindlessHeapsHelper::BindlessHeapsHelper(Device *rootDevice, bool isMultiOsContextCapable) : rootDevice(rootDevice),
                                                                                             memManager(rootDevice->getMemoryManager()),
                                                                                             stateCacheDirtyForContext(memManager->getRegisteredEngines(rootDevice->getRootDeviceIndex()).size()),
                                                                                             deviceBitfield(rootDevice->getDeviceBitfield()),
                                                                                             surfaceStateSize(rootDevice->getRootDeviceEnvironment().getHelper<GfxCoreHelper>().getRenderSurfaceStateSize(rootDevice->getRootDeviceEnvironment())),
                                                                                             rootDeviceIndex(rootDevice->getRootDeviceIndex()),
                                                                                             firstContextId(memManager->getFirstContextIdForRootDevice(rootDeviceIndex)),
                                                                                             isMultiOsContextCapable(isMultiOsContextCapable) {

    if (isReservedMemoryModeAvailable() &&
        !tryReservingMemoryForSpecialSsh(MemoryConstants::pageSize64k, MemoryConstants::pageSize64k)) {
        useReservedMemory = initializeReservedMemory();
    }

    auto &hwInfo = *rootDevice->getRootDeviceEnvironment().getHardwareInfo();
    this->heaplessEnabled = rootDevice->getRootDeviceEnvironment().getHelper<CompilerProductHelper>().isHeaplessModeEnabled(hwInfo);
    UNRECOVERABLE_IF(hwInfo.caps.reducedSurfaceStateSupported && !this->heaplessEnabled);
}

std::optional<AddressRange> BindlessHeapsHelper::reserveMemoryRange(size_t size, size_t alignment, HeapIndex heapIndex) {
    RootDeviceIndicesContainer rootDeviceIndices;
    rootDeviceIndices.pushUnique(rootDeviceIndex);

    uint32_t reservedOnRootDevice = 0;
    auto reservedRange = memManager->reserveGpuAddressOnHeap(
        0ull, size, rootDeviceIndices, &reservedOnRootDevice, heapIndex, alignment);

    if (reservedRange.address == 0u) {
        return std::nullopt;
    }

    reservedRanges.push_back({reservedRange.address, reservedRange.size});

    return reservedRange;
}

bool BindlessHeapsHelper::tryReservingMemoryForSpecialSsh(const size_t size, size_t alignment) {
    auto heapIndex = memManager->isLocalMemorySupported(rootDeviceIndex) ? HeapIndex::heapExternalDeviceFrontWindow : HeapIndex::heapExternalFrontWindow;
    auto reservedRange = reserveMemoryRange(size, alignment, heapIndex);
    return reservedRange.has_value();
}

bool BindlessHeapsHelper::initializeReservedMemory() {
    if (reservedMemoryInitialized) {
        return true;
    }

    auto reservedRangeOpt = reserveMemoryRange(reservedRangeSize, MemoryConstants::pageSize64k, heapIndexForPoolReservedRange);
    if (!reservedRangeOpt.has_value()) {
        return false;
    }

    DEBUG_BREAK_IF((reservedRangeOpt.value().address % MemoryConstants::pageSize64k) != 0);

    auto reservedRange = reservedRangeOpt.value();
    reservedRangeBase = rootDevice->getRootDeviceEnvironmentRef().getGmmHelper()->decanonize(reservedRange.address);
    auto heapFrontWindowSize = memManager->getGfxPartition(rootDeviceIndex)->getExternalFrontWindowPoolSize();
    auto heapRegularSize = reservedRangeSize - heapFrontWindowSize;

    heapFrontWindow = std::make_unique<HeapAllocator>(reservedRangeBase, heapFrontWindowSize, MemoryConstants::pageSize64k, 0);
    heapRegular = std::make_unique<HeapAllocator>(reservedRangeBase + heapFrontWindowSize, heapRegularSize, MemoryConstants::pageSize64k, 0);

    memManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, true, rootDeviceIndex, {heapFrontWindow.get(), reservedRangeBase});
    memManager->addCustomHeapAllocatorConfig(AllocationType::linearStream, false, rootDeviceIndex, {heapRegular.get(), reservedRangeBase});

    reservedMemoryInitialized = true;
    return true;
}

BindlessHeapsHelper::~BindlessHeapsHelper() {
    for (auto *allocation : ssHeapsAllocations) {
        memManager->freeGraphicsMemory(allocation);
    }
    memManager->freeGraphicsMemory(borderColorStates.load());
    ssHeapsAllocations.clear();

    for (const auto &range : reservedRanges) {
        memManager->freeGpuAddress(range, rootDeviceIndex);
    }
    reservedRanges.clear();

    if (reservedMemoryInitialized) {
        memManager->removeCustomHeapAllocatorConfig(AllocationType::linearStream, true, rootDeviceIndex);
        memManager->removeCustomHeapAllocatorConfig(AllocationType::linearStream, false, rootDeviceIndex);
    }
}

GraphicsAllocation *BindlessHeapsHelper::getHeapAllocation(size_t heapSize, size_t alignment, bool allocInFrontWindow) {
    auto allocationType = AllocationType::linearStream;
    NEO::AllocationProperties properties{rootDeviceIndex, true, heapSize, allocationType, isMultiOsContextCapable, deviceBitfield};
    properties.flags.use32BitFrontWindow = allocInFrontWindow;
    properties.alignment = alignment;

    GraphicsAllocation *allocation = memManager->allocateGraphicsMemoryWithProperties(properties);
    if (allocation == nullptr) {
        return nullptr;
    }
    MemoryOperationsHandler *memoryOperationsIface = rootDevice->getRootDeviceEnvironmentRef().memoryOperationsInterface.get();
    auto result = memoryOperationsIface->makeResident(rootDevice, std::span<NEO::GraphicsAllocation *>(&allocation, 1), false, false);
    if (result != NEO::MemoryOperationsStatus::success) {
        memManager->freeGraphicsMemory(allocation);
        return nullptr;
    }
    return allocation;
}

bool BindlessHeapsHelper::isReservedMemoryModeAvailable() {
    auto osInterface = rootDevice->getRootDeviceEnvironment().osInterface.get();
    if (!osInterface) {
        return false;
    }
    return osInterface->getDriverModel()->getDriverModelType() == NEO::DriverModelType::wddm;
}

void BindlessHeapsHelper::clearStateDirtyForContext(uint32_t osContextId) {
    uint32_t contextIdShifted = osContextId - firstContextId;
    DEBUG_BREAK_IF(contextIdShifted >= stateCacheDirtyForContext.size());

    stateCacheDirtyForContext.at(contextIdShifted) = false;
}

void BindlessHeapsHelper::markStateDirtyForAllContexts() {
    std::fill(stateCacheDirtyForContext.begin(), stateCacheDirtyForContext.end(), true);
}

void BindlessHeapsHelper::markStateDirtyAfterReusedSlotWrite(SurfaceStateInHeapInfo &surfaceStateInfo) {
    if (surfaceStateInfo.reusedFromPool) {
        surfaceStateInfo.reusedFromPool = false;
        markStateDirtyForAllContexts();
    }
}

void BindlessHeapsHelper::markStateDirtyAfterReusedSlotWrite(GraphicsAllocation &allocation) {
    if (allocation.getBindlessInfo().reusedFromPool) {
        auto surfaceStateInfo = allocation.getBindlessInfo();
        markStateDirtyAfterReusedSlotWrite(surfaceStateInfo);
        allocation.setBindlessInfo(surfaceStateInfo);
    }
}

bool BindlessHeapsHelper::getStateDirtyForContext(uint32_t osContextId) {
    uint32_t contextIdShifted = osContextId - firstContextId;
    DEBUG_BREAK_IF(contextIdShifted >= stateCacheDirtyForContext.size());

    return stateCacheDirtyForContext.at(contextIdShifted);
}

SurfaceStateInHeapInfo BindlessHeapsHelper::allocateSSInHeap(size_t ssSize, GraphicsAllocation *surfaceAllocation, BindlesHeapType heapType) {
    auto heap = getHeap(heapType);
    if (heap == nullptr) {
        return SurfaceStateInHeapInfo{};
    }

    auto lock = this->obtainUniqueOwnership();
    if (heapType == BindlesHeapType::globalSsh) {

        if (!allocateFromReusePool) {
            if ((surfaceStateInHeapVectorReuse[releasePoolIndex][0].size() + surfaceStateInHeapVectorReuse[releasePoolIndex][1].size()) > reuseSlotCountThreshold) {
                allocateFromReusePool = true;
                allocatePoolIndex = releasePoolIndex;
                releasePoolIndex = allocatePoolIndex == 0 ? 1 : 0;
            }
        }

        if (allocateFromReusePool) {
            int index = getReusedSshVectorIndex(ssSize);

            if (surfaceStateInHeapVectorReuse[allocatePoolIndex][index].size()) {
                SurfaceStateInHeapInfo surfaceStateFromVector = surfaceStateInHeapVectorReuse[allocatePoolIndex][index].back();
                surfaceStateInHeapVectorReuse[allocatePoolIndex][index].pop_back();
                surfaceStateFromVector.reusedFromPool = true;
                std::fill(stateCacheDirtyForContext.begin(), stateCacheDirtyForContext.end(), true);

                if (surfaceStateInHeapVectorReuse[allocatePoolIndex][index].empty()) {
                    allocateFromReusePool = false;

                    // copy remaining slots from allocate pool to release pool
                    int otherSizeIndex = index == 0 ? 1 : 0;
                    surfaceStateInHeapVectorReuse[releasePoolIndex][otherSizeIndex].insert(surfaceStateInHeapVectorReuse[releasePoolIndex][otherSizeIndex].end(),
                                                                                           surfaceStateInHeapVectorReuse[allocatePoolIndex][otherSizeIndex].begin(),
                                                                                           surfaceStateInHeapVectorReuse[allocatePoolIndex][otherSizeIndex].end());

                    surfaceStateInHeapVectorReuse[allocatePoolIndex][otherSizeIndex].clear();
                }

                return surfaceStateFromVector;
            }
        }
    }

    void *ptrInHeap = getSpaceInHeap(*heap, ssSize, heapType);
    SurfaceStateInHeapInfo bindlesInfo = {nullptr, 0, nullptr};

    if (ptrInHeap) {
        memset(ptrInHeap, 0, ssSize);
        auto bindlessOffset = heap->getGraphicsAllocation()->getGpuAddress() - heap->getGraphicsAllocation()->getGpuBaseAddress() + heap->getUsed() - ssSize;

        if (this->heaplessEnabled) {
            bindlessOffset += heap->getGraphicsAllocation()->getGpuBaseAddress();
        }

        bindlesInfo = SurfaceStateInHeapInfo{heap->getGraphicsAllocation(), bindlessOffset, ptrInHeap, ssSize};
    }

    return bindlesInfo;
}

void *BindlessHeapsHelper::getSpaceInHeap(IndirectHeap &heap, size_t ssSize, BindlesHeapType heapType) {
    if (heap.getAvailableSpace() < ssSize) {
        if (!growHeap(heapType)) {
            return nullptr;
        }
    }
    return heap.getSpace(ssSize);
}

uint64_t BindlessHeapsHelper::getGlobalHeapsBase() {
    auto globalSsh = getHeap(BindlesHeapType::globalSsh);
    UNRECOVERABLE_IF(globalSsh == nullptr);
    return globalSsh->getGraphicsAllocation()->getGpuBaseAddress();
}

GraphicsAllocation *BindlessHeapsHelper::getBorderColorStates() {
    auto allocation = borderColorStates.load(std::memory_order_acquire);
    if (allocation) {
        return allocation;
    }

    auto lock = this->obtainUniqueOwnership();
    allocation = borderColorStates.load(std::memory_order_relaxed);
    if (allocation == nullptr) {
        allocation = getHeapAllocation(MemoryConstants::pageSize, MemoryConstants::pageSize, false);
        if (allocation == nullptr) {
            return nullptr;
        }
        float borderColorDefault[4] = {0, 0, 0, 0};
        memcpy_s(allocation->getUnderlyingBuffer(), sizeof(borderColorDefault), borderColorDefault, sizeof(borderColorDefault));
        float borderColorAlpha[4] = {0, 0, 0, 1.0};
        memcpy_s(ptrOffset(allocation->getUnderlyingBuffer(), borderColorAlphaOffset), sizeof(borderColorAlpha), borderColorAlpha, sizeof(borderColorDefault));
        borderColorStates.store(allocation, std::memory_order_release);
    }
    return allocation;
}

uint32_t BindlessHeapsHelper::getDefaultBorderColorOffset() {
    auto borderColorAllocation = getBorderColorStates();
    UNRECOVERABLE_IF(borderColorAllocation == nullptr);
    return static_cast<uint32_t>(borderColorAllocation->getGpuAddress() - borderColorAllocation->getGpuBaseAddress());
}
uint32_t BindlessHeapsHelper::getAlphaBorderColorOffset() {
    return getDefaultBorderColorOffset() + borderColorAlphaOffset;
}

IndirectHeap *BindlessHeapsHelper::getHeap(BindlesHeapType heapType) {
    auto heap = initializedHeaps[heapType].load(std::memory_order_acquire);
    if (heap) {
        return heap;
    }

    auto lock = this->obtainUniqueOwnership();
    if (surfaceStateHeaps[heapType] == nullptr) {
        auto heapAllocation = getHeapAllocation(MemoryConstants::pageSize64k, MemoryConstants::pageSize64k, heapType == BindlesHeapType::specialSsh);
        if (heapAllocation == nullptr) {
            return nullptr;
        }
        ssHeapsAllocations.push_back(heapAllocation);
        surfaceStateHeaps[heapType] = std::make_unique<IndirectHeap>(heapAllocation, true);
    }
    heap = surfaceStateHeaps[heapType].get();
    initializedHeaps[heapType].store(heap, std::memory_order_release);
    return heap;
}

bool BindlessHeapsHelper::growHeap(BindlesHeapType heapType) {
    auto heap = surfaceStateHeaps[heapType].get();
    auto allocInFrontWindow = false;
    auto newAlloc = getHeapAllocation(globalSshAllocationSize, MemoryConstants::pageSize64k, allocInFrontWindow);
    DEBUG_BREAK_IF(newAlloc == nullptr);
    if (newAlloc == nullptr) {
        return false;
    }
    ssHeapsAllocations.push_back(newAlloc);
    heap->replaceGraphicsAllocation(newAlloc);
    heap->replaceBuffer(newAlloc->getUnderlyingBuffer(),
                        newAlloc->getUnderlyingBufferSize());
    return true;
}

void BindlessHeapsHelper::releaseSSToReusePool(const SurfaceStateInHeapInfo &surfStateInfo) {
    if (surfStateInfo.heapAllocation != nullptr) {
        auto lock = this->obtainUniqueOwnership();
        int index = getReusedSshVectorIndex(surfStateInfo.ssSize);
        surfaceStateInHeapVectorReuse[releasePoolIndex][index].push_back(surfStateInfo);
    }

    return;
}

} // namespace NEO
