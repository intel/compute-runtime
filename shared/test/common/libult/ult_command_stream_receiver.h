/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/command_stream/aub_subcapture_status.h"
#include "shared/source/command_stream/command_stream_receiver_hw.h"
#include "shared/source/command_stream/submissions_aggregator.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/helpers/blit_properties.h"
#include "shared/source/helpers/flush_stamp.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/surface.h"
#include "shared/source/os_interface/defs.h"
#include "shared/source/os_interface/external_semaphore.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/user_fence.h"
#include "shared/test/common/helpers/dispatch_flags_helper.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/test_macros/mock_method_macros.h"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace NEO {
class GmmPageTableMngr;

struct WaitUserFenceParams {
    uint64_t latestWaitedAddress = 0;
    uint64_t latestWaitedValue = 0;
    int64_t latestWaitedTimeout = 0;
    uint32_t callCount = 0;
    uint32_t callCountWithOperation = 0;
    uint32_t externalInterruptId = NEO::InterruptId::notUsed;
    GraphicsAllocation *latestAllocForInterruptWait = nullptr;
    UserFenceWaitOperation latestWaitOperation = UserFenceWaitOperation::greaterOrEqual;
    UserFenceValueWidth latestWaitValueWidth = UserFenceValueWidth::u64;
    bool userInterrupt = false;
    bool forceRetStatusEnabled = false;
    bool forceRetStatusValue = true;
    std::function<void()> onWait;
};

struct KmdWaiterParams {
    uint32_t createCount = 0;
    uint32_t waitCount = 0;
    FlushStamp latestFlushStamp = 0;
    TaskCountType latestTaskCount = 0;
    uint64_t latestWaitTimeout = 0;
    bool createWaiter = true;
    std::optional<WaitStatus> waitStatus = WaitStatus::notReady;
    std::function<void()> onWait;
};

struct UltKmdWaiter : KmdWaiter {
    UltKmdWaiter(KmdWaiterParams &params) : params(params) {}
    std::optional<WaitStatus> wait(uint64_t timeoutNanoseconds) override {
        params.waitCount++;
        params.latestWaitTimeout = timeoutNanoseconds;
        if (params.onWait) {
            params.onWait();
        }
        return params.waitStatus;
    }
    KmdWaiterParams &params;
};

struct WrittenMemoryChunk {
    GraphicsAllocation *gfxAllocation = nullptr;
    uint64_t gpuVaChunkOffset = 0;
    size_t chunkSize = 0;
    bool operator==(const WrittenMemoryChunk &) const = default;
};

struct WriteMemoryParams {
    std::vector<WrittenMemoryChunk> chunkWrites;
    GraphicsAllocation *latestGfxAllocation = nullptr;
    uint64_t latestGpuVaChunkOffset = 0;
    size_t latestChunkSize = 0;
    uint32_t totalCallCount = 0;
    uint32_t chunkWriteCallCount = 0;
    bool latestChunkedMode = false;
    bool latestAllocationTbxWritable = false;
};

struct MonitoredFence;
struct MockSyncFence : SyncFence {
    volatile uint64_t *getCpuAddress() override { return 0u; }
    uint64_t getGpuAddress() override { return 0u; }
    void setFenceValue(uint64_t value) override { fenceValue = value; }
    MonitoredFence *getFence() override { return nullptr; }
    uint64_t fenceValue;
};

template <typename GfxFamily>
class UltCommandStreamReceiver : public CommandStreamReceiverHw<GfxFamily> {
    using BaseClass = CommandStreamReceiverHw<GfxFamily>;

