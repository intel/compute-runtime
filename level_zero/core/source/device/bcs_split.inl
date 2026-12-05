/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

namespace L0 {

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t BcsSplit::appendImmediateSplitCall(CommandListCoreFamilyImmediate<gfxCoreFamily> *cmdList,
                                               const BcsSplitParams::CopyParams &copyParams,
                                               size_t size,
                                               ze_event_handle_t hSignalEvent,
                                               uint32_t numWaitEvents,
                                               ze_event_handle_t *phWaitEvents,
                                               bool performMigration,
                                               bool hasRelaxedOrderingDependencies,
                                               NEO::TransferDirection direction,
                                               size_t estimatedCmdBufferSize,
                                               AppendCallFuncT<gfxCoreFamily> appendCall) {

    using GfxFamily = typename NEO::GfxFamilyMapper<gfxCoreFamily>::GfxFamily;

    const auto aggregatedEventsMode = this->events.isAggregatedEventMode();
    auto signalEvent = Event::fromHandle(hSignalEvent);

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto cmdListsForSplit = this->getCmdListsForSplit(direction, size, cmdList->getImmediateQueuePriority() == ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH);
    auto engineCount = cmdListsForSplit.size();

    const bool useSignalEventForSubcopy = aggregatedEventsMode && cmdList->isUsingAdditionalBlitProperties() && Event::isAggregatedEvent(signalEvent) &&
                                          (signalEvent->getInOrderIncrementValue(1) % engineCount == 0);

    BcsSplitParams::SplitEventPackage *eventPackage = nullptr;
    if (!useSignalEventForSubcopy) {
        eventPackage = this->events.obtainForImmediateSplit(Context::fromHandle(cmdList->getCmdListContext()), maxEventCountInPool<GfxFamily>);
        if (eventPackage == nullptr) {
            return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        }
    }

    const uint64_t aggregatedEventIncrementVal = getAggregatedEventIncrementValForSplit(signalEvent, useSignalEventForSubcopy, engineCount);

    auto barrierRequired = !cmdList->isInOrderExecutionEnabled() && cmdList->isBarrierRequired();

    Event *markerEvent = useSignalEventForSubcopy ? nullptr : eventPackage->marker;
    Event *barrierEvent = (barrierRequired && !useSignalEventForSubcopy) ? eventPackage->barrier : nullptr;
    const bool signalSplitBarrier = barrierEvent != nullptr;

    if (signalSplitBarrier) {
        CmdListSignalEventParameters signalEventParameters = {
            .relaxedOrderingDispatch = false,
        };
        cmdList->appendSignalEvent(barrierEvent->toHandle(), signalEventParameters);
    }

    StackVec<ze_event_handle_t, 16> eventHandles;

    if (!cmdList->handleCounterBasedEventOperations(signalEvent, false)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    auto totalSize = size;
    for (size_t i = 0; i < cmdListsForSplit.size(); i++) {
        auto subCmdList = static_cast<CommandListCoreFamilyImmediate<gfxCoreFamily> *>(cmdListsForSplit[i]);

        auto lock = subCmdList->getCsr(false)->obtainUniqueOwnership();
        subCmdList->setQueueThrottle(cmdList->getQueueThrottle());

        auto spaceCheckStatus = subCmdList->checkAvailableSpace(numWaitEvents, hasRelaxedOrderingDependencies, estimatedCmdBufferSize, false);
        if (spaceCheckStatus != ZE_RESULT_SUCCESS) {
            return spaceCheckStatus;
        }

        if (signalSplitBarrier) {
            auto barrierEventHandle = barrierEvent->toHandle();
            CmdListWaitEventParameters waitEventsParameters = {
                .outWaitCmds = nullptr,
                .relaxedOrderingAllowed = hasRelaxedOrderingDependencies,
                .trackDependencies = false,
                .waitForImplicitInOrderDependency = true,
                .skipAddingWaitEventsToResidency = false,
                .dualStreamCopyOffloadOperation = false,
            };
            const auto waitResult = subCmdList->addEventsToCmdList(1u, &barrierEventHandle, waitEventsParameters);
            if (waitResult != ZE_RESULT_SUCCESS) {
                return waitResult;
            }
        }

        ze_event_handle_t eventHandle;
        if (useSignalEventForSubcopy) {
            eventHandle = signalEvent;
        } else {
            eventHandle = (aggregatedEventsMode ? eventPackage->subcopyEvents[0] : eventPackage->subcopyEvents[i])->toHandle();
        }

        result = appendSubSplitCommon<gfxCoreFamily>(cmdList, subCmdList, copyParams, size, signalEvent, numWaitEvents, phWaitEvents, eventHandle, aggregatedEventIncrementVal,
                                                     totalSize, engineCount, useSignalEventForSubcopy, (i == 0), appendCall);

        subCmdList->flushImmediate(result, true, !hasRelaxedOrderingDependencies, hasRelaxedOrderingDependencies, NEO::AppendOperations::nonKernel, false, nullptr, true, &lock, nullptr);

        if ((aggregatedEventsMode && i == 0) || !aggregatedEventsMode) {
            eventHandles.push_back(eventHandle);
        }

        if (signalEvent) {
            signalEvent->appendAdditionalCsr(subCmdList->getCsr(false));
        }
    }

    const auto postSubCopySyncResult = this->appendPostSubCopySync<gfxCoreFamily>(cmdList, eventHandles, signalEvent, markerEvent, useSignalEventForSubcopy, hasRelaxedOrderingDependencies);
    if (postSubCopySyncResult != ZE_RESULT_SUCCESS) {
        return postSubCopySyncResult;
    }

    return result;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t BcsSplit::appendPostSubCopySync(CommandListCoreFamily<gfxCoreFamily> *mainCmdList,
                                            StackVec<ze_event_handle_t, 16> &subCopyEvents,
                                            Event *signalEvent,
                                            Event *markerEvent,
                                            bool useSignalEventForSubCopy,
                                            bool hasRelaxedOrderingDependencies) {

    const bool dualStreamCopyOffload = mainCmdList->isImmediateType() && mainCmdList->isDualStreamCopyOffloadOperation(mainCmdList->isCopyOffloadEnabled());

    if (useSignalEventForSubCopy && mainCmdList->isInOrderExecutionEnabled()) {
        auto &inOrderExecHelper = signalEvent->getInOrderExecEventHelper();

        auto currentCounter = inOrderExecHelper.getAggregatedEventUsageCounter();
        auto expectedCounter = currentCounter + signalEvent->getInOrderIncrementValue(1);
        mainCmdList->appendWaitOnInOrderDependency(inOrderExecHelper.getDeviceCounterAllocation(), inOrderExecHelper.getBaseDeviceAddress(), inOrderExecHelper.getEventData()->devicePartitions, nullptr,
                                                   expectedCounter,
                                                   signalEvent->getInOrderAllocationOffset(),
                                                   hasRelaxedOrderingDependencies, false, false, false, dualStreamCopyOffload);
    }

    if (!useSignalEventForSubCopy) {
        CmdListWaitEventParameters waitEventsParameters = {
            .outWaitCmds = nullptr,
            .relaxedOrderingAllowed = hasRelaxedOrderingDependencies,
            .trackDependencies = false,
            .waitForImplicitInOrderDependency = true,
            .skipAddingWaitEventsToResidency = false,
            .dualStreamCopyOffloadOperation = dualStreamCopyOffload,
        };
        const auto waitResult = mainCmdList->addEventsToCmdList(static_cast<uint32_t>(subCopyEvents.size()), subCopyEvents.data(), waitEventsParameters);
        if (waitResult != ZE_RESULT_SUCCESS) {
            return waitResult;
        }
    }

    const auto isCopyCmdList = mainCmdList->isCopyOnly(dualStreamCopyOffload);

    if (!useSignalEventForSubCopy && signalEvent) {
        mainCmdList->appendSignalEventPostWalker(signalEvent, nullptr, nullptr, !isCopyCmdList, false, isCopyCmdList);
    }

    if (!events.isAggregatedEventMode()) {
        auto lock = events.obtainLock();
        mainCmdList->appendSignalEventPostWalker(markerEvent, nullptr, nullptr, !isCopyCmdList, false, isCopyCmdList);
    }

    if (mainCmdList->isInOrderExecutionEnabled()) {
        mainCmdList->appendSignalInOrderDependencyCounter(signalEvent, dualStreamCopyOffload, false, false, useSignalEventForSubCopy);
    }
    CmdListHandleInOrderDependencyParams inOrderDependencyParams{
        .nonWalkerInOrderCmdsChaining = false,
        .copyOffloadOperation = dualStreamCopyOffload,
        .apiRequiredExternalGraphEvent = false};
    mainCmdList->handleInOrderDependencyCounter(signalEvent, inOrderDependencyParams);

    if (events.isAggregatedEventMode() && !useSignalEventForSubCopy) {
        auto lock = events.obtainLock();
        mainCmdList->assignInOrderExecInfoToEvent(markerEvent, false);
    }

    return ZE_RESULT_SUCCESS;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t BcsSplit::appendSubSplitCommon(CommandListCoreFamily<gfxCoreFamily> *mainCmdList,
                                           CommandListCoreFamily<gfxCoreFamily> *subCmdList,
                                           const BcsSplitParams::CopyParams &copyParams,
                                           size_t size,
                                           Event *signalEvent,
                                           uint32_t numWaitEvents,
                                           ze_event_handle_t *phWaitEvents,
                                           ze_event_handle_t subCopyOutEventHandle,
                                           uint64_t aggregatedEventIncrementVal,
                                           size_t &totalSize,
                                           size_t &engineCount,
                                           bool useSignalEventForSubcopy,
                                           bool appendStartProfiling,
                                           AppendCallFuncT<gfxCoreFamily> appendCall) {

    if (mainCmdList->hasInOrderDependencies()) {
        auto &inOrderExecInfo = mainCmdList->getInOrderExecInfo();

        subCmdList->appendWaitOnInOrderDependency(inOrderExecInfo->getDeviceCounterAllocation(), inOrderExecInfo->getBaseDeviceAddress(), inOrderExecInfo->getNumDevicePartitionsToWait(),
                                                  nullptr, inOrderExecInfo->getCounterValue(), inOrderExecInfo->getAllocationOffset(), false, false, false, false, false);
    }

    CmdListWaitEventParameters waitEventsParameters = {
        .outWaitCmds = nullptr,
        .relaxedOrderingAllowed = false,
        .trackDependencies = false,
        .waitForImplicitInOrderDependency = false,
        .skipAddingWaitEventsToResidency = false,
        .dualStreamCopyOffloadOperation = false,
    };
    subCmdList->addEventsToCmdList(numWaitEvents, phWaitEvents, waitEventsParameters);

    if (!useSignalEventForSubcopy && signalEvent && appendStartProfiling) {
        subCmdList->appendEventForProfilingAllWalkers(signalEvent, nullptr, nullptr, true, true, false, true);
    }

    auto localSize = totalSize / engineCount;

    BcsSplitParams::CopyParams localCopyParams;

    std::visit([&](auto &&arg) {
        using T = std::decay_t<decltype(arg)>;
        localCopyParams = T{ptrOffset(arg.dst, size - totalSize),
                            ptrOffset(arg.src, size - totalSize)};
    },
               copyParams);

    if (events.isAggregatedEventMode() && !useSignalEventForSubcopy) {
        subCmdList->getCmdContainer().addToResidencyContainer(Event::fromHandle(subCopyOutEventHandle)->getInOrderExecEventHelper().getDeviceCounterAllocation());
    }

    if (useSignalEventForSubcopy) {
        subCmdList->getCmdContainer().addToResidencyContainer(subCmdList->getInOrderExecInfo()->getDeviceCounterAllocation());
        subCmdList->addInOrderHostCountersToResidency(subCmdList->getCmdContainer());
    }

    auto result = appendCall(subCmdList, localCopyParams, localSize, subCopyOutEventHandle, aggregatedEventIncrementVal);

    totalSize -= localSize;
    engineCount--;

    return result;
}

template <GFXCORE_FAMILY gfxCoreFamily>
ze_result_t BcsSplit::appendRecordedInOrderSplitCall(CommandListCoreFamily<gfxCoreFamily> *cmdList,
                                                     const BcsSplitParams::CopyParams &copyParams,
                                                     size_t size,
                                                     ze_event_handle_t hSignalEvent,
                                                     uint32_t numWaitEvents,
                                                     ze_event_handle_t *phWaitEvents,
                                                     AppendCallFuncT<gfxCoreFamily> appendCall) {

    UNRECOVERABLE_IF(!this->events.isAggregatedEventMode());
    auto signalEvent = Event::fromHandle(hSignalEvent);

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto cmdListsForSplit = cmdList->getRegularCmdListsForSplit(size, splitSettings.perEngineMaxSize, this->cmdLists.size());
    auto engineCount = cmdListsForSplit.size();

    const bool useSignalEventForSubcopy = cmdList->isUsingAdditionalBlitProperties() && Event::isAggregatedEvent(signalEvent) && (signalEvent->getInOrderIncrementValue(1) % engineCount == 0);

    Event *markerEvent = nullptr;
    BcsSplitParams::SplitEventPackage *eventPackage = nullptr;
    if (!useSignalEventForSubcopy) {
        eventPackage = this->events.obtainForRecordedSplit(Context::fromHandle(cmdList->getCmdListContext()));
        cmdList->storeEventsForBcsSplit(eventPackage);
        markerEvent = eventPackage->marker;
    }

    const uint64_t aggregatedEventIncrementVal = getAggregatedEventIncrementValForSplit(signalEvent, useSignalEventForSubcopy, engineCount);

    if (!cmdList->handleCounterBasedEventOperations(signalEvent, false)) {
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    ze_event_handle_t subCopyOutEventHandle{};
    if (useSignalEventForSubcopy) {
        subCopyOutEventHandle = signalEvent;
    } else {
        subCopyOutEventHandle = eventPackage->subcopyEvents[0]->toHandle();
    }

    auto totalSize = size;
    for (size_t i = 0; i < cmdListsForSplit.size(); i++) {
        auto subCmdList = static_cast<CommandListCoreFamily<gfxCoreFamily> *>(cmdListsForSplit[i]);

        result = appendSubSplitCommon<gfxCoreFamily>(cmdList, subCmdList, copyParams, size, signalEvent, numWaitEvents, phWaitEvents, subCopyOutEventHandle, aggregatedEventIncrementVal,
                                                     totalSize, engineCount, useSignalEventForSubcopy, (i == 0), appendCall);
    }

    StackVec<ze_event_handle_t, 16> subCopyEvents{subCopyOutEventHandle};
    appendPostSubCopySync<gfxCoreFamily>(cmdList, subCopyEvents, signalEvent, markerEvent, useSignalEventForSubcopy, false);

    return result;
}

} // namespace L0
