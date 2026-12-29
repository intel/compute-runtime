/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/profiling_info.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"
#include "shared/source/utilities/stackvec.h"

#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include "level_zero/api/opencl/source/sharings/gl/leo_gl_arb_sync_event.h"

#include <atomic>
#include <limits>
#include <mutex>
#include <vector>

namespace L0 {
struct Event;
} // namespace L0

namespace NEO {
class TagNodeBase;
}

namespace NEO {
namespace LEO {

class Event;

template <>
struct OpenCLObjectMapper<_cl_event> {
    using DerivedType = Event;
};

class EventHandleSpan {
  public:
    static constexpr uint32_t maxInlineWaitEvents = 16u;

    EventHandleSpan() noexcept = default;
    EventHandleSpan(const EventHandleSpan &) = delete;
    EventHandleSpan &operator=(const EventHandleSpan &) = delete;
    EventHandleSpan(EventHandleSpan &&) noexcept = default;
    EventHandleSpan &operator=(EventHandleSpan &&) noexcept = default;

    void reserve(size_t capacity) { this->handles.reserve(capacity); }
    void append(ze_event_handle_t handle) { this->handles.push_back(handle); }

    [[nodiscard]] uint32_t size() const noexcept { return static_cast<uint32_t>(this->handles.size()); }
    [[nodiscard]] ze_event_handle_t *data() noexcept { return this->handles.empty() ? nullptr : this->handles.data(); }

  private:
    StackVec<ze_event_handle_t, maxInlineWaitEvents> handles;
};

struct EventSetupResult {
    EventHandleSpan waitEvents;
    ze_event_handle_t signalEvent = nullptr;
    cl_int result = CL_SUCCESS;
};

static_assert(!std::is_copy_constructible_v<EventHandleSpan>);
static_assert(!std::is_copy_assignable_v<EventHandleSpan>);
static_assert(std::is_nothrow_move_constructible_v<EventHandleSpan>);
static_assert(std::is_nothrow_move_assignable_v<EventHandleSpan>);

class Event : public BaseObject<_cl_event> {
  public:
    static constexpr cl_ulong objectMagic = 0x80134213A43C981ALL;
    static constexpr cl_int executionAbortedDueToGpuHang = -777;
    static constexpr cl_int executionTerminatedOnDestruction = -1;
    static constexpr uint64_t asyncCompletionWaitTimeoutNs = 100'000'000ull;

    struct Callback {
        using ClbFuncT = void(CL_CALLBACK *)(cl_event, cl_int, void *);

        Callback(cl_event event, ClbFuncT clb, cl_int type, void *data)
            : event(event), callbackFunction(clb), callbackExecutionStatusTarget(type), userData(data) {
        }

        void execute() const {
            callbackFunction(event, callbackExecutionStatusTarget, userData);
        }

        void overrideCallbackExecutionStatusTarget(cl_int newCallbackExecutionStatusTarget) {
            DEBUG_BREAK_IF(newCallbackExecutionStatusTarget >= 0);
            callbackExecutionStatusTarget = newCallbackExecutionStatusTarget;
        }

      private:
        cl_event event;
        ClbFuncT callbackFunction;
        cl_int callbackExecutionStatusTarget;
        void *userData;
    };

    ~Event() override;

    static std::unique_ptr<Event> create(cl_command_type commandType, NEO::LEO::CommandQueue *commandQueue);
    static std::unique_ptr<Event> create(NEO::LEO::Context *context);

    static EventSetupResult setupEvents(cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                                        cl_event *event, cl_command_type commandType,
                                        NEO::LEO::CommandQueue *commandQueue);
    static EventSetupResult setupEventsWithSignalEvent(cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                                                       cl_event *event, std::unique_ptr<Event> signalEvent,
                                                       NEO::LEO::CommandQueue *commandQueue);
    static cl_int createIfRequested(cl_event *event, cl_command_type commandType, NEO::LEO::CommandQueue *commandQueue,
                                    std::unique_ptr<Event> &createdEvent);

    struct WithoutTracingScope {
        cl_int exit(cl_int result) { return result; }
    };

    template <typename AppendFunc>
    static cl_int appendWithEvents(cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                                   cl_event *event, cl_command_type commandType,
                                   NEO::LEO::CommandQueue *commandQueue, AppendFunc &&append) {
        WithoutTracingScope withoutTracingScope;
        return appendWithEvents(withoutTracingScope, numEventsInWaitList, eventWaitList, event, commandType, commandQueue, std::forward<AppendFunc>(append));
    }