  public:
    using BaseClass::bcsRelaxedOrderingAllowed;
    using BaseClass::blitterDirectSubmission;
    using BaseClass::checkPlatformSupportsGpuIdleImplicitFlush;
    using BaseClass::checkPlatformSupportsNewResourceImplicitFlush;
    using BaseClass::createScratchSpaceController;
    using BaseClass::csrSizeRequestFlags;
    using BaseClass::dcFlushSupport;
    using BaseClass::directSubmission;
    using BaseClass::dshState;
    using BaseClass::externalSemaphoreGpuWaitAllowed;
    using BaseClass::flushTaskHeapful;
    using BaseClass::flushTaskHeapless;
    using BaseClass::getCmdSizeForExceptions;
    using BaseClass::getCmdSizeForHeaplessPrologue;
    using BaseClass::getCmdSizeForPageTableManagerRegisters;
    using BaseClass::getCmdSizeForPrologue;
    using BaseClass::getFrontEndPrologueSize;
    using BaseClass::getHostFunctionStreamer;
    using BaseClass::getScratchPatchAddress;
    using BaseClass::getScratchSpaceController;
    using BaseClass::handleAllocationsResidencyForHeaplessProlog;
    using BaseClass::handleFrontEndStateTransition;
    using BaseClass::handleImmediateFlushStatelessAllocationsResidency;
    using BaseClass::handlePipelineSelectStateTransition;
    using BaseClass::handleStateBaseAddressStateTransition;
    using BaseClass::heapStorageRequiresRecyclingTag;
    using BaseClass::indirectHeap;
    using BaseClass::iohState;
    using BaseClass::isBlitterDirectSubmissionEnabled;
    using BaseClass::isDirectSubmissionEnabled;
    using BaseClass::isHeaplessStatePrologRequiredForContext;
    using BaseClass::isPerDssBackedBufferSent;
    using BaseClass::isPerQueuePrologueEnabled;
    using BaseClass::isWalkerWithProfilingEnqueued;
    using BaseClass::lateMidThreadPreemptionStartSubmissionPending;
    using BaseClass::makeResident;
    using BaseClass::pageTableManagerInitialized;
    using BaseClass::pollForCompletion;
    using BaseClass::postInitFlagsSetup;
    using BaseClass::primaryCsr;
    using BaseClass::programActivePartitionConfig;
    using BaseClass::programEnginePrologue;
    using BaseClass::programExceptions;
    using BaseClass::programFrontEndPrologue;
    using BaseClass::programPreamble;
    using BaseClass::programStallingCommandsForBarrier;
    using BaseClass::programStallingNoPostSyncCommandsForBarrier;
    using BaseClass::programStallingPostSyncCommandsForBarrier;
    using BaseClass::programStateSip;
    using BaseClass::programVFEState;
    using BaseClass::requiresInstructionCacheFlush;
    using BaseClass::residencyContainerDuplicateRemovalRequired;
    using BaseClass::rootDeviceIndex;
    using BaseClass::shouldProgramExceptions;
    using BaseClass::skipPreemptionAllocation;
    using BaseClass::sshState;
    using BaseClass::staticWorkPartitioningEnabled;
    using BaseClass::streamProperties;
    using BaseClass::submitLateMidThreadPreemptionStart;
    using BaseClass::ucResourceRequiresTagUpdate;
    using BaseClass::waitForFlushStamp;
    using BaseClass::wasSubmittedToSingleSubdevice;
    using BaseClass::CommandStreamReceiver::activePartitions;
    using BaseClass::CommandStreamReceiver::activePartitionsConfig;
    using BaseClass::CommandStreamReceiver::areExceptionsSent;
    using BaseClass::CommandStreamReceiver::baseWaitFunction;
    using BaseClass::CommandStreamReceiver::bindingTableBaseAddressRequired;
    using BaseClass::CommandStreamReceiver::checkForNewResources;
    using BaseClass::CommandStreamReceiver::checkImplicitFlushForGpuIdle;
    using BaseClass::CommandStreamReceiver::cleanupResources;
    using BaseClass::CommandStreamReceiver::clearColorAllocation;
    using BaseClass::CommandStreamReceiver::commandStream;
    using BaseClass::CommandStreamReceiver::debugConfirmationFunction;
    using BaseClass::CommandStreamReceiver::debugPauseStateAddress;
    using BaseClass::CommandStreamReceiver::debugSurface;
    using BaseClass::CommandStreamReceiver::device;
    using BaseClass::CommandStreamReceiver::deviceBitfield;
    using BaseClass::CommandStreamReceiver::dispatchMode;
    using BaseClass::CommandStreamReceiver::doubleSbaWa;
    using BaseClass::CommandStreamReceiver::downloadAllocationImpl;
    using BaseClass::CommandStreamReceiver::executionEnvironment;
    using BaseClass::CommandStreamReceiver::feSupportFlags;
    using BaseClass::CommandStreamReceiver::flushBcsTask;
    using BaseClass::CommandStreamReceiver::flushStamp;
    using BaseClass::CommandStreamReceiver::globalFenceAllocation;
    using BaseClass::CommandStreamReceiver::globalStatelessHeapAllocation;
    using BaseClass::CommandStreamReceiver::gpuHangCheckPeriodUs;
    using BaseClass::CommandStreamReceiver::gsbaFor32BitProgrammed;
    using BaseClass::CommandStreamReceiver::heaplessModeEnabled;
    using BaseClass::CommandStreamReceiver::heaplessPrologProgrammed;
    using BaseClass::CommandStreamReceiver::immWritePostSyncWriteOffset;
    using BaseClass::CommandStreamReceiver::initDirectSubmission;
    using BaseClass::CommandStreamReceiver::initializeTagAllocation;
    using BaseClass::CommandStreamReceiver::internalAllocationStorage;
    using BaseClass::CommandStreamReceiver::isBlitterDirectSubmissionEnabled;
    using BaseClass::CommandStreamReceiver::isDirectSubmissionEnabled;
    using BaseClass::CommandStreamReceiver::isEnginePrologueSent;
    using BaseClass::CommandStreamReceiver::isPreambleSent;
    using BaseClass::CommandStreamReceiver::isStateSipSent;
    using BaseClass::CommandStreamReceiver::lastAdditionalKernelExecInfo;
    using BaseClass::CommandStreamReceiver::lastKernelExecutionType;
    using BaseClass::CommandStreamReceiver::lastMemoryCompressionState;
    using BaseClass::CommandStreamReceiver::lastPreemptionMode;
    using BaseClass::CommandStreamReceiver::lastSystolicPipelineSelectMode;
    using BaseClass::CommandStreamReceiver::lastVmeSubslicesConfig;
    using BaseClass::CommandStreamReceiver::latestFlushedTaskCount;
    using BaseClass::CommandStreamReceiver::latestSentStatelessMocsConfig;
    using BaseClass::CommandStreamReceiver::latestSentTaskCount;
    using BaseClass::CommandStreamReceiver::latestTaskCountUpdateOnlyFlushTaskCount;
    using BaseClass::CommandStreamReceiver::mediaVfeStateDirty;
    using BaseClass::CommandStreamReceiver::midThreadPreemptionAllocationOnDemand;
    using BaseClass::CommandStreamReceiver::newResources;
    using BaseClass::CommandStreamReceiver::osContext;
    using BaseClass::CommandStreamReceiver::ownershipMutex;
    using BaseClass::CommandStreamReceiver::perfCounterAllocator;
    using BaseClass::CommandStreamReceiver::pipelineSupportFlags;
    using BaseClass::CommandStreamReceiver::preemptionAllocation;
    using BaseClass::CommandStreamReceiver::profilingTimeStampAllocator;
    using BaseClass::CommandStreamReceiver::releaseGlobalStatelessHeap;
    using BaseClass::CommandStreamReceiver::requestedPreallocationsAmount;
    using BaseClass::CommandStreamReceiver::requiredScratchSlot0Size;
    using BaseClass::CommandStreamReceiver::requiredScratchSlot1Size;
    using BaseClass::CommandStreamReceiver::resourcesInitialized;
    using BaseClass::CommandStreamReceiver::samplerCacheFlushRequired;
    using BaseClass::CommandStreamReceiver::sbaSupportFlags;
    using BaseClass::CommandStreamReceiver::scratchSpaceController;
    using BaseClass::CommandStreamReceiver::stateComputeModeDirty;
    using BaseClass::CommandStreamReceiver::submissionAggregator;
    using BaseClass::CommandStreamReceiver::tagAddress;
    using BaseClass::CommandStreamReceiver::tagAllocation;
    using BaseClass::CommandStreamReceiver::taskCount;
    using BaseClass::CommandStreamReceiver::taskLevel;
    using BaseClass::CommandStreamReceiver::timestampPacketAllocator;
    using BaseClass::CommandStreamReceiver::timestampPacketWriteEnabled;
    using BaseClass::CommandStreamReceiver::timeStampPostSyncWriteOffset;
    using BaseClass::CommandStreamReceiver::ucTagAddress;
    using BaseClass::CommandStreamReceiver::use4GbHeaps;
    using BaseClass::CommandStreamReceiver::useGpuIdleImplicitFlush;
    using BaseClass::CommandStreamReceiver::useNewResourceImplicitFlush;
    using BaseClass::CommandStreamReceiver::useNotifyEnableForPostSync;
    using BaseClass::CommandStreamReceiver::userPauseConfirmation;
    using BaseClass::CommandStreamReceiver::waitForTaskCountAndCleanAllocationList;
    using BaseClass::CommandStreamReceiver::workPartitionAllocation;

