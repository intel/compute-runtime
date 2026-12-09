/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/get_info_status.h"

#include <CL/cl.h>

namespace NEO {
namespace LEO {

[[nodiscard]] constexpr cl_int changeGetInfoStatusToCLResultType(GetInfoStatus status) noexcept {
    switch (status) {
    case GetInfoStatus::success:
        return CL_SUCCESS;
    case GetInfoStatus::invalidContext:
        return CL_INVALID_CONTEXT;
    case GetInfoStatus::invalidValue:
        return CL_INVALID_VALUE;
    }
    return CL_INVALID_VALUE;
}

} // namespace LEO
} // namespace NEO
