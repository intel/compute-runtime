/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/kernel/kernel.h"

#include "level_zero/core/source/module/module.h"

#include "neo_igfxfmid.h"

namespace L0 {

KernelAllocatorFn kernelFactory[NEO::maxCoreEnumValue] = {};

KernelId getKernelId(const Kernel &kernel) {
    KernelId kernelId;
    if (const auto *module = kernel.getModule()) {
        kernelId.moduleId = module->getModuleId();
    }
    if (const auto *kernelImmData = kernel.getImmutableData()) {
        kernelId.kernelOrdinal = kernelImmData->getKernelOrdinal();
    }
    return kernelId;
}

} // namespace L0
