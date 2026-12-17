/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/cmdlist/cmdlist.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/debugger/debugger_l0.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/bcs_split_settings.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/cpu_copy_helper.h"
#include "shared/source/helpers/engine_control.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/memory_manager/internal_allocation_storage.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/memory_manager/prefetch_manager.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"
#include "shared/source/utilities/pool_allocators.h"
#include "shared/source/utilities/tag_allocator.h"

#include "level_zero/core/source/cmdlist/cmdlist_launch_params.h"
#include "level_zero/core/source/cmdlist/pnext_helpers.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/device/bcs_split.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/core/source/kernel/kernel_imp.h"
#include "level_zero/core/source/module/module_imp.h"
#include "level_zero/core/source/semaphore/external_semaphore_imp.h"
#include "level_zero/experimental/source/graph/graph.h"
#include "level_zero/tools/source/metrics/metric.h"

#include <algorithm>

namespace L0 {

void NEO_HOST_FUNCTION_CALLBACK CommandList::semaphoreWaitHostFunction(void *data) {
    DEBUG_BREAK_IF(data == nullptr);
    auto extSemaphoreHostFnData = static_cast<ExternalSemaphoreHostFunctionData *>(data);
    auto &cmdList = extSemaphoreHostFnData->cmdList;
    auto osInterface = cmdList.device->getOsInterface();
    DEBUG_BREAK_IF(osInterface == nullptr);

    ExternalSemaphoreImp::semaphoreWait(*osInterface->getDriverModel(), extSemaphoreHostFnData->operationData);

    if (cmdList.isImmediateType()) {
        std::lock_guard<std::mutex> lock(cmdList.externalSemaphoreHostFunctionDataMutex);
        cmdList.externalSemaphoreHostFunctionData.erase(extSemaphoreHostFnData->self);
    }
}

void NEO_HOST_FUNCTION_CALLBACK CommandList::semaphoreSignalHostFunction(void *data) {
    DEBUG_BREAK_IF(data == nullptr);
    auto extSemaphoreHostFnData = static_cast<ExternalSemaphoreHostFunctionData *>(data);
    auto &cmdList = extSemaphoreHostFnData->cmdList;
    auto osInterface = cmdList.device->getOsInterface();
    DEBUG_BREAK_IF(osInterface == nullptr);

    ExternalSemaphoreImp::semaphoreSignal(*osInterface->getDriverModel(), extSemaphoreHostFnData->operationData);

    if (cmdList.isImmediateType()) {
        std::lock_guard<std::mutex> lock(cmdList.externalSemaphoreHostFunctionDataMutex);
        cmdList.externalSemaphoreHostFunctionData.erase(extSemaphoreHostFnData->self);
    }
}

CmdListNonUniformLaunch::CmdListNonUniformLaunch(const CmdListNonUniformLaunchArgs &launchArgs) : args(launchArgs) {
    struct DimensionSegment {
        uint32_t groupSize;
        uint32_t groupStart;
        uint32_t groupCount;
    };
    constexpr uint32_t maxSegmentsPerDimension = 2u;
    std::array<std::array<DimensionSegment, maxSegmentsPerDimension>, 3> segments{};
    std::array<uint32_t, 3> segmentCount{};

    for (uint32_t dim = 0u; dim < 3u; dim++) {
        const auto groupSize = this->args.enqueuedGroupSize[dim];
        const auto fullGroupCount = this->args.globalWorkSize[dim] / groupSize;
        const auto remainder = this->args.globalWorkSize[dim] % groupSize;
        if (fullGroupCount > 0u) {
            segments[dim][segmentCount[dim]++] = {groupSize, 0u, fullGroupCount};
        }
        if (remainder > 0u) {
            segments[dim][segmentCount[dim]++] = {remainder, fullGroupCount, 1u};
        }
        this->totalGroupCount[dim] = fullGroupCount + (remainder > 0u ? 1u : 0u);
    }

    for (uint32_t z = 0u; z < segmentCount[2]; z++) {
        for (uint32_t y = 0u; y < segmentCount[1]; y++) {
            for (uint32_t x = 0u; x < segmentCount[0]; x++) {
                const auto &segmentX = segments[0][x];
                const auto &segmentY = segments[1][y];
                const auto &segmentZ = segments[2][z];
                this->regions[this->regionCount++] = {
                    .groupSize = {segmentX.groupSize, segmentY.groupSize, segmentZ.groupSize},
                    .groupStart = {segmentX.groupStart, segmentY.groupStart, segmentZ.groupStart},
                    .groupCount = {segmentX.groupCount, segmentY.groupCount, segmentZ.groupCount}};
            }
        }
    }
}

CommandList::CommandList(uint32_t numIddsPerBlock) : commandContainer(numIddsPerBlock) {}

void CommandList::initializeFlatCapture() {
    this->flatCapture = std::make_unique<RecordedApiCommands>();
}

void CommandList::resetFlatCapture() {
    if (flatCapture) {
        flatCapture->reset();
    }
}

bool CommandList::containsSystemAllocation(const NEO::ResidencyContainer &residencyContainer) {
    for (const auto allocation : residencyContainer) {
        if (allocation != nullptr && isUsingSystemAllocation(allocation->getAllocationType())) {
            return true;
        }
    }
    return false;
}

bool CommandList::isKernelUsingSystemMemory(const KernelImp &kernel, bool sharedSystemAllocationsAllowed) {
    const auto &argumentsResidencyContainer = kernel.getArgumentsResidencyContainer();

    if (sharedSystemAllocationsAllowed) {
        const auto &kernelArgInfos = kernel.getKernelArgInfos();
        for (size_t index = 0; index < argumentsResidencyContainer.size(); index++) {
            const auto argValue = index < kernelArgInfos.size() ? kernelArgInfos[index].value : nullptr;
            if (isUsingSystemMemory(argValue, argumentsResidencyContainer[index], true)) {
                return true;
            }
        }
    } else if (containsSystemAllocation(argumentsResidencyContainer)) {
        return true;
    }

    return containsSystemAllocation(kernel.getInternalResidencyContainer());
}

CommandList::~CommandList() {
    if (cmdQImmediate) {
        cmdQImmediate->destroy();
    }
    for (auto copyOffloadQueue : cmdQImmediateCopyOffload) {
        if (copyOffloadQueue) {
            copyOffloadQueue->destroy();
        }
    }
    for (auto copyOffloadStreamCmdList : copyOffloadSubCmdLists) {
        if (copyOffloadStreamCmdList) {
            copyOffloadStreamCmdList->destroy();
        }
    }
    removeDeallocationContainerData();
    if (!isImmediateType()) {
        removeHostPtrAllocations();
    }
    removeMemoryPrefetchAllocations();
    printfKernelContainer.clear();
    if (graphCapture && (false == graphCapture->wasPreallocated())) {
        delete graphCapture;
    }
}

ze_result_t CommandList::visit(const ze_command_visit_ext_desc_t *desc) {
    if (nullptr == this->flatCapture) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    return flatCapture->visit(desc);
}

void CommandList::disableFlatCapture() {
    flatCapture.reset();
}

void CommandList::storePrintfKernel(Kernel *kernel) {
    auto it = std::find_if(this->printfKernelContainer.begin(), this->printfKernelContainer.end(), [&kernel](const auto &kernelWeakPtr) { return kernelWeakPtr.lock().get() == kernel; });

    if (it == this->printfKernelContainer.end()) {
        auto module = static_cast<const ModuleImp *>(&static_cast<KernelImp *>(kernel)->getParentModule());
        this->printfKernelContainer.push_back(module->getPrintfKernelWeakPtr(kernel->toHandle()));
    }
}

void CommandList::removeHostPtrAllocations() {
    auto memoryManager = device ? device->getNEODevice()->getMemoryManager() : nullptr;

    bool restartDirectSubmission = !this->hostPtrMap.empty() && memoryManager && device->getNEODevice()->getRootDeviceEnvironment().getProductHelper().restartDirectSubmissionForHostptrFree();
    if (restartDirectSubmission) {
        const auto &engines = memoryManager->getRegisteredEngines(device->getRootDeviceIndex());
        for (const auto &engine : engines) {
            engine.commandStreamReceiver->stopDirectSubmission(false, true);
        }
    }

    for (auto &allocation : hostPtrMap) {
        UNRECOVERABLE_IF(memoryManager == nullptr);
        memoryManager->freeGraphicsMemory(allocation.second);
    }

    if (restartDirectSubmission) {
        const auto &engines = memoryManager->getRegisteredEngines(device->getRootDeviceIndex());
        for (const auto &engine : engines) {
            if (engine.commandStreamReceiver->isAnyDirectSubmissionEnabled()) {
                engine.commandStreamReceiver->flushTagUpdate();
            }
        }
    }

    hostPtrMap.clear();
}

void CommandList::removeMemoryPrefetchAllocations() {
    if (this->performMemoryPrefetch) {
        auto prefetchManager = this->device->getDriverHandle()->getMemoryManager()->getPrefetchManager();
        if (prefetchManager) {
            prefetchManager->removeAllocations(prefetchContext);
        }
        performMemoryPrefetch = false;
    }
}

void CommandList::storeAppendResourcesForReuse() {
    for (auto &patternAlloc : this->patternAllocations) {
        device->storeReusableAllocation(*patternAlloc);
    }
    this->patternAllocations.clear();
    for (auto &patternTag : this->patternTags) {
        patternTag->returnTag();
    }
    this->patternTags.clear();
    for (auto &timestampsDataAllocation : this->queryKernelTimestampsDataAllocations) {
        if (timestampsDataAllocation->isView()) {
            device->getNEODevice()->getDeviceTimestampViewPoolAllocator().free(timestampsDataAllocation);
        } else {
            device->storeReusableAllocation(*timestampsDataAllocation);
        }
    }
    this->queryKernelTimestampsDataAllocations.clear();
    this->queryKernelTimestampsDataUsedSize = 0;
}

NEO::GraphicsAllocation *CommandList::reserveQueryKernelTimestampsData(size_t size, size_t &offsetInAllocation) {
    auto &allocations = this->queryKernelTimestampsDataAllocations;
    if (allocations.empty() || this->queryKernelTimestampsDataUsedSize + size > allocations.back()->getUnderlyingBufferSize()) {
        auto neoDevice = device->getNEODevice();
        auto &timestampViewPoolAllocator = neoDevice->getDeviceTimestampViewPoolAllocator();
        auto immediateCsr = isImmediateType() ? getCsr(false) : nullptr;
        constexpr auto allocationType = NEO::AllocationType::gpuTimestampDeviceBuffer;

        if (immediateCsr != nullptr && !allocations.empty()) {
            auto retiredAllocation = allocations.back();
            allocations.pop_back();
            const auto taskCount = immediateCsr->peekTaskCount() + 1;
            if (retiredAllocation->isView()) {
                timestampViewPoolAllocator.free(retiredAllocation, {{immediateCsr, taskCount}});
            } else {
                immediateCsr->getInternalAllocationStorage()->storeAllocationWithTaskCount(std::unique_ptr<NEO::GraphicsAllocation>(retiredAllocation), NEO::AllocationUsage::REUSABLE_ALLOCATION, taskCount);
            }
        }

        const size_t alignedSize = alignUp<size_t>(size, MemoryConstants::pageSize64k);
        NEO::GraphicsAllocation *allocation = nullptr;
        if (NEO::TimestampViewPoolAllocator::isEnabled(neoDevice->getProductHelper())) {
            allocation = timestampViewPoolAllocator.allocate(alignedSize);
        }
        if (allocation == nullptr && immediateCsr != nullptr) {
            allocation = immediateCsr->getInternalAllocationStorage()->obtainReusableAllocation(alignedSize, allocationType).release();
        }
        if (allocation == nullptr) {
            allocation = device->obtainReusableAllocation(alignedSize, allocationType);
        }
        if (allocation == nullptr) {
            const auto devices = neoDevice->getDeviceBitfield();
            NEO::AllocationProperties allocationProperties{device->getRootDeviceIndex(),
                                                           true,
                                                           alignedSize,
                                                           allocationType,
                                                           devices.count() > 1,
                                                           false,
                                                           devices};
            allocation = device->getDriverHandle()->getMemoryManager()->allocateGraphicsMemoryWithProperties(allocationProperties);
            UNRECOVERABLE_IF(allocation == nullptr);
        }
        allocations.push_back(allocation);
        this->queryKernelTimestampsDataUsedSize = 0;
    }

    auto allocation = allocations.back();
    offsetInAllocation = this->queryKernelTimestampsDataUsedSize;
    this->queryKernelTimestampsDataUsedSize += size;
    if (allocation->isView()) {
        offsetInAllocation += allocation->getOffsetInParent();
        return allocation->getParentAllocation();
    }
    return allocation;
}

NEO::GraphicsAllocation *CommandList::getAllocationFromHostPtrMap(const void *buffer, uint64_t bufferSize, bool copyOffload, bool *nonUsmHostPtrPartialOverlapFound, bool writableRequired) {
    auto allocation = hostPtrMap.lower_bound(buffer);
    if (allocation != hostPtrMap.end()) {
        if (buffer == allocation->first && ptrOffset(allocation->first, allocation->second->getUnderlyingBufferSize()) >= ptrOffset(buffer, bufferSize) && !(writableRequired && allocation->second->isReadOnlyGpuResource())) {
            return allocation->second;
        }
    }
    if (allocation != hostPtrMap.begin()) {
        allocation--;
        if (ptrOffset(allocation->first, allocation->second->getUnderlyingBufferSize()) >= ptrOffset(buffer, bufferSize) && !(writableRequired && allocation->second->isReadOnlyGpuResource())) {
            return allocation->second;
        }
    }
    if (isImmediateType()) {
        UNRECOVERABLE_IF(this->cmdQImmediate == nullptr);
        auto csr = getCsr(copyOffload);

        auto allocation = csr->getInternalAllocationStorage()->obtainTemporaryAllocationWithPtr(bufferSize, buffer, NEO::AllocationType::externalHostPtr, nonUsmHostPtrPartialOverlapFound, writableRequired);
        if (allocation != nullptr) {
            auto alloc = allocation.get();
            alloc->incrementHostPtrTaskCountAssignment();
            csr->getInternalAllocationStorage()->storeAllocationWithTaskCount(std::move(allocation), NEO::AllocationUsage::TEMPORARY_ALLOCATION, csr->peekTaskCount());
            return alloc;
        }
    }
    return nullptr;
}

NEO::GraphicsAllocation *CommandList::getAllocationFromHostPtrMap(const void *buffer, uint64_t bufferSize, bool copyOffload) {
    return getAllocationFromHostPtrMap(buffer, bufferSize, copyOffload, nullptr, false);
}

NEO::GraphicsAllocation *CommandList::getAllocationFromHostPtrMap(const void *buffer, uint64_t bufferSize, bool copyOffload, bool *nonUsmHostPtrPartialOverlapFound) {
    return getAllocationFromHostPtrMap(buffer, bufferSize, copyOffload, nonUsmHostPtrPartialOverlapFound, false);
}

NEO::GraphicsAllocation *CommandList::getHostPtrAlloc(const void *buffer, uint64_t bufferSize, bool hostCopyAllowed, bool copyOffload) {
    if (isImmediateType()) {
        ze_result_t initializationResult = ZE_RESULT_SUCCESS;
        if (!getCsr(copyOffload, initializationResult)) {
            return nullptr;
        }
    }

    NEO::GraphicsAllocation *alloc = getAllocationFromHostPtrMap(buffer, bufferSize, copyOffload, nullptr, !hostCopyAllowed);
    if (alloc) {
        return alloc;
    }
    alloc = device->allocateMemoryFromHostPtr(buffer, bufferSize, hostCopyAllowed);
    if (alloc == nullptr) {
        return nullptr;
    }
    if (isImmediateType()) {
        alloc->incrementHostPtrTaskCountAssignment();
        auto csr = getCsr(copyOffload);
        csr->getInternalAllocationStorage()->storeAllocationWithTaskCount(std::unique_ptr<NEO::GraphicsAllocation>(alloc), NEO::AllocationUsage::TEMPORARY_ALLOCATION, csr->peekTaskCount());
    } else if (alloc->getAllocationType() == NEO::AllocationType::externalHostPtr) {
        auto emplaced = hostPtrMap.emplace(buffer, alloc);
        if (!emplaced.second) {
            commandContainer.getDeallocationContainer().push_back(emplaced.first->second);
            emplaced.first->second = alloc;
        }
    } else {
        commandContainer.getDeallocationContainer().push_back(alloc);
    }
    return alloc;
}

void CommandList::removeDeallocationContainerData() {
    auto memoryManager = device ? device->getNEODevice()->getMemoryManager() : nullptr;

    auto container = commandContainer.getDeallocationContainer();
    for (auto &deallocation : container) {
        DEBUG_BREAK_IF(deallocation == nullptr);
        UNRECOVERABLE_IF(memoryManager == nullptr);
        NEO::SvmAllocationData *allocData = device->getDriverHandle()->getSvmAllocsManager()->getSVMAlloc(reinterpret_cast<void *>(deallocation->getGpuAddress()));
        if (allocData) {
            device->getDriverHandle()->getSvmAllocsManager()->removeSVMAlloc(*allocData);
        }
        if (!((deallocation->getAllocationType() == NEO::AllocationType::internalHeap) ||
              (deallocation->getAllocationType() == NEO::AllocationType::linearStream))) {
            memoryManager->freeGraphicsMemory(deallocation);
            eraseDeallocationContainerEntry(deallocation);
        }
    }
}

void CommandList::eraseDeallocationContainerEntry(NEO::GraphicsAllocation *allocation) {
    std::vector<NEO::GraphicsAllocation *>::iterator allocErase;
    auto container = &commandContainer.getDeallocationContainer();

    allocErase = std::find(container->begin(), container->end(), allocation);
    if (allocErase != container->end()) {
        container->erase(allocErase);
    }
}

void CommandList::eraseResidencyContainerEntry(NEO::GraphicsAllocation *allocation) {
    std::vector<NEO::GraphicsAllocation *>::iterator allocErase;
    auto container = &commandContainer.getResidencyContainer();

    allocErase = std::find(container->begin(), container->end(), allocation);
    if (allocErase != container->end()) {
        container->erase(allocErase);
    }
}

void CommandList::migrateSharedAllocations() {
    auto driverHandle = device->getDriverHandle();
    std::lock_guard<std::mutex> lock(driverHandle->sharedMakeResidentAllocationsLock);
    auto pageFaultManager = driverHandle->getMemoryManager()->getPageFaultManager();
    for (auto &alloc : driverHandle->sharedMakeResidentAllocations) {
        pageFaultManager->moveAllocationToGpuDomain(reinterpret_cast<void *>(alloc.second->getGpuAddress()));
    }
    if (this->unifiedMemoryControls.indirectSharedAllocationsAllowed) {
        auto pageFaultManager = device->getDriverHandle()->getMemoryManager()->getPageFaultManager();
        pageFaultManager->moveAllocationsWithinUMAllocsManagerToGpuDomain(this->device->getDriverHandle()->getSvmAllocsManager());
    }
}

bool CommandList::isTimestampEventForMultiTile(Event *signalEvent) {
    if (this->partitionCount > 1 && signalEvent && signalEvent->isEventTimestampFlagSet()) {
        return true;
    }

    return false;
}

bool CommandList::setupTimestampEventForMultiTile(Event *signalEvent) {
    if (isTimestampEventForMultiTile(signalEvent)) {
        signalEvent->setPacketsInUse(this->partitionCount);
        return true;
    }
    return false;
}

bool CommandList::isInOrderCounterWaitRequired(const Event *event) const {
    if (event == nullptr || (!event->hasInOrderTimestampNode() && !event->isEventTimestampFlagSet())) {
        return true;
    }
    return heaplessModeEnabled && !event->isCbEventWithProfiling();
}

void CommandList::synchronizeEventList(uint32_t numWaitEvents, ze_event_handle_t *waitEventList) {
    for (uint32_t i = 0; i < numWaitEvents; i++) {
        Event *event = Event::fromHandle(waitEventList[i]);
        event->hostSynchronize(std::numeric_limits<uint64_t>::max());
    }
}

NEO::CommandStreamReceiver *CommandList::getCsr(bool copyOffload, ze_result_t &returnValue) {
    returnValue = ensureImmediateResourcesInitialized();
    if (returnValue != ZE_RESULT_SUCCESS) {
        return nullptr;
    }

    return getCsr(copyOffload);
}

NEO::CommandStreamReceiver *CommandList::getCsr(bool copyOffload) const {
    return this->getImmediateQueue(copyOffload)->getCsr();
}

TaskCountType CommandList::getTaskCount(bool copyOffload) const {
    return this->getImmediateQueue(copyOffload)->getTaskCount();
}

CommandQueue *CommandList::getImmediateQueue(bool copyOffload) const {
    return this->isDualStreamCopyOffloadOperation(copyOffload) ? this->cmdQImmediateCopyOffload[this->activeCopyOffloadQueueIndex] : this->cmdQImmediate;
}

void CommandList::registerWalkerWithProfilingEnqueued(Event *event) {
    if (this->shouldRegisterEnqueuedWalkerWithProfiling && event && event->isEventTimestampFlagSet()) {
        this->isWalkerWithProfilingEnqueued = true;
    }
}

ze_result_t CommandList::setKernelState(Kernel *kernel, const ze_group_size_t groupSizes, void **arguments) {
    if (kernel == nullptr) {
        return ZE_RESULT_ERROR_INVALID_NULL_HANDLE;
    }

    auto result = kernel->setGroupSize(groupSizes.groupSizeX, groupSizes.groupSizeY, groupSizes.groupSizeZ);

    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    auto &args = kernel->getImmutableData()->getDescriptor().payloadMappings.explicitArgs;

    if (args.size() > 0 && !arguments) {
        return ZE_RESULT_ERROR_INVALID_NULL_POINTER;
    }

    auto lock = static_cast<KernelImp *>(kernel)->getParentModule().getDevice()->getDriverHandle()->getSvmAllocsManager()->obtainReadContainerLock();

    for (auto i = 0u; i < args.size(); i++) {

        auto &arg = args[i];
        auto argSize = sizeof(void *);
        auto argValue = arguments[i];

        switch (arg.type) {
        case NEO::ArgDescriptor::argTPointer:
            if (arg.getTraits().getAddressQualifier() == NEO::KernelArgMetadata::AddrLocal) {
                argSize = *reinterpret_cast<const size_t *>(argValue);
                argValue = nullptr;
            }
            break;
        case NEO::ArgDescriptor::argTValue:
            argSize = std::numeric_limits<size_t>::max();
            break;
        default:
            break;
        }
        result = kernel->setArgumentValue(i, argSize, argValue);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

bool CommandList::isKernelStateArgumentSizeValid(const NEO::ArgDescriptor &argDescriptor, size_t argSize) {
    if (false == argDescriptor.is<NEO::ArgDescriptor::argTValue>()) {
        return true;
    }
    const auto &elements = argDescriptor.as<NEO::ArgDescValue>().elements;
    return std::none_of(elements.begin(), elements.end(), [argSize](const auto &element) {
        return element.sourceOffset >= argSize;
    });
}

ze_result_t CommandList::setKernelStateArgument(const NEO::ArgDescriptor &argDescriptor, void *argument, size_t argSize, const void *argValue) {
    const size_t argumentSize = argDescriptor.getTraits().argByValSize;
    if (argDescriptor.is<NEO::ArgDescriptor::argTPointer>() && (argDescriptor.getTraits().getAddressQualifier() == NEO::KernelArgMetadata::AddrLocal)) {
        memcpy_s(argument, argumentSize, &argSize, sizeof(argSize));
        return ZE_RESULT_SUCCESS;
    }
    if (false == isKernelStateArgumentSizeValid(argDescriptor, argSize)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    if (nullptr == argValue) {
        memset(argument, 0, argumentSize);
        return ZE_RESULT_SUCCESS;
    }
    memcpy_s(argument, argumentSize, argValue, std::min(argSize, argumentSize));
    return ZE_RESULT_SUCCESS;
}

void CommandList::executeCleanupCallbacks() {
    std::vector<CleanupCallbackT> callbacksToExecute;
    callbacksToExecute.swap(this->cleanupCallbacks);

    for (auto &callback : callbacksToExecute) {
        callback.first(callback.second);
    }
}

bool CommandList::verifyMemory(const void *allocationPtr,
                               const void *expectedData,
                               size_t sizeOfComparison,
                               uint32_t comparisonMode) {
    ze_result_t initializationResult = ZE_RESULT_SUCCESS;
    auto csr = getCsr(false, initializationResult);
    if (!csr) {
        return false;
    }
    return csr->expectMemory(allocationPtr, expectedData, sizeOfComparison, comparisonMode);
}

void CommandList::setPatchingPreamble(bool patching) {
    if (isImmediateType()) {
        UNRECOVERABLE_IF(cmdQImmediate == nullptr);
        cmdQImmediate->setPatchingPreamble(patching);
    }
}

void CommandList::setupPatchPreambleEnabled(bool initValue) {
    this->patchPreambleEnabled = initValue;
    int32_t enableRegularCmdListPatchPreamble = NEO::debugManager.flags.ForceEnableRegularCmdListPatchPreamble.get();
    if (enableRegularCmdListPatchPreamble != -1) {
        this->patchPreambleEnabled = !!(enableRegularCmdListPatchPreamble);
    }
}

CommandListAllocatorFn commandListFactory[NEO::maxCoreEnumValue] = {};
CommandListAllocatorFn commandListFactoryImmediate[NEO::maxCoreEnumValue] = {};

ze_result_t CommandList::destroy() {
    if (this->isBcsSplitEnabled()) {
        destroyRecordedBcsSplitResources();
        this->device->bcsSplit->releaseResources(false);
    }
    if (isImmediateType() && !this->cmdQImmediate) {
        if (NEO::Debugger::isDebugEnabled(internalUsage) && device->getL0Debugger() && this->debuggerQueueNotified) {
            this->device->getL0Debugger()->notifyCommandQueueDestroyed(device->getNEODevice());
        }
    }
    if (this->cmdQImmediate && !this->isSyncModeQueue) {
        this->hostSynchronize(std::numeric_limits<uint64_t>::max());
    }

    if (!isImmediateType() &&
        !isCopyOnly(false) &&
        this->stateBaseAddressTracking &&
        this->cmdListHeapAddressModel == NEO::HeapAddressModel::privateHeaps) {

        auto surfaceStateHeap = this->commandContainer.getIndirectHeap(NEO::HeapType::surfaceState);
        if (surfaceStateHeap) {
            auto heapAllocation = surfaceStateHeap->getGraphicsAllocation();

            auto rootDeviceIndex = device->getRootDeviceIndex();
            auto &deviceEngines = device->getNEODevice()->getMemoryManager()->getRegisteredEngines(rootDeviceIndex);
            for (auto &engine : deviceEngines) {
                if (NEO::EngineHelpers::isComputeEngine(engine.getEngineType())) {
                    auto contextId = engine.osContext->getContextId();
                    if (heapAllocation->isUsedByOsContext(contextId) && engine.osContext->isInitialized() && heapAllocation->getTaskCount(contextId) > 0) {
                        engine.commandStreamReceiver->sendRenderStateCacheFlush();
                    }
                }
            }
        }
    }

    executeCleanupCallbacks();

    delete this;
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandList::appendMetricMemoryBarrier() {
    auto returnValue = ensureImmediateResourcesInitialized();
    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }
    return device->getMetricDeviceContext().appendMetricMemoryBarrier(*this);
}

ze_result_t CommandList::appendMetricStreamerMarker(zet_metric_streamer_handle_t hMetricStreamer,
                                                    uint32_t value) {
    auto returnValue = ensureImmediateResourcesInitialized();
    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }
    return MetricStreamer::fromHandle(hMetricStreamer)->appendStreamerMarker(*this, value);
}

ze_result_t CommandList::appendMetricMarker(zet_metric_group_handle_t hMetricGroup, uint32_t value) {
    auto returnValue = this->ensureImmediateResourcesInitialized();
    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }
    auto metricGroupImp = static_cast<MetricGroupImp *>(MetricGroup::fromHandle(hMetricGroup));
    return metricGroupImp->getMetricSource().appendMarker(this->toHandle(), hMetricGroup, value);
}

ze_result_t CommandList::appendMetricQueryBegin(zet_metric_query_handle_t hMetricQuery) {
    auto returnValue = ensureImmediateResourcesInitialized();
    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }
    returnValue = MetricQuery::fromHandle(hMetricQuery)->appendBegin(*this);
    if (returnValue == ZE_RESULT_SUCCESS) {
        this->openMetricQueryCount++;
    }
    return returnValue;
}

ze_result_t CommandList::appendMetricQueryEnd(zet_metric_query_handle_t hMetricQuery, ze_event_handle_t hSignalEvent,
                                              uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (hSignalEvent != nullptr && Event::fromHandle(hSignalEvent)->isCounterBasedExplicitlyEnabled()) {
        return ZE_RESULT_ERROR_INVALID_SYNCHRONIZATION_OBJECT;
    }
    auto returnValue = ensureImmediateResourcesInitialized();
    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }
    returnValue = MetricQuery::fromHandle(hMetricQuery)->appendEnd(*this, hSignalEvent, numWaitEvents, phWaitEvents);
    if ((returnValue == ZE_RESULT_SUCCESS) && (this->openMetricQueryCount > 0)) {
        this->openMetricQueryCount--;
    }
    return returnValue;
}

