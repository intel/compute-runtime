/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/drm_memory_operations_handler_bind.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_memory_manager.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/os_context.h"

#include <algorithm>
#include <span>

namespace NEO {

namespace {
void markAlwaysResident(GraphicsAllocation &allocation, uint32_t contextId) {
    allocation.updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, contextId);
    if (auto parentAllocation = allocation.getParentAllocation()) {
        parentAllocation->updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, contextId);
    }
}
} // namespace

DrmMemoryOperationsHandlerBind::DrmMemoryOperationsHandlerBind(const RootDeviceEnvironment &rootDeviceEnvironment, uint32_t rootDeviceIndex)
    : DrmMemoryOperationsHandler(rootDeviceEnvironment, rootDeviceIndex) {
    setKeepDriverAllocationsResidentByDefault(true);
};

void DrmMemoryOperationsHandlerBind::setKeepDriverAllocationsResidentByDefault(bool keepResident) {
    this->keepDriverAllocationsResident = debugManager.flags.KeepDriverAllocationsResident.getIfNotDefault(keepResident);
}

DrmMemoryOperationsHandlerBind::~DrmMemoryOperationsHandlerBind() = default;

namespace {
bool isEngineInResidencyScope(const EngineControl &engine, const Device &device) {
    return (engine.osContext->getDeviceBitfield() & device.getDeviceBitfield()).any();
}
} // namespace

