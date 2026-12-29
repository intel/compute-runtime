/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/submission_status.h"
#include "shared/source/command_stream/wait_status.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/helpers/error_code_helper_l0.h"

#include <cerrno>

namespace L0 {
namespace ult {

TEST(ErrorCodeHelperTest, givenSubmissionStatusWhenGettingErrorCodeThenProperValueIsReturned) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, getErrorCodeForSubmissionStatus(NEO::SubmissionStatus::success));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, getErrorCodeForSubmissionStatus(NEO::SubmissionStatus::outOfMemory));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, getErrorCodeForSubmissionStatus(NEO::SubmissionStatus::outOfHostMemory));
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, getErrorCodeForSubmissionStatus(NEO::SubmissionStatus::failed));
}

TEST(ErrorCodeHelperTest, givenWaitStatusWhenGettingErrorCodeThenProperValueIsReturned) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, getErrorCodeForWaitStatus(NEO::WaitStatus::ready));
    EXPECT_EQ(ZE_RESULT_NOT_READY, getErrorCodeForWaitStatus(NEO::WaitStatus::notReady));
    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_LOST, getErrorCodeForWaitStatus(NEO::WaitStatus::gpuHang));
}

TEST(ErrorCodeHelperTest, givenFabricErrorWhenGettingErrorCodeThenKnownErrnoIsMappedAndOtherValuesKeepDefault) {
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, getErrorCodeForFabricError(-ENOENT, ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY));
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, getErrorCodeForFabricError(-EBUSY, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, getErrorCodeForFabricError(-ENODEV, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, getErrorCodeForFabricError(-ETIMEDOUT, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, getErrorCodeForFabricError(-EHOSTUNREACH, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, getErrorCodeForFabricError(-EOPNOTSUPP, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_SIZE, getErrorCodeForFabricError(-ERANGE, ZE_RESULT_ERROR_INVALID_ARGUMENT));

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY, getErrorCodeForFabricError(-EINVAL, ZE_RESULT_ERROR_OUT_OF_HOST_MEMORY));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, getErrorCodeForFabricError(-EAGAIN, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, getErrorCodeForFabricError(-EINTR, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, getErrorCodeForFabricError(-1, ZE_RESULT_ERROR_INVALID_ARGUMENT));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, getErrorCodeForFabricError(0, ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, getErrorCodeForFabricError(ENOENT, ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY));
}

} // namespace ult
} // namespace L0