CommandList *CommandList::create(Device *device, NEO::EngineGroupType engineGroupType,
                                 ze_command_list_flags_t flags, ze_result_t &returnValue,
                                 bool internalUsage, uint32_t estimatedNumberOfCommands) {
    CommandListAllocatorFn allocator = nullptr;
    auto gfxCoreFamily = device->getNEODevice()->getRenderCoreFamily();
    if (gfxCoreFamily < NEO::maxCoreEnumValue) {
        allocator = commandListFactory[gfxCoreFamily];
    }

    CommandList *commandList = nullptr;
    returnValue = ZE_RESULT_ERROR_UNINITIALIZED;

    if (allocator) {
        commandList = (*allocator)(CommandList::defaultNumIddsPerBlock);
        commandList->internalUsage = internalUsage;
        commandList->setEstimatedNumberOfCommands(estimatedNumberOfCommands);
        returnValue = commandList->initialize(device, engineGroupType, flags);
        if (returnValue != ZE_RESULT_SUCCESS) {
            commandList->destroy();
            commandList = nullptr;
        }
    }

    return commandList;
}

ze_result_t CommandList::getDeviceHandle(ze_device_handle_t *phDevice) {
    *phDevice = getDevice()->toHandle();
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandList::getContextHandle(ze_context_handle_t *phContext) {
    *phContext = getCmdListContext();
    return ZE_RESULT_SUCCESS;
}

uint32_t CommandList::getOrdinal() const {
    UNRECOVERABLE_IF(ordinal == std::nullopt);
    return ordinal.value();
}

ze_result_t CommandList::getFlags(ze_command_list_flags_t *pFlags) {
    *pFlags = flags;
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandList::getImmediateIndex(uint32_t *pIndex) {
    if (isImmediateType()) {
        *pIndex = immediateCmdListQueueDesc.index;
        return ZE_RESULT_SUCCESS;
    }
    return ZE_RESULT_ERROR_INVALID_ARGUMENT;
}

ze_result_t CommandList::getImmediateFlags(ze_command_queue_flags_t *pFlags) {
    if (isImmediateType()) {
        *pFlags = immediateCmdListQueueDesc.flags;
        return ZE_RESULT_SUCCESS;
    }
    return ZE_RESULT_ERROR_INVALID_ARGUMENT;
}

ze_result_t CommandList::getImmediateMode(ze_command_queue_mode_t *pMode) {
    if (isImmediateType()) {
        *pMode = immediateCmdListQueueDesc.mode;
        return ZE_RESULT_SUCCESS;
    }
    return ZE_RESULT_ERROR_INVALID_ARGUMENT;
}

ze_result_t CommandList::getImmediatePriority(ze_command_queue_priority_t *pPriority) {
    if (isImmediateType()) {
        *pPriority = immediateCmdListQueueDesc.priority;
        return ZE_RESULT_SUCCESS;
    }
    return ZE_RESULT_ERROR_INVALID_ARGUMENT;
}

ze_result_t CommandList::isImmediate(ze_bool_t *pIsImmediate) {
    *pIsImmediate = isImmediateType();
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandList::isMutableExp(ze_bool_t *pIsMutable) {
    *pIsMutable = (asMutable() != nullptr);
    return ZE_RESULT_SUCCESS;
}

CommandList *CommandList::createImmediate(Device *device,
                                          const ze_command_queue_desc_t *desc,
                                          bool internalUsage, NEO::EngineGroupType engineGroupType,
                                          ze_result_t &returnValue,
                                          uint8_t powerHint) {
    return createImmediate(device, desc, internalUsage, engineGroupType, nullptr, returnValue, powerHint);
}

CommandList *CommandList::createImmediate(Device *device,
                                          const ze_command_queue_desc_t *desc,
                                          bool internalUsage, NEO::EngineGroupType engineGroupType, NEO::CommandStreamReceiver *csr,
                                          ze_result_t &returnValue,
                                          uint8_t powerHint) {

    ze_command_queue_desc_t cmdQdesc = *desc;

    int32_t overrideImmediateCmdListSyncMode = NEO::debugManager.flags.OverrideImmediateCmdListSynchronousMode.get();
    if (overrideImmediateCmdListSyncMode != -1) {
        cmdQdesc.mode = static_cast<ze_command_queue_mode_t>(overrideImmediateCmdListSyncMode);
    }
    CommandListAllocatorFn allocator = nullptr;
    CommandQueueAllocatorFn immediateQueueAllocator = nullptr;
    auto gfxCoreFamily = device->getNEODevice()->getRenderCoreFamily();
    if (gfxCoreFamily < NEO::maxCoreEnumValue) {
        allocator = commandListFactoryImmediate[gfxCoreFamily];
        immediateQueueAllocator = commandQueueFactory[gfxCoreFamily];
    }

    CommandList *commandList = nullptr;
    returnValue = ZE_RESULT_ERROR_UNINITIALIZED;

    if (!allocator || !immediateQueueAllocator) {
        return nullptr;
    }

    auto queueProperties = CommandQueue::extractQueueProperties(cmdQdesc);

    const auto &hwInfo = device->getHwInfo();
    auto &gfxCoreHelper = device->getGfxCoreHelper();
    auto &productHelper = device->getProductHelper();

    const bool isCopyOnlyEngine = NEO::EngineHelper::isCopyOnlyEngineType(engineGroupType);
    bool useInternalCopyEngine = false;
    if (!csr && internalUsage) {
        useInternalCopyEngine = isCopyOnlyEngine && (device->getActiveDevice()->getInternalCopyEngine() != nullptr);
        if (!useInternalCopyEngine) {
            engineGroupType = device->getInternalEngineGroupType();
        }
    }
    if (!csr && !internalUsage && !device->isQueueGroupOrdinalAndIndexValid(cmdQdesc.ordinal, cmdQdesc.index)) {
        returnValue = ZE_RESULT_ERROR_INVALID_ARGUMENT;
        return nullptr;
    }

    commandList = (*allocator)(CommandList::commandListimmediateIddsPerBlock);
    commandList->useInternalCopyEngine = useInternalCopyEngine;
    commandList->device = device;
    commandList->engineGroupType = engineGroupType;
    commandList->internalUsage = internalUsage;
    commandList->cmdListType = CommandListType::typeImmediate;
    commandList->isSyncModeQueue = (cmdQdesc.mode == ZE_COMMAND_QUEUE_MODE_SYNCHRONOUS);
    commandList->queueThrottle = queueProperties.throttle;
    if (NEO::debugManager.flags.MakeEachEnqueueBlocking.get()) {
        commandList->isSyncModeQueue |= true;
    }

    if (!internalUsage) {
        auto &rootDeviceEnvironment = device->getNEODevice()->getRootDeviceEnvironment();
        bool enabledCmdListSharing = !isCopyOnlyEngine;
        commandList->immediateCmdListHeapSharing = L0GfxCoreHelper::enableImmediateCmdListHeapSharing(rootDeviceEnvironment, enabledCmdListSharing);
    }

    commandList->immediateCmdListQueueDesc = cmdQdesc;
    commandList->immediateQueuePriorityLevel = queueProperties.priorityLevel;
    commandList->immediateQueuePriority = device->getEffectiveQueuePriority(cmdQdesc.priority, queueProperties.priorityLevel, isCopyOnlyEngine);
    commandList->powerHint = powerHint;
    commandList->commandListPreemptionMode = device->getDevicePreemptionMode();
    commandList->copyThroughLockedPtrEnabled = gfxCoreHelper.copyThroughLockedPtrEnabled(hwInfo, productHelper);
    commandList->isSmallBarConfigPresent = NEO::isSmallBarConfigPresent(device->getOsInterface());

    if ((cmdQdesc.flags & ZE_COMMAND_QUEUE_FLAG_IN_ORDER) || (NEO::debugManager.flags.ForceInOrderImmediateCmdListExecution.get() == 1)) {
        commandList->flags |= ZE_COMMAND_LIST_FLAG_IN_ORDER;
    }

    if (queueProperties.synchronizedDispatchMode != NEO::SynchronizedDispatchMode::disabled) {
        if (commandList->flags & ZE_COMMAND_LIST_FLAG_IN_ORDER) {
            commandList->requestedSynchronizedDispatchMode = queueProperties.synchronizedDispatchMode;
        } else {
            commandList->destroy();
            returnValue = ZE_RESULT_ERROR_INVALID_ARGUMENT;
            return nullptr;
        }
    }

    auto isBcsPreferredForCopyOffload = NEO::debugManager.flags.EnableBlitterForEnqueueOperations.getIfNotDefault(productHelper.blitEnqueuePreferred(false));
    const bool inOrderOrOutOfOrderOffloadSupported = (commandList->flags & ZE_COMMAND_LIST_FLAG_IN_ORDER) ||
                                                     device->getL0GfxCoreHelper().isCopyOffloadForOutOfOrderImmediateCmdListSupported();
    const bool cmdListSupportsCopyOffload = inOrderOrOutOfOrderOffloadSupported && !gfxCoreHelper.crossEngineCacheFlushRequired() && isBcsPreferredForCopyOffload;
    commandList->copyOffloadHintRequested = (NEO::debugManager.flags.ForceCopyOperationOffloadForComputeCmdList.get() == 1 || queueProperties.copyOffloadHint) && cmdListSupportsCopyOffload;
    if (commandList->copyOffloadHintRequested) {
        commandList->flags |= ZE_COMMAND_LIST_FLAG_COPY_OFFLOAD_HINT;
    }

    if (csr) {
        commandList->preassignedImmediateCsr = csr;
        returnValue = commandList->ensureImmediateResourcesInitialized();
    } else {
        bool initializeCmdListResources = true;

        if (device->getFirstImmCmdlistCreated() && device->getNEODevice()->isDeferredImmediateCmdListEnabled()) {
            initializeCmdListResources = false;
            if (!isCopyOnlyEngine && NEO::debugManager.flags.DeferCmdQGpgpuInitialization.get() != -1) {
                initializeCmdListResources = !NEO::debugManager.flags.DeferCmdQGpgpuInitialization.get();
            }

            if (isCopyOnlyEngine && NEO::debugManager.flags.DeferCmdQBcsInitialization.get() != -1) {
                initializeCmdListResources = !NEO::debugManager.flags.DeferCmdQBcsInitialization.get();
            }
        }

        if (initializeCmdListResources) {
            returnValue = commandList->ensureImmediateResourcesInitialized();

        } else {
            returnValue = ZE_RESULT_SUCCESS;
        }
    }
    if (returnValue != ZE_RESULT_SUCCESS) {
        commandList->destroy();
        return nullptr;
    }

    if (NEO::Debugger::isDebugEnabled(internalUsage) && device->getL0Debugger()) {
        device->getL0Debugger()->notifyCommandQueueCreated(device->getNEODevice());
        commandList->debuggerQueueNotified = true;
    }
    if (!internalUsage) {
        device->setFirstImmCmdlistCreated();
    }
    return commandList;
}

NEO::CommandStreamReceiver *CommandList::obtainCsrForImmediateCmdList(ze_result_t &returnValue, bool &queueOwnershipTaken) {
    returnValue = ZE_RESULT_SUCCESS;

    if (this->preassignedImmediateCsr) {
        return this->preassignedImmediateCsr;
    }

    if (this->internalUsage) {
        if (this->useInternalCopyEngine) {
            return device->getActiveDevice()->getInternalCopyEngine()->commandStreamReceiver;
        }
        return device->getActiveDevice()->getInternalEngine().commandStreamReceiver;
    }

    NEO::CommandStreamReceiver *csr = nullptr;
    returnValue = device->getCsrForOrdinalAndIndex(&csr, this->immediateCmdListQueueDesc.ordinal, this->immediateCmdListQueueDesc.index,
                                                   this->immediateCmdListQueueDesc.priority, this->immediateQueuePriorityLevel, this->powerHint, &queueOwnershipTaken);
    return csr;
}

ze_result_t CommandList::initializeImmediateResources() {
    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    bool queueOwnershipTaken = false;

    auto csr = obtainCsrForImmediateCmdList(returnValue, queueOwnershipTaken);
    if (returnValue != ZE_RESULT_SUCCESS) {
        return returnValue;
    }
    UNRECOVERABLE_IF(nullptr == csr);

    csr->initializeResourcesAndDirectSubmission(device->getDevicePreemptionMode());

    auto commandQueue = CommandQueue::create(device, csr, &this->immediateCmdListQueueDesc,
                                             isCopyOnly(false), this->internalUsage, true, returnValue);
    if (queueOwnershipTaken) {
        if (commandQueue != nullptr) {
            commandQueue->takeCsrQueueOwnership(this->immediateQueuePriorityLevel, this->powerHint);
        } else {
            csr->releaseQueueOwnership();
        }
    }
    if (!commandQueue) {
        return returnValue;
    }

    commandQueue->setQueueThrottle(this->queueThrottle);
    this->cmdQImmediate = commandQueue;
    returnValue = initialize(device, this->engineGroupType, this->flags);
    if (returnValue != ZE_RESULT_SUCCESS) {
        this->cmdQImmediate = nullptr;
        commandQueue->destroy();
        return returnValue;
    }

    if (this->requestedSynchronizedDispatchMode != NEO::SynchronizedDispatchMode::disabled) {
        enableSynchronizedDispatch(this->requestedSynchronizedDispatchMode);
    }

    this->isTbxMode = csr->isTbxMode();
    this->csrReassignmentAllowed = this->isHeaplessModeEnabled() && commandQueue->isCsrReassignmentEnabled();

    if (this->copyOffloadHintRequested) {
        enableCopyOperationOffload();
    }

    enableBcsSplit();

    return ZE_RESULT_SUCCESS;
}

void CommandList::enableBcsSplit() {
    if (device->getNEODevice()->isBcsSplitSupported() && !internalUsage && !isBcsSplitEnabled()) {
        const bool copyOffloadOnly = NEO::debugManager.flags.SplitBcsCopyOffloadOnly.getIfNotDefault(device->getProductHelper().getBcsSplitSettings(device->getHwInfo()).copyOffloadOnly);
        if (copyOffloadOnly && !isCopyOffloadEnabled()) {
            return;
        }
        auto isAggregatedModeEnabled = NEO::debugManager.flags.SplitBcsAggregatedEventsMode.getIfNotDefault(device->getHwInfo().caps.bcsSplitAggregatedModeEnabled);
        if (isImmediateType()) {
            this->bcsSplitMode = getDevice()->bcsSplit->setupDevice(getCsr(false), isCopyOffloadEnabled(), this->immediateQueuePriority == ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH) ? BcsSplitParams::BcsSplitMode::immediate : BcsSplitParams::BcsSplitMode::disabled;
        } else if (isInOrderExecutionEnabled() && isAggregatedModeEnabled && (NEO::debugManager.flags.SplitBcsForRegularCmdList.get() != 0)) {
            auto csr = getDevice()->getNEODevice()->getDefaultEngine().commandStreamReceiver;
            auto isCopyEnabled = isCopyOnly(true);
            bcsSplitMode = getDevice()->bcsSplit->setupDevice(csr, isCopyEnabled, false) ? BcsSplitParams::BcsSplitMode::recorded : BcsSplitParams::BcsSplitMode::disabled;
        }
    }
}

void CommandList::enableCopyOperationOffload() {
    if (isCopyOnly(false) || !device->tryGetCopyEngineOrdinal().has_value()) {
        return;
    }

    this->copyOffloadMode = device->getL0GfxCoreHelper().getDefaultCopyOffloadMode(device->getProductHelper().useAdditionalBlitProperties());

    if (this->copyOffloadMode == CopyOffloadModes::dualStream && !isImmediateType()) {
        // Regular cmd list records copy operations into separate copy engine stream, synchronized with in-order counter.
        if (!isInOrderExecutionEnabled()) {
            this->copyOffloadMode = CopyOffloadModes::disabled;
        }
        this->copyOffloadWriteStreamAllowed = isCopyOffloadWriteEngineAllowed(device->getCopyEngineOrdinal());
        return;
    }

    if (this->copyOffloadMode != CopyOffloadModes::dualStream || !isImmediateType()) {
        // No need to create internal bcs queue
        return;
    }

    NEO::CommandStreamReceiver *copyCsr = nullptr;
    uint32_t ordinal = device->getCopyEngineOrdinal();

    bool queueOwnershipTaken = false;
    device->getCsrForOrdinalAndIndex(&copyCsr, ordinal, 0, immediateQueuePriority, std::nullopt, this->powerHint, &queueOwnershipTaken);
    UNRECOVERABLE_IF(!copyCsr);

    if (immediateQueuePriority == ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW && !copyCsr->getOsContext().isLowPriority()) {
        this->copyOffloadMode = CopyOffloadModes::disabled;
        if (queueOwnershipTaken) {
            copyCsr->releaseQueueOwnership();
        }
        return;
    }

    if (this->powerHint == NEO::OsContext::getUmdPowerHintMax() && !copyCsr->getOsContext().isPowerHint()) {
        this->copyOffloadMode = CopyOffloadModes::disabled;
        if (queueOwnershipTaken) {
            copyCsr->releaseQueueOwnership();
        }
        return;
    }

    this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex] = createCopyOffloadCmdQImmediate(copyCsr, ordinal, queueOwnershipTaken);

    if (isCopyOffloadWriteEngineAllowed(ordinal)) {
        NEO::CommandStreamReceiver *writeCopyCsr = nullptr;
        bool writeQueueOwnershipTaken = false;
        device->getCsrForOrdinalAndIndex(&writeCopyCsr, ordinal, DualStreamCopyOffload::copyOffloadWriteIndex, immediateQueuePriority, std::nullopt, this->powerHint, &writeQueueOwnershipTaken);
        UNRECOVERABLE_IF(!writeCopyCsr);

        if (writeCopyCsr->getOsContext().getEngineType() != copyCsr->getOsContext().getEngineType()) {
            this->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex] = createCopyOffloadCmdQImmediate(writeCopyCsr, ordinal, writeQueueOwnershipTaken);
        } else if (writeQueueOwnershipTaken) {
            writeCopyCsr->releaseQueueOwnership();
        }
    }
}

bool CommandList::isCopyOffloadCmdQImmediate(const CommandQueue *cmdQ) const {
    return (cmdQ != nullptr) && (std::find(this->cmdQImmediateCopyOffload.begin(), this->cmdQImmediateCopyOffload.end(), cmdQ) != this->cmdQImmediateCopyOffload.end());
}

bool CommandList::isCopyOffloadWriteEngineAllowed(uint32_t copyEngineOrdinal) const {
    if (!this->copyOffloadWriteEngineSupported || !isInOrderExecutionEnabled()) {
        return false;
    }

    return device->isQueueGroupOrdinalAndIndexValid(copyEngineOrdinal, DualStreamCopyOffload::copyOffloadWriteIndex);
}

CommandQueue *CommandList::createCopyOffloadCmdQImmediate(NEO::CommandStreamReceiver *copyCsr, uint32_t ordinal, bool queueOwnershipTaken) {
    ze_command_queue_desc_t copyQueueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    copyQueueDesc.ordinal = ordinal;
    copyQueueDesc.mode = this->isSyncModeQueue ? ZE_COMMAND_QUEUE_MODE_SYNCHRONOUS : ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    copyQueueDesc.priority = immediateQueuePriority;

    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    auto offloadCommandQueue = CommandQueue::create(device, copyCsr, &copyQueueDesc, true, false, true, returnValue);
    UNRECOVERABLE_IF(!offloadCommandQueue);
    offloadCommandQueue->setQueueThrottle(this->queueThrottle);
    if (queueOwnershipTaken) {
        offloadCommandQueue->takeCsrQueueOwnership(std::nullopt, this->powerHint);
    }

    if (NEO::Debugger::isDebugEnabled(internalUsage) && device->getL0Debugger()) {
        device->getL0Debugger()->notifyCommandQueueCreated(device->getNEODevice());
    }

    return offloadCommandQueue;
}

void CommandList::setStreamPropertiesDefaultSettings(NEO::StreamProperties &streamProperties) {
    if (this->stateComputeModeTracking) {
        streamProperties.stateComputeMode.setPropertiesPerContext(true, std::nullopt);
    }

    streamProperties.frontEndState.setPropertiesDisableOverdispatch(cmdListDefaultDisableOverdispatch, true);
    streamProperties.pipelineSelect.setPropertiesModeSelected(cmdListDefaultPipelineSelectModeSelected, true);

    const bool isDebuggerActive = device->getNEODevice()->getDebugger() != nullptr;
    streamProperties.stateBaseAddress.l1CachePolicy.value = static_cast<int32_t>(device->getProductHelper().getL1CachePolicy(isDebuggerActive));
}

void CommandList::enableInOrderExecution() {
    UNRECOVERABLE_IF(inOrderExecInfo.get());

    auto deviceCounterNode = this->device->getDeviceInOrderCounterAllocator()->getTag();
    NEO::TagNodeBase *hostCounterNode = nullptr;

    auto &gfxCoreHelper = device->getGfxCoreHelper();

    if (gfxCoreHelper.duplicatedInOrderCounterStorageEnabled()) {
        hostCounterNode = this->device->getHostInOrderCounterAllocator()->getTag();
    }

    inOrderExecInfo = NEO::InOrderExecInfo::create(deviceCounterNode, hostCounterNode, *this->device->getNEODevice(), this->partitionCount);
    if (isImmediateType()) {
        inOrderExecInfo->setSimulationUploadCsr(getCsr(false));
        inOrderExecInfo->uploadAllocationsToSimulation();
    }
}

void CommandList::storeReferenceTsToMappedEvents(bool isClearEnabled) {
    if (mappedTsEventList.size()) {
        uint64_t currentCpuTimeStamp = 0;
        device->getNEODevice()->getOSTime()->getCpuTime(&currentCpuTimeStamp);
        for (auto &event : mappedTsEventList) {
            event->setReferenceTs(currentCpuTimeStamp);
        }

        if (isClearEnabled) {
            mappedTsEventList.clear();
        }
    }
}

void CommandList::addToMappedEventList(Event *event) {
    if (event && event->hasKernelMappedTsCapability) {
        if (std::find(mappedTsEventList.begin(), mappedTsEventList.end(), event) == mappedTsEventList.end()) {
            mappedTsEventList.push_back(event);
        }
    }
}

void CommandList::clearInOrderExecCounterAllocation() {
    if (isInOrderExecutionEnabled()) {
        inOrderExecInfo->initializeAllocationsFromHost();
    }
}

size_t CommandList::getInOrderExecDeviceRequiredSize() const {
    size_t size = 0;
    if (isInOrderExecutionEnabled()) {
        size = inOrderExecInfo->getDeviceNodeWriteSize();
    }
    return size;
}

uint64_t CommandList::getInOrderExecDeviceGpuAddress() const {
    uint64_t gpuAddress = 0;
    if (isInOrderExecutionEnabled()) {
        gpuAddress = inOrderExecInfo->getDeviceNodeGpuAddress();
        UNRECOVERABLE_IF(!isAligned(gpuAddress, sizeof(uint64_t)));
    }
    return gpuAddress;
}

size_t CommandList::getInOrderExecHostSlotRequiredSize() const {
    size_t size = 0;
    if (isInOrderExecutionEnabled()) {
        size = inOrderExecInfo->getHostNodeWriteSize();
    }
    return size;
}

size_t CommandList::getInOrderExecHostRequiredSize() const {
    size_t size = 0;
    for (uint32_t hostCounterSlot = 0; hostCounterSlot < NEO::InOrderExecInfo::maxHostCounterSlots; hostCounterSlot++) {
        if (getInOrderExecHostGpuAddress(hostCounterSlot) != 0) {
            size += getInOrderExecHostSlotRequiredSize();
        }
    }
    return size;
}

uint64_t CommandList::getInOrderExecHostGpuAddress(uint32_t hostCounterSlot) const {
    uint64_t gpuAddress = 0;
    if (isInOrderExecutionEnabled()) {
        gpuAddress = inOrderExecInfo->getHostNodeGpuAddress(hostCounterSlot);
        UNRECOVERABLE_IF(!isAligned(gpuAddress, sizeof(uint64_t)));
    }
    return gpuAddress;
}

static_assert(DualStreamCopyOffload::getHostCounterSlot(DualStreamCopyOffload::numCopyOffloadQueues - 1) < NEO::InOrderExecInfo::maxHostCounterSlots);

uint32_t CommandList::getCopyOffloadHostCounterSlot() {
    const auto hostCounterSlot = DualStreamCopyOffload::getHostCounterSlot(this->activeCopyOffloadQueueIndex);
    if (!inOrderExecInfo->hasHostCounterSlot(hostCounterSlot)) {
        inOrderExecInfo->addHostCounterSlot(hostCounterSlot, this->device->getHostInOrderCounterAllocator()->getTag());
    }
    return hostCounterSlot;
}

void CommandList::addInOrderHostCountersToResidency(NEO::CommandContainer &container) const {
    for (uint32_t hostCounterSlot = 0; hostCounterSlot < NEO::InOrderExecInfo::maxHostCounterSlots; hostCounterSlot++) {
        if (auto hostCounterAllocation = inOrderExecInfo->getHostCounterAllocation(hostCounterSlot)) {
            container.addToResidencyContainer(hostCounterAllocation);
        }
    }
}

void CommandList::enableSynchronizedDispatch(NEO::SynchronizedDispatchMode mode) {
    if (!device->isImplicitScalingCapable() || this->synchronizedDispatchMode != NEO::SynchronizedDispatchMode::disabled) {
        return;
    }

    this->synchronizedDispatchMode = mode;

    if (mode == NEO::SynchronizedDispatchMode::full) {
        this->syncDispatchQueueId = device->getNextSyncDispatchQueueId();
    } else if (mode == NEO::SynchronizedDispatchMode::limited) {
        // Limited mode does not acquire new token during execution. It only checks if token is already acquired by full sync dispatch.
        device->ensureSyncDispatchTokenAllocation();
    }
}

void CommandList::setInterruptEventsCsr(NEO::CommandStreamReceiver &csr) {
    for (auto &event : interruptEvents) {
        event->setCsr(&csr, true);
    }
}

void CommandList::setForSubCopyBcsSplit() {
    copyOffloadMode = CopyOffloadModes::disabled;
    bcsSplitMode = BcsSplitParams::BcsSplitMode::disabled;
}

BcsSplitParams::CmdListsForSplitContainer CommandList::getRegularCmdListsForSplit(size_t totalTransferSize, size_t perEngineMaxSize, size_t splitQueuesCount) {
    const size_t maxEnginesToUse = std::max(totalTransferSize / perEngineMaxSize, size_t(1));
    const auto engineCount = std::min(splitQueuesCount, maxEnginesToUse);

    ensureSubCmdLists(engineCount);

    return {subCmdListsForRecordedBcsSplit.begin(), subCmdListsForRecordedBcsSplit.begin() + engineCount};
}

void CommandList::ensureSubCmdLists(size_t count) {
    if (subCmdListsForRecordedBcsSplit.size() >= count) {
        return;
    }

    const auto currentSize = subCmdListsForRecordedBcsSplit.size();

    for (size_t i = currentSize; i < count; i++) {
        auto splitCmdList = device->bcsSplit->cmdLists[i];
        auto subCmdListDevice = splitCmdList->getDevice();

        ze_result_t returnValue = ZE_RESULT_SUCCESS;

        auto subCmdList = CommandList::create(subCmdListDevice, splitCmdList->getEngineGroupType(), ZE_COMMAND_LIST_FLAG_IN_ORDER, returnValue, true);
        UNRECOVERABLE_IF(returnValue != ZE_RESULT_SUCCESS);

        subCmdList->forceDisableInOrderWaits();

        subCmdListsForRecordedBcsSplit.push_back(subCmdList);
    }
}

bool CommandList::isCopyOffloadStreamUsed() const {
    return std::any_of(this->copyOffloadStreamUsed.begin(), this->copyOffloadStreamUsed.end(), [](bool streamUsed) { return streamUsed; });
}

bool CommandList::isResidencyBoundOnClose() const {
    return this->isGraphInstantiationTarget && NEO::debugManager.flags.MakeGraphResidentOnInstantiate.get();
}

void CommandList::bindResidencyInDefaultContext() {
    auto neoDevice = this->device->getNEODevice();
    neoDevice->getMemoryManager()->bindAllocationsInDefaultContext(neoDevice->getRootDeviceIndex(), this->getCmdContainer().getResidencyContainer());
}

void CommandList::ensureCopyOffloadSubCmdList(size_t queueIndex) {
    if (this->copyOffloadSubCmdLists[queueIndex] == nullptr) {
        ze_result_t returnValue = ZE_RESULT_SUCCESS;
        this->copyOffloadSubCmdLists[queueIndex] = CommandList::create(device, NEO::EngineGroupType::copy, 0, returnValue, true);
        UNRECOVERABLE_IF(returnValue != ZE_RESULT_SUCCESS);
    }
    this->copyOffloadStreamUsed[queueIndex] = true;
}

void CommandList::storeEventsForBcsSplit(BcsSplitParams::SplitEventPackage *package) {
    eventsForRecordedBcsSplit.push_back(package);
}

void CommandList::destroyRecordedBcsSplitResources() {
    for (auto &subCmdList : this->subCmdListsForRecordedBcsSplit) {
        subCmdList->destroy();
    }
    this->subCmdListsForRecordedBcsSplit.clear();
    device->bcsSplit->events.resetAggregatedEventsStateForRecordedSubmission(this->eventsForRecordedBcsSplit, false, true);
    this->eventsForRecordedBcsSplit.clear();
}

void CommandList::getPatchPreambleFullData(uint64_t &outCounterValue,
                                           uint64_t *&outHostAddress,
                                           uint64_t &outHostGpuAddress,
                                           NEO::GraphicsAllocation *&outHostNodeGraphicsAllocation,
                                           uint64_t &outDeviceGpuAddress,
                                           NEO::GraphicsAllocation *&outDeviceNodeGraphicsAllocation) {
    UNRECOVERABLE_IF(cmdQImmediate == nullptr);
    cmdQImmediate->getPatchPreambleFullData(outCounterValue, outHostAddress, outHostGpuAddress, outHostNodeGraphicsAllocation, outDeviceGpuAddress, outDeviceNodeGraphicsAllocation);
}

uint32_t CommandList::getImmediateQueuePartitionCount() const {
    UNRECOVERABLE_IF(cmdQImmediate == nullptr);
    return cmdQImmediate->getPartitionCount();
}

bool CommandList::isImmediateQueueWaitForPreambleSaved() const {
    UNRECOVERABLE_IF(cmdQImmediate == nullptr);
    return cmdQImmediate->getSaveWaitForPreamble();
}

ze_result_t CommandList::cloneAppendEventExtensions(const ze_base_desc_t *desc, void *&outPnext) {
    outPnext = nullptr;
    ze_base_desc_t *chainedDesc = nullptr;

    while (desc) {
        if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC) {
            cloneDescriptorHandler<ze_event_exp_flags_desc_t>(desc, outPnext, chainedDesc);
        } else if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC) {
            cloneDescriptorHandler<ze_event_ext_flags_desc_t>(desc, outPnext, chainedDesc);
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        chainNextDescriptor(desc, chainedDesc);
    }
    return ZE_RESULT_SUCCESS;
}

