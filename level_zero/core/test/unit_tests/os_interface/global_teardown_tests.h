/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

namespace L0 {
namespace ult {
void *backupAdditionalGlobalState();
void restoreAdditionalGlobalState(void *saved);
} // namespace ult
} // namespace L0
