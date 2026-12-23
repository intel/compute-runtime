/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/drm_allocation.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/os_interface/linux/cache_info.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_memory_manager.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/i915_prelim.h"
#include "shared/source/os_interface/linux/ioctl_helper.h"
#include "shared/source/os_interface/linux/memory_info.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/product_helper.h"

#include <algorithm>
#include <sstream>

namespace NEO {

DrmAllocation::DrmAllocation(uint32_t rootDeviceIndex, size_t numGmms, AllocationType allocationType, BufferObject *bo, void *ptrIn, size_t sizeIn, osHandle sharedHandle, MemoryPool pool, uint64_t canonizedGpuAddress)
    : GraphicsAllocation(rootDeviceIndex, numGmms, allocationType, ptrIn, sizeIn, sharedHandle, pool, MemoryManager::maxOsContextCount, canonizedGpuAddress) {
    bufferObjects.push_back(bo);
    this->numHandles = (bo != nullptr) ? 1u : 0u;
    resizeBufferObjects(EngineLimits::maxHandleCount);
    handles.resize(EngineLimits::maxHandleCount, std::numeric_limits<uint64_t>::max());
}

DrmAllocation::DrmAllocation(uint32_t rootDeviceIndex, size_t numGmms, AllocationType allocationType, BufferObject *bo, void *ptrIn, uint64_t canonizedGpuAddress, size_t sizeIn, MemoryPool pool)
    : GraphicsAllocation(rootDeviceIndex, numGmms, allocationType, ptrIn, canonizedGpuAddress, 0, sizeIn, pool, MemoryManager::maxOsContextCount) {
    bufferObjects.push_back(bo);
    this->numHandles = (bo != nullptr) ? 1u : 0u;
    resizeBufferObjects(EngineLimits::maxHandleCount);
    handles.resize(EngineLimits::maxHandleCount, std::numeric_limits<uint64_t>::max());
}

DrmAllocation::DrmAllocation(uint32_t rootDeviceIndex, size_t numGmms, AllocationType allocationType, BufferObjects &bos, void *ptrIn, uint64_t canonizedGpuAddress, size_t sizeIn, MemoryPool pool)
    : GraphicsAllocation(rootDeviceIndex, numGmms, allocationType, ptrIn, canonizedGpuAddress, 0, sizeIn, pool, MemoryManager::maxOsContextCount),
      bufferObjects(bos) {
    this->numHandles = static_cast<uint32_t>(bufferObjects.size());
    handles.resize(EngineLimits::maxHandleCount, std::numeric_limits<uint64_t>::max());
}

DrmAllocation::DrmAllocation(DrmAllocation *parent, size_t offsetInParentAllocation, size_t viewSize)
    : GraphicsAllocation(parent, offsetInParentAllocation, viewSize),
      bufferObjects(parent->bufferObjects),
      numHandles(parent->numHandles),
      usmHostAllocation(parent->usmHostAllocation) {
    this->osContext = parent->osContext;
}

GraphicsAllocation *DrmAllocation::createView(size_t offsetInParentAllocation, size_t viewSize) {
    return new DrmAllocation(this, offsetInParentAllocation, viewSize);
}

DrmAllocation::~DrmAllocation() {
    [[maybe_unused]] int retCode;
    for (auto &memory : this->memoryToUnmap) {
        retCode = memory.unmapFunction(memory.pointer, memory.size);
        DEBUG_BREAK_IF(retCode != 0);
    }
}

std::string DrmAllocation::getAllocationInfoString() const {
    std::stringstream ss;
    for (auto bo : bufferObjects) {
        if (bo != nullptr) {
            ss << " Handle: " << bo->peekHandle();
        }
    }
    return ss.str();
}

std::string DrmAllocation::getPatIndexInfoString() const {
    std::stringstream ss;

    auto bo = getBO();
    if (bo) {
        ss << " PATIndex: " << bo->peekPatIndex() << ",";
    }
    auto gmm = getDefaultGmm();
    if (gmm) {
        ss << " Gmm resource usage: "
           << "[ " << gmm->getUsageTypeString() << " ],";
        ss << " Cacheable: " << gmm->resourceCreateDesc.flags.cpuCacheable;
        ss << " NotLockable: " << gmm->resourceCreateDesc.flags.notLockable;
    }
    return ss.str();
}

void DrmAllocation::clearInternalHandle(uint32_t handleId) {
    if (parentAllocation) {
        static_cast<DrmAllocation *>(parentAllocation)->clearInternalHandle(handleId);
        return;
    }
    handles[handleId] = std::numeric_limits<uint64_t>::max();
}

bool DrmAllocation::hasInternalHandle(uint32_t handleId) const {
    if (parentAllocation) {
        return static_cast<const DrmAllocation *>(parentAllocation)->hasInternalHandle(handleId);
    }
    return handles[handleId] != std::numeric_limits<uint64_t>::max();
}

int DrmAllocation::createInternalHandle(MemoryManager *memoryManager, uint32_t handleId, uint64_t &handle, void *reservedHandleData) {
    return peekInternalHandle(memoryManager, handleId, handle, reservedHandleData);
}

int DrmAllocation::peekInternalHandle(MemoryManager *memoryManager, uint64_t &handle, void *reservedHandleData) {
    return peekInternalHandle(memoryManager, 0u, handle, reservedHandleData);
}

int DrmAllocation::peekInternalHandle(MemoryManager *memoryManager, uint32_t handleId, uint64_t &handle, void *reservedHandleData) {
    if (parentAllocation) {
        return static_cast<DrmAllocation *>(parentAllocation)->peekInternalHandle(memoryManager, handleId, handle, reservedHandleData);
    }

    if (handles[handleId] != std::numeric_limits<uint64_t>::max()) {
        handle = handles[handleId];
        if (reservedHandleData) {
            auto boHandle = static_cast<uint32_t>(getBufferObjectToModify(handleId)->peekHandle());
            int reservedHandleRet = static_cast<DrmMemoryManager *>(memoryManager)->obtainReservedHandleData(static_cast<int>(handle), boHandle, this->getRootDeviceIndex(), reservedHandleData);
            if (reservedHandleRet != 0) {
                return reservedHandleRet;
            }
        }
        return 0;
    }

    auto bufferObject = getBufferObjectToModify(handleId);
    if (bufferObject == nullptr) {
        return -1;
    }
    auto boHandle = bufferObject->peekHandle();
    int64_t ret = static_cast<int64_t>((static_cast<DrmMemoryManager *>(memoryManager))->obtainFdFromHandle(boHandle, this->rootDeviceIndex));
    if (ret < 0) {
        return -1;
    }
    if (reservedHandleData) {
        int reservedHandleRet = static_cast<DrmMemoryManager *>(memoryManager)->obtainReservedHandleData(static_cast<int>(ret), static_cast<uint32_t>(boHandle), this->getRootDeviceIndex(), reservedHandleData);
        if (reservedHandleRet != 0) {
            uint64_t dmabufFd = static_cast<uint64_t>(ret);
            memoryManager->closeInternalHandle(dmabufFd, handleId, nullptr);
            return reservedHandleRet;
        }
    }

    handle = handles[handleId] = ret;

    return 0;
}

void DrmAllocation::setCachePolicy(CachePolicy memType) {
    for (auto bo : bufferObjects) {
        if (bo != nullptr) {
            bo->setCachePolicy(memType);
        }
    }
}

bool DrmAllocation::setPreferredLocation(Drm *drm, PreferredLocation memoryLocation) {
    auto ioctlHelper = drm->getIoctlHelper();
    auto remainingMemoryBanks = storageInfo.memoryBanks;
    bool success = true;
    auto pHwInfo = drm->getRootDeviceEnvironment().getHardwareInfo();

    if (this->storageInfo.isChunked && debugManager.flags.EnableBOChunkingPreferredLocationHint.get() == 1) {
        prelim_drm_i915_gem_memory_class_instance region{};
        region.memory_class = NEO::PrelimI915::PRELIM_I915_MEMORY_CLASS_DEVICE;
        auto banks = std::bitset<4>(remainingMemoryBanks);
        MemRegionsVec memRegions{};
        size_t currentBank = 0;
        size_t i = 0;
        while (i < banks.count()) {
            if (banks.test(currentBank)) {
                auto regionClassAndInstance = drm->getMemoryInfo()->getMemoryRegionClassAndInstance(1u << currentBank, *pHwInfo);
                memRegions.push_back(regionClassAndInstance);
                i++;
            }
            currentBank++;
        }

        for (uint32_t i = 0; i < this->storageInfo.numOfChunks; i++) {
            // Depth-first
            region.memory_instance = memRegions[i / (this->storageInfo.numOfChunks / memRegions.size())].memoryInstance;
            uint64_t chunkLength = (bufferObjects[0]->peekSize() / this->storageInfo.numOfChunks);
            uint64_t chunkStart = i * chunkLength;
            PRINT_STRING(debugManager.flags.PrintBOChunkingLogs.get(), stdout,
                         "Setting PRELIM_DRM_I915_GEM_VM_ADVISE for BO-%d chunk 0x%lx chunkLength %ld memory_class %d, memory_region %d\n",
                         bufferObjects[0]->peekHandle(),
                         chunkStart,
                         chunkLength,
                         region.memory_class,
                         region.memory_instance);
            success &= ioctlHelper->setVmBoAdviseForChunking(bufferObjects[0]->peekHandle(),
                                                             chunkStart,
                                                             chunkLength,
                                                             ioctlHelper->getPreferredLocationAdvise(),
                                                             &region);
        }
        return success;
    }

    for (uint8_t handleId = 0u; handleId < numHandles; handleId++) {
        auto memoryInstance = Math::getMinLsbSet(static_cast<uint32_t>(remainingMemoryBanks.to_ulong()));

        std::optional<MemoryClassInstance> region = ioctlHelper->getPreferredLocationRegion(memoryLocation, memoryInstance);
        if (region != std::nullopt) {
            auto bo = this->getBOs()[handleId];
            success &= ioctlHelper->setVmBoAdvise(bo->peekHandle(), ioctlHelper->getPreferredLocationAdvise(), &region);
        }

        remainingMemoryBanks.reset(memoryInstance);
    }

    return success;
}

bool DrmAllocation::setCacheRegion(Drm *drm, CacheRegion regionIndex) {
    if (regionIndex == CacheRegion::defaultRegion) {
        return true;
    }

    auto cacheInfo = drm->getCacheInfo();
    if (cacheInfo == nullptr) {
        return false;
    }

    const auto cacheLevel{cacheInfo->getLevelForRegion(regionIndex)};
    const auto maxCacheRegions{cacheInfo->getMaxReservationNumCacheRegions(cacheLevel)};
    const auto maxReservationCacheSize{cacheInfo->getMaxReservationCacheSize(cacheLevel)};
    const auto regionSize{(maxCacheRegions > 0) ? maxReservationCacheSize / maxCacheRegions : 0};
    if (regionSize == 0) {
        return false;
    }

    const auto patIndex = getClosPatIndexForRegion(drm, regionSize, regionIndex, !isAllocatedInLocalMemoryPool());
    if (false == patIndex.has_value()) {
        return false;
    }
    for (auto bo : getCacheAdviceBOs()) {
        bo->setCacheRegion(regionIndex, patIndex.value());
    }
    return true;
}

MemoryOperationsStatus DrmAllocation::setCacheAdvice(Drm *drm, size_t regionSize, CacheRegion regionIndex, bool isSystemMemoryPool, const std::function<bool()> &isAllocationInUse) {
    const bool isDefaultRegion = (regionIndex == CacheRegion::defaultRegion);
    uint64_t closPatIndex = CommonConstants::unsupportedPatIndex;
    if (false == isDefaultRegion) {
        const auto patIndex = getClosPatIndexForRegion(drm, regionSize, regionIndex, isSystemMemoryPool);
        if (false == patIndex.has_value()) {
            return MemoryOperationsStatus::failed;
        }
        closPatIndex = patIndex.value();
    }

    struct BoCacheAdvice {
        BufferObject *bo;
        CacheRegion region;
        uint64_t patIndex;
    };
    StackVec<BoCacheAdvice, EngineLimits::maxHandleCount> previousAdvice;
    for (auto bo : getCacheAdviceBOs()) {
        const bool isAdviceApplied = (bo->peekCacheRegion() == regionIndex) && (isDefaultRegion || bo->peekPatIndex() == closPatIndex);
        if (!isAdviceApplied) {
            previousAdvice.push_back({bo, bo->peekCacheRegion(), bo->peekPatIndex()});
        }
    }
    if (previousAdvice.empty()) {
        return MemoryOperationsStatus::success;
    }

    const auto applyAdvice = [&] {
        for (const auto &advice : previousAdvice) {
            advice.bo->setCacheRegion(regionIndex, closPatIndex);
        }
    };
    const auto restorePreviousAdvice = [&previousAdvice] {
        for (const auto &advice : previousAdvice) {
            advice.bo->setCacheRegion(advice.region, advice.patIndex);
        }
    };
    auto memoryOperationsHandler = static_cast<DrmMemoryOperationsHandler *>(drm->getRootDeviceEnvironment().memoryOperationsInterface.get());
    return memoryOperationsHandler->changeBindingAttributes(*this, isAllocationInUse, applyAdvice, restorePreviousAdvice);
}

BufferObjects DrmAllocation::getCacheAdviceBOs() const {
    BufferObjects advisedBos{};
    if (getFragmentCount() > 0) {
        for (uint32_t i = 0; i < getFragmentCount(); i++) {
            advisedBos.push_back(static_cast<OsHandleLinux *>(fragmentsStorage->fragmentStorageData[i].osHandleStorage)->bo);
        }
    } else {
        std::copy_if(bufferObjects.begin(), bufferObjects.end(), std::back_inserter(advisedBos), [](auto bo) { return bo != nullptr; });
    }
    return advisedBos;
}

std::optional<uint64_t> DrmAllocation::getClosPatIndexForRegion(Drm *drm, size_t regionSize, CacheRegion regionIndex, bool isSystemMemoryPool) const {
    if (!drm->getCacheInfo()->getCacheRegion(regionSize, regionIndex)) {
        return std::nullopt;
    }
    return drm->getClosPatIndex(allocationType, regionIndex, CachePolicy::writeBack, isSystemMemoryPool);
}

bool DrmAllocation::prefetchBOWithChunking(Drm *drm) {
    auto getSubDeviceIds = [](const DeviceBitfield &subDeviceBitfield) {
        SubDeviceIdsVec subDeviceIds;
        for (auto subDeviceId = 0u; subDeviceId < subDeviceBitfield.size(); subDeviceId++) {
            if (subDeviceBitfield.test(subDeviceId)) {
                subDeviceIds.push_back(subDeviceId);
            }
        }
        return subDeviceIds;
    };

    auto bo = this->getBO();

    auto ioctlHelper = drm->getIoctlHelper();
    auto memoryClassDevice = ioctlHelper->getDrmParamValue(DrmParam::memoryClassDevice);
    auto subDeviceIds = getSubDeviceIds(storageInfo.subDeviceBitfield);

    uint32_t chunksPerSubDevice = this->storageInfo.numOfChunks / subDeviceIds.size();
    uint64_t chunkLength = (bo->peekSize() / this->storageInfo.numOfChunks);
    bool success = true;
    for (uint32_t i = 0; i < this->storageInfo.numOfChunks; i++) {
        uint64_t chunkStart = bo->peekAddress() + i * chunkLength;
        auto subDeviceId = subDeviceIds[i / chunksPerSubDevice];
        for (auto vmHandleId : subDeviceIds) {
            auto region = static_cast<uint32_t>((memoryClassDevice << 16u) | subDeviceId);
            auto vmId = drm->getVirtualMemoryAddressSpace(vmHandleId);

            PRINT_STRING(debugManager.flags.PrintBOPrefetchingResult.get(), stdout,
                         "prefetching BO=%d to VM %u, drmVmId=%u, range: %llx - %llx, size: %lld, region: %x\n",
                         bo->peekHandle(), vmId, vmHandleId, chunkStart, ptrOffset(chunkStart, chunkLength), chunkLength, region);

            success &= ioctlHelper->setVmPrefetch(chunkStart, chunkLength, region, vmId);

            PRINT_STRING(debugManager.flags.PrintBOPrefetchingResult.get(), stdout,
                         "prefetched BO=%d to VM %u, drmVmId=%u, range: %llx - %llx, size: %lld, region: %x, result: %d\n",
                         bo->peekHandle(), vmId, vmHandleId, chunkStart, ptrOffset(chunkStart, chunkLength), chunkLength, region, success);
        }
    }

    return success;
}

StackVec<BufferObject *, maxFragmentsCount> DrmAllocation::getFragmentBOsForResidency(uint32_t vmHandleId) const {
    StackVec<BufferObject *, maxFragmentsCount> residencyBufferObjects;
    if (debugManager.flags.EnableUsmHostPtrFragments.get() == 1) {
        for (auto fragmentId = 0u; fragmentId < getFragmentCount(); fragmentId++) {
            residencyBufferObjects.push_back(static_cast<OsHandleLinux *>(fragmentsStorage->fragmentStorageData[fragmentId].osHandleStorage)->bo);
        }
    } else {
        residencyBufferObjects.push_back(getBOForVmHandle(vmHandleId));
    }
    return residencyBufferObjects;
}

int DrmAllocation::makeBOsResident(OsContext *osContext, uint32_t vmHandleId, std::vector<BufferObject *> *bufferObjects, bool bind, const bool forcePagingFence) {
    if (this->getFragmentCount()) {
        const bool fragmentsBoundInEveryVm = bufferObjects == nullptr && debugManager.flags.EnableUsmHostPtrFragments.get() == 1;
        if (fragmentsBoundInEveryVm && !bind) {
            return 0;
        }
        for (unsigned int f = 0; f < this->getFragmentCount(); f++) {
            auto bo = static_cast<OsHandleLinux *>(this->fragmentsStorage->fragmentStorageData[f].osHandleStorage)->bo;
            const bool fragmentAlreadyCollected = bufferObjects != nullptr && std::find(bufferObjects->begin(), bufferObjects->end(), bo) != bufferObjects->end();
            if (fragmentAlreadyCollected) {
                continue;
            }
            int retVal = bindBO(bo, osContext, vmHandleId, bufferObjects, bind, forcePagingFence);
            if (retVal) {
                return retVal;
            }
        }
    } else {
        int retVal = bindBOs(osContext, vmHandleId, bufferObjects, bind, forcePagingFence);
        if (retVal) {
            return retVal;
        }
    }

    return 0;
}

int DrmAllocation::bindBO(BufferObject *bo, OsContext *osContext, uint32_t vmHandleId, std::vector<BufferObject *> *bufferObjects, bool bind, const bool forcePagingFence) {
    auto retVal = 0;
    if (bind && this->gpuAccessDenied) {
        return retVal;
    }
    if (bo) {
        bo->requireExplicitResidency(bo->peekDrm()->hasPageFaultSupport() && !shouldAllocationPageFault(bo->peekDrm()));
        if (bufferObjects) {
            if (bo->peekIsReusableAllocation()) {
                for (auto bufferObject : *bufferObjects) {
                    if (bufferObject == bo) {
                        return 0;
                    }
                }
            }

            bufferObjects->push_back(bo);

        } else {
            if (bind) {
                retVal = bo->bind(osContext, vmHandleId, forcePagingFence);
            } else if (sharedBoUnbindDeferred && bo->peekIsReusableAllocation() && bo->getRefCount() > 1) {
                retVal = 0;
            } else {
                retVal = bo->unbind(osContext, vmHandleId);
            }
        }
    }
    return retVal;
}

void DrmAllocation::setVirtualMemoryAccess(bool readOnly, bool accessDenied) {
    this->virtualMemoryReadOnly = readOnly;
    this->gpuAccessDenied = accessDenied;
    for (auto bo : this->bufferObjects) {
        if (bo) {
            bo->setAsReadOnly(readOnly);
        }
    }
}

int DrmAllocation::bindBOs(OsContext *osContext, uint32_t vmHandleId, std::vector<BufferObject *> *bufferObjects, bool bind, const bool forcePagingFence) {
    int retVal = 0;
    auto &bos = this->getBOs();
    if (this->storageInfo.getNumBanks() > 1 && this->storageInfo.tileInstanced) {
        auto bo = bos[vmHandleId];
        retVal = bindBO(bo, osContext, vmHandleId, bufferObjects, bind, forcePagingFence);
        if (retVal) {
            return retVal;
        }
    } else {
        for (auto bo : bos) {
            retVal = bindBO(bo, osContext, vmHandleId, bufferObjects, bind, forcePagingFence);
            if (retVal) {
                return retVal;
            }
        }
    }
    return 0;
}

bool DrmAllocation::prefetchBO(BufferObject *bo, uint32_t vmHandleId, uint32_t subDeviceId) {
    auto drm = bo->peekDrm();
    auto ioctlHelper = drm->getIoctlHelper();
    auto memoryClassDevice = ioctlHelper->getDrmParamValue(DrmParam::memoryClassDevice);
    auto region = static_cast<uint32_t>((memoryClassDevice << 16u) | subDeviceId);
    auto vmId = drm->getVirtualMemoryAddressSpace(vmHandleId);

    auto result = ioctlHelper->setVmPrefetch(bo->peekAddress(), bo->peekSize(), region, vmId);

    PRINT_STRING(debugManager.flags.PrintBOPrefetchingResult.get(), stdout,
                 "prefetch BO=%d to VM %u, drmVmId=%u, range: %llx - %llx, size: %lld, region: %x, result: %d\n",
                 bo->peekHandle(), vmId, vmHandleId, bo->peekAddress(), ptrOffset(bo->peekAddress(), bo->peekSize()), bo->peekSize(), region, result);
    return result;
}

void DrmAllocation::registerBOBindExtHandle(Drm *drm) {
    if (!drm->getIoctlHelper()->resourceRegistrationEnabled()) {
        return;
    }

    if (!registeredBoBindHandles.empty()) {
        return;
    }

    drm->getIoctlHelper()->registerBOBindHandle(drm, this);
}

void DrmAllocation::setAsReadOnly() {
    auto &bos = getBOs();
    for (auto &bo : bos) {
        if (bo) {
            bo->setAsReadOnly(true);
        }
    }
}

bool DrmAllocation::isReadOnlyGpuResource() const {
    for (auto bo : getBOs()) {
        if (bo && bo->isReadOnlyGpuResource()) {
            return true;
        }
    }
    return false;
}

void DrmAllocation::setIsaDebugDataHandle(uint32_t handle) {
    auto &bos = getBOs();
    for (auto bo : bos) {
        if (bo) {
            bo->setIsaDebugDataHandle(handle);
        }
    }
}

void DrmAllocation::setDrmResourceClass(DrmResourceClass resourceClassToSet) {
    auto &bos = getBOs();
    for (auto bo : bos) {
        if (bo) {
            bo->setDrmResourceClass(resourceClassToSet);
        }
    }
}

void DrmAllocation::linkWithRegisteredHandle(uint32_t handle) {
    auto &bos = getBOs();
    for (auto bo : bos) {
        if (bo) {
            bo->addBindExtHandle(handle);
            bo->requireImmediateBinding(true);
        }
    }
}

void DrmAllocation::freeRegisteredBOBindExtHandles(Drm *drm) {
    for (auto it = registeredBoBindHandles.rbegin(); it != registeredBoBindHandles.rend(); ++it) {
        drm->unregisterResource(*it);
    }
}

void DrmAllocation::markForCapture() {
    auto &bos = getBOs();
    for (auto bo : bos) {
        if (bo) {
            bo->markForCapture();
        }
    }
}

bool DrmAllocation::shouldAllocationPageFault(const Drm *drm) {
    if (!drm->hasPageFaultSupport()) {
        return false;
    }

    if (debugManager.flags.EnableImplicitMigrationOnFaultableHardware.get() != -1) {
        return debugManager.flags.EnableImplicitMigrationOnFaultableHardware.get();
    }

    switch (this->allocationType) {
    case AllocationType::unifiedSharedMemory:
        return drm->hasKmdMigrationSupport();
    case AllocationType::buffer:
        return debugManager.flags.UseKmdMigrationForBuffers.get() > 0;
    default:
        return false;
    }
}

bool DrmAllocation::setMemAdvise(Drm *drm, MemAdviseFlags flags) {
    bool success = true;
    auto currentFlags = this->getMemAdviseFlags();

    if (flags.cachedMemory != currentFlags.cachedMemory) {
        CachePolicy memType = flags.cachedMemory ? CachePolicy::writeBack : CachePolicy::uncached;
        setCachePolicy(memType);
    }

    auto ioctlHelper = drm->getIoctlHelper();
    if (flags.nonAtomic != currentFlags.nonAtomic) {
        for (auto bo : bufferObjects) {
            if (bo != nullptr) {
                success &= ioctlHelper->setVmBoAdvise(bo->peekHandle(), ioctlHelper->getAtomicAdvise(flags.nonAtomic), nullptr);
            }
        }
    }

    if (flags.devicePreferredLocation != currentFlags.devicePreferredLocation) {
        success &= setPreferredLocation(drm, flags.devicePreferredLocation ? PreferredLocation::device : PreferredLocation::clear);
    }

    if (flags.systemPreferredLocation != currentFlags.systemPreferredLocation) {
        success &= setPreferredLocation(drm, flags.systemPreferredLocation ? PreferredLocation::system : PreferredLocation::defaultLocation);
    }

    if (success) {
        this->setMemAdviseFlags(flags);
    }

    return success;
}

bool DrmAllocation::setAtomicAccess(Drm *drm, size_t size, AtomicAccessMode mode) {
    bool success = true;

    if (mode == AtomicAccessMode::host) {
        // Host mode not currently supported by KMD
        return success;
    }

    auto ioctlHelper = drm->getIoctlHelper();

    for (auto bo : bufferObjects) {
        if (bo != nullptr) {
            success &= ioctlHelper->setVmBoAdvise(bo->peekHandle(), ioctlHelper->getAtomicAccess(mode), nullptr);
        }
    }
    return success;
}

bool DrmAllocation::setMemPrefetch(Drm *drm, SubDeviceIdsVec &subDeviceIds) {
    UNRECOVERABLE_IF(subDeviceIds.size() == 0);

    bool success = true;

    if (numHandles > 1) {
        for (uint8_t handleId = 0u; handleId < numHandles; handleId++) {
            auto bo = this->getBOs()[handleId];
            auto subDeviceId = handleId;
            if (debugManager.flags.KMDSupportForCrossTileMigrationPolicy.get() > 0) {
                subDeviceId = subDeviceIds[handleId % subDeviceIds.size()];
            }
            for (auto vmHandleId : subDeviceIds) {
                success &= prefetchBO(bo, vmHandleId, subDeviceId);
            }
        }
    } else {
        auto bo = this->getBO();
        if (bo->isChunked()) {
            auto drm = bo->peekDrm();
            success = prefetchBOWithChunking(const_cast<Drm *>(drm));
        } else {
            success = prefetchBO(bo, subDeviceIds[0], subDeviceIds[0]);
        }
    }

    return success;
}

void DrmAllocation::registerMemoryToUnmap(void *pointer, size_t size, MemoryUnmapFunction unmapFunction) {
    this->memoryToUnmap.push_back({pointer, size, unmapFunction});
}

uint64_t DrmAllocation::getHandleAddressBase(uint32_t handleIndex) {
    return bufferObjects[handleIndex]->peekAddress();
}

size_t DrmAllocation::getHandleSize(uint32_t handleIndex) {
    return bufferObjects[handleIndex]->peekSize();
}

bool DrmAllocation::isPartialObjectMapping() const {
    auto bo = this->getBO();
    if (bo == nullptr) {
        return false;
    }
    const auto mappedSize = bo->getVirtualMappingSize();
    return bo->getPhysicalMemoryOffset() != 0u || (mappedSize != 0u && mappedSize != bo->peekSize());
}

} // namespace NEO
