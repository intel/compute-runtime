/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/command_stream/task_count_helper.h"
#include "shared/source/utilities/cpuintrinsics.h"

#include <cstdint>
#include <functional>
#include <utility>

namespace NEO {

struct HardwareInfo;

namespace WaitUtils {

enum class WaitpkgUse : int32_t {
    uninitialized = -1,
    noUse = 0,
    umonitorAndUmwait,
    tpause
};

constexpr int64_t defaultWaitPkgThresholdInMicroSeconds = 20;
constexpr int64_t defaultWaitPkgThresholdForDiscreteInMicroSeconds = 28;
constexpr uint64_t defaultCounterValue = 12000;
constexpr uint32_t defaultControlValue = 0;
constexpr uint32_t defaultWaitCount = 1u;

constexpr int64_t defaultWaitPkgThresholdForUllsLightInMicroSeconds = 1;
constexpr uint64_t defaultCounterValueForUllsLight = 16000;

constexpr int64_t defaultWaitPkgThresholdForHostSyncInMicroSeconds = 50;
constexpr uint64_t defaultCounterValueForHostSync = 2000;
constexpr int64_t longWaitThresholdForHostSyncInMicroSeconds = 200;

extern WaitpkgUse waitpkgUse;
extern int64_t waitPkgThresholdInMicroSeconds;
extern int64_t waitPkgThresholdForHostSyncInMicroSeconds;
extern uint64_t waitpkgCounterValue;
extern uint64_t counterValueForHostSync;
extern uint32_t waitpkgControlValue;
extern uint32_t waitCount;
extern bool ullsLightWaitpkgParamsActive;
extern bool waitpkgSupport;

inline uint64_t getCounterValueForHostSync(int64_t timeElapsedSinceWaitStarted) {
    return timeElapsedSinceWaitStarted > longWaitThresholdForHostSyncInMicroSeconds ? waitpkgCounterValue : counterValueForHostSync;
}

inline void tpause(uint64_t counterValue) {
    uint64_t currentCounter = CpuIntrinsics::rdtsc() + counterValue;
    CpuIntrinsics::tpause(waitpkgControlValue, currentCounter);
}

inline void tpause() {
    tpause(waitpkgCounterValue);
}

inline bool monitorWait(volatile void const *monitorAddress) {
    uint64_t currentCounter = CpuIntrinsics::rdtsc() + (waitpkgCounterValue);
    CpuIntrinsics::umonitor(const_cast<void *>(monitorAddress));
    return CpuIntrinsics::umwait(waitpkgControlValue, currentCounter) == 0;
}

template <typename T, typename Predicate>
inline bool pollFunctionWithPredicate(volatile T const *pollAddress, T expectedValue, Predicate &&predicate, int64_t timeElapsedSinceWaitStarted, uint64_t counterValue, int64_t waitPkgThreshold, bool blockOnMiss) {
    auto isReached = [&]() {
        const T currentValue = *pollAddress;
        return predicate(currentValue, expectedValue);
    };

    if (waitpkgUse == WaitpkgUse::tpause && timeElapsedSinceWaitStarted > waitPkgThreshold) {
        tpause(counterValue);
    } else {
        for (uint32_t i = 0; i < waitCount; i++) {
            CpuIntrinsics::pause();
        }
    }

    if (pollAddress != nullptr) {
        if (isReached()) {
            return true;
        }
        if (blockOnMiss && waitpkgUse == WaitpkgUse::umonitorAndUmwait) {
            if (monitorWait(pollAddress)) {
                if (isReached()) {
                    return true;
                }
            }
        }
    }
    if (blockOnMiss) {
        CpuIntrinsics::yield();
    }
    return false;
}

template <typename T, typename Predicate>
inline bool waitFunctionWithPredicate(volatile T const *pollAddress, T expectedValue, Predicate &&predicate, int64_t timeElapsedSinceWaitStarted, uint64_t counterValue, int64_t waitPkgThreshold) {
    return pollFunctionWithPredicate<T>(pollAddress, expectedValue, std::forward<Predicate>(predicate), timeElapsedSinceWaitStarted, counterValue, waitPkgThreshold, true);
}

template <typename T, typename Predicate>
inline bool waitFunctionWithPredicate(volatile T const *pollAddress, T expectedValue, Predicate &&predicate, int64_t timeElapsedSinceWaitStarted, uint64_t counterValue) {
    return waitFunctionWithPredicate<T>(pollAddress, expectedValue, std::forward<Predicate>(predicate), timeElapsedSinceWaitStarted, counterValue, waitPkgThresholdInMicroSeconds);
}

template <typename T, typename Predicate>
inline bool waitFunctionWithPredicate(volatile T const *pollAddress, T expectedValue, Predicate &&predicate, int64_t timeElapsedSinceWaitStarted) {
    return waitFunctionWithPredicate<T>(pollAddress, expectedValue, std::forward<Predicate>(predicate), timeElapsedSinceWaitStarted, waitpkgCounterValue);
}

inline void waitFunctionWithoutPredicate(int64_t timeElapsedSinceWaitStarted) {
    if (waitpkgUse == WaitpkgUse::tpause && timeElapsedSinceWaitStarted > waitPkgThresholdInMicroSeconds) {
        tpause();
    } else {
        for (uint32_t i = 0; i < waitCount; i++) {
            CpuIntrinsics::pause();
        }
    }
}

inline bool pollFunction(volatile TagAddressType *pollAddress, TaskCountType expectedValue, int64_t timeElapsedSinceWaitStarted, bool blockOnMiss) {
    return pollFunctionWithPredicate<TaskCountType>(pollAddress, expectedValue, std::greater_equal<TaskCountType>(), timeElapsedSinceWaitStarted, waitpkgCounterValue, waitPkgThresholdInMicroSeconds, blockOnMiss);
}

inline bool waitFunction(volatile TagAddressType *pollAddress, TaskCountType expectedValue, int64_t timeElapsedSinceWaitStarted) {
    return waitFunctionWithPredicate<TaskCountType>(pollAddress, expectedValue, std::greater_equal<TaskCountType>(), timeElapsedSinceWaitStarted);
}

void init(WaitpkgUse inputWaitpkgUse, const HardwareInfo &hwInfo);
void overrideWaitpkgParams();
void adjustWaitpkgParamsForUllsLight();

} // namespace WaitUtils

} // namespace NEO
