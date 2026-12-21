/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver_hw.h"
#include "shared/source/command_stream/csr_definitions.h"
#include "shared/source/os_interface/os_context.h"

namespace NEO {

template <typename GfxFamily>
SubmissionStatus CommandStreamReceiverHw<GfxFamily>::initializeDeviceWithFirstSubmission(Device &device) {
    if (this->primaryCsr || this->latestFlushedTaskCount > 0) {
        return SubmissionStatus::success;
    }

    auto status = flushTagUpdate();

    if (isTbxMode() && (status == SubmissionStatus::success)) {
        waitForCompletionWithTimeout({true, false, true, TimeoutControls::maxTimeout}, this->taskCount);
    }

    if (status == SubmissionStatus::success) {
        this->stateInitTaskCount = this->taskCount;
        this->stateInitPartitionCount = this->activePartitions;
        this->osContext->onFirstSubmission();
    }

    return status;
}

template <typename GfxFamily>
CompletionStamp CommandStreamReceiverHw<GfxFamily>::flushTaskHeapless(
    LinearStream &commandStream, size_t commandStreamStart,
    const IndirectHeap *dsh, const IndirectHeap *ioh, const IndirectHeap *ssh,
    TaskCountType taskLevel, DispatchFlags &dispatchFlags, Device &device) {

    UNRECOVERABLE_IF(true);
    return {};
}

template <typename GfxFamily>
CompletionStamp CommandStreamReceiverHw<GfxFamily>::flushImmediateTaskHeapless(LinearStream &immediateCommandStream, size_t immediateCommandStreamStart,
                                                                               ImmediateDispatchFlags &dispatchFlags, Device &device) {
    UNRECOVERABLE_IF(true);
    return {};
}

template <typename GfxFamily>
void CommandStreamReceiverHw<GfxFamily>::handleImmediateFlushStatelessAllocationsResidency(size_t csrEstimatedSize,
                                                                                           LinearStream &csrStream,
                                                                                           Device &device) {
    UNRECOVERABLE_IF(true);
}

template <typename GfxFamily>
SubmissionStatus CommandStreamReceiverHw<GfxFamily>::programHeaplessProlog(Device &device) {
    UNRECOVERABLE_IF(true);
    return SubmissionStatus::unsupported;
}

template <typename GfxFamily>
void CommandStreamReceiverHw<GfxFamily>::programComputeModeHeapless(Device &device, LinearStream &commandStream) {
    UNRECOVERABLE_IF(true);
}

template <typename GfxFamily>
void CommandStreamReceiverHw<GfxFamily>::programHeaplessStateProlog(Device &device, LinearStream &commandStream) {
    UNRECOVERABLE_IF(true);
}

template <typename GfxFamily>
bool CommandStreamReceiverHw<GfxFamily>::isHeaplessStatePrologRequiredForContext() const {
    UNRECOVERABLE_IF(true);
    return false;
}

template <typename GfxFamily>
size_t CommandStreamReceiverHw<GfxFamily>::getCmdSizeForHeaplessPrologue(Device &device) const {
    UNRECOVERABLE_IF(true);
    return 0;
}

template <typename GfxFamily>
void CommandStreamReceiverHw<GfxFamily>::handleAllocationsResidencyForFlushTaskHeapless(const IndirectHeap *dsh, const IndirectHeap *ioh,
                                                                                        const IndirectHeap *ssh, Device &device) {
    UNRECOVERABLE_IF(true);
}

template <typename GfxFamily>
void CommandStreamReceiverHw<GfxFamily>::handleAllocationsResidencyForHeaplessProlog(LinearStream &linearStream, Device &device) {
    UNRECOVERABLE_IF(true);
}

template <typename GfxFamily>
inline size_t CommandStreamReceiverHw<GfxFamily>::getRequiredCmdStreamHeaplessSize(const DispatchFlags &dispatchFlags, Device &device) {
    UNRECOVERABLE_IF(true);
    return 0u;
}

template <typename GfxFamily>
inline size_t CommandStreamReceiverHw<GfxFamily>::getRequiredCmdStreamHeaplessSizeAligned(const DispatchFlags &dispatchFlags, Device &device) {
    UNRECOVERABLE_IF(true);
    return 0u;
}

} // namespace NEO
