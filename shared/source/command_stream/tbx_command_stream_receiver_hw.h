/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/command_stream/command_stream_receiver_simulated_hw.h"
#include "shared/source/command_stream/tbx_command_stream_receiver.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include <array>
#include <atomic>
#include <set>

namespace NEO {

class AubCenter;
class AubSubCaptureManager;
class CpuPageFaultManager;

template <typename GfxFamily>
class TbxCommandStreamReceiverHw : public CommandStreamReceiverSimulatedHw<GfxFamily> {
  protected:
    typedef CommandStreamReceiverSimulatedHw<GfxFamily> BaseClass;
    using BaseClass::forceSkipResourceCleanupRequired;
    using BaseClass::getParametersForMemory;
    using BaseClass::osContext;
    using BaseClass::pollForCompletion;

    uint32_t getMaskAndValueForPollForCompletion() const;
    bool getpollNotEqualValueForPollForCompletion() const;
    void flushSubmissionsAndDownloadAllocations(TaskCountType taskCount, bool skipAllocationsDownload);
    MOCKABLE_VIRTUAL uint64_t getNonBlockingDownloadTimeoutMs() const {
        return 2000; // 2s
    }

    bool isAllocTbxFaultable(GraphicsAllocation *gfxAlloc);
    static bool isNonSvmHostPtrAllocation(const GraphicsAllocation &gfxAllocation);
    bool isAllocationModifiedByHost(GraphicsAllocation &gfxAllocation);
    bool shareAllocationMemoryWithSimulator(GraphicsAllocation &gfxAllocation);
    void writeAllocationWithAubManager(GraphicsAllocation &gfxAllocation, bool isChunkCopy, uint64_t gpuVaChunkOffset, size_t chunkSize);
    void registerAllocationWithTbxFaultMngrIfTbxFaultable(GraphicsAllocation *gfxAllocation, void *cpuAddress, size_t size);
    void allowCPUMemoryAccessIfTbxFaultable(GraphicsAllocation *gfxAllocation, void *cpuAddress, size_t size);
    void protectCPUMemoryAccessIfTbxFaultable(GraphicsAllocation *gfxAllocation, void *cpuAddress, size_t size);
    void protectCPUMemoryFromWritesIfTbxFaultable(GraphicsAllocation *gfxAllocation, void *cpuAddress, size_t size);
    void executeDownloadAllocations(TaskCountType taskCountToWait);
    void downloadSubmittedAllocationsWithoutRetiring(TaskCountType taskCount);
    TaskCountType peekCompletedTaskCount() const;
    TaskCountType getCompletedTaskCountFromTags(const volatile TagAddressType *tags) const;
    TaskCountType readCompletedTaskCountFromSimulator();
    TaskCountType waitForCompletionOfTaskCount(TaskCountType taskCountToWait);

  public:
    using BaseClass::waitForTaskCountWithKmdNotifyFallback;
    using CommandStreamReceiverSimulatedCommonHw<GfxFamily>::aubManager;
    using CommandStreamReceiverSimulatedCommonHw<GfxFamily>::hardwareContextController;
    using CommandStreamReceiverSimulatedCommonHw<GfxFamily>::engineInfo;
    using CommandStreamReceiverSimulatedCommonHw<GfxFamily>::peekExecutionEnvironment;
    using CommandStreamReceiverSimulatedCommonHw<GfxFamily>::writeMemory;

    SubmissionStatus flush(BatchBuffer &batchBuffer, ResidencyContainer &allocationsForResidency) override;

    WaitStatus waitForTaskCountWithKmdNotifyFallback(TaskCountType taskCountToWait, FlushStamp flushStampToWait, bool useQuickKmdSleep, QueueThrottle throttle) override;
    WaitStatus waitForCompletionWithTimeout(const WaitParams &params, TaskCountType taskCountToWait) override;
    void downloadAllocations(bool blockingWait, TaskCountType taskCount) override;
    void resubmitStarvedHardwareContexts();
    MOCKABLE_VIRTUAL uint64_t getStarvedHardwareContextsResubmitIntervalNs() const { return starvedHardwareContextsResubmitIntervalNs; }
    void downloadAllocationChunkTbx(GraphicsAllocation &gfxAllocation, uint64_t chunkOffset, size_t chunkSize);
    void removeDownloadAllocation(GraphicsAllocation *alloc) override;
    bool isTaskCountCompletedByDevice(TaskCountType taskCount) override;
    void makeNonResident(GraphicsAllocation &gfxAllocation) override;

    void processEviction() override;
    SubmissionStatus processResidency(ResidencyContainer &allocationsForResidency, uint32_t handleId) override;
    bool writeMemory(GraphicsAllocation &gfxAllocation, bool isChunkCopy, uint64_t gpuVaChunkOffset, size_t chunkSize) override;
    bool isChunkCopySupportedForSimulation() const override { return true; }
    void setWritableForSimulation(bool writable, GraphicsAllocation &gfxAllocation) override {
        this->setTbxWritable(writable, gfxAllocation);
    }
    void writeMMIO(uint32_t offset, uint32_t value) override;
    bool expectMemory(const void *gfxAddress, const void *srcAddress, size_t length, uint32_t compareOperation) override;
    void writePooledMemory(SharedPoolAllocation &sharedPoolAllocation, bool initFullPageTables) override;

    AubSubCaptureStatus checkAndActivateAubSubCapture(const std::string &kernelName) override;

    // Family specific version
    MOCKABLE_VIRTUAL void submitBatchBufferTbx(uint64_t batchBufferGpuAddress, const void *batchBuffer, size_t batchBufferSize, uint32_t memoryBank, uint64_t entryBits, bool overrideRingHead);
    void pollForCompletion(bool skipTaskCountCheck) override;
    void pollForAubCompletion() override {
        if (!this->pollForCompletionEnabled) {
            return;
        }
        if (getType() == CommandStreamReceiverType::tbxWithAub) {
            pollForCompletion(true);
        }
    }
    void dumpAllocation(GraphicsAllocation &gfxAllocation) override;

    static CommandStreamReceiver *create(const std::string &baseName,
                                         bool withAubDump,
                                         ExecutionEnvironment &executionEnvironment,
                                         uint32_t rootDeviceIndex,
                                         const DeviceBitfield deviceBitfield);

    TbxCommandStreamReceiverHw(ExecutionEnvironment &executionEnvironment,
                               uint32_t rootDeviceIndex,
                               const DeviceBitfield deviceBitfield);
    ~TbxCommandStreamReceiverHw() override;

    void initializeEngine() override;

    MOCKABLE_VIRTUAL MemoryManager *getMemoryManager() {
        return CommandStreamReceiver::getMemoryManager();
    }

    MOCKABLE_VIRTUAL CpuPageFaultManager *getTbxPageFaultManager();

    std::unique_ptr<AubSubCaptureManager> subCaptureManager;
    bool streamInitialized = false;

    std::set<GraphicsAllocation *> allocationsForDownload = {};

    static constexpr uint64_t starvedHardwareContextsResubmitIntervalNs = 100'000'000;
    std::atomic<uint64_t> lastStarvedHardwareContextsResubmitTime{0};
    std::atomic<size_t> nextStarvedHardwareContextsEngineIndex{0};

    CommandStreamReceiverType getType() const override {
        return CommandStreamReceiverType::tbx;
    }

    bool dumpTbxNonWritable = false;
    bool isEngineInitialized = false;
    bool allocationMemorySharedWithSimulator = false;
    AubCenter *simulationAubCenter = nullptr;
};
} // namespace NEO
