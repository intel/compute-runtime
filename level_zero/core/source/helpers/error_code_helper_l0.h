/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <level_zero/ze_api.h>

namespace NEO {
enum class SubmissionStatus : uint32_t;
enum class WaitStatus;
} // namespace NEO

namespace L0 {
ze_result_t getErrorCodeForSubmissionStatus(NEO::SubmissionStatus status);
ze_result_t getErrorCodeForWaitStatus(NEO::WaitStatus status);
ze_result_t getErrorCodeForFabricError(int error, ze_result_t defaultResult);

} // namespace L0
