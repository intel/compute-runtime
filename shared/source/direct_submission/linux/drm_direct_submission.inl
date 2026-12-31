/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/implicit_scaling.h"
#include "shared/source/command_stream/linear_stream.h"
#include "shared/source/command_stream/tag_allocation_layout.h"
#include "shared/source/device/device.h"
#include "shared/source/direct_submission/linux/drm_direct_submission.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_memory_manager.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/drm_wrappers.h"
#include "shared/source/os_interface/linux/ioctl_helper.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/os_interface/linux/sys_calls.h"
#include "shared/source/utilities/wait_util.h"

#include <iostream>
#include <memory>

namespace NEO {

template <typename GfxFamily, typename Dispatcher>
DrmDirectSubmission<GfxFamily, Dispatcher>::DrmDirectSubmission(const DirectSubmissionInputParams &inputParams)
    : DirectSubmissionHw<GfxFamily, Dispatcher>(inputParams) {
    this->execObjectsStorage.resize(1u);

    this->completionFenceValue = debugManager.flags.OverrideUserFenceStartValue.getIfNotDefault<TaskCountType>(inputParams.initialCompletionFenceValue);

    const auto &subDevices = this->osContext.getDeviceBitfield();
    if (Dispatcher::isMultiTileSynchronizationSupported() && ImplicitScalingHelper::isImplicitScalingEnabled(subDevices, true)) {
        this->activeTiles = static_cast<uint32_t>(subDevices.count());
    }
    this->partitionedMode = this->activeTiles > 1u;
    this->partitionConfigSet = !this->partitionedMode;

    auto &drm = getDrm();
    drm.setDirectSubmissionActive(true);

    if (!drm.isVmBindAvailable()) {
        static_cast<DrmMemoryManager *>(this->memoryManager)->disableForcePin();
    }

    const bool usePciBarrier = debugManager.flags.DirectSubmissionPCIBarrier.getIfNotDefault<bool>(!this->hwInfo->capabilityTable.isIntegratedDevice);
    if (usePciBarrier) {
        auto ptr = static_cast<uint32_t *>(drm.getIoctlHelper()->pciBarrierMmap());
        if (ptr != MAP_FAILED) {
            this->pciBarrierPtr = ptr;
        }
    }
    PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stderr, "Using PCI barrier ptr: %p\n", this->pciBarrierPtr);

    if (this->partitionedMode) {
        this->workPartitionAllocation = inputParams.workPartitionAllocation;
        UNRECOVERABLE_IF(this->workPartitionAllocation == nullptr);
    }

    this->completionFenceSupported = drm.completionFenceSupport();
    if ((this->miMemFenceRequired || this->completionFenceSupported) && debugManager.flags.PrintCompletionFenceUsage.get()) {
        std::cout << "Completion fence for DirectSubmission:"
                  << " GPU address: " << std::hex << (this->completionFenceAllocation->getGpuAddress() + TagAllocationLayout::completionFenceOffset)
                  << ", CPU address: " << (castToUint64(this->completionFenceAllocation->getUnderlyingBuffer()) + TagAllocationLayout::completionFenceOffset)
                  << std::dec << std::endl;
    }
}

template <typename GfxFamily, typename Dispatcher>
OsContextLinux &DrmDirectSubmission<GfxFamily, Dispatcher>::getOsContextLinux() const {
    return static_cast<OsContextLinux &>(this->osContext);
}

template <typename GfxFamily, typename Dispatcher>
Drm &DrmDirectSubmission<GfxFamily, Dispatcher>::getDrm() const {
    return getOsContextLinux().getDrm();
}

template <typename GfxFamily, typename Dispatcher>
inline DrmDirectSubmission<GfxFamily, Dispatcher>::~DrmDirectSubmission() {
    if (this->ringStart) {
        this->stopRingBuffer(true);
    }
    this->tagAddress = nullptr;
    if (this->completionFenceSupported) {
        auto completionFenceCpuAddress = castToUint64(this->completionFenceAllocation->getUnderlyingBuffer()) + TagAllocationLayout::completionFenceOffset;
        getDrm().waitOnUserFences(getOsContextLinux(), completionFenceCpuAddress, this->completionFenceValue, this->activeTiles, -1, this->immWritePostSyncOffset, false, NEO::InterruptId::notUsed, nullptr);
    }
    this->deallocateResources();
    if (this->pciBarrierPtr) {
        SysCalls::munmap(this->pciBarrierPtr, MemoryConstants::pageSize);
    }
}

