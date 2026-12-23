/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/direct_submission/windows/wddm_direct_submission.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/os_interface/windows/os_context_win.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"
#include "shared/source/os_interface/windows/wddm/wddm_interface.h"
#include "shared/source/os_interface/windows/wddm/wddm_residency_logger.h"
#include "shared/source/os_interface/windows/wddm_memory_operations_handler.h"

namespace NEO {

// Initialize COMMAND_BUFFER_HEADER         Type PatchList  Streamer Perf Tag
DECLARE_COMMAND_BUFFER(CommandBufferHeader, UMD_OCL, FALSE, FALSE, PERFTAG_OCL);

template <typename GfxFamily, typename Dispatcher>
WddmDirectSubmission<GfxFamily, Dispatcher>::WddmDirectSubmission(const DirectSubmissionInputParams &inputParams)
    : DirectSubmissionHw<GfxFamily, Dispatcher>(inputParams),
      osContextWin(static_cast<OsContextWin *>(&inputParams.osContext)),
      wddm(osContextWin->getWddm()),
      commandBufferHeader(std::make_unique<COMMAND_BUFFER_HEADER_REC>(CommandBufferHeader)) {
    commandBufferHeader->RequiresCoherency = false;
    commandBufferHeader->UmdRequestedSliceState = 0;
    commandBufferHeader->UmdRequestedSubsliceCount = 0;
    commandBufferHeader->UmdRequestedEUCount = wddm->getRequestedEUCount();
    commandBufferHeader->NeedsMidBatchPreEmptionSupport = true;
    perfLogResidencyVariadicLog(wddm->getResidencyLogger(), "Starting Wddm ULLS. Placement ring buffer: %d semaphore %d\n",
                                debugManager.flags.DirectSubmissionBufferPlacement.get(),
                                debugManager.flags.DirectSubmissionSemaphorePlacement.get());

    UNRECOVERABLE_IF(!this->completionFenceAllocation);
}

template <typename GfxFamily, typename Dispatcher>
WddmDirectSubmission<GfxFamily, Dispatcher>::~WddmDirectSubmission() {
    perfLogResidencyVariadicLog(wddm->getResidencyLogger(), "Stopping Wddm ULLS\n");
    if (this->ringStart) {
        this->stopRingBuffer(true);
    }
    this->deallocateResources();
    wddm->getWddmInterface()->destroyMonitorFence(ringFence);
}

template <typename GfxFamily, typename Dispatcher>
inline void WddmDirectSubmission<GfxFamily, Dispatcher>::flushMonitorFence(bool notifyKmd) {
    this->flushMonitorFenceImpl(notifyKmd, true);
}

template <typename GfxFamily, typename Dispatcher>
bool WddmDirectSubmission<GfxFamily, Dispatcher>::tryFlushMonitorFence(bool notifyKmd) {
    return this->flushMonitorFenceImpl(notifyKmd, false);
}

template <typename GfxFamily, typename Dispatcher>
bool WddmDirectSubmission<GfxFamily, Dispatcher>::flushMonitorFenceImpl(bool notifyKmd, bool allowBlocking) {
    auto needStart = !this->ringStart;

    size_t requiredMinimalSize = this->getSizeSemaphoreSection(false) +
                                 Dispatcher::getSizeMonitorFence(this->rootDeviceEnvironment) +
                                 this->getSizeNewResourceHandler() +
                                 this->getSizeSwitchRingBufferSection() +
                                 this->getSizeEnd(false);
    // Each of these may wait on the CPU; outside the hardware mode (e.g. TBX) every submission also handles residency.
    if (!allowBlocking && (!this->csr.isHardwareMode() || needStart || this->relaxedOrderingSchedulerRequired || (this->ringCommandStream.getAvailableSpace() < requiredMinimalSize))) {
        return false;
    }
    const bool ringBufferAvailable = this->ensureRingBufferSpace(requiredMinimalSize, nullptr);
    UNRECOVERABLE_IF(!ringBufferAvailable);

    auto startVA = this->ringCommandStream.getCurrentGpuAddressPosition();

    this->handleNewResourcesSubmission();
    this->programMonitorFence(this->getTagAddressValue(), notifyKmd);

    this->dispatchSemaphoreSection(this->currentQueueWorkCount + 1);
    this->submitCommandBufferToGpu(needStart, startVA, requiredMinimalSize, allowBlocking, nullptr);
    this->currentQueueWorkCount++;

    this->updateTagValueImpl();
    return true;
}

template <typename GfxFamily, typename Dispatcher>
void WddmDirectSubmission<GfxFamily, Dispatcher>::ensureRingCompletion() {
    // At process termination the direct submission controller thread, which normally signals this semaphore, is already terminated.
    if (this->wddm->isShutdownInProgress()) {
        unblockPagingFenceSemaphore(this->wddm->getCurrentPagingFenceValue());
    }
    wddm->waitFromCpu(ringFence.lastSubmittedFence, ringFence, false);
}

template <typename GfxFamily, typename Dispatcher>
bool WddmDirectSubmission<GfxFamily, Dispatcher>::allocateOsResources() {
    bool ret = wddm->getWddmInterface()->createFenceForDirectSubmission(ringFence, *this->osContextWin);
    perfLogResidencyVariadicLog(wddm->getResidencyLogger(), "ULLS resource allocation finished with: %d\n", ret);

    DirectSubmissionHw<GfxFamily, Dispatcher>::allocateOsResources();

    return ret;
}

template <typename GfxFamily, typename Dispatcher>
bool WddmDirectSubmission<GfxFamily, Dispatcher>::submit(uint64_t gpuAddress, size_t size, const ResidencyContainer *allocationsForResidency) {
    perfLogResidencyVariadicLog(wddm->getResidencyLogger(), "ULLS Submit to GPU\n");

    WddmSubmitArguments submitArgs = {};
    submitArgs.contextHandle = osContextWin->getWddmContextHandle();
    submitArgs.hwQueueHandle = osContextWin->getHwQueue().handle;
    submitArgs.monitorFence = &ringFence;
    submitArgs.physicalAdapterIndex = osContextWin->getPhysicalAdapterIndex();

    return wddm->submit(gpuAddress, size, commandBufferHeader.get(), submitArgs);
}

template <typename GfxFamily, typename Dispatcher>
void WddmDirectSubmission<GfxFamily, Dispatcher>::handleResidency(const ResidencyContainer *allocationsForResidency) {
    wddm->waitOnPagingFenceFromCpu(this->lastSubmittedThrottle == QueueThrottle::LOW);
    perfLogResidencyVariadicLog(wddm->getResidencyLogger(), "ULLS residency wait exit\n");
}

template <typename GfxFamily, typename Dispatcher>
void WddmDirectSubmission<GfxFamily, Dispatcher>::handleStopRingBuffer() {
    updateTagValueImplForSwitchRingBuffer(this->currentRingBuffer);
    updateTagValueImpl();
}

template <typename GfxFamily, typename Dispatcher>
void WddmDirectSubmission<GfxFamily, Dispatcher>::handleSwitchRingBuffers() {
    updateTagValueImplForSwitchRingBuffer(this->previousRingBuffer);
}

template <typename GfxFamily, typename Dispatcher>
uint64_t WddmDirectSubmission<GfxFamily, Dispatcher>::updateTagValue(bool requireMonitorFence) {
    if (this->detectGpuHang) {
        bool osHang = wddm->isGpuHangDetected(*osContextWin);
        bool ringHang = *ringFence.cpuAddress == Wddm::gpuHangIndication;

        if (osHang || ringHang) {
            wddm->getDeviceState();
            return DirectSubmissionHw<GfxFamily, Dispatcher>::updateTagValueFail;
        }
    }

    if (requireMonitorFence) {
        return this->updateTagValueImpl();
    }
    return osContextWin->getMonitoredFence().currentFenceValue;
}

template <typename GfxFamily, typename Dispatcher>
bool WddmDirectSubmission<GfxFamily, Dispatcher>::dispatchMonitorFenceRequired(bool requireMonitorFence) {
    return requireMonitorFence;
}

template <typename GfxFamily, typename Dispatcher>
uint64_t WddmDirectSubmission<GfxFamily, Dispatcher>::updateTagValueImpl() {
    MonitoredFence &currentFence = osContextWin->getMonitoredFence();

    currentFence.lastSubmittedFence = currentFence.currentFenceValue;
    currentFence.currentFenceValue++;

    return currentFence.lastSubmittedFence;
}

template <typename GfxFamily, typename Dispatcher>
void WddmDirectSubmission<GfxFamily, Dispatcher>::updateTagValueImplForSwitchRingBuffer(uint32_t completionBufferIndex) {
    this->ringTagValue++;
    this->ringBuffers[completionBufferIndex].completionFence = this->ringTagValue;
}

template <typename GfxFamily, typename Dispatcher>
TagData WddmDirectSubmission<GfxFamily, Dispatcher>::getTagAddressValue() {
    const MonitoredFence &currentFence = osContextWin->getMonitoredFence();
    return {wddm->getRootDeviceEnvironment().getGmmHelper()->canonize(currentFence.gpuAddress), currentFence.currentFenceValue};
}

template <typename GfxFamily, typename Dispatcher>
void WddmDirectSubmission<GfxFamily, Dispatcher>::dispatchStopRingBufferSection() {
    this->programMonitorFence(this->getRingTagData(), false);
    DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchStopRingBufferSection();
}

template <typename GfxFamily, typename Dispatcher>
size_t WddmDirectSubmission<GfxFamily, Dispatcher>::dispatchStopRingBufferSectionSize() {
    return Dispatcher::getSizeMonitorFence(this->rootDeviceEnvironment) + DirectSubmissionHw<GfxFamily, Dispatcher>::dispatchStopRingBufferSectionSize();
}

/**
 * @brief Unblocks pipeline by waiting for paging fence value and signals semaphore with latest value.
 * Signals semaphore with latest fence value instead of passed one to unblock immediately subsequent semaphores.
 *
 * @param[in] pagingFenceValue paging fence submitted from user thread to wait for.
 */
template <typename GfxFamily, typename Dispatcher>
inline void WddmDirectSubmission<GfxFamily, Dispatcher>::unblockPagingFenceSemaphore(uint64_t pagingFenceValue) {
    this->wddm->waitOnPagingFenceFromCpu(pagingFenceValue, true);

    typename DirectSubmissionHw<GfxFamily, Dispatcher>::SemaphoreFenceHelper fence(*this);
    this->semaphoreData->pagingFenceCounter = static_cast<uint32_t>(*this->wddm->getPagingFenceAddress());
}

} // namespace NEO
