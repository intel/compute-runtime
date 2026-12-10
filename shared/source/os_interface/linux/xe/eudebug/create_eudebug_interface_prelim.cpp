/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/os_interface/linux/xe/eudebug/eudebug_interface_prelim.h"
#include "shared/source/os_interface/linux/xe/eudebug/eudebug_interface_prelim_v11.h"

namespace NEO {
std::unique_ptr<EuDebugInterface> createEuDebugInterfacePrelim() {
    constexpr int32_t prelimVersionV11 = 11;
    if (debugManager.flags.DebuggerEuDebugPrelimVersion.get() == prelimVersionV11) {
        return std::make_unique<EuDebugInterfacePrelimV11>();
    }
    return std::make_unique<EuDebugInterfacePrelim>();
}
} // namespace NEO
