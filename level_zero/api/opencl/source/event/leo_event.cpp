/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/event/leo_event.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/event_profiling_helpers.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/os_time.h"
#include "shared/source/os_interface/performance_counters.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/perf_counter.h"
#include "shared/source/utilities/tag_allocator.h"

#include "level_zero/api/internal/l0_event.h"
#include "level_zero/api/opencl/source/event/leo_async_events_handler.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"

#include <utility>

namespace NEO {
namespace LEO {

Event::Event(cl_command_type commandType, NEO::LEO::CommandQueue *commandQueue) : commandType(commandType), cmdQueue(commandQueue) {
    UNRECOVERABLE_IF(!commandQueue);
    this->context = commandQueue->getContext();
    commandQueue->incRefInternal();

    const bool profiling = commandQueue->isProfilingEnabled();
    if (profiling) {
        this->setQueueTimeStamp();
    }

    if (commandQueue->isOutOfOrder()) {
        this->backing = profiling ? EventBacking::regularTimestamp : EventBacking::regular;
        const bool deferCacheFlushToHostSync = (NEO::debugManager.flags.ExperimentalLeoDeferCacheFlushForOutOfOrderEvents.get() == 1) &&
                                               this->context->isSingleDeviceContext() &&
                                               commandQueue->getDevice()->getDevice().getProductHelper().isDcFlushAllowed();
        this->eventHandle = this->context->obtainRegularEvent(profiling, deferCacheFlushToHostSync);
    } else {
        auto l0CmdList = commandQueue->getL0Object();
        auto deviceHandle = l0CmdList->getDevice();
        auto contextHandle = l0CmdList->getCmdListContext();

        ze_event_counter_based_desc_t eventDesc{ZE_STRUCTURE_TYPE_EVENT_COUNTER_BASED_DESC, nullptr, ZE_EVENT_COUNTER_BASED_FLAG_IMMEDIATE, ZE_EVENT_SCOPE_FLAG_HOST, ZE_EVENT_SCOPE_FLAG_DEVICE};
        if (profiling) {
            eventDesc.flags |= ZE_EVENT_COUNTER_BASED_FLAG_DEVICE_TIMESTAMP;
        }

        if (zeEventCounterBasedCreate(contextHandle, deviceHandle, &eventDesc, &this->eventHandle) != ZE_RESULT_SUCCESS) {
            this->eventHandle = nullptr;
        }
    }

    this->perfCountersEnabled = commandQueue->isPerfCountersEnabled();
}

Event::Event(NEO::LEO::Context *context) : commandType(CL_COMMAND_USER), backing(EventBacking::regular), context(context) {
    UNRECOVERABLE_IF(!context);
    context->incRefInternal();
    this->eventHandle = context->obtainRegularEvent(false, false);
}

namespace {

std::unique_ptr<Event> nullIfWithoutL0Event(std::unique_ptr<Event> event) {
    if (event->getL0Handle() == nullptr) [[unlikely]] {
        return nullptr;
    }
    return event;
}

} // namespace

std::unique_ptr<Event> Event::create(cl_command_type commandType, NEO::LEO::CommandQueue *commandQueue) {
    return nullIfWithoutL0Event(std::unique_ptr<Event>(new Event(commandType, commandQueue)));
}

std::unique_ptr<Event> Event::create(NEO::LEO::Context *context) {
    return nullIfWithoutL0Event(std::unique_ptr<Event>(new Event(context)));
}

Event::~Event() {
    if (this->eventHandle != nullptr) {
        const auto lastStatus = this->eventStatus.load();
        this->completeExecution(lastStatus > CL_COMPLETE ? executionTerminatedOnDestruction : lastStatus);

        this->arbEvent.reset();

        if (this->perfCounterNode != nullptr) {
            UNRECOVERABLE_IF(this->isUserEvent());
            this->cmdQueue->getPerfCounters()->deleteQuery(this->perfCounterNode->getQueryHandleRef());
            this->perfCounterNode->getQueryHandleRef() = {};
            this->perfCounterNode->returnTag();
            this->getL0Object()->setPerfCounterNode(nullptr);
        }

        if (this->backing == EventBacking::counterBased) {
            zeEventDestroy(this->eventHandle);
        } else if (this->awaitingSubmission) {
            this->context->returnUnsubmittedRegularEvent(this->eventHandle, this->backing == EventBacking::regularTimestamp);
        } else {
            this->context->returnRegularEvent(this->eventHandle, this->backing == EventBacking::regularTimestamp);
        }
    }

    if (this->isUserEvent()) {
        this->context->decRefInternal();
    } else {
        this->cmdQueue->decRefInternal();
    }
}

cl_int Event::getProfilingInfo(cl_profiling_info paramName, size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) {
    if (this->isUserEvent() || !this->cmdQueue->isProfilingEnabled()) {
        return CL_PROFILING_INFO_NOT_AVAILABLE;
    }

    const ProfilingInfo *anchor = nullptr;
    switch (paramName) {
    case CL_PROFILING_COMMAND_QUEUED:
        anchor = &this->queueTimeStamp;
        break;
    case CL_PROFILING_COMMAND_SUBMIT:
        anchor = &this->submitTimeStamp;
        break;
    case CL_PROFILING_COMMAND_START:
        anchor = &this->startTimeStamp;
        break;
    case CL_PROFILING_COMMAND_END:
    case CL_PROFILING_COMMAND_COMPLETE:
        anchor = &this->endTimeStamp;
        break;
    case CL_PROFILING_COMMAND_PERFCOUNTERS_INTEL:
        return this->getPerfCountersReport(paramValueSize, paramValue, paramValueSizeRet);
    default:
        return CL_INVALID_VALUE;
    }

    auto device = this->getL0Object()->getDevice();
    auto neoDevice = device->getNEODevice();
    const auto resolution = neoDevice->getDeviceInfo().profilingTimerResolution;

    // calculateProfilingData can move the submit/queue anchors, so a second pass would shift them again.
    // The query can wait for the timestamp writeback, so it runs before ownership is taken.
    if (!this->dataCalculated.load(std::memory_order_acquire)) {
        ze_kernel_timestamp_result_t ts{};
        auto queryResult = this->queryKernelTimestamp(ts);
        if (queryResult != ZE_RESULT_SUCCESS) {
            return L0ToClResultMapper(queryResult);
        }

        auto lock = this->takeOwnership();
        if (!this->dataCalculated) {
            auto &gfxCoreHelper = neoDevice->getGfxCoreHelper();
            const uint32_t kernelTimestampValidBits = neoDevice->getHardwareInfo().capabilityTable.kernelTimestampValidBits;
            uint64_t contextCompleteTS = 0; // no separate device-enqueue completion writeback -> complete == end
            NEO::calculateProfilingData(gfxCoreHelper, *neoDevice->getOSTime(), resolution, kernelTimestampValidBits,
                                        this->queueTimeStamp, this->submitTimeStamp, this->startTimeStamp, this->endTimeStamp, this->completeTimeStamp,
                                        ts.global.kernelStart, ts.global.kernelEnd, &contextCompleteTS, ts.global.kernelStart);
            this->dataCalculated.store(true, std::memory_order_release);
        }
    }

    const uint64_t timestamp = device->getGfxCoreHelper().getGpuTimeStampInNS(anchor->gpuTimeStamp, resolution);
    return InfoWriter(paramValue, paramValueSize, paramValueSizeRet).writeValue(timestamp);
}

cl_int Event::getPerfCountersReport(size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) {
    if (!this->perfCountersEnabled) {
        return CL_INVALID_VALUE;
    }
    const bool isEventCompleted = this->queryAndUpdateEventStatus() == CL_COMPLETE;
    if (!this->cmdQueue->getPerfCounters()->getApiReport(this->perfCounterNode, paramValueSize, paramValue, paramValueSizeRet, isEventCompleted)) {
        return CL_PROFILING_INFO_NOT_AVAILABLE;
    }
    return CL_SUCCESS;
}

ze_result_t Event::queryKernelTimestamp(ze_kernel_timestamp_result_t &result) {
    return zeEventQueryKernelTimestamp(this->eventHandle, &result);
}

cl_int Event::getEventInfo(cl_event_info paramName, size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet) {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_EVENT_L0_HANDLE_INTEL:
        return infoWriter.writeValue(this->eventHandle);
    case CL_EVENT_COMMAND_QUEUE:
        return infoWriter.writeValue<cl_command_queue>(this->cmdQueue);
    case CL_EVENT_CONTEXT:
        return infoWriter.writeValue<cl_context>(this->context);
    case CL_EVENT_COMMAND_TYPE:
        return infoWriter.writeValue<cl_command_type>(this->commandType);
    case CL_EVENT_COMMAND_EXECUTION_STATUS:
        return infoWriter.writeValue<cl_int>(this->queryAndUpdateEventStatus());
    case CL_EVENT_REFERENCE_COUNT:
        return infoWriter.writeValue<cl_uint>(this->getReference());
    default:
        return CL_INVALID_VALUE;
    }
}

ze_result_t Event::wait(uint64_t timeout) {
    return zeEventHostSynchronize(this->eventHandle, timeout);
}

bool Event::isPendingOutsideOf(const CommandQueue *commandQueue) const {
    if ((this->cmdQueue == commandQueue) || (this->peekExecutionStatus() <= CL_COMPLETE)) {
        return false;
    }
    return this->isUserEvent() || (zeEventQueryStatus(this->eventHandle) != ZE_RESULT_SUCCESS);
}

ze_result_t Event::signal(cl_int executionStatus) {
    auto ret = zeEventHostSignal(this->eventHandle);
    if (ret == ZE_RESULT_SUCCESS) {
        this->completeExecution(executionStatus);
    }
    return ret;
}

void Event::updateExecutionStatus() {
    auto status = this->queryAndUpdateEventStatus();
    if (status <= CL_COMPLETE) {
        this->executeCallbacks(status);
    }
}

void Event::abortExecutionDueToGpuHang() {
    this->completeExecution(executionAbortedDueToGpuHang);
}

void Event::completeExecution(cl_int executionStatus) {
    this->eventStatus.store(executionStatus);
    this->executeCallbacks(executionStatus);
}

bool Event::peekHasCallbacks() const {
    return this->hasCallbacks.load();
}

void Event::addCallback(Callback::ClbFuncT fn, cl_int type, void *data) {
    DEBUG_BREAK_IF((type != CL_RUNNING) && (type != CL_COMPLETE));
    {
        std::lock_guard lock{this->callbacksMtx};
        this->callbacks.emplace_back(this, fn, type, data);
        this->hasCallbacks.store(true);
    }

    const auto status = this->peekExecutionStatus();
    if (status <= CL_COMPLETE) {
        this->executeCallbacks(status);
        return;
    }

    if (!this->isUserEvent()) {
        this->context->getClDevice()->getPlatform()->getAsyncEventsHandler().registerEvent(this);
    }
}

void Event::makeResultsVisibleToHost() {
    if (!this->isUserEvent()) {
        this->wait(0);
    }
}

void Event::executeCallbacks(cl_int executionStatus) {
    if (!this->hasCallbacks.load()) {
        return;
    }
    const bool terminated = executionStatus < 0;

    std::vector<Callback> detachedCallbacks;
    {
        std::lock_guard lock{this->callbacksMtx};
        detachedCallbacks.swap(this->callbacks);
        this->hasCallbacks.store(false);
    }

    if ((executionStatus == CL_COMPLETE) && !detachedCallbacks.empty()) {
        this->makeResultsVisibleToHost();
    }

    for (auto &callback : detachedCallbacks) {
        if (terminated) {
            callback.overrideCallbackExecutionStatusTarget(executionStatus);
        }
        callback.execute();
    }
}

cl_int Event::queryAndUpdateEventStatus() {
    auto status = this->eventStatus.load();
    if (status <= CL_COMPLETE) {
        return status;
    }

    if (zeEventQueryStatus(this->eventHandle) != ZE_RESULT_SUCCESS) {
        return this->eventStatus.load();
    }

    if (this->getL0Object()->isCacheFlushDeferredToHostSync() && (this->wait(0) != ZE_RESULT_SUCCESS)) {
        return this->eventStatus.load();
    }

    if (!this->eventStatus.compare_exchange_strong(status, CL_COMPLETE)) {
        return status;
    }

    if (!this->isUserEvent()) {
        auto cmdList = this->cmdQueue->getL0Object();
        if (!cmdList->getPrintfKernelContainer().empty()) {
            auto ret = this->wait();
            cmdList->handlePostSyncPrintfAndAssert(ret != ZE_RESULT_SUCCESS);
        }
    }
    return CL_COMPLETE;
}

void Event::setQueueTimeStamp() {
    this->cmdQueue->getDevice()->getDevice().getOSTime()->getCpuTime(&this->queueTimeStamp.cpuTimeInNs);
}

void Event::setSubmitTimeStamp() {
    auto device = this->getL0Object()->getDevice()->getNEODevice();
    const auto resolution = device->getDeviceInfo().profilingTimerResolution;
    auto osTime = device->getOSTime();

    osTime->getCpuTime(&this->submitTimeStamp.cpuTimeInNs);
    TimeStampData submitCpuGpuTime{};
    osTime->getGpuCpuTime(&submitCpuGpuTime);
    this->submitTimeStamp.gpuTimeInNs = device->getGfxCoreHelper().getGpuTimeStampInNS(submitCpuGpuTime.gpuTimeStamp, resolution);
    this->submitTimeStamp.gpuTimeStamp = submitCpuGpuTime.gpuTimeStamp;

    NEO::setupRelativeProfilingInfo(this->queueTimeStamp, this->submitTimeStamp, resolution);
}

EventSetupResult Event::setupEvents(cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                                    cl_event *event, cl_command_type commandType,
                                    NEO::LEO::CommandQueue *commandQueue) {
    std::unique_ptr<Event> newEvent;
    if (const auto result = Event::createIfRequested(event, commandType, commandQueue, newEvent); result != CL_SUCCESS) [[unlikely]] {
        return {.result = result};
    }
    return Event::setupEventsWithSignalEvent(numEventsInWaitList, eventWaitList, event, std::move(newEvent), commandQueue);
}

cl_int Event::createIfRequested(cl_event *event, cl_command_type commandType, NEO::LEO::CommandQueue *commandQueue,
                                std::unique_ptr<Event> &createdEvent) {
    if (event) {
        createdEvent = Event::create(commandType, commandQueue);
        if (!createdEvent) [[unlikely]] {
            return CL_OUT_OF_RESOURCES;
        }
        createdEvent->awaitingSubmission = true;
    }
    return CL_SUCCESS;
}

EventSetupResult Event::setupEventsWithSignalEvent(cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                                                   cl_event *event, std::unique_ptr<Event> signalEvent,
                                                   NEO::LEO::CommandQueue *commandQueue) {
    auto waitEvents = commandQueue->storeDependencies(numEventsInWaitList, eventWaitList);
    ze_event_handle_t signalEventHandle = nullptr;

    if (signalEvent) {
        signalEventHandle = signalEvent->getL0Handle();
        signalEvent->awaitingSubmission = false;

        if (commandQueue->isProfilingEnabled()) {
            signalEvent->setSubmitTimeStamp();
        }

        *event = signalEvent.release();
    }

    return {std::move(waitEvents), signalEventHandle};
}

TagNodeBase *Event::getHwPerfCounterNode() {
    auto lock = this->takeOwnership();
    if (this->perfCounterNode == nullptr) {
        auto perfCounters = this->cmdQueue->getPerfCounters();
        auto csr = perfCounters ? this->cmdQueue->getL0Object()->getCsr(false) : nullptr;
        if (csr) {
            this->perfCounterNode = csr->getEventPerfCountAllocator(HwPerfCounter::getSize(*perfCounters))->getTag();
        }
    }
    return this->perfCounterNode;
}

L0::Event *Event::getL0Object() const { return L0::Event::fromHandle(this->eventHandle); }

} // namespace LEO
} // namespace NEO
