/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/kernel/leo_kernel.h"

#include <algorithm>

namespace NEO {
namespace LEO {
namespace ult {

inline Image *getKernelImageArg(const Kernel &kernel, uint32_t argIndex) {
    const auto &imageArgs = kernel.getImageArgs();
    const auto it = std::ranges::find(imageArgs, argIndex, &Kernel::ImageArgs::value_type::first);
    return it != imageArgs.end() ? it->second : nullptr;
}

} // namespace ult
} // namespace LEO
} // namespace NEO