    UltCommandStreamReceiver(ExecutionEnvironment &executionEnvironment,
                             uint32_t rootDeviceIndex,
                             const DeviceBitfield deviceBitfield)
        : BaseClass(executionEnvironment, rootDeviceIndex, deviceBitfield), recursiveLockCounter(0),
          recordedDispatchFlags(DispatchFlagsHelper::createDefaultDispatchFlags()),
          recordedBcsDispatchFlags(DispatchFlagsHelper::createDefaultBcsDispatchFlags()) {
        this->downloadAllocationImpl = [this](GraphicsAllocation &graphicsAllocation, uint64_t, size_t) {
            this->downloadAllocationUlt(graphicsAllocation);
        };
        gpuHangCheckPeriodUs = 0;
    }
    ~UltCommandStreamReceiver() override {
        this->downloadAllocationImpl = nullptr;
        if (initialOsContext) {
            BaseClass::setupContext(*initialOsContext);
        }
    }
    static CommandStreamReceiver *create(bool withAubDump,
                                         ExecutionEnvironment &executionEnvironment,
                                         uint32_t rootDeviceIndex,
                                         const DeviceBitfield deviceBitfield) {
        return new UltCommandStreamReceiver<GfxFamily>(executionEnvironment, rootDeviceIndex, deviceBitfield);
    }

    GmmPageTableMngr *createPageTableManager() override {
        createPageTableManagerCalled = true;
        return nullptr;
    }

    uint64_t peekTotalMemoryUsed() {
        return this->totalMemoryUsed;
    }

    void makeSurfacePackNonResident(ResidencyContainer &allocationsForResidency, bool clearAllocations) override {
        makeSurfacePackNonResidentCalled++;
        BaseClass::makeSurfacePackNonResident(allocationsForResidency, clearAllocations);
    }

    NEO::SubmissionStatus flush(BatchBuffer &batchBuffer, ResidencyContainer &allocationsForResidency) override {
        if (incrementFlushStampOnFlush) {
            this->flushStamp->setStamp(this->obtainCurrentFlushStamp() + 1);
        }
        if (flushReturnValue) {
            return *flushReturnValue;
        }
        if (recordFlushedBatchBuffer) {
            latestFlushedBatchBuffer = batchBuffer;
        }
        latestSentTaskCountValueDuringFlush = latestSentTaskCount;
        return BaseClass::flush(batchBuffer, allocationsForResidency);
    }

    CompletionStamp flushTask(LinearStream &commandStream, size_t commandStreamStart,
                              const IndirectHeap *dsh, const IndirectHeap *ioh, const IndirectHeap *ssh,
                              TaskCountType taskLevel, DispatchFlags &dispatchFlags, Device &device) override {
        recordedDispatchFlags = dispatchFlags;
        recordedSsh = ssh;
        this->lastFlushedCommandStream = &commandStream;
        return BaseClass::flushTask(commandStream, commandStreamStart, dsh, ioh, ssh, taskLevel, dispatchFlags, device);
    }

    CompletionStamp flushImmediateTask(LinearStream &immediateCommandStream,
                                       size_t immediateCommandStreamStart,
                                       ImmediateDispatchFlags &dispatchFlags,
                                       Device &device) override {
        recordedImmediateDispatchFlags = dispatchFlags;
        this->lastFlushedCommandStream = &commandStream;
        this->lastFlushedImmediateCommandStream = &immediateCommandStream;
        auto completionStamp = BaseClass::flushImmediateTask(immediateCommandStream, immediateCommandStreamStart, dispatchFlags, device);
        if (onFlushImmediateTask) {
            onFlushImmediateTask();
        }
        return completionStamp;
    }

    CompletionStamp flushImmediateTaskHeapless(LinearStream &immediateCommandStream,
                                               size_t immediateCommandStreamStart,
                                               ImmediateDispatchFlags &dispatchFlags,
                                               Device &device) override {
        recordedImmediateDispatchFlags = dispatchFlags;
        this->lastFlushedCommandStream = &commandStream;
        this->lastFlushedImmediateCommandStream = &immediateCommandStream;
        auto completionStamp = BaseClass::flushImmediateTaskHeapless(immediateCommandStream, immediateCommandStreamStart, dispatchFlags, device);
        if (onFlushImmediateTask) {
            onFlushImmediateTask();
        }
        return completionStamp;
    }

    CompletionStamp flushBcsTask(LinearStream &commandStreamTask, size_t commandStreamTaskStart,
                                 const DispatchBcsFlags &dispatchBcsFlags, const HardwareInfo &hwInfo) override {
        this->recordedBcsDispatchFlags = dispatchBcsFlags;
        this->lastFlushedBcsCommandStream = &commandStreamTask;
        return BaseClass::flushBcsTask(commandStreamTask, commandStreamTaskStart, dispatchBcsFlags, hwInfo);
    }

