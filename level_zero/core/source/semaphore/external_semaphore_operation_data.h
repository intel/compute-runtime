/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/external_semaphore.h"
#include "shared/source/utilities/stackvec.h"

#include <cstdint>

namespace L0 {
class ExternalSemaphoreImp;

struct ExternalSemaphoreOperationData {
    void add(const ExternalSemaphoreImp &semaphore, uint64_t fenceValue);

    StackVec<NEO::ExternalSemaphoreOperation, 4> operations;
};

} // namespace L0
