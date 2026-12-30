/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver_simulated_hw.h"
#include "shared/source/device/device.h"
#include "shared/source/direct_submission/os_agnostic_direct_submission.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/os_interface/os_context.h"

#include <algorithm>
namespace NEO {

template <typename GfxFamily, typename Dispatcher>
OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::OsAgnosticDirectSubmission(const DirectSubmissionInputParams &inputParams)
    : DirectSubmissionHw<GfxFamily, Dispatcher>(inputParams) {
}

template <typename GfxFamily, typename Dispatcher>
OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::~OsAgnosticDirectSubmission() {
    if (this->ringStart) {
        this->stopRingBuffer(true);
    }
    this->deallocateResources();
}

template <typename GfxFamily, typename Dispatcher>
CommandStreamReceiverSimulatedHw<GfxFamily> &OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::getSimulatedCsr() {
    return static_cast<CommandStreamReceiverSimulatedHw<GfxFamily> &>(this->csr);
}

template <typename GfxFamily, typename Dispatcher>
TaskCountType *OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::getCompletionValuePointer() {
    return &this->completionFenceValue;
}

template <typename GfxFamily, typename Dispatcher>
void OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::ensureRingCompletion() {
    this->csr.pollForCompletion(false);
}

template <typename GfxFamily, typename Dispatcher>
bool OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::submit(uint64_t gpuAddress, size_t size, const ResidencyContainer *allocationsForResidency) {
    uploadRelaxedOrderingScheduler();

    if (size == 0u) {
        return true;
    }
    auto &csrSimulatedHw = getSimulatedCsr();
    auto ringBufferAllocation = this->ringCommandStream.getGraphicsAllocation();
    auto offset = static_cast<size_t>(ptrDiff(gpuAddress, ringBufferAllocation->getGpuAddress()));
    auto batchBuffer = ptrOffset(ringBufferAllocation->getUnderlyingBuffer(), offset);
    auto memoryBank = csrSimulatedHw.getMemoryBank(ringBufferAllocation);
    auto submittedSize = std::max(size, this->ringCommandStream.getUsed() - offset);

    csrSimulatedHw.submit(*ringBufferAllocation, gpuAddress, batchBuffer, submittedSize, memoryBank, MemoryConstants::pageSize64k, this->isAubWritingDirectSubmission());
    this->uploadedRingBufferAllocation = ringBufferAllocation;
    this->uploadedRingBufferOffset = this->ringCommandStream.getUsed();
    return true;
}

template <typename GfxFamily, typename Dispatcher>
void OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::unblockGpu() {
    DirectSubmissionHw<GfxFamily, Dispatcher>::unblockGpu();
    uploadRelaxedOrderingScheduler();
    if (!this->isAubWritingDirectSubmission()) {
        uploadPendingRingBufferSection();
    }
    this->csr.writeMemory(*this->semaphores, true, offsetof(RingSemaphoreData, queueWorkCount), sizeof(this->semaphoreData->queueWorkCount));
}

template <typename GfxFamily, typename Dispatcher>
void OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::handleResidency(const ResidencyContainer *allocationsForResidency) {
    if (allocationsForResidency) {
        uploadPendingRingBufferSection();
        getSimulatedCsr().resubmitInactiveHardwareContexts();
    }
}

template <typename GfxFamily, typename Dispatcher>
void OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::uploadPendingRingBufferSection() {
    auto ringBufferAllocation = this->ringCommandStream.getGraphicsAllocation();
    size_t sectionStartOffset = (ringBufferAllocation == this->uploadedRingBufferAllocation) ? this->uploadedRingBufferOffset : 0u;
    size_t sectionEndOffset = this->ringCommandStream.getUsed();
    uploadRingBufferSection(*ringBufferAllocation, sectionStartOffset, sectionEndOffset - sectionStartOffset);
    this->uploadedRingBufferAllocation = ringBufferAllocation;
    this->uploadedRingBufferOffset = sectionEndOffset;
}

template <typename GfxFamily, typename Dispatcher>
void OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::uploadRingBufferSection(GraphicsAllocation &ringBufferAllocation, size_t sectionOffset, size_t sectionSize) {
    if (sectionSize == 0u) {
        return;
    }
    this->csr.writeMemory(ringBufferAllocation, true, sectionOffset, sectionSize);
}

template <typename GfxFamily, typename Dispatcher>
void OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::uploadRelaxedOrderingScheduler() {
    if (!this->relaxedOrderingInitialized || this->relaxedOrderingSchedulerUploaded) {
        return;
    }
    this->csr.writeAllocationChunkToSimulation(*this->relaxedOrderingSchedulerAllocation, 0u, this->relaxedOrderingSchedulerAllocation->getUnderlyingBufferSize());
    this->relaxedOrderingSchedulerUploaded = true;
}

template <typename GfxFamily, typename Dispatcher>
void OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::handleSwitchRingBuffers() {
    if (this->ringStart && this->uploadedRingBufferAllocation != nullptr) {
        auto previousRingBufferUsableSize = this->getRingBufferUsableSize(*this->uploadedRingBufferAllocation);
        uploadRingBufferSection(*this->uploadedRingBufferAllocation, this->uploadedRingBufferOffset, previousRingBufferUsableSize - this->uploadedRingBufferOffset);
    }
    this->uploadedRingBufferAllocation = this->ringCommandStream.getGraphicsAllocation();
    this->uploadedRingBufferOffset = 0u;
}

template <typename GfxFamily, typename Dispatcher>
uint64_t OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::updateTagValue(bool requireMonitorFence) {
    return 0;
}

template <typename GfxFamily, typename Dispatcher>
bool OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::dispatchMonitorFenceRequired(bool requireMonitorFence) {
    return requireMonitorFence;
}

template <typename GfxFamily, typename Dispatcher>
bool OsAgnosticDirectSubmission<GfxFamily, Dispatcher>::isCompleted(uint32_t ringBufferIndex) {
    this->csr.downloadAllocation(*this->ringBuffers[ringBufferIndex].ringBuffer);
    return DirectSubmissionHw<GfxFamily, Dispatcher>::isCompleted(ringBufferIndex);
}

} // namespace NEO