    SubmissionStatus initializeDeviceWithFirstSubmission(Device &device) override {
        initializeDeviceWithFirstSubmissionCalled++;
        initializeDeviceWithFirstSubmissionDevice = &device;
        if (initializeDeviceWithFirstSubmissionResult) {
            return *initializeDeviceWithFirstSubmissionResult;
        }
        return BaseClass::initializeDeviceWithFirstSubmission(device);
    }

    SubmissionStatus flushPrimaryCsrStateInitWait(TaskCountType primaryStateInitTaskCount, uint32_t primaryPartitionCount) override {
        flushPrimaryCsrStateInitWaitCalled++;
        flushPrimaryCsrStateInitWaitTaskCount = primaryStateInitTaskCount;
        flushPrimaryCsrStateInitWaitPartitionCount = primaryPartitionCount;
        if (flushPrimaryCsrStateInitWaitResult) {
            return *flushPrimaryCsrStateInitWaitResult;
        }
        return BaseClass::flushPrimaryCsrStateInitWait(primaryStateInitTaskCount, primaryPartitionCount);
    }

    void programHeaplessStateProlog(Device &device, LinearStream &commandStream) override {
        this->commandStreamHeaplessProlog = &commandStream;
        return BaseClass::programHeaplessStateProlog(device, commandStream);
    }

    bool writeMemory(GraphicsAllocation &gfxAllocation, bool isChunkCopy, uint64_t gpuVaChunkOffset, size_t chunkSize) override {
        writeMemoryParams.totalCallCount++;
        if (isChunkCopy) {
            writeMemoryParams.chunkWriteCallCount++;
            writeMemoryParams.chunkWrites.push_back({&gfxAllocation, gpuVaChunkOffset, chunkSize});
        }

        writeMemoryParams.latestGfxAllocation = &gfxAllocation;
        writeMemoryParams.latestChunkedMode = isChunkCopy;
        writeMemoryParams.latestGpuVaChunkOffset = gpuVaChunkOffset;
        writeMemoryParams.latestChunkSize = chunkSize;
        writeMemoryParams.latestAllocationTbxWritable = gfxAllocation.isTbxWritable(GraphicsAllocation::allBanks);

        return BaseClass::writeMemory(gfxAllocation, isChunkCopy, gpuVaChunkOffset, chunkSize);
    }

    void writePooledMemory(SharedPoolAllocation &sharedPoolAllocation, bool initFullPageTables) override {
        writePooledMemoryCalledCount++;
        latestWritePooledMemoryInitFullPageTables = initFullPageTables;
        latestWritePooledMemoryAllocation = &sharedPoolAllocation;
        BaseClass::writePooledMemory(sharedPoolAllocation, initFullPageTables);
    }

    bool isChunkCopySupportedForSimulation() const override { return chunkCopySupported; }

    uint32_t getPreferredTagPoolSize() const override {
        return std::min(BaseClass::getPreferredTagPoolSize(), 128u);
    }
    void setPreemptionAllocation(GraphicsAllocation *allocation) { this->preemptionAllocation = allocation; }

    void downloadAllocations(bool blockingWait, TaskCountType taskCount) override {
        downloadAllocationsCalledCount++;
        latestDownloadAllocationsBlocking = blockingWait;
        latestDownloadAllocationsTaskCount = taskCount;
        if (onDownloadAllocations) {
            onDownloadAllocations();
        }
    }

    void downloadAllocationUlt(GraphicsAllocation &gfxAllocation) {
        downloadAllocationCalled = true;
    }

    WaitStatus waitForCompletionWithTimeout(const WaitParams &params, TaskCountType taskCountToWait) override {
        {
            std::lock_guard<std::mutex> guard(mutex);
            latestWaitForCompletionWithTimeoutTaskCount.store(taskCountToWait);
            latestWaitForCompletionWithTimeoutWaitParams = params;
            waitForCompletionWithTimeoutTaskCountCalled++;
        }
        if (onWaitForCompletionWithTimeout) {
            onWaitForCompletionWithTimeout();
        }
        if (callBaseWaitForCompletionWithTimeout) {
            return BaseClass::waitForCompletionWithTimeout(params, taskCountToWait);
        }
        return returnWaitForCompletionWithTimeout;
    }

    void fillReusableAllocationsList() override {
        fillReusableAllocationsListCalled++;
        if (callBaseFillReusableAllocationsList) {
            return BaseClass::fillReusableAllocationsList();
        }
    }

    WaitStatus waitForCompletionWithTimeout(bool enableTimeout, int64_t timeoutMicroseconds, TaskCountType taskCountToWait) {
        return waitForCompletionWithTimeout(WaitParams{false, enableTimeout, false, timeoutMicroseconds}, taskCountToWait);
    }

    void captureWaitForTaskCountWithKmdNotifyFallbackInputParams(TaskCountType taskCountToWait, FlushStamp flushStampToWait, bool useQuickKmdSleep, QueueThrottle throttle) {
        if (this->captureWaitForTaskCountWithKmdNotifyInputParams) {
            std::lock_guard<std::mutex> guard(this->mutex);
            this->waitForTaskCountWithKmdNotifyInputParams.push_back({taskCountToWait, flushStampToWait, useQuickKmdSleep, throttle});
        }
    }

    WaitStatus waitForTaskCountWithKmdNotifyFallback(TaskCountType taskCountToWait, FlushStamp flushStampToWait, bool useQuickKmdSleep, QueueThrottle throttle) override {
        this->captureWaitForTaskCountWithKmdNotifyFallbackInputParams(taskCountToWait, flushStampToWait, useQuickKmdSleep, throttle);
        if (waitForTaskCountWithKmdNotifyFallbackReturnValue.has_value()) {
            return *waitForTaskCountWithKmdNotifyFallbackReturnValue;
        }

        return BaseClass::waitForTaskCountWithKmdNotifyFallback(taskCountToWait, flushStampToWait, useQuickKmdSleep, throttle);
    }

