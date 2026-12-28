/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/direct_submission/direct_submission_hw.h"
#include "shared/source/os_interface/windows/windows_defs.h"

struct COMMAND_BUFFER_HEADER_REC; // NOLINT(readability-identifier-naming), forward declaration from sharedata_wrapper.h
typedef struct COMMAND_BUFFER_HEADER_REC COMMAND_BUFFER_HEADER;

namespace NEO {

class OsContextWin;
class Wddm;

template <typename GfxFamily, typename Dispatcher>
class WddmDirectSubmission : public DirectSubmissionHw<GfxFamily, Dispatcher> {
  public:
    WddmDirectSubmission(const DirectSubmissionInputParams &inputParams);

    ~WddmDirectSubmission() override;

    void flushMonitorFence(bool notifyKmd) override;
    bool tryFlushMonitorFence(bool notifyKmd) override;
    void unblockPagingFenceSemaphore(uint64_t pagingFenceValue) override;

  protected:
    bool flushMonitorFenceImpl(bool notifyKmd, bool allowBlocking);
    bool allocateOsResources() override;
    bool submit(uint64_t gpuAddress, size_t size, const ResidencyContainer *allocationsForResidency) override;

    void handleResidency(const ResidencyContainer *allocationsForResidency) override;
    void ensureRingCompletion() override;
    void handleSwitchRingBuffers() override;
    void handleStopRingBuffer() override;
    uint64_t updateTagValue(bool requireMonitorFence) override;
    bool dispatchMonitorFenceRequired(bool requireMonitorFence) override;
    uint64_t updateTagValueImpl();
    void updateTagValueImplForSwitchRingBuffer(uint32_t completionBufferIndex);
    TagData getTagAddressValue() override;
    bool isGlobalFenceResidentAtInit() const override { return false; }
    void dispatchStopRingBufferSection() override;
    size_t dispatchStopRingBufferSectionSize() override;

    OsContextWin *const osContextWin;
    Wddm *const wddm;
    std::unique_ptr<COMMAND_BUFFER_HEADER> commandBufferHeader;
    MonitoredFence ringFence;
};
} // namespace NEO
