/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/aub/aub_center.h"
#include "shared/source/aub/aub_helper.h"
#include "shared/source/aub_mem_dump/aub_alloc_dump.h"
#include "shared/source/aub_mem_dump/aub_alloc_dump.inl"
#include "shared/source/command_stream/aub_command_stream_receiver.h"
#include "shared/source/command_stream/command_stream_receiver_with_aub_dump.h"
#include "shared/source/command_stream/submission_status.h"
#include "shared/source/command_stream/submissions_aggregator.h"
#include "shared/source/command_stream/task_count_helper.h"
#include "shared/source/command_stream/tbx_command_stream_receiver_hw.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/direct_submission/direct_submission_hw.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/kmd_notify_properties.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/allocation_type.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"
#include "shared/source/utilities/shared_pool_allocation.h"

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace NEO {

template <typename GfxFamily>
CpuPageFaultManager *TbxCommandStreamReceiverHw<GfxFamily>::getTbxPageFaultManager() {
    return this->getMemoryManager()->getPageFaultManager();
}

template <typename GfxFamily>
TbxCommandStreamReceiverHw<GfxFamily>::TbxCommandStreamReceiverHw(ExecutionEnvironment &executionEnvironment,
                                                                  uint32_t rootDeviceIndex,
                                                                  const DeviceBitfield deviceBitfield)
    : BaseClass(executionEnvironment, rootDeviceIndex, deviceBitfield) {

    forceSkipResourceCleanupRequired = true;

    executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->initAubCenter(this->localMemoryEnabled, "", this->getType());
    simulationAubCenter = executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->aubCenter.get();
    UNRECOVERABLE_IF(nullptr == simulationAubCenter);

    aubManager = simulationAubCenter->getAubManager();
    UNRECOVERABLE_IF(nullptr == aubManager);
    allocationMemorySharedWithSimulator = simulationAubCenter->isAllocationMemorySharedWithSimulator();

    this->downloadAllocationImpl = [this](GraphicsAllocation &graphicsAllocation, uint64_t chunkOffset, size_t chunkSize) {
        this->downloadAllocationChunkTbx(graphicsAllocation, chunkOffset, chunkSize);
    };

    this->uploadAllocationChunkImpl = [this](GraphicsAllocation &graphicsAllocation, uint64_t chunkOffset, size_t chunkSize) {
        this->writeAllocationWithAubManager(graphicsAllocation, true, chunkOffset, chunkSize);
    };
}

template <typename GfxFamily>
TbxCommandStreamReceiverHw<GfxFamily>::~TbxCommandStreamReceiverHw() {
    this->unregisterDirectSubmissionFromController();
    this->downloadAllocationImpl = nullptr;
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::writeAllocationWithAubManager(GraphicsAllocation &gfxAllocation, bool isChunkCopy, uint64_t gpuVaChunkOffset, size_t chunkSize) {
    if (shareAllocationMemoryWithSimulator(gfxAllocation)) {
        return;
    }
    this->writeMemoryWithAubManager(gfxAllocation, isChunkCopy, gpuVaChunkOffset, chunkSize);
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::shareAllocationMemoryWithSimulator(GraphicsAllocation &gfxAllocation) {
    if (!allocationMemorySharedWithSimulator) {
        return false;
    }
    auto pageTablesLock = simulationAubCenter->obtainPageTablesLock();
    if (gfxAllocation.isSimulationMemoryShared()) {
        return true;
    }
    const bool isLocalMemory = gfxAllocation.isAllocatedInLocalMemoryPool();
    const bool isUserHostMemory = isNonSvmHostPtrAllocation(gfxAllocation);
    if (gfxAllocation.isSimulationMemorySharingAttempted() || (gfxAllocation.getDriverAllocatedCpuPtr() == nullptr && !isUserHostMemory) || gfxAllocation.isCompressionEnabled() ||
        (isLocalMemory && !this->isWrittenWithAubManager(gfxAllocation)) || isAllocTbxFaultable(&gfxAllocation)) {
        return false;
    }

    uint64_t gpuAddress = 0;
    void *cpuAddress = nullptr;
    size_t size = 0;
    if (!this->getParametersForMemory(gfxAllocation, gpuAddress, cpuAddress, size)) {
        return false;
    }

    const size_t gpuPageSize = gfxAllocation.getUsedPageSize();
    const auto physicalPageSize = std::max(gpuPageSize, MemoryConstants::pageSize64k);
    uint64_t offsetInPhysicalReservation = 0u;
    if (isUserHostMemory) {
        auto pageAlignedCpuAddress = alignDown(cpuAddress, MemoryConstants::pageSize);
        gpuAddress -= ptrDiff(cpuAddress, pageAlignedCpuAddress);
        size = alignSizeWholePage(cpuAddress, size);
        cpuAddress = pageAlignedCpuAddress;
        offsetInPhysicalReservation = gpuAddress & (physicalPageSize - 1);
        gpuAddress -= offsetInPhysicalReservation;
    }
    const size_t physicalReservationSize = isUserHostMemory ? alignUp(static_cast<size_t>(offsetInPhysicalReservation) + size, physicalPageSize) : size;
    if (!isAligned(gpuAddress, physicalPageSize) || !isAligned(physicalReservationSize, physicalPageSize) || !isAligned<MemoryConstants::pageSize>(cpuAddress)) {
        return false;
    }

    auto allocationParams = this->createAllocationParams(gfxAllocation, gpuAddress, nullptr, physicalReservationSize);
    if (isLocalMemory && DeviceBitfield(allocationParams.memoryBanks).count() != 1) {
        return false;
    }
    allocationParams.pageSize = physicalPageSize;
    aub_stream::PhysicalAllocationInfo physicalAllocationInfo{};
    gfxAllocation.setSimulationMemorySharingAttempted(true);
    if (!aubManager->reserveOnlyPhysicalSpace(allocationParams, physicalAllocationInfo)) {
        return false;
    }

    const auto mappedPhysicalAddress = physicalAllocationInfo.physicalAddress + offsetInPhysicalReservation;
    if (!aubManager->mapSystemMemoryToPhysicalAddress(mappedPhysicalAddress, size, MemoryConstants::pageSize, isLocalMemory, cpuAddress)) {
        return false;
    }

    allocationParams.gfxAddress = gpuAddress + offsetInPhysicalReservation;
    allocationParams.size = size;
    allocationParams.pageSize = std::min(gpuPageSize, physicalAllocationInfo.pageSize);
    if (!aubManager->mapGpuVa2(mappedPhysicalAddress, allocationParams)) {
        return false;
    }
    gfxAllocation.setSimulationMemoryShared(true);
    this->getMemoryManager()->setNewResourceBoundOnRegisteredEngines(this->rootDeviceIndex);
    return true;
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::isNonSvmHostPtrAllocation(const GraphicsAllocation &gfxAllocation) {
    auto allocationType = gfxAllocation.getAllocationType();
    const bool isHostPtrAllocationType = allocationType == AllocationType::externalHostPtr ||
                                         allocationType == AllocationType::mapAllocation ||
                                         allocationType == AllocationType::bufferHostMemory;
    return isHostPtrAllocationType && gfxAllocation.getDriverAllocatedCpuPtr() == nullptr && gfxAllocation.getFragmentCount() == 0u &&
           gfxAllocation.getMemoryPool() == MemoryPool::system4KBPages;
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::isAllocTbxFaultable(GraphicsAllocation *gfxAlloc) {
    // indicates host memory not managed by the driver
    if ((gfxAlloc->getDriverAllocatedCpuPtr() == nullptr) ||
        (debugManager.isTbxPageFaultManagerEnabled() == false) ||
        (this->getTbxPageFaultManager() == nullptr)) {
        return false;
    }
    auto allocType = gfxAlloc->getAllocationType();

    if (allocType == AllocationType::bufferHostMemory) {
        return true;
    }
    return false;
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::isAllocationModifiedByHost(GraphicsAllocation &gfxAllocation) {
    return isAllocTbxFaultable(&gfxAllocation) && this->isTbxWritable(gfxAllocation);
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::registerAllocationWithTbxFaultMngrIfTbxFaultable(GraphicsAllocation *gfxAlloc, void *cpuAddress, size_t size) {
    if (!isAllocTbxFaultable(gfxAlloc)) {
        return;
    }
    auto bank = this->getMemoryBank(gfxAlloc);
    if (bank == 0u || gfxAlloc->storageInfo.cloningOfPageTables) {
        bank = GraphicsAllocation::defaultBank;
    }
    auto faultManager = getTbxPageFaultManager();
    faultManager->insertAllocation(this, gfxAlloc, bank, cpuAddress, size);
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::allowCPUMemoryAccessIfTbxFaultable(GraphicsAllocation *gfxAlloc, void *cpuAddress, size_t size) {
    if (!isAllocTbxFaultable(gfxAlloc)) {
        return;
    }
    auto faultManager = getTbxPageFaultManager();
    faultManager->allowCPUMemoryAccess(cpuAddress, size);
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::protectCPUMemoryAccessIfTbxFaultable(GraphicsAllocation *gfxAlloc, void *cpuAddress, size_t size) {
    if (!isAllocTbxFaultable(gfxAlloc)) {
        return;
    }
    auto faultManager = getTbxPageFaultManager();
    faultManager->protectCPUMemoryAccess(cpuAddress, size);
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::protectCPUMemoryFromWritesIfTbxFaultable(GraphicsAllocation *gfxAlloc, void *cpuAddress, size_t size) {
    if (!isAllocTbxFaultable(gfxAlloc)) {
        return;
    }
    auto faultManager = getTbxPageFaultManager();
    faultManager->protectCpuMemoryFromWrites(cpuAddress, size);
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::initializeEngine() {
    if (!isEngineInitialized) {
        isEngineInitialized = true;

        if (hardwareContextController) {
            hardwareContextController->createHardwareContexts(*aubManager);
            hardwareContextController->initialize();
            return;
        }
    }
}

template <typename GfxFamily>
CommandStreamReceiver *TbxCommandStreamReceiverHw<GfxFamily>::create(const std::string &baseName,
                                                                     bool withAubDump,
                                                                     ExecutionEnvironment &executionEnvironment,
                                                                     uint32_t rootDeviceIndex,
                                                                     const DeviceBitfield deviceBitfield) {
    TbxCommandStreamReceiverHw<GfxFamily> *csr;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex];
    auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();
    auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();
    if (withAubDump) {
        auto localMemoryEnabled = gfxCoreHelper.getEnableLocalMemory(hwInfo);
        auto fullName = AUBCommandStreamReceiver::createFullFilePath(hwInfo, rootDeviceEnvironment.getReleaseHelper(), baseName, rootDeviceIndex);
        if (debugManager.flags.AUBDumpCaptureFileName.get() != "unk") {
            fullName.assign(debugManager.flags.AUBDumpCaptureFileName.get());
        }
        rootDeviceEnvironment.initAubCenter(localMemoryEnabled, fullName, CommandStreamReceiverType::tbxWithAub);

        csr = new CommandStreamReceiverWithAUBDump<TbxCommandStreamReceiverHw<GfxFamily>>(baseName, executionEnvironment, rootDeviceIndex, deviceBitfield);

        auto aubCenter = rootDeviceEnvironment.aubCenter.get();
        UNRECOVERABLE_IF(nullptr == aubCenter);

        auto subCaptureCommon = aubCenter->getSubCaptureCommon();
        UNRECOVERABLE_IF(nullptr == subCaptureCommon);

        if (subCaptureCommon->subCaptureMode > AubSubCaptureManager::SubCaptureMode::off) {
            csr->subCaptureManager = std::make_unique<AubSubCaptureManager>(fullName, *subCaptureCommon, ApiSpecificConfig::getRegistryPath());
        }

        if (!csr->aubManager->isOpen()) {
            const auto aubFilePath = csr->subCaptureManager ? csr->subCaptureManager->getSubCaptureFileName("") : fullName;
            AUBCommandStreamReceiver::createDirectoriesForFilePath(aubFilePath);
            csr->aubManager->open(aubFilePath);
            UNRECOVERABLE_IF(!csr->aubManager->isOpen());
        }
    } else {
        csr = new TbxCommandStreamReceiverHw<GfxFamily>(executionEnvironment, rootDeviceIndex, deviceBitfield);
    }
    return csr;
}

template <typename GfxFamily>
SubmissionStatus TbxCommandStreamReceiverHw<GfxFamily>::flush(BatchBuffer &batchBuffer, ResidencyContainer &allocationsForResidency) {
    if (subCaptureManager) {
        aubManager->pause(false);
    }

    initializeEngine();

    // Write our batch buffer
    auto pBatchBuffer = ptrOffset(batchBuffer.commandBufferAllocation->getUnderlyingBuffer(), batchBuffer.startOffset);
    auto batchBufferGpuAddress = ptrOffset(batchBuffer.commandBufferAllocation->getGpuAddress(), batchBuffer.startOffset);
    auto currentOffset = batchBuffer.usedSize;
    DEBUG_BREAK_IF(currentOffset < batchBuffer.startOffset);
    auto sizeBatchBuffer = currentOffset - batchBuffer.startOffset;
    auto overrideRingHead = false;

    auto submissionTaskCount = this->taskCount + 1;
    allocationsForResidency.push_back(batchBuffer.commandBufferAllocation);
    batchBuffer.commandBufferAllocation->updateResidencyTaskCount(submissionTaskCount, this->osContext->getContextId());
    batchBuffer.commandBufferAllocation->updateTaskCount(submissionTaskCount, osContext->getContextId());

    // Write only the new command buffer chunk to avoid overwriting data being executed by TBX
    this->writeBatchBufferToSimulation(batchBuffer);

    // Write allocations for residency
    processResidency(allocationsForResidency, 0u);

    if (subCaptureManager) {
        auto status = subCaptureManager->getSubCaptureStatus();
        if (!status.wasActiveInPreviousEnqueue && status.isActive) {
            overrideRingHead = true;
        }
        if (!status.wasActiveInPreviousEnqueue && !status.isActive) {
            aubManager->pause(true);
        }
    }

    batchBuffer.allocationsForResidency = &allocationsForResidency;

    if (this->directSubmission.get() || this->blitterDirectSubmission.get()) {
        bool dispatched = this->directSubmission.get() ? this->directSubmission->dispatchCommandBuffer(batchBuffer, *this->flushStamp.get())
                                                       : this->blitterDirectSubmission->dispatchCommandBuffer(batchBuffer, *this->flushStamp.get());
        if (!dispatched) {
            return this->directSubmission.get() ? this->directSubmission->getDispatchStatus() : this->blitterDirectSubmission->getDispatchStatus();
        }
        return SubmissionStatus::success;
    }

    submitBatchBufferTbx(
        batchBufferGpuAddress, pBatchBuffer, sizeBatchBuffer,
        this->getMemoryBank(batchBuffer.commandBufferAllocation),
        this->getPPGTTAdditionalBits(batchBuffer.commandBufferAllocation),
        overrideRingHead);

    if (subCaptureManager) {
        pollForCompletion();
        subCaptureManager->disableSubCapture();
    }

    return SubmissionStatus::success;
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::submitBatchBufferTbx(uint64_t batchBufferGpuAddress, const void *batchBuffer, size_t batchBufferSize, uint32_t memoryBank, uint64_t entryBits, bool overrideRingHead) {
    if (hardwareContextController && batchBufferSize) {
        hardwareContextController->submit(batchBufferGpuAddress, batchBuffer, batchBufferSize, memoryBank, MemoryConstants::pageSize64k, overrideRingHead);
    }
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::pollForCompletion(bool skipTaskCountCheck) {
    if (!hardwareContextController || !this->pollForCompletionEnabled || this->driverUnloadWaitTimedOut) {
        return;
    }
    const auto timeoutMs = this->getActiveDriverUnloadWaitTimeoutMs();
    if (timeoutMs < 0) {
        hardwareContextController->pollForCompletion();
        return;
    }
    constexpr uint32_t maxBoundedPollTimeoutMs = std::numeric_limits<uint32_t>::max() - 1;
    const auto pollTimeoutMs = static_cast<uint32_t>(std::min<int64_t>(timeoutMs, maxBoundedPollTimeoutMs));
    if (!hardwareContextController->pollForCompletionWithTimeout(pollTimeoutMs)) {
        this->markDriverUnloadWaitTimedOut(timeoutMs);
    }
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::writeMemory(GraphicsAllocation &gfxAllocation, bool isChunkCopy, uint64_t gpuVaChunkOffset, size_t chunkSize) {
    uint64_t gpuAddress;
    void *cpuAddress;
    size_t size;

    if (!this->getParametersForMemory(gfxAllocation, gpuAddress, cpuAddress, size)) {
        return false;
    }

    auto allocType = gfxAllocation.getAllocationType();
    this->registerAllocationWithTbxFaultMngrIfTbxFaultable(&gfxAllocation, cpuAddress, size);

    if (!isChunkCopy && !this->isTbxWritable(gfxAllocation)) {
        return false;
    }

    this->protectCPUMemoryFromWritesIfTbxFaultable(&gfxAllocation, cpuAddress, size);

    initializeEngine();

    this->writeAllocationWithAubManager(gfxAllocation, isChunkCopy, gpuVaChunkOffset, chunkSize);

    if (AubHelper::isOneTimeAubWritableAllocationType(allocType)) {
        this->setTbxWritable(false, gfxAllocation);
    }
    this->protectCPUMemoryAccessIfTbxFaultable(&gfxAllocation, cpuAddress, size);

    return true;
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::writeMMIO(uint32_t offset, uint32_t value) {
    if (hardwareContextController) {
        hardwareContextController->writeMMIO(offset, value);
    }
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::expectMemory(const void *gfxAddress, const void *srcAddress,
                                                         size_t length, uint32_t compareOperation) {
    if (hardwareContextController) {
        auto readMemory = std::make_unique_for_overwrite<char[]>(length);
        // note: memory bank should not matter assuming that we call expect on the memory that was previously allocated
        hardwareContextController->readMemory((uint64_t)gfxAddress, readMemory.get(), length, this->getMemoryBankForGtt(), MemoryConstants::pageSize64k);
        auto isMemoryEqual = (memcmp(readMemory.get(), srcAddress, length) == 0);
        auto isEqualMemoryExpected = (compareOperation == aub_stream::CompareOperationValues::CompareEqual);
        hardwareContextController->expectMemory(reinterpret_cast<uint64_t>(gfxAddress), srcAddress, length, compareOperation);
        return (isMemoryEqual == isEqualMemoryExpected);
    }

    return BaseClass::expectMemory(gfxAddress, srcAddress, length, compareOperation);
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::writePooledMemory(SharedPoolAllocation &sharedPoolAllocation, bool initFullPageTables) {
    auto &gfxAllocation = *sharedPoolAllocation.getGraphicsAllocation();

    auto writeMemoryOperation = [&]() {
        constexpr uint32_t allBanks = std::numeric_limits<uint32_t>::max();
        if (initFullPageTables && gfxAllocation.isTbxWritable(allBanks)) {
            writeMemory(gfxAllocation, false, 0, 0);
        }

        [[maybe_unused]] const auto writeMemoryStatus = writeMemory(gfxAllocation, true, sharedPoolAllocation.getOffset(), sharedPoolAllocation.getSize());
        DEBUG_BREAK_IF(!writeMemoryStatus);
        gfxAllocation.setTbxWritable(false, allBanks);
    };

    if (auto mutex = sharedPoolAllocation.getMutex(); mutex) {
        std::lock_guard<std::mutex> lock(*mutex);
        writeMemoryOperation();
    } else {
        writeMemoryOperation();
    }
}

template <typename GfxFamily>
TaskCountType TbxCommandStreamReceiverHw<GfxFamily>::peekCompletedTaskCount() const {
    if (this->getTagAllocation() == nullptr) {
        return 0u;
    }

    return getCompletedTaskCountFromTags(this->getTagAddress());
}

template <typename GfxFamily>
TaskCountType TbxCommandStreamReceiverHw<GfxFamily>::getCompletedTaskCountFromTags(const volatile TagAddressType *tags) const {
    auto completedTaskCount = std::numeric_limits<TaskCountType>::max();
    for (uint32_t i = 0; i < this->activePartitions; i++) {
        completedTaskCount = std::min(completedTaskCount, static_cast<TaskCountType>(*tags));
        tags = ptrOffset(tags, this->immWritePostSyncWriteOffset);
    }
    return completedTaskCount;
}

template <typename GfxFamily>
TaskCountType TbxCommandStreamReceiverHw<GfxFamily>::readCompletedTaskCountFromSimulator() {
    auto &tagAllocation = *this->getTagAllocation();
    uint64_t tagsGpuAddress = 0;
    void *tagsCpuAddress = nullptr;
    size_t tagAllocationSize = 0;
    this->getParametersForMemory(tagAllocation, tagsGpuAddress, tagsCpuAddress, tagAllocationSize);
    const size_t tagsSize = (this->activePartitions - 1) * this->immWritePostSyncWriteOffset + sizeof(TagAddressType);
    std::vector<uint8_t> tags(tagsSize);
    hardwareContextController->readMemory(tagsGpuAddress, tags.data(), tagsSize, this->getMemoryBank(&tagAllocation), tagAllocation.getUsedPageSize());
    return getCompletedTaskCountFromTags(reinterpret_cast<const TagAddressType *>(tags.data()));
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::isTaskCountCompletedByDevice(TaskCountType taskCount) {
    return readCompletedTaskCountFromSimulator() >= taskCount;
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::resubmitStarvedHardwareContexts() {
    auto lastResubmitTime = lastStarvedHardwareContextsResubmitTime.load();
    const auto currentTime = HostClock::getCurrentTimeInNs();
    if ((currentTime - lastResubmitTime) < getStarvedHardwareContextsResubmitIntervalNs() ||
        !lastStarvedHardwareContextsResubmitTime.compare_exchange_strong(lastResubmitTime, currentTime)) {
        return;
    }

    const auto &engines = this->executionEnvironment.memoryManager->getRegisteredEngines(this->rootDeviceIndex);
    const auto firstEngineIndex = nextStarvedHardwareContextsEngineIndex.load();
    for (size_t i = 0; i < engines.size(); i++) {
        const auto engineIndex = (firstEngineIndex + i) % engines.size();
        auto csr = engines[engineIndex].commandStreamReceiver;
        if (!csr->isTbxMode() || csr->peekTaskCount() == 0) {
            continue;
        }
        auto tbxCsr = static_cast<TbxCommandStreamReceiverHw<GfxFamily> *>(csr);
        auto lock = tbxCsr->tryObtainUniqueOwnership();
        if (!lock.owns_lock() || !tbxCsr->hardwareContextController || !tbxCsr->getTagAllocation()) {
            continue;
        }
        if (tbxCsr->peekTaskCount() > tbxCsr->readCompletedTaskCountFromSimulator()) {
            tbxCsr->hardwareContextController->resubmitInactiveContexts();
            nextStarvedHardwareContextsEngineIndex = engineIndex + 1;
            return;
        }
    }
}

template <typename GfxFamily>
TaskCountType TbxCommandStreamReceiverHw<GfxFamily>::waitForCompletionOfTaskCount(TaskCountType taskCountToWait) {
    this->flushTagUpdateIfRequired(taskCountToWait);

    volatile TagAddressType *pollAddress = this->getTagAddress();
    const auto waitStartTime = HostClock::getCurrentTimeInNs();
    for (uint32_t i = 0; i < this->activePartitions; i++) {
        while (*pollAddress < taskCountToWait) {
            if (this->hasDriverUnloadWaitTimedOut(waitStartTime)) {
                return this->peekCompletedTaskCount();
            }
            this->downloadAllocation(*this->getTagAllocation());
            this->resubmitStarvedHardwareContexts();
            const auto elapsedMs = static_cast<uint64_t>(HostClock::getElapsedTimeInMs(waitStartTime, HostClock::getCurrentTimeInNs()));
            if (elapsedMs > this->getNonBlockingDownloadTimeoutMs()) {
                break;
            }
        }
        pollAddress = ptrOffset(pollAddress, this->immWritePostSyncWriteOffset);
    }
    return this->peekCompletedTaskCount();
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::executeDownloadAllocations(TaskCountType taskCountToWait) {
    const uint32_t contextId = this->osContext->getContextId();
    TaskCountType highestPendingAllocationTaskCount = 0u;

    // download allocations that are completed, and remove them from the list
    for (auto it = this->allocationsForDownload.begin(); it != this->allocationsForDownload.end();) {
        auto graphicsAllocation = *it;
        const auto allocationTaskCount = graphicsAllocation->getTaskCount(contextId);
        const bool isAllocationTaskCompleted = !graphicsAllocation->isUsedByOsContext(contextId) ||
                                               (allocationTaskCount <= taskCountToWait);

        if (isAllocationModifiedByHost(*graphicsAllocation)) {
            it = this->allocationsForDownload.erase(it);
        } else if (isAllocationTaskCompleted) {
            this->downloadAllocation(*graphicsAllocation);
            it = this->allocationsForDownload.erase(it);
        } else {
            // not completed yet, move to the next allocation
            ++it;
            if (allocationTaskCount > highestPendingAllocationTaskCount) {
                highestPendingAllocationTaskCount = allocationTaskCount;
            }
        }
    }

    if (!this->allocationsForDownload.empty()) {
        const auto completedTaskCount = this->waitForCompletionOfTaskCount(highestPendingAllocationTaskCount);

        for (auto it = this->allocationsForDownload.begin(); it != this->allocationsForDownload.end();) {
            auto graphicsAllocation = *it;
            const auto allocationTaskCount = graphicsAllocation->getTaskCount(contextId);
            const bool isAllocationTaskCompleted = !graphicsAllocation->isUsedByOsContext(contextId) ||
                                                   (allocationTaskCount <= completedTaskCount);

            if (isAllocationTaskCompleted) {
                this->downloadAllocation(*graphicsAllocation);
                it = this->allocationsForDownload.erase(it);
            } else {
                PRINT_STRING(debugManager.flags.PrintDebugMessages.get(), stdout, "Allocation %p is not completed yet and in effect not downloaded, taskCount: %llu, completedTaskCount: %llu\n",
                             graphicsAllocation, allocationTaskCount, completedTaskCount);
                DEBUG_BREAK_IF(!this->driverUnloadWaitTimedOut);
                ++it;
            }
        }
    }
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::downloadSubmittedAllocationsWithoutRetiring(TaskCountType taskCount) {
    const uint32_t contextId = this->osContext->getContextId();
    for (auto it = this->allocationsForDownload.begin(); it != this->allocationsForDownload.end();) {
        auto graphicsAllocation = *it;
        if (isAllocationModifiedByHost(*graphicsAllocation)) {
            it = this->allocationsForDownload.erase(it);
            continue;
        }
        if (!graphicsAllocation->isUsedByOsContext(contextId) || graphicsAllocation->getTaskCount(contextId) <= taskCount) {
            this->downloadAllocation(*graphicsAllocation);
        }
        ++it;
    }
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::flushSubmissionsAndDownloadAllocations(TaskCountType taskCountToWait, bool skipAllocationsDownload) {
    this->flushBatchedSubmissions();

    if (this->latestFlushedTaskCount < taskCountToWait) {
        this->flushTagUpdate();
    }

    volatile TagAddressType *pollAddress = this->getTagAddress();
    const auto waitStartTime = HostClock::getCurrentTimeInNs();
    for (uint32_t i = 0; i < this->activePartitions; i++) {
        while (*pollAddress < this->latestFlushedTaskCount) {
            if (this->hasDriverUnloadWaitTimedOut(waitStartTime)) {
                return;
            }
            this->downloadAllocation(*this->getTagAllocation());
            this->resubmitStarvedHardwareContexts();
        }
        pollAddress = ptrOffset(pollAddress, this->immWritePostSyncWriteOffset);
    }

    if (skipAllocationsDownload) {
        return;
    }

    auto lockCSR = this->obtainUniqueOwnership();
    this->executeDownloadAllocations(taskCountToWait);
}

template <typename GfxFamily>
WaitStatus TbxCommandStreamReceiverHw<GfxFamily>::waitForTaskCountWithKmdNotifyFallback(TaskCountType taskCountToWait, FlushStamp flushStampToWait, bool useQuickKmdSleep, QueueThrottle throttle) {
    flushSubmissionsAndDownloadAllocations(taskCountToWait, false);
    return BaseClass::waitForTaskCountWithKmdNotifyFallback(taskCountToWait, flushStampToWait, useQuickKmdSleep, throttle);
}

template <typename GfxFamily>
WaitStatus TbxCommandStreamReceiverHw<GfxFamily>::waitForCompletionWithTimeout(const WaitParams &params, TaskCountType taskCountToWait) {
    flushSubmissionsAndDownloadAllocations(taskCountToWait, params.skipTbxDownload);
    return BaseClass::waitForCompletionWithTimeout(params, taskCountToWait);
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::processEviction() {
    auto lockCSR = this->obtainUniqueOwnership();
    BaseClass::processEviction();
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::makeNonResident(GraphicsAllocation &gfxAllocation) {
    auto lock = this->obtainUniqueOwnership();
    if (gfxAllocation.isResident(osContext->getContextId()) && !gfxAllocation.isSimulationMemoryShared() &&
        (GraphicsAllocation::isSuitableForDownload(gfxAllocation.getAllocationType()) || debugManager.flags.TbxDownloadAllAllocations.get())) {
        this->allocationsForDownload.insert(&gfxAllocation);
    }
    BaseClass::makeNonResident(gfxAllocation);
}

template <typename GfxFamily>
SubmissionStatus TbxCommandStreamReceiverHw<GfxFamily>::processResidency(ResidencyContainer &allocationsForResidency, uint32_t handleId) {

    for (auto &gfxAllocation : allocationsForResidency) {
        if (dumpTbxNonWritable) {
            this->setTbxWritable(true, *gfxAllocation);
        }
        if (!writeMemory(*gfxAllocation)) {
            DEBUG_BREAK_IF(!((gfxAllocation->getUnderlyingBufferSize() == 0) ||
                             !this->isTbxWritable(*gfxAllocation)));
        }
        gfxAllocation->updateResidencyTaskCount(this->taskCount + 1, this->osContext->getContextId());
    }

    if (this->executionEnvironment.rootDeviceEnvironments[this->rootDeviceIndex]->memoryOperationsInterface) {
        this->executionEnvironment.rootDeviceEnvironments[this->rootDeviceIndex]->memoryOperationsInterface->processFlushResidency(this);
    }

    dumpTbxNonWritable = false;
    return SubmissionStatus::success;
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::downloadAllocationChunkTbx(GraphicsAllocation &gfxAllocation, uint64_t chunkOffset, size_t chunkSize) {
    if (gfxAllocation.isSimulationMemoryShared()) {
        return;
    }

    uint64_t gpuAddress = 0;
    void *cpuAddress = nullptr;
    size_t allocSize = 0;

    this->getParametersForMemory(gfxAllocation, gpuAddress, cpuAddress, allocSize);

    DEBUG_BREAK_IF(chunkOffset + chunkSize > allocSize);

    gpuAddress += chunkOffset;
    cpuAddress = ptrOffset(cpuAddress, static_cast<size_t>(chunkOffset));

    this->allowCPUMemoryAccessIfTbxFaultable(&gfxAllocation, cpuAddress, chunkSize);

    if (hardwareContextController) {
        hardwareContextController->readMemory(gpuAddress, cpuAddress, chunkSize,
                                              this->getMemoryBank(&gfxAllocation), gfxAllocation.getUsedPageSize());
        this->protectCPUMemoryFromWritesIfTbxFaultable(&gfxAllocation, cpuAddress, chunkSize);
    }
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::downloadAllocations(bool blockingWait, TaskCountType taskCount) {
    volatile TagAddressType *pollAddress = this->getTagAddress();

    auto waitTaskCount = std::min(taskCount, this->latestFlushedTaskCount.load());

    for (uint32_t i = 0; i < this->activePartitions; i++) {
        if (*pollAddress < waitTaskCount) {
            this->downloadAllocation(*this->getTagAllocation());
            this->resubmitStarvedHardwareContexts();

            const auto waitStartTime = HostClock::getCurrentTimeInNs();

            while (*pollAddress < waitTaskCount) {
                if (this->hasDriverUnloadWaitTimedOut(waitStartTime)) {
                    return;
                }
                if (!blockingWait) {
                    // Additional delay to reach PC in case of Event wait
                    const auto timeDiff = static_cast<uint64_t>(HostClock::getElapsedTimeInMs(waitStartTime, HostClock::getCurrentTimeInNs()));
                    if (timeDiff > getNonBlockingDownloadTimeoutMs()) {
                        auto lockCSR = this->obtainUniqueOwnership();
                        this->downloadSubmittedAllocationsWithoutRetiring(waitTaskCount);
                        return;
                    }
                }
                this->downloadAllocation(*this->getTagAllocation());
                this->resubmitStarvedHardwareContexts();
            }
        }

        pollAddress = ptrOffset(pollAddress, this->immWritePostSyncWriteOffset);
    }
    auto lockCSR = this->obtainUniqueOwnership();
    this->executeDownloadAllocations(waitTaskCount);
}

template <typename GfxFamily>
uint32_t TbxCommandStreamReceiverHw<GfxFamily>::getMaskAndValueForPollForCompletion() const {
    return 0x100;
}

template <typename GfxFamily>
bool TbxCommandStreamReceiverHw<GfxFamily>::getpollNotEqualValueForPollForCompletion() const {
    return false;
}

template <typename GfxFamily>
AubSubCaptureStatus TbxCommandStreamReceiverHw<GfxFamily>::checkAndActivateAubSubCapture(const std::string &kernelName) {
    if (!subCaptureManager) {
        return {false, false};
    }

    auto status = subCaptureManager->checkAndActivateSubCapture(kernelName);
    if (status.isActive && !status.wasActiveInPreviousEnqueue) {
        dumpTbxNonWritable = true;
    }
    return status;
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::dumpAllocation(GraphicsAllocation &gfxAllocation) {
    if (!hardwareContextController) {
        return;
    }

    bool isBcsCsr = EngineHelpers::isBcs(this->osContext->getEngineType());

    if (isBcsCsr != gfxAllocation.getAubInfo().bcsDumpOnly) {
        return;
    }

    if (debugManager.flags.AUBDumpAllocsOnEnqueueReadOnly.get() || debugManager.flags.AUBDumpAllocsOnEnqueueSVMMemcpyOnly.get()) {
        if (!gfxAllocation.isAllocDumpable()) {
            return;
        }
        gfxAllocation.setAllocDumpable(false, isBcsCsr);
    }

    auto dumpFormat = AubAllocDump::getDumpFormat(gfxAllocation);
    auto surfaceInfo = std::unique_ptr<aub_stream::SurfaceInfo>(AubAllocDump::getDumpSurfaceInfo<GfxFamily>(gfxAllocation, *this->peekGmmHelper(), dumpFormat));
    if (surfaceInfo) {
        hardwareContextController->pollForCompletion();
        hardwareContextController->dumpSurface(*surfaceInfo.get());
    }
}

template <typename GfxFamily>
void TbxCommandStreamReceiverHw<GfxFamily>::removeDownloadAllocation(GraphicsAllocation *alloc) {
    auto lockCSR = this->obtainUniqueOwnership();

    this->allocationsForDownload.erase(alloc);

    auto faultManager = getTbxPageFaultManager();
    if (faultManager != nullptr) {
        faultManager->removeAllocation(alloc);
    }
}
} // namespace NEO