template <typename GfxFamily, typename Dispatcher>
TaskCountType *DrmDirectSubmission<GfxFamily, Dispatcher>::getCompletionValuePointer() {
    if (this->completionFenceSupported) {
        return &this->completionFenceValue;
    }
    return DirectSubmissionHw<GfxFamily, Dispatcher>::getCompletionValuePointer();
}

template <typename GfxFamily, typename Dispatcher>
void DrmDirectSubmission<GfxFamily, Dispatcher>::ensureRingCompletion() {
    if (this->tagAddress) {
        this->wait(static_cast<TaskCountType>(this->ringTagValue));
    }
}

template <typename GfxFamily, typename Dispatcher>
bool DrmDirectSubmission<GfxFamily, Dispatcher>::submit(uint64_t gpuAddress, size_t size, const ResidencyContainer *allocationsForResidency) {
    auto bb = static_cast<DrmAllocation *>(this->ringCommandStream.getGraphicsAllocation())->getBO();

    auto &osContextLinux = getOsContextLinux();
    const auto execFlags = osContextLinux.getEngineFlag() | getDrm().getIoctlHelper()->getDrmParamValue(DrmParam::execNoReloc);
    const auto &drmContextIds = osContextLinux.getDrmContextIds();
    const auto &deviceBitfield = osContextLinux.getDeviceBitfield();

    // Each ring start is an execbuf. Without VM_BIND, only this execbuf binds evicted BOs again.
    ResidencyContainer fullResidency;
    if (allocationsForResidency) {
        fullResidency = *allocationsForResidency;
        static_cast<DrmMemoryOperationsHandler *>(this->memoryOperationHandler)->appendMissingResidency(fullResidency);
        allocationsForResidency = &fullResidency;
    }

    if (!allocationsForResidency) {
        this->handleResidency(nullptr);
    } else {
        this->lastUllsLightExecTimestamp = std::chrono::steady_clock::now();
        this->boHandleForExec = bb->peekHandle();
    }

    const auto offset = ptrDiff(gpuAddress, this->ringCommandStream.getGraphicsAllocation()->getGpuAddress());
    const auto residencyCount = allocationsForResidency ? allocationsForResidency->size() : 0u;

    TaskCountType completionValue = 0u;
    uint64_t completionFenceGpuAddress = 0u;
    if (this->completionFenceSupported) {
        completionValue = completionFenceValue + 1;
        completionFenceGpuAddress = this->completionFenceAllocation->getGpuAddress() + TagAllocationLayout::completionFenceOffset;
    }

    bool ret = true;
    uint32_t drmContextId = 0u;
    for (auto tile = 0u; tile < deviceBitfield.size(); tile++) {
        if (!deviceBitfield.test(tile)) {
            continue;
        }
        for (size_t i = 0; i < residencyCount; i++) {
            static_cast<DrmAllocation *>((*allocationsForResidency)[i])->makeBOsResident(&this->osContext, tile, &this->residency, false, false);
        }

        const auto requiredSize = this->residency.size() + 1;
        if (requiredSize > this->execObjectsStorage.size()) {
            this->execObjectsStorage.resize(requiredSize);
        }

        const auto errorCode = bb->exec(static_cast<uint32_t>(residencyCount),
                                        offset,
                                        execFlags,
                                        false,
                                        &this->osContext,
                                        tile,
                                        drmContextIds[drmContextId],
                                        this->residency.data(),
                                        this->residency.size(),
                                        this->execObjectsStorage.data(),
                                        completionFenceGpuAddress,
                                        completionValue);
        if (errorCode != 0) {
            this->dispatchStatus = Drm::getSubmissionStatusFromReturnCode(errorCode);
            ret = false;
            break;
        }
        drmContextId++;
        if (completionFenceGpuAddress) {
            completionFenceGpuAddress += this->immWritePostSyncOffset;
        }
    }

    this->residency.clear();

    if (this->completionFenceSupported && ret) {
        completionFenceValue++;
    }

    return ret;
}

