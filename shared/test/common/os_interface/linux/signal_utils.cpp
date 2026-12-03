/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/libult/signal_utils.h"

#include "shared/test/common/helpers/ult_output_guard.h"

#include "gtest/gtest.h"

#include <sys/time.h>
#include <unistd.h>

std::string lastTest("");

namespace NEO {
extern const unsigned int ultIterationMaxTimeInS;
extern const char *executionName;
extern const char *apiName;
} // namespace NEO

int newStdOut = -1;

struct sigaction oldSigAbrt;
void handleSIGABRT(int signal) {
    UltOutputGuard::onFatal();
    if (newStdOut != -1) {
        dup2(newStdOut, 1);
    }
    std::cout << "SIGABRT in " << NEO::apiName << " " << NEO::executionName << ", on: " << lastTest << std::endl;
    if (sigaction(SIGABRT, &oldSigAbrt, nullptr) == -1) {
        std::cout << "FATAL: cannot fatal SIGABRT handler" << std::endl;
        std::cout << "FATAL: try SEGV" << std::endl;
        uint8_t *ptr = nullptr;
        *ptr = 0;
        std::cout << "FATAL: still alive, call exit()" << std::endl;
        exit(-1);
    }
    raise(signal);
}

uint64_t iterationStartCpuTimeInMs = 0;
uint64_t windowStartCpuTimeInMs = 0;
auto currentUltIterationMaxTimeInS = NEO::ultIterationMaxTimeInS;

uint64_t getProcessCpuTimeInMs() {
    struct timespec cpuTime = {};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpuTime) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(cpuTime.tv_sec) * 1000 + cpuTime.tv_nsec / 1000000;
}

void setCpuTimeAlarm(unsigned int timeInS) {
    struct itimerval timer = {};
    timer.it_value.tv_sec = timeInS;
    setitimer(ITIMER_PROF, &timer, nullptr);
}

void handleSIGPROF(int signal) {
    if (newStdOut != -1) {
        dup2(newStdOut, 1);
    }
    auto elapsedTime = static_cast<uint32_t>((getProcessCpuTimeInMs() - iterationStartCpuTimeInMs) / 1000);
    handleTestsTimeout(lastTest, elapsedTime);
}

void handleSIGALRM(int signal) {
    auto cpuTimeInMs = getProcessCpuTimeInMs();
    if (cpuTimeInMs >= windowStartCpuTimeInMs + minCpuTimeProgressInMs) {
        windowStartCpuTimeInMs = cpuTimeInMs;
        alarm(currentUltIterationMaxTimeInS);
        return;
    }
    if (newStdOut != -1) {
        dup2(newStdOut, 1);
    }
    handleTestsTimeout(lastTest, currentUltIterationMaxTimeInS);
}

void handleSIGSEGV(int signal) {
    UltOutputGuard::onFatal();
    if (newStdOut != -1) {
        dup2(newStdOut, 1);
    }
    std::cout << "SIGSEGV in " << NEO::apiName << " " << NEO::executionName << ", on: " << lastTest << std::endl;
    abort();
}

int setAbrt(bool enableAbrt) {
    std::cout << "enable SIGABRT handler: " << enableAbrt << std::endl;
    struct sigaction sa;
    sa.sa_handler = &handleSIGABRT;
    sa.sa_flags = SA_RESTART;
    sigfillset(&sa.sa_mask);
    if (sigaction(SIGABRT, &sa, &oldSigAbrt) == -1) {
        std::cout << "FATAL ERROR: cannot intercept SIGABRT" << std::endl;
        return -2;
    }
    if (newStdOut == -1) {
        newStdOut = dup(1);
    }
    return 0;
}

int setAlarm(bool enableAlarm) {
    std::cout << "enable SIGALRM handler: " << enableAlarm << std::endl;
    if (enableAlarm) {
        std::string envVar = std::string("NEO_") + NEO::executionName + "_DISABLE_TEST_ALARM";
        char *envValue = getenv(envVar.c_str());
        if (envValue != nullptr) {
            enableAlarm = false;
            std::cout << "WARNING: SIGALRM handler disabled by environment variable: " << envVar << std::endl;
        }
    }
    if (enableAlarm) {
        std::string envVar = std::string("NEO_") + NEO::executionName + "_ITERATION_MAX_TIME";
        auto ultIterationMaxTimeInSEnv = getenv(envVar.c_str());
        if (ultIterationMaxTimeInSEnv != nullptr) {
            currentUltIterationMaxTimeInS = atoi(ultIterationMaxTimeInSEnv);
        } else {
            ultIterationMaxTimeInSEnv = getenv("NEO_ULT_ITERATION_MAX_TIME");
            if (ultIterationMaxTimeInSEnv != nullptr) {
                currentUltIterationMaxTimeInS = atoi(ultIterationMaxTimeInSEnv);
            }
        }

        struct sigaction sa;
        sa.sa_handler = &handleSIGALRM;
        sa.sa_flags = SA_RESTART;
        sigfillset(&sa.sa_mask);
        if (sigaction(SIGALRM, &sa, NULL) == -1) {
            std::cout << "FATAL ERROR: cannot intercept SIGALRM" << std::endl;
            return -2;
        }
        sa.sa_handler = &handleSIGPROF;
        if (sigaction(SIGPROF, &sa, NULL) == -1) {
            std::cout << "FATAL ERROR: cannot intercept SIGPROF" << std::endl;
            return -2;
        }
        if (newStdOut == -1) {
            newStdOut = dup(1);
        }
        std::cout << "timeout per iteration: " << currentUltIterationMaxTimeInS << " seconds" << std::endl;
    }
    return 0;
}

void resetAlarm(bool enableAlarm) {
    if (!enableAlarm) {
        return;
    }
    iterationStartCpuTimeInMs = getProcessCpuTimeInMs();
    windowStartCpuTimeInMs = iterationStartCpuTimeInMs;
    setCpuTimeAlarm(currentUltIterationMaxTimeInS);
    alarm(currentUltIterationMaxTimeInS);
}

int setSegv(bool enableSegv) {
    std::cout << "enable SIGSEGV handler: " << enableSegv << std::endl;
    struct sigaction sa;
    sa.sa_handler = &handleSIGSEGV;
    sa.sa_flags = SA_RESTART;
    sigfillset(&sa.sa_mask);
    if (sigaction(SIGSEGV, &sa, NULL) == -1) {
        std::cout << "FATAL ERROR: cannot intercept SIGSEGV" << std::endl;
        return -2;
    }
    if (newStdOut == -1) {
        newStdOut = dup(1);
    }
    return 0;
}

void pauseAlarm(bool enableAlarm) {
    if (!enableAlarm) {
        return;
    }
    setCpuTimeAlarm(0);
    alarm(0);
}

void cleanupSignals() {
    setCpuTimeAlarm(0);
    alarm(0);
}
