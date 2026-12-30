/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/direct_submission/direct_submission_controller.h"

namespace NEO {
bool mockDirectSubmissionControllerSupported = false;

bool DirectSubmissionController::isSupported() {
    return mockDirectSubmissionControllerSupported;
}
} // namespace NEO
