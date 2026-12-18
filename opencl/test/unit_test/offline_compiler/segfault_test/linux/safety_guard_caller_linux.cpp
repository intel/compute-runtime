/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/offline_compiler/source/utilities/linux/safety_guard_linux.h"

#include "../segfault_helper.h"

#include <csignal>

int generateSegfaultWithSafetyGuard(SegfaultHelper *segfaultHelper) {
    SafetyGuardLinux safetyGuard;
    safetyGuard.onSigSegv = segfaultHelper->segfaultHandlerCallback;
    int retVal = -60;

    return safetyGuard.call<int, SegfaultHelper, decltype(&SegfaultHelper::generateSegfault)>(segfaultHelper, &SegfaultHelper::generateSegfault, retVal);
}

bool isSegfaultSignalBlocked() {
    sigset_t blockedSignals;
    sigemptyset(&blockedSignals);
    sigprocmask(SIG_BLOCK, nullptr, &blockedSignals);
    return sigismember(&blockedSignals, SIGSEGV) == 1;
}