const EngineControlContainer &DrmMemoryOperationsHandlerBind::getEnginesForResidency(Device *device) const {
    // with per-context VMs every registered context has its own VM
    if (rootDeviceEnvironment.osInterface->getDriverModel()->as<Drm>()->isPerContextVMRequired()) {
        return rootDeviceEnvironment.executionEnvironment.memoryManager->getRegisteredEngines(rootDeviceIndex);
    }
    return device->getAllEngines();
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::makeResident(Device *device, std::span<GraphicsAllocation *> gfxAllocations, bool isDummyExecNeeded, const bool forcePagingFence) {
    MemoryOperationsStatus result = MemoryOperationsStatus::success;
    for (const auto &engine : getEnginesForResidency(device)) {
        if (!isEngineInResidencyScope(engine, *device)) {
            continue;
        }
        engine.commandStreamReceiver->initializeResources(device->getPreemptionMode());
        result = this->makeResidentWithinOsContext(engine.osContext, gfxAllocations, false, forcePagingFence, true);
        if (result != MemoryOperationsStatus::success) {
            break;
        }
    }
    return result;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::decompress(Device *device, GraphicsAllocation &gfxAllocation) {
    auto drmAllocation = static_cast<DrmAllocation *>(&gfxAllocation);
    auto &engines = device->getAllEngines();
    const auto drm = rootDeviceEnvironment.osInterface->getDriverModel()->as<Drm>();

    // The compression state is read and changed only under this lock, so concurrent callers decompress once.
    std::lock_guard<std::mutex> lock(mutex);
    if (!gfxAllocation.isCompressionEnabled()) {
        return MemoryOperationsStatus::success;
    }

    const uint64_t decompressPatIndex = drm->getDecompressPatIndex(*drmAllocation->getDefaultGmm());

    auto setDecompressOnBO = [&](BufferObject &bo, bool value) {
        bo.requireResourceDecompress(value);
        bo.setResourceDecompressPatIndex(value ? decompressPatIndex : CommonConstants::unsupportedPatIndex);
    };

    auto setDecompressOnBOs = [&](bool value) {
        if (drmAllocation->storageInfo.isChunked) {
            if (auto bo = drmAllocation->getBO()) {
                setDecompressOnBO(*bo, value);
            }
        } else {
            for (auto &bo : drmAllocation->getBOs()) {
                if (bo) {
                    setDecompressOnBO(*bo, value);
                }
            }
        }
    };

    const bool perContextVms = drm->isPerContextVMRequired();
    for (const auto &engine : engines) {
        auto osContext = engine.osContext;
        auto deviceBitfield = osContext->getDeviceBitfield();

        uint32_t devicesDone = 0u;
        for (uint32_t vmHandleId = 0u; devicesDone < deviceBitfield.count(); vmHandleId++) {
            if (not deviceBitfield.test(vmHandleId)) {
                continue;
            }
            devicesDone++;

            setDecompressOnBOs(true);

            int retVal = drmAllocation->bindBOs(osContext, vmHandleId, nullptr, true, true);

            setDecompressOnBOs(false);

            if (retVal) {
                return MemoryOperationsStatus::failed;
            }
        }

        if (not perContextVms) {
            break;
        }
    }
    gfxAllocation.getDefaultGmm()->applyAuxFlagsForBuffer(false);
    return MemoryOperationsStatus::success;
}

static bool isBoundInVm(BufferObject &bo, OsContext *osContext, uint32_t vmHandleId) {
    return bo.getBindInfo()[bo.getOsContextId(osContext)][vmHandleId];
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::changeVirtualMemoryAccess(DrmAllocation &drmAllocation, bool readOnly, bool accessDenied) {
    const bool previousReadOnly = drmAllocation.isVirtualMemoryReadOnly();
    const bool previousAccessDenied = drmAllocation.isGpuAccessDenied();
    std::lock_guard<std::mutex> lock(this->mutex);
    return rebindWithChangedAttributesLocked(
        drmAllocation,
        [&] { drmAllocation.setVirtualMemoryAccess(readOnly, accessDenied); },
        [&] { drmAllocation.setVirtualMemoryAccess(previousReadOnly, previousAccessDenied); });
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::changeBindingAttributes(DrmAllocation &drmAllocation, const std::function<bool()> &isAllocationInUse, const std::function<void()> &applyChange, const std::function<void()> &revertChange) {
    std::lock_guard<std::mutex> lock(this->mutex);
    if (isAllocationInUse()) {
        return MemoryOperationsStatus::inUse;
    }
    return rebindWithChangedAttributesLocked(drmAllocation, applyChange, revertChange);
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::rebindWithChangedAttributesLocked(DrmAllocation &drmAllocation, const std::function<void()> &applyChange, const std::function<void()> &revertChange) {
    struct ResidentVm {
        OsContext *osContext;
        uint32_t vmHandleId;
    };
    StackVec<ResidentVm, 8> residentVms;
    for (const auto &engine : this->rootDeviceEnvironment.executionEnvironment.memoryManager->getRegisteredEngines(this->rootDeviceIndex)) {
        auto osContext = engine.osContext;
        const bool alwaysResident = drmAllocation.isAlwaysResident(osContext->getContextId());
        const auto &deviceBitfield = osContext->getDeviceBitfield();
        for (uint32_t vmHandleId = 0u; vmHandleId < deviceBitfield.size(); vmHandleId++) {
            if (!deviceBitfield.test(vmHandleId)) {
                continue;
            }
            const auto bufferObjects = drmAllocation.getBOsForResidency(vmHandleId);
            if (alwaysResident || std::any_of(bufferObjects.begin(), bufferObjects.end(), [&](BufferObject *bo) { return isBoundInVm(*bo, osContext, vmHandleId); })) {
                residentVms.push_back({osContext, vmHandleId});
            }
        }
    }

    auto changeBindings = [&](bool bind) {
        bool success = true;
        for (const auto &residentVm : residentVms) {
            if (drmAllocation.makeBOsResident(residentVm.osContext, residentVm.vmHandleId, nullptr, bind, false) != 0) {
                success = false;
            }
        }
        return success;
    };

    // A VM binding keeps the attributes it was bound with, so the range is unbound before they change.
    if (!changeBindings(false)) {
        changeBindings(true);
        return MemoryOperationsStatus::failed;
    }
    applyChange();
    if (!changeBindings(true)) {
        changeBindings(false);
        revertChange();
        changeBindings(true);
        return MemoryOperationsStatus::failed;
    }
    return MemoryOperationsStatus::success;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::lock(Device *device, std::span<GraphicsAllocation *> gfxAllocations) {
    for (auto gfxAllocation = gfxAllocations.begin(); gfxAllocation != gfxAllocations.end(); gfxAllocation++) {
        (*gfxAllocation)->setLockedMemory(true);
    }
    return makeResident(device, gfxAllocations, false, false);
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::makeResidentWithinOsContext(OsContext *osContext, std::span<GraphicsAllocation *> gfxAllocations, bool evictable, const bool forcePagingFence, const bool acquireLock) {
    auto deviceBitfield = osContext->getDeviceBitfield();

    std::lock_guard<std::mutex> lock(mutex);
    auto devicesDone = 0u;
    for (auto drmIterator = 0u; devicesDone < deviceBitfield.count(); drmIterator++) {
        if (!deviceBitfield.test(drmIterator)) {
            continue;
        }
        devicesDone++;

        for (auto gfxAllocation = gfxAllocations.begin(); gfxAllocation != gfxAllocations.end(); gfxAllocation++) {
            auto drmAllocation = static_cast<DrmAllocation *>(*gfxAllocation);
            const auto bufferObjects = drmAllocation->getBOsForResidency(drmIterator);
            const bool allBound = std::all_of(bufferObjects.begin(), bufferObjects.end(), [&](BufferObject *bo) {
                return isBoundInVm(*bo, osContext, drmIterator);
            });

            if (!allBound) {
                for (auto bo : bufferObjects) {
                    bo->requireExplicitLockedMemory(drmAllocation->isLockedMemory());
                    bo->requireImmediateBinding(true);
                }

                int result = drmAllocation->makeBOsResident(osContext, drmIterator, nullptr, true, forcePagingFence);
                if (result) {
                    return MemoryOperationsStatus::outOfMemory;
                }
            }
            if (!evictable) {
                markAlwaysResident(*drmAllocation, osContext->getContextId());
            }
        }
    }

    if (evictable && this->keepDriverAllocationsResident) {
        for (auto gfxAllocation : gfxAllocations) {
            if (!isEvictableUnderMemoryPressure(*gfxAllocation)) {
                markAlwaysResident(*gfxAllocation, osContext->getContextId());
            }
        }
    }

    return MemoryOperationsStatus::success;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::evict(Device *device, GraphicsAllocation &gfxAllocation) {
    auto retVal = MemoryOperationsStatus::success;
    gfxAllocation.setLockedMemory(false);
    for (const auto &engine : getEnginesForResidency(device)) {
        if (!isEngineInResidencyScope(engine, *device)) {
            continue;
        }
        retVal = this->evictWithinOsContext(engine.osContext, gfxAllocation);
        if (retVal != MemoryOperationsStatus::success) {
            return retVal;
        }
    }
    return MemoryOperationsStatus::success;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::releaseExplicitResidency(Device *device, GraphicsAllocation &gfxAllocation) {
    // the always-resident mark is shared with indirect and creation residency, so an unbind faults in-flight work that relies on them
    return MemoryOperationsStatus::success;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::evictWithinOsContext(OsContext *osContext, GraphicsAllocation &gfxAllocation) {
    std::lock_guard<std::mutex> lock(mutex);
    int retVal = evictImpl(osContext, gfxAllocation, osContext->getDeviceBitfield());
    if (retVal) {
        return MemoryOperationsStatus::failed;
    }
    return MemoryOperationsStatus::success;
}

int DrmMemoryOperationsHandlerBind::evictImpl(OsContext *osContext, GraphicsAllocation &gfxAllocation, DeviceBitfield deviceBitfield) {
    auto drmAllocation = static_cast<DrmAllocation *>(&gfxAllocation);
    for (auto drmIterator = 0u; drmIterator < deviceBitfield.size(); drmIterator++) {
        if (deviceBitfield.test(drmIterator)) {
            int retVal = drmAllocation->makeBOsResident(osContext, drmIterator, nullptr, false, false);
            if (retVal) {
                return retVal;
            }
            for (auto bo : drmAllocation->getBOsForResidency(drmIterator)) {
                bo->requireImmediateBinding(false);
            }
        }
    }
    drmAllocation->updateResidencyTaskCount(GraphicsAllocation::objectNotResident, osContext->getContextId());

    return 0;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::isResident(Device *device, GraphicsAllocation &gfxAllocation) {
    std::lock_guard<std::mutex> lock(mutex);
    bool isResident = true;
    for (const auto &engine : getEnginesForResidency(device)) {
        if (!isEngineInResidencyScope(engine, *device)) {
            continue;
        }
        isResident &= gfxAllocation.isAlwaysResident(engine.osContext->getContextId());
    }

    if (isResident) {
        return MemoryOperationsStatus::success;
    }
    return MemoryOperationsStatus::memoryNotFound;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::mergeWithResidencyContainer(OsContext *osContext, ResidencyContainer &residencyContainer) {
    if (debugManager.flags.MakeEachAllocationResident.get() == 2) {
        auto memoryManager = static_cast<DrmMemoryManager *>(this->rootDeviceEnvironment.executionEnvironment.memoryManager.get());

        auto allocLock = memoryManager->acquireAllocLock();
        this->makeResidentWithinOsContext(osContext, std::span<GraphicsAllocation *>(memoryManager->getSysMemAllocs()), true, false, true);
        this->makeResidentWithinOsContext(osContext, std::span<GraphicsAllocation *>(memoryManager->getLocalMemAllocs(this->rootDeviceIndex)), true, false, true);
    }

    auto retVal = this->makeResidentWithinOsContext(osContext, std::span<GraphicsAllocation *>(residencyContainer), true, false, true);
    if (retVal != MemoryOperationsStatus::success) {
        return retVal;
    }

    return MemoryOperationsStatus::success;
}

std::unique_lock<std::mutex> DrmMemoryOperationsHandlerBind::lockHandlerIfUsed() {
    return std::unique_lock<std::mutex>(mutex);
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::evictUnusedAllocations(bool waitForCompletion, bool isLockNeeded) {
    auto memoryManager = static_cast<DrmMemoryManager *>(this->rootDeviceEnvironment.executionEnvironment.memoryManager.get());

    std::unique_lock<std::mutex> evictLock(mutex, std::defer_lock);
    if (isLockNeeded) {
        evictLock.lock();
    }

    auto allocLock = memoryManager->acquireAllocLock();

    for (const auto status : {
             this->evictUnusedAllocationsImpl(memoryManager->getSysMemAllocs(), waitForCompletion, true),
             this->evictUnusedAllocationsImpl(memoryManager->getLocalMemAllocs(this->rootDeviceIndex), waitForCompletion, true)}) {

        if (status == MemoryOperationsStatus::gpuHangDetectedDuringOperation) {
            return MemoryOperationsStatus::gpuHangDetectedDuringOperation;
        }
    }

    return MemoryOperationsStatus::success;
}

/**
 * @note CSR won't implicitly wait for residency of this allocation.
 * Caller must ensure that waitForAsyncResidency is called before submitting any command that uses this allocation.
 */
MemoryOperationsStatus DrmMemoryOperationsHandlerBind::makeResidentAsync(OsContext *osContext, GraphicsAllocation *gfxAllocation) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        gfxAllocation->updateResidencyTaskCount(GraphicsAllocation::objectAlwaysResident, osContext->getContextId());
    }

    auto deviceBitfield = osContext->getDeviceBitfield();
    auto devicesDone = 0u;
    for (auto drmIterator = 0u; devicesDone < deviceBitfield.count(); drmIterator++) {
        if (!deviceBitfield.test(drmIterator)) {
            continue;
        }
        devicesDone++;
        auto &drmAllocation = *static_cast<DrmAllocation *>(gfxAllocation);
        for (auto bo : drmAllocation.getBOsForResidency(drmIterator)) {
            bo->requireExplicitLockedMemory(drmAllocation.isLockedMemory());
            bo->requireImmediateBinding(true);
            bo->setAsyncPagingFenceRequired();
        }

        int result = drmAllocation.makeBOsResident(osContext, drmIterator, nullptr, true, false);
        if (result) {
            std::lock_guard<std::mutex> lock(mutex);
            gfxAllocation->updateResidencyTaskCount(GraphicsAllocation::objectNotResident, osContext->getContextId());
            return MemoryOperationsStatus::outOfMemory;
        }
    }
    return MemoryOperationsStatus::success;
}

MemoryOperationsStatus DrmMemoryOperationsHandlerBind::waitForAsyncResidency(OsContext *osContext, GraphicsAllocation *gfxAllocation) {
    auto deviceBitfield = osContext->getDeviceBitfield();
    auto devicesDone = 0u;
    for (auto drmIterator = 0u; devicesDone < deviceBitfield.count(); drmIterator++) {
        if (!deviceBitfield.test(drmIterator)) {
            continue;
        }
        devicesDone++;

        auto &drmAllocation = *static_cast<DrmAllocation *>(gfxAllocation);
        for (auto bo : drmAllocation.getBOsForResidency(drmIterator)) {
            UNRECOVERABLE_IF(!bo->isAsyncPagingFenceRequired());
            auto ret = bo->waitOnAsyncPagingFence(osContext, drmIterator);
            if (ret != 0) {
                return MemoryOperationsStatus::gpuHangDetectedDuringOperation;
            }
        }
    }
    return MemoryOperationsStatus::success;
}

} // namespace NEO
