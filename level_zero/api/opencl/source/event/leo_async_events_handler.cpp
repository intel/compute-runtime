/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/event/leo_async_events_handler.h"

#include "shared/source/os_interface/os_thread.h"

#include "level_zero/api/opencl/source/event/leo_event.h"

#include <algorithm>
#include <thread>
#include <utility>

namespace NEO {
namespace LEO {

AsyncEventsHandler::AsyncEventsHandler() {
    this->registerList.reserve(initialListCapacity);
    this->list.reserve(initialListCapacity);
    this->pendingList.reserve(initialListCapacity);
}

AsyncEventsHandler::~AsyncEventsHandler() {
    this->closeThread();
}

void AsyncEventsHandler::registerEvent(Event *event) {
    std::lock_guard lock{this->asyncMtx};
    this->openThread();

    event->incRefInternal();
    this->registerList.push_back(event);
    this->asyncCond.notify_one();
}

Event *AsyncEventsHandler::processList() {
    Event *sleepCandidate = nullptr;
    this->pendingList.clear();

    for (auto event : this->list) {
        event->updateExecutionStatus();
        if (event->peekHasCallbacks()) {
            this->pendingList.push_back(event);
            if (sleepCandidate == nullptr) {
                sleepCandidate = event;
            }
        } else {
            event->decRefInternal();
        }
    }

    this->list.swap(this->pendingList);
    return sleepCandidate;
}

void *AsyncEventsHandler::asyncProcess(void *arg) {
    auto self = static_cast<AsyncEventsHandler *>(arg);
    std::unique_lock lock{self->asyncMtx, std::defer_lock};

    while (true) {
        lock.lock();
        self->transferRegisterList();
        if (!self->allowAsyncProcess) {
            self->drainAndReleaseEvents(lock);
            break;
        }
        if (self->list.empty()) {
            self->asyncCond.wait(lock);
        }
        lock.unlock();

        if (auto sleepCandidate = self->processList()) {
            const auto result = sleepCandidate->wait(Event::asyncCompletionWaitTimeoutNs);
            if ((result != ZE_RESULT_SUCCESS) && (result != ZE_RESULT_NOT_READY)) {
                sleepCandidate->abortExecutionDueToGpuHang();
            }
        }
        std::this_thread::yield();
    }
    return nullptr;
}

void AsyncEventsHandler::closeThread() {
    std::unique_lock lock{this->asyncMtx};
    if (this->allowAsyncProcess) {
        this->allowAsyncProcess = false;
        this->asyncCond.notify_one();
        lock.unlock();
        this->thread->join();
        this->thread.reset();
    }
}

void AsyncEventsHandler::openThread() {
    if (!this->thread) {
        DEBUG_BREAK_IF(this->allowAsyncProcess);
        this->allowAsyncProcess = true;
        this->thread = Thread::createFunc(asyncProcess, this);
    }
}

void AsyncEventsHandler::transferRegisterList() {
    // An event is registered once per added callback, so the same event can show up here more than
    // once - either several times within this batch or again while it is already being tracked.
    for (auto event : this->registerList) {
        if (std::ranges::find(this->list, event) == this->list.end()) {
            this->list.push_back(event); // adopt the reference registerEvent() took
        } else {
            event->decRefInternal(); // already tracked - hand the reference back
        }
    }
    this->registerList.clear();
}

void AsyncEventsHandler::drainAndReleaseEvents(std::unique_lock<std::mutex> &lock) {
    DEBUG_BREAK_IF(!lock.owns_lock());

    auto detachedList = std::exchange(this->list, {});
    UNRECOVERABLE_IF(!this->registerList.empty());

    lock.unlock();

    for (auto event : detachedList) {
        event->updateExecutionStatus();
        event->decRefInternal();
    }

    lock.lock();
}

} // namespace LEO
} // namespace NEO