    template <typename TracingScopeT, typename AppendFunc>
    static cl_int appendWithEvents(TracingScopeT &tracingScope, cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                                   cl_event *event, cl_command_type commandType,
                                   NEO::LEO::CommandQueue *commandQueue, AppendFunc &&append) {
        auto lock = commandQueue->takeOwnership();
        return appendWithEvents(tracingScope, lock, numEventsInWaitList, eventWaitList, event, commandType, commandQueue, std::forward<AppendFunc>(append));
    }

    template <typename TracingScopeT, typename AppendFunc>
    static cl_int appendWithEvents(TracingScopeT &tracingScope, std::unique_lock<std::recursive_mutex> &lock,
                                   cl_uint numEventsInWaitList, const cl_event *eventWaitList,
                                   cl_event *event, cl_command_type commandType,
                                   NEO::LEO::CommandQueue *commandQueue, AppendFunc &&append) {
        if (event == nullptr && (numEventsInWaitList == 0 || eventWaitList == nullptr)) {
            EventHandleSpan noWaitEvents;
            return append(lock, noWaitEvents, nullptr);
        }
        auto [waitEvents, signalEvent, result] = Event::setupEvents(numEventsInWaitList, eventWaitList, event, commandType, commandQueue);
        if (result != CL_SUCCESS) [[unlikely]] {
            return tracingScope.exit(result);
        }
        return append(lock, waitEvents, signalEvent);
    }

    cl_int getProfilingInfo(cl_profiling_info paramName,
                            size_t paramValueSize,
                            void *paramValue,
                            size_t *paramValueSizeRet);

    cl_int getEventInfo(cl_event_info paramName,
                        size_t paramValueSize,
                        void *paramValue,
                        size_t *paramValueSizeRet);

    ze_result_t wait() {
        return this->wait(std::numeric_limits<uint64_t>::max());
    }
    MOCKABLE_VIRTUAL ze_result_t wait(uint64_t timeout);
    ze_result_t signal(cl_int executionStatus);
    cl_int queryAndUpdateEventStatus();
    MOCKABLE_VIRTUAL ze_result_t queryKernelTimestamp(ze_kernel_timestamp_result_t &result);

    cl_int peekExecutionStatus() const { return this->eventStatus.load(); }

    void addCallback(Callback::ClbFuncT fn, cl_int type, void *data);
    void makeResultsVisibleToHost();
    bool peekHasCallbacks() const;
    void updateExecutionStatus();
    void abortExecutionDueToGpuHang();

    void updateCommandType(cl_command_type newType) { this->commandType = newType; }
    cl_command_type getCommandType() const { return this->commandType; }
    bool isUserEvent() const { return this->cmdQueue == nullptr; }
    bool isPendingOutsideOf(const CommandQueue *commandQueue) const;
    Context *getContext() const { return this->context; }

    GlArbSyncEvent *getGlArbSyncEvent() const { return this->arbEvent.get(); }
    void setGlArbSyncEvent(GlArbSyncEvent *arbEvent) { this->arbEvent.reset(arbEvent); }

    ze_event_handle_t getL0Handle() const { return this->eventHandle; }
    L0::Event *getL0Object() const;

    bool isPerfCountersEnabled() const { return this->perfCountersEnabled; }
    TagNodeBase *getHwPerfCounterNode();

  protected:
    explicit Event(cl_command_type commandType, NEO::LEO::CommandQueue *commandQueue);
    explicit Event(NEO::LEO::Context *context);

    enum class EventBacking { counterBased,
                              regular,
                              regularTimestamp };

    cl_int getPerfCountersReport(size_t paramValueSize, void *paramValue, size_t *paramValueSizeRet);
    void setQueueTimeStamp();
    void setSubmitTimeStamp();

    void executeCallbacks(cl_int executionStatus);
    void completeExecution(cl_int executionStatus);

    std::mutex callbacksMtx;
    std::vector<Callback> callbacks;
    std::atomic<bool> hasCallbacks = false;

    ProfilingInfo queueTimeStamp{};
    ProfilingInfo submitTimeStamp{};
    ProfilingInfo startTimeStamp{};
    ProfilingInfo endTimeStamp{};
    ProfilingInfo completeTimeStamp{};
    std::atomic<bool> dataCalculated = false;

    cl_command_type commandType = 0;
    std::atomic<cl_int> eventStatus = CL_SUBMITTED;

    std::unique_ptr<GlArbSyncEvent> arbEvent;

    ze_event_handle_t eventHandle = nullptr;
    EventBacking backing = EventBacking::counterBased;
    CommandQueue *cmdQueue = nullptr;
    Context *context = nullptr;
    TagNodeBase *perfCounterNode = nullptr;
    bool perfCountersEnabled = false;
    bool awaitingSubmission = false;
};

static_assert(NEO::NonCopyableAndNonMovable<Event>);

} // namespace LEO
} // namespace NEO