    WaitStatus waitForTaskCountWithKmdNotifyFallback(TaskCountType taskCountToWait, FlushStamp flushStampToWait, bool useQuickKmdSleep, QueueThrottle throttle, uint64_t timeoutNanoseconds) override {
        this->captureWaitForTaskCountWithKmdNotifyFallbackInputParams(taskCountToWait, flushStampToWait, useQuickKmdSleep, throttle);
        if (waitForTaskCountWithKmdNotifyFallbackReturnValue.has_value()) {
            return *waitForTaskCountWithKmdNotifyFallbackReturnValue;
        }

        return BaseClass::waitForTaskCountWithKmdNotifyFallback(taskCountToWait, flushStampToWait, useQuickKmdSleep, throttle, timeoutNanoseconds);
    }

    bool waitForFlushStamp(FlushStamp &flushStampToWait) override {
        waitForFlushStampCalled++;
        return BaseClass::waitForFlushStamp(flushStampToWait);
    }

    std::unique_ptr<KmdWaiter> createKmdWaiter(FlushStamp flushStamp, TaskCountType taskCount) override {
        kmdWaiterParams.createCount++;
        kmdWaiterParams.latestFlushStamp = flushStamp;
        kmdWaiterParams.latestTaskCount = taskCount;
        if (!kmdWaiterParams.createWaiter) {
            return nullptr;
        }
        return std::make_unique<UltKmdWaiter>(kmdWaiterParams);
    }

    WaitStatus waitForTaskCount(TaskCountType requiredTaskCount) override {
        this->waitForTaskCountCalled = true;
        this->latestWaitForTaskCountValue = requiredTaskCount;
        if (waitForTaskCountReturnValue.has_value()) {
            return *waitForTaskCountReturnValue;
        }
        return BaseClass::waitForTaskCount(requiredTaskCount);
    }

    void overrideCsrSizeReqFlags(CsrSizeRequestFlags &flags) { this->csrSizeRequestFlags = flags; }
    GraphicsAllocation *getPreemptionAllocation() const { return this->preemptionAllocation; }

    void makeResident(GraphicsAllocation &gfxAllocation) override {
        makeResidentCalledTimes++;
        if (storeMakeResidentAllocations) {
            std::map<GraphicsAllocation *, uint32_t>::iterator it = makeResidentAllocations.find(&gfxAllocation);
            if (it == makeResidentAllocations.end()) {
                std::pair<std::map<GraphicsAllocation *, uint32_t>::iterator, bool> result;
                result = makeResidentAllocations.insert(std::pair<GraphicsAllocation *, uint32_t>(&gfxAllocation, 1));
                DEBUG_BREAK_IF(!result.second);
            } else {
                makeResidentAllocations[&gfxAllocation]++;
            }
        }
        BaseClass::makeResident(gfxAllocation);
    }

    bool isMadeResident(GraphicsAllocation *graphicsAllocation) const {
        return makeResidentAllocations.contains(graphicsAllocation);
    }

    bool isMadeResident(GraphicsAllocation *graphicsAllocation, TaskCountType taskCount) const {
        auto it = makeResidentAllocations.find(graphicsAllocation);
        if (it == makeResidentAllocations.end()) {
            return false;
        }
        return (it->first->getTaskCount(osContext->getContextId()) == taskCount);
    }

    bool isMadeResident(GraphicsAllocation *graphicsAllocation, uint32_t residentCount) const {
        auto it = makeResidentAllocations.find(graphicsAllocation);
        if (it == makeResidentAllocations.end()) {
            return false;
        }
        return it->second == residentCount;
    }

    std::map<GraphicsAllocation *, uint32_t> makeResidentAllocations;
    bool storeMakeResidentAllocations = false;

    AubSubCaptureStatus checkAndActivateAubSubCapture(const std::string &kernelName) override {
        auto status = CommandStreamReceiverHw<GfxFamily>::checkAndActivateAubSubCapture(kernelName);
        checkAndActivateAubSubCaptureCalled = true;
        return status;
    }
    void addAubComment(const char *message) override {
        CommandStreamReceiverHw<GfxFamily>::addAubComment(message);
        aubCommentMessages.push_back(message);
        addAubCommentCalled = true;
    }
    bool flushBatchedSubmissions() override {
        auto commandStreamReceiverOwnership = this->obtainUniqueOwnership();
        flushBatchedSubmissionsCalled = true;

        if (shouldFailFlushBatchedSubmissions) {
            return false;
        }

        if (shouldFlushBatchedSubmissionsReturnSuccess) {
            return true;
        }

        return CommandStreamReceiverHw<GfxFamily>::flushBatchedSubmissions();
    }
    SubmissionStatus flushTagUpdate() override {
        flushTagUpdateCalled = true;
        auto ret = flushTagUpdateResult;
        if (this->callFlushTagUpdate) {
            ret = CommandStreamReceiverHw<GfxFamily>::flushTagUpdate();
        }
        return ret;
    }

    bool isUpdateTagFromWaitEnabled() override {
        if (this->updateTagFromWaitDisabled) {
            return false;
        }
        return BaseClass::isUpdateTagFromWaitEnabled();
    }

    void initProgrammingFlags() override {
        CommandStreamReceiverHw<GfxFamily>::initProgrammingFlags();
        initProgrammingFlagsCalled = true;
    }

    std::unique_lock<CommandStreamReceiver::MutexType> obtainUniqueOwnership() override {
        recursiveLockCounter++;
        return CommandStreamReceiverHw<GfxFamily>::obtainUniqueOwnership();
    }

    std::unique_lock<CommandStreamReceiver::MutexType> tryObtainUniqueOwnership() override {
        if (tryObtainUniqueOwnershipFails) {
            return std::unique_lock<CommandStreamReceiver::MutexType>();
        }
        return CommandStreamReceiverHw<GfxFamily>::tryObtainUniqueOwnership();
    }

    TaskCountType flushBcsTask(const BlitPropertiesContainer &blitPropertiesContainer, bool blocking, Device &device) override {
        blitBufferCalled++;
        receivedBlitProperties = blitPropertiesContainer;

        if (callBaseFlushBcsTask) {
            return CommandStreamReceiverHw<GfxFamily>::flushBcsTask(blitPropertiesContainer, blocking, device);
        } else {
            return flushBcsTaskReturnValue;
        }
    }

