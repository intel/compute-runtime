/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/helpers/error_code_helper_l0.h"

#include "shared/source/command_stream/submission_status.h"
#include "shared/source/command_stream/wait_status.h"

#include <cerrno>

namespace L0 {
ze_result_t getErrorCodeForSubmissionStatus(NEO::SubmissionStatus status) {
    switch (status) {
    case NEO::SubmissionStatus::success:
        return ZE_RESULT_SUCCESS;
        break;
    case NEO::SubmissionStatus::outOfMemory:
        return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
        break;
    case NEO::SubmissionStatus::outOfHostMemory:
        return ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY;
        break;
    default:
        return ZE_RESULT_ERROR_UNKNOWN;
        break;
    }
}

ze_result_t getErrorCodeForWaitStatus(NEO::WaitStatus status) {
    switch (status) {
    case NEO::WaitStatus::ready:
        return ZE_RESULT_SUCCESS;
    case NEO::WaitStatus::gpuHang:
        return ZE_RESULT_ERROR_DEVICE_LOST;
    default:
        return ZE_RESULT_NOT_READY;
    }
}

ze_result_t getErrorCodeForFabricError(int error, ze_result_t defaultResult) {
    switch (-error) {
    case ENOENT:
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    case EBUSY:
    case ENODEV:
    case ETIMEDOUT:
    case EHOSTUNREACH:
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    case EOPNOTSUPP:
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    case ERANGE:
        return ZE_RESULT_ERROR_UNSUPPORTED_SIZE;
    default:
        return defaultResult;
    }
}

} // namespace L0
