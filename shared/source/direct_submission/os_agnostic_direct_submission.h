/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/direct_submission/direct_submission_hw.h"

namespace NEO {

template <typename GfxFamily>
class CommandStreamReceiverSimulatedHw;

template <typename GfxFamily, typename Dispatcher>
class OsAgnosticDirectSubmission : public DirectSubmissionHw<GfxFamily, Dispatcher> {
  public:
    OsAgnosticDirectSubmission(const DirectSubmissionInputParams &inputParams);

    ~OsAgnosticDirectSubmission() override;

  protected:
    bool submit(uint64_t gpuAddress, size_t size, const ResidencyContainer *allocationsForResidency) override;

    void handleResidency(const ResidencyContainer *allocationsForResidency) override;
    void ensureRingCompletion() override;
    void handleSwitchRingBuffers() override;
    uint64_t updateTagValue(bool requireMonitorFence) override;
    bool dispatchMonitorFenceRequired(bool requireMonitorFence) override;
    bool isCompleted(uint32_t ringBufferIndex) override;
    TaskCountType *getCompletionValuePointer() override;
    void unblockGpu() override;
    void uploadPendingRingBufferSection();
    void uploadRingBufferSection(GraphicsAllocation &ringBufferAllocation, size_t sectionOffset, size_t sectionSize);
    void uploadRelaxedOrderingScheduler();
    CommandStreamReceiverSimulatedHw<GfxFamily> &getSimulatedCsr();

    GraphicsAllocation *uploadedRingBufferAllocation = nullptr;
    size_t uploadedRingBufferOffset = 0u;
    bool relaxedOrderingSchedulerUploaded = false;
    TaskCountType completionFenceValue{};
};
} // namespace NEO