    bool getAndClearIsWalkerWithProfilingEnqueued() override {
        if (this->isWalkerWithProfilingEnqueued) {
            ++this->walkerWithProfilingEnqueuedTimes;
        }
        return CommandStreamReceiverHw<GfxFamily>::getAndClearIsWalkerWithProfilingEnqueued();
    }

    bool isMultiOsContextCapable() const override {
        if (callBaseIsMultiOsContextCapable) {
            return BaseClass::isMultiOsContextCapable();
        }
        return multiOsContextCapable;
    }

    bool initDirectSubmission() override {
        if (ultHwConfig.csrFailInitDirectSubmission) {
            return false;
        }
        initDirectSubmissionCalled++;
        return BaseClass::CommandStreamReceiver::initDirectSubmission();
    }

    bool isDirectSubmissionEnabled() const override {
        if (ultHwConfig.csrBaseCallDirectSubmissionAvailable) {
            return BaseClass::isDirectSubmissionEnabled();
        }
        if (ultHwConfig.csrSuperBaseCallDirectSubmissionAvailable) {
            return BaseClass::CommandStreamReceiver::isDirectSubmissionEnabled();
        }
        return directSubmissionAvailable;
    }

    bool isBlitterDirectSubmissionEnabled() const override {
        if (ultHwConfig.csrBaseCallBlitterDirectSubmissionAvailable) {
            return BaseClass::isBlitterDirectSubmissionEnabled();
        }
        if (ultHwConfig.csrSuperBaseCallBlitterDirectSubmissionAvailable) {
            return BaseClass::CommandStreamReceiver::isBlitterDirectSubmissionEnabled();
        }
        return blitterDirectSubmissionAvailable;
    }

    bool isKmdWaitOnTaskCountAllowed() const override {
        if (callBaseIsKmdWaitOnTaskCountAllowed) {
            return BaseClass::isKmdWaitOnTaskCountAllowed();
        }
        return isKmdWaitOnTaskCountAllowedValue;
    }

    bool createAllocationForHostSurface(HostPtrSurface &surface, bool requiresL3Flush) override {
        createAllocationForHostSurfaceCalled++;
        cpuCopyForHostPtrSurfaceAllowed = surface.peekIsPtrCopyAllowed();
        return BaseClass::createAllocationForHostSurface(surface, requiresL3Flush);
    }

    void ensureCommandBufferAllocation(LinearStream &commandStream, size_t minimumRequiredSize, size_t additionalAllocationSize) override {
        ensureCommandBufferAllocationCalled++;
        BaseClass::ensureCommandBufferAllocation(commandStream, minimumRequiredSize, additionalAllocationSize);
    }

    CommandStreamReceiverType getType() const override {
        return commandStreamReceiverType;
    }

    void setType(CommandStreamReceiverType commandStreamReceiverType) {
        this->commandStreamReceiverType = commandStreamReceiverType;
    }

    void pollForCompletion(bool skipTaskCountCheck) override {
        pollForCompletionCalled++;
    }

    void pollForAubCompletion() override {
        pollForAubCompletionCalled++;
    }

    bool checkGpuHangDetected(CommandStreamReceiver::TimeType currentTime, CommandStreamReceiver::TimeType &lastHangCheckTime) const override {
        checkGpuHangDetectedCalled++;
        if (forceReturnGpuHang) {
            return true;
        }

        return BaseClass::checkGpuHangDetected(currentTime, lastHangCheckTime);
    }

    SubmissionStatus sendRenderStateCacheFlush() override {
        this->renderStateCacheFlushed = true;
        if (callBaseSendRenderStateCacheFlush) {
            return BaseClass::sendRenderStateCacheFlush();
        }
        return *flushReturnValue;
    }

    void stopDirectSubmission(bool blocking, bool needsLock) override {
        stopDirectSubmissionCalled = true;
        stopDirectSubmissionCalledBlocking = blocking;
        stopDirectSubmissionCalledNeedsLock = needsLock;
        if (initialOsContext) {
            BaseClass::setupContext(*initialOsContext);
        }
        if (this->callBaseStopDirectSubmission) {
            BaseClass::stopDirectSubmission(blocking, needsLock);
        }
    }

    bool submitExternalSemaphoreWaits(std::span<const ExternalSemaphoreOperation> waits) override {
        submitExternalSemaphoreWaitsCalled++;
        submittedExternalSemaphoreWaits.assign(waits.begin(), waits.end());
        taskCountAtExternalSemaphoreWaitsSubmission = this->peekTaskCount();
        return submitExternalSemaphoreWaitsReturnValue;
    }

    void setupContext(OsContext &osContext) override {
        if (!initialOsContext) {
            initialOsContext = this->osContext;
        }
        BaseClass::setupContext(osContext);
    }

    void signalHostFunctionWorker(uint32_t nHostFunctions) override {
        signalHostFunctionWorkerCounter += nHostFunctions;
    }

    void createHostFunctionWorker() override {
        createHostFunctionWorkerCounter++;
    }

    bool waitUserFence(TaskCountType waitValue, uint64_t hostAddress, int64_t timeout, bool userInterrupt, uint32_t externalInterruptId, GraphicsAllocation *allocForInterruptWait, SyncFence *fence) override {
        waitUserFenceParams.callCount++;
        waitUserFenceParams.latestWaitedAddress = hostAddress;
        waitUserFenceParams.latestWaitedValue = waitValue;
        waitUserFenceParams.latestWaitedTimeout = timeout;
        waitUserFenceParams.userInterrupt = userInterrupt;
        waitUserFenceParams.externalInterruptId = externalInterruptId;
        waitUserFenceParams.latestAllocForInterruptWait = allocForInterruptWait;
        if (waitUserFenceParams.onWait) {
            waitUserFenceParams.onWait();
        }

        if (waitUserFenceParams.forceRetStatusEnabled) {
            return waitUserFenceParams.forceRetStatusValue;
        }

        return BaseClass::waitUserFence(waitValue, hostAddress, timeout, userInterrupt, externalInterruptId, allocForInterruptWait, nullptr);
    }

