/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include <level_zero/loader/ze_loader.h>
#include <level_zero/ze_api.h>

namespace NEO {
class Device;
}

namespace L0 {
extern decltype(&zelSetDriverTeardown) setDriverTeardownFunc;

void globalDriverTeardown();
void removePageFaultManagerAtTermination();
void stopDirectSubmissionWithoutWait(NEO::Device &device);
void stopDirectSubmissionAtTermination();
void globalDriverSetup();

} // namespace L0
