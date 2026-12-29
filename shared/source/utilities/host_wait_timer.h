/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/utilities/host_clock.h"

#include <cstdint>
#include <limits>

namespace NEO {

class HostWaitTimer {
  public:
    static constexpr uint64_t infiniteTimeoutNs = std::numeric_limits<uint64_t>::max();

    explicit HostWaitTimer(uint64_t timeoutNs)
        : timeoutNs(timeoutNs), startTime(HostClock::getCurrentTimeInNs()), currentTime(startTime) {}

    HostClock::TimestampNs update() {
        this->currentTime = HostClock::getCurrentTimeInNs();
        return this->currentTime;
    }

    HostClock::TimestampNs getStartTime() const { return this->startTime; }
    uint64_t getTimeoutNs() const { return this->timeoutNs; }
    bool isInfinite() const { return this->timeoutNs == infiniteTimeoutNs; }
    bool blockOnMiss() const { return this->timeoutNs != 0; }

    uint64_t getElapsedNs() const {
        return static_cast<uint64_t>(HostClock::getElapsedTimeInNs(this->startTime, this->currentTime));
    }

    int64_t getElapsedUs() const {
        return HostClock::getElapsedTimeInUs(this->startTime, this->currentTime);
    }

    bool isExpired() const {
        return !isInfinite() && (getElapsedNs() >= this->timeoutNs);
    }

  private:
    const uint64_t timeoutNs;
    const HostClock::TimestampNs startTime;
    HostClock::TimestampNs currentTime;
};

} // namespace NEO