    bool waitUserFence(UserFenceWaitOperation operation, uint64_t waitValue, uint64_t hostAddress, UserFenceValueWidth dataWidth, int64_t timeout, bool userInterrupt, uint32_t externalInterruptId, GraphicsAllocation *allocForInterruptWait, SyncFence *fence) override {
        waitUserFenceParams.callCountWithOperation++;
        waitUserFenceParams.latestWaitOperation = operation;
        waitUserFenceParams.latestWaitValueWidth = dataWidth;
        waitUserFenceParams.latestWaitedAddress = hostAddress;
        waitUserFenceParams.latestWaitedValue = waitValue;
        waitUserFenceParams.latestWaitedTimeout = timeout;
        waitUserFenceParams.userInterrupt = userInterrupt;
        waitUserFenceParams.externalInterruptId = externalInterruptId;
        waitUserFenceParams.latestAllocForInterruptWait = allocForInterruptWait;
        if (waitUserFenceParams.onWait) {
            waitUserFenceParams.onWait();
        }

        if (waitUserFenceParams.forceRetStatusEnabled) {
            return waitUserFenceParams.forceRetStatusValue;
        }

        return BaseClass::waitUserFence(operation, waitValue, hostAddress, dataWidth, timeout, userInterrupt, externalInterruptId, allocForInterruptWait, nullptr);
    }

    bool waitUserFenceSupported(SyncFence *syncFence) override { return isUserFenceWaitSupported; }

    bool isWaitUserFenceNotEqualSupported() override { return isWaitUserFenceNotEqualSupportedValue; }

    bool getAcLineConnected(bool updateStatus) const override {
        getAcLineConnectedCalled++;
        getAcLineConnectedLastUpdateStatus = updateStatus;
        if (getAcLineConnectedCallBase) {
            return BaseClass::getAcLineConnected(updateStatus);
        }
        return getAcLineConnectedReturnValue;
    }

    void unblockPagingFenceSemaphore(uint64_t pagingFenceValue) override {
        this->pagingFenceValueToUnblock = pagingFenceValue;
        BaseClass::unblockPagingFenceSemaphore(pagingFenceValue);
    }

    void drainPagingFenceQueue() override {
        drainPagingFenceQueueCalled++;
        BaseClass::drainPagingFenceQueue();
    }
    SubmissionStatus flushHandler(BatchBuffer &batchBuffer, ResidencyContainer &allocationsForResidency) override {
        flushHandlerCalled++;
        return BaseClass::flushHandler(batchBuffer, allocationsForResidency);
    }
    bool isAnyDirectSubmissionEnabled() const override {
        if (isAnyDirectSubmissionEnabledCallBase) {
            return BaseClass::isAnyDirectSubmissionEnabled();
        }
        return isAnyDirectSubmissionEnabledResult;
    }

    using BaseClass::testTaskCountReady;
    bool testTaskCountReady(volatile TagAddressType *pollAddress, TaskCountType taskCountToWait, bool blockOnMiss) override {
        if (testTaskCountReadyReturnValue.has_value()) {
            return *testTaskCountReadyReturnValue;
        }
        return BaseClass::testTaskCountReady(pollAddress, taskCountToWait, blockOnMiss);
    }
    using BaseClass::isTagReached;
    bool isTagReached(volatile TagAddressType *pollAddress, TaskCountType taskCountToWait, bool blockOnMiss) override {
        isTagReachedCalled++;
        if (isTagReachedReturnValue.has_value()) {
            return *isTagReachedReturnValue;
        }
        return BaseClass::isTagReached(pollAddress, taskCountToWait, blockOnMiss);
    }

    bool isGpuHangDetected() const override {
        if (isGpuHangDetectedReturnValue.has_value()) {
            return *isGpuHangDetectedReturnValue;
        } else {
            return CommandStreamReceiver::isGpuHangDetected();
        }
    }

    void allocateUserFence(std::unique_ptr<SyncFence> &mf) override {
        userFenceAllocationAttemptCount++;

        if (shouldAllocateUserFenceReturnSuccess) {
            mf = std::make_unique<MockSyncFence>();
            return;
        }

        return CommandStreamReceiver::allocateUserFence(mf);
    }

    std::vector<std::string> aubCommentMessages;

    BatchBuffer latestFlushedBatchBuffer = {};

    std::atomic<TaskCountType> latestWaitForCompletionWithTimeoutTaskCount{0};
    TaskCountType latestSentTaskCountValueDuringFlush = 0;
    WaitParams latestWaitForCompletionWithTimeoutWaitParams{};
    WaitUserFenceParams waitUserFenceParams;
    KmdWaiterParams kmdWaiterParams;
    WriteMemoryParams writeMemoryParams;
    uint32_t writePooledMemoryCalledCount = 0;
    bool latestWritePooledMemoryInitFullPageTables = false;
    SharedPoolAllocation *latestWritePooledMemoryAllocation = nullptr;
    TaskCountType flushBcsTaskReturnValue{};

    LinearStream *lastFlushedCommandStream = nullptr;
    LinearStream *lastFlushedImmediateCommandStream = nullptr;
    LinearStream *lastFlushedBcsCommandStream = nullptr;
    LinearStream *commandStreamHeaplessProlog = nullptr;

    const IndirectHeap *recordedSsh = nullptr;

    struct WaitForTaskCountWithKmdNotifyParams {
        TaskCountType taskCountToWait;
        FlushStamp flushStampToWait;
        bool useQuickKmdSleep;
        QueueThrottle throttle;
    };

    std::vector<WaitForTaskCountWithKmdNotifyParams> waitForTaskCountWithKmdNotifyInputParams;