template <typename GfxFamily, typename Dispatcher>
void DrmDirectSubmission<GfxFamily, Dispatcher>::handleResidency(const ResidencyContainer *allocationsForResidency) {
    getOsContextLinux().waitForPagingFence();
}

template <typename GfxFamily, typename Dispatcher>
void DrmDirectSubmission<GfxFamily, Dispatcher>::handleRingRestartForUllsLightResidency(const ResidencyContainer *allocationsForResidency) {
    if (allocationsForResidency) {
        auto restartNeeded = (static_cast<DrmMemoryOperationsHandler *>(this->memoryOperationHandler)->obtainAndResetNewResourcesSinceLastRingSubmit() ||
                              std::chrono::duration_cast<std::chrono::microseconds>(this->getCpuTimePoint() - this->lastUllsLightExecTimestamp) > ullsLightTimeout);
        if (restartNeeded) {
            this->stopRingBuffer(false);
        }
    }
}

template <typename GfxFamily, typename Dispatcher>
inline void DrmDirectSubmission<GfxFamily, Dispatcher>::handleResidencyContainerForUllsLightNewRingAllocation(ResidencyContainer *allocationsForResidency) {
    if (allocationsForResidency) {
        allocationsForResidency->clear();
        static_cast<DrmMemoryOperationsHandler *>(this->memoryOperationHandler)->mergeWithResidencyContainer(&this->osContext, *allocationsForResidency);
    }
}

template <typename GfxFamily, typename Dispatcher>
void DrmDirectSubmission<GfxFamily, Dispatcher>::handleStopRingBuffer() {
    this->ringTagValue++;
}

template <typename GfxFamily, typename Dispatcher>
void DrmDirectSubmission<GfxFamily, Dispatcher>::handleSwitchRingBuffers() {
    if (this->ringStart) {
        this->ringTagValue++;
    }

    bool updateCompletionFences = true;
    if (debugManager.flags.EnableRingSwitchTagUpdateWa.get() != -1) {
        updateCompletionFences = !debugManager.flags.EnableRingSwitchTagUpdateWa.get() || this->ringStart;
    }

    if (updateCompletionFences) {
        this->ringBuffers[this->previousRingBuffer].completionFence = this->ringTagValue;
    }
}

template <typename GfxFamily, typename Dispatcher>
uint64_t DrmDirectSubmission<GfxFamily, Dispatcher>::updateTagValue(bool requireMonitorFence) {
    return boHandleForExec;
}

template <typename GfxFamily, typename Dispatcher>
void DrmDirectSubmission<GfxFamily, Dispatcher>::wait(TaskCountType taskCountToWait) {
    auto lastHangCheckTime = std::chrono::high_resolution_clock::now();
    auto waitStartTime = lastHangCheckTime;
    auto pollAddress = this->tagAddress;
    for (uint32_t i = 0; i < this->activeTiles; i++) {
        while (!WaitUtils::waitFunction(pollAddress, taskCountToWait, std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - waitStartTime).count()) &&
               !isGpuHangDetected(lastHangCheckTime)) {
        }
        pollAddress = ptrOffset(pollAddress, this->immWritePostSyncOffset);
    }
}

template <typename GfxFamily, typename Dispatcher>
std::chrono::steady_clock::time_point DrmDirectSubmission<GfxFamily, Dispatcher>::getCpuTimePoint() {
    return std::chrono::steady_clock::now();
}

template <typename GfxFamily, typename Dispatcher>
bool DrmDirectSubmission<GfxFamily, Dispatcher>::isGpuHangDetected(std::chrono::high_resolution_clock::time_point &lastHangCheckTime) {
    if (!this->detectGpuHang) {
        return false;
    }

    const auto currentTime = std::chrono::high_resolution_clock::now();
    if (std::chrono::duration_cast<std::chrono::microseconds>(currentTime - lastHangCheckTime) < gpuHangCheckPeriod) {
        return false;
    }
    lastHangCheckTime = currentTime;
    return getDrm().isGpuHangDetected(this->osContext);
}

} // namespace NEO