void CommandList::freeClonedAppendEventExtensions(void *pNext) {
    auto desc = static_cast<ze_base_desc_t *>(pNext);
    while (desc) {
        // cloned descriptors are not const memory
        pNext = const_cast<void *>(desc->pNext);
        if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC) {
            auto eventFlagsExpDesc = reinterpret_cast<ze_event_exp_flags_desc_t *>(desc);
            delete eventFlagsExpDesc;
        } else if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC) {
            auto eventFlagsExtDesc = reinterpret_cast<ze_event_ext_flags_desc_t *>(desc);
            delete eventFlagsExtDesc;
        }
        desc = static_cast<ze_base_desc_t *>(pNext);
    }
}

ze_result_t CommandList::obtainWaitEventParamsFromExtensions(const ze_base_desc_t *desc, CmdListWaitEventParameters &waitEventParams) {
    while (desc) {
        if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC) {
            auto eventFlagsExpDesc = reinterpret_cast<const ze_event_exp_flags_desc_t *>(desc);
            if (eventFlagsExpDesc->flags & ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL) {
                waitEventParams.apiRequestForGraphExternal = true;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC) {
            auto eventFlagsExtDesc = reinterpret_cast<const ze_event_ext_flags_desc_t *>(desc);
            if (eventFlagsExtDesc->flags & ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL) {
                waitEventParams.apiRequestForGraphExternal = true;
            }
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
        desc = static_cast<const ze_base_desc_t *>(desc->pNext);
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t CommandList::obtainSignalEventParamsFromExtensions(const ze_base_desc_t *desc, CmdListSignalEventParameters &signalEventParams) {
    while (desc) {
        if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXP_FLAGS_DESC) {
            auto eventFlagsExpDesc = reinterpret_cast<const ze_event_exp_flags_desc_t *>(desc);
            if (eventFlagsExpDesc->flags & ZE_EVENT_EXP_FLAG_APPEND_GRAPH_EXTERNAL) {
                signalEventParams.apiRequestForGraphExternal = true;
            }
        } else if (desc->stype == ZE_STRUCTURE_TYPE_EVENT_EXT_FLAGS_DESC) {
            auto eventFlagsExtDesc = reinterpret_cast<const ze_event_ext_flags_desc_t *>(desc);
            if (eventFlagsExtDesc->flags & ZE_EVENT_EXT_FLAG_APPEND_GRAPH_EXTERNAL) {
                signalEventParams.apiRequestForGraphExternal = true;
            }
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }

        desc = static_cast<const ze_base_desc_t *>(desc->pNext);
    }
    return ZE_RESULT_SUCCESS;
}

} // namespace L0