    std::mutex mutex;
    std::atomic<uint32_t> recursiveLockCounter;
    std::atomic<uint32_t> waitForCompletionWithTimeoutTaskCountCalled{0};
    std::atomic<uint64_t> pagingFenceValueToUnblock{0u};
    uint32_t makeResidentCalledTimes = 0;
    uint32_t makeSurfacePackNonResidentCalled = false;
    uint32_t blitBufferCalled = 0;
    uint32_t initDirectSubmissionCalled = 0;
    uint32_t fillReusableAllocationsListCalled = 0;
    uint32_t pollForCompletionCalled = 0;
    std::atomic<uint32_t> pollForAubCompletionCalled = 0;
    uint32_t waitForFlushStampCalled = 0;
    uint32_t initializeDeviceWithFirstSubmissionCalled = 0;
    Device *initializeDeviceWithFirstSubmissionDevice = nullptr;
    std::optional<SubmissionStatus> initializeDeviceWithFirstSubmissionResult{};
    uint32_t flushPrimaryCsrStateInitWaitCalled = 0;
    TaskCountType flushPrimaryCsrStateInitWaitTaskCount = 0;
    uint32_t flushPrimaryCsrStateInitWaitPartitionCount = 0;
    std::optional<SubmissionStatus> flushPrimaryCsrStateInitWaitResult{};
    uint32_t drainPagingFenceQueueCalled = 0;
    uint32_t flushHandlerCalled = 0;
    uint32_t obtainUniqueOwnershipCalledTimes = 0;
    uint32_t walkerWithProfilingEnqueuedTimes = 0;
    uint32_t createHostFunctionWorkerCounter = 0;
    uint32_t signalHostFunctionWorkerCounter = 0;
    uint32_t userFenceAllocationAttemptCount = 0;
    mutable uint32_t checkGpuHangDetectedCalled = 0;
    int ensureCommandBufferAllocationCalled = 0;
    DispatchFlags recordedDispatchFlags;
    DispatchBcsFlags recordedBcsDispatchFlags;
    ImmediateDispatchFlags recordedImmediateDispatchFlags = {};
    BlitPropertiesContainer receivedBlitProperties = {};
    std::atomic<uint32_t> createAllocationForHostSurfaceCalled = 0;
    WaitStatus returnWaitForCompletionWithTimeout = WaitStatus::ready;
    std::optional<WaitStatus> waitForTaskCountWithKmdNotifyFallbackReturnValue{};
    std::optional<WaitStatus> waitForTaskCountReturnValue{};
    std::optional<SubmissionStatus> flushReturnValue{};
    std::optional<bool> isGpuHangDetectedReturnValue{};
    std::optional<bool> testTaskCountReadyReturnValue{};
    std::optional<bool> isTagReachedReturnValue{};
    std::atomic<uint32_t> isTagReachedCalled = 0;
    CommandStreamReceiverType commandStreamReceiverType = CommandStreamReceiverType::hardware;
    std::atomic<uint32_t> downloadAllocationsCalledCount = 0;
    std::atomic<bool> latestDownloadAllocationsBlocking = false;
    std::atomic<TaskCountType> latestDownloadAllocationsTaskCount = 0;
    std::function<void()> onDownloadAllocations;
    std::function<void()> onWaitForCompletionWithTimeout;
    std::function<void()> onFlushImmediateTask;
    OsContext *initialOsContext = nullptr;

    bool renderStateCacheFlushed = false;
    std::atomic_bool cpuCopyForHostPtrSurfaceAllowed = false;
    bool createPageTableManagerCalled = false;
    bool recordFlushedBatchBuffer = false;
    bool checkAndActivateAubSubCaptureCalled = false;
    bool addAubCommentCalled = false;
    bool waitForTaskCountCalled = false;
    TaskCountType latestWaitForTaskCountValue = 0;
    std::atomic_bool downloadAllocationCalled = false;
    std::atomic_bool downloadAllocationsCalled = false;
    std::atomic_bool flushBatchedSubmissionsCalled = false;
    std::atomic_bool flushTagUpdateCalled = false;
    bool callFlushTagUpdate = true;
    SubmissionStatus flushTagUpdateResult = SubmissionStatus::success;
    bool updateTagFromWaitDisabled = false;
    bool tryObtainUniqueOwnershipFails = false;
    bool callBaseStopDirectSubmission = true;
    bool initProgrammingFlagsCalled = false;
    bool multiOsContextCapable = false;
    bool memoryCompressionEnabled = false;
    bool directSubmissionAvailable = false;
    bool blitterDirectSubmissionAvailable = false;
    bool callBaseIsMultiOsContextCapable = false;
    bool callBaseWaitForCompletionWithTimeout = true;
    bool shouldFailFlushBatchedSubmissions = false;
    bool shouldFlushBatchedSubmissionsReturnSuccess = false;
    bool shouldAllocateUserFenceReturnSuccess = false;
    bool callBaseFillReusableAllocationsList = false;
    bool callBaseFlushBcsTask{true};
    bool callBaseSendRenderStateCacheFlush = true;
    bool forceReturnGpuHang = false;
    bool callBaseIsKmdWaitOnTaskCountAllowed = false;
    bool isKmdWaitOnTaskCountAllowedValue = false;
    bool stopDirectSubmissionCalled = false;
    bool stopDirectSubmissionCalledBlocking = false;
    bool stopDirectSubmissionCalledNeedsLock = false;
    bool submitExternalSemaphoreWaitsReturnValue = true;
    uint32_t submitExternalSemaphoreWaitsCalled = 0;
    std::vector<ExternalSemaphoreOperation> submittedExternalSemaphoreWaits;
    TaskCountType taskCountAtExternalSemaphoreWaitsSubmission = 0;
    bool isUserFenceWaitSupported = false;
    bool isWaitUserFenceNotEqualSupportedValue = false;
    bool getAcLineConnectedCallBase = true;
    mutable uint32_t getAcLineConnectedCalled = 0u;
    mutable bool getAcLineConnectedLastUpdateStatus = false;
    bool getAcLineConnectedReturnValue = false;
    bool isAnyDirectSubmissionEnabledCallBase = true;
    bool isAnyDirectSubmissionEnabledResult = true;
    std::atomic_bool captureWaitForTaskCountWithKmdNotifyInputParams = false;
    bool incrementFlushStampOnFlush = false;
    bool chunkCopySupported = false;
};

} // namespace NEO
