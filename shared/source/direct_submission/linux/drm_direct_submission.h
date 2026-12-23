/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/direct_submission/direct_submission_hw.h"
#include "shared/source/os_interface/linux/drm_buffer_object.h"
#include "shared/source/os_interface/linux/drm_wrappers.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include <chrono>

namespace NEO {
class Drm;
class OsContextLinux;

template <typename GfxFamily, typename Dispatcher>
class DrmDirectSubmission : public DirectSubmissionHw<GfxFamily, Dispatcher> {
  public:
    using DirectSubmissionHw<GfxFamily, Dispatcher>::ringCommandStream;
    using DirectSubmissionHw<GfxFamily, Dispatcher>::switchRingBuffersAllocations;

    DrmDirectSubmission(const DirectSubmissionInputParams &inputParams);

    ~DrmDirectSubmission() override;

    TaskCountType *getCompletionValuePointer() override;

  protected:
    bool submit(uint64_t gpuAddress, size_t size, const ResidencyContainer *allocationsForResidency) override;

    void handleResidency(const ResidencyContainer *allocationsForResidency) override;
    void handleRingRestartForUllsLightResidency(const ResidencyContainer *allocationsForResidency) override;
    void handleResidencyContainerForUllsLightNewRingAllocation(ResidencyContainer *allocationsForResidency) override;
    void handleStopRingBuffer() override;

    void ensureRingCompletion() override;
    void handleSwitchRingBuffers() override;
    uint64_t updateTagValue(bool requireMonitorFence) override;
    OsContextLinux &getOsContextLinux() const;
    Drm &getDrm() const;
    bool isGpuHangDetected(std::chrono::high_resolution_clock::time_point &lastHangCheckTime);
    MOCKABLE_VIRTUAL std::chrono::steady_clock::time_point getCpuTimePoint();

    MOCKABLE_VIRTUAL void wait(TaskCountType taskCountToWait);

    TaskCountType completionFenceValue{};
    std::chrono::microseconds gpuHangCheckPeriod{CommonConstants::gpuHangCheckTimeInUS};

    static constexpr std::chrono::microseconds ullsLightTimeout{2'000'000};
    std::chrono::steady_clock::time_point lastUllsLightExecTimestamp{};
    int boHandleForExec = 0;
    bool completionFenceSupported = false;

    std::vector<BufferObject *> residency{};
    std::vector<ExecObject> execObjectsStorage{};
};
} // namespace NEO
