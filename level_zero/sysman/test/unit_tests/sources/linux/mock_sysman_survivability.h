/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/linux/drm_neo.h"

#include "level_zero/sysman/test/unit_tests/common/sysman_test_hw_info.h"

namespace L0 {
namespace Sysman {
namespace ult {

inline uint32_t getValidDeviceIdForProduct() {
    for (size_t i = 0; NEO::deviceDescriptorTable[i].deviceId != 0; i++) {
        if (NEO::deviceDescriptorTable[i].productFamily == defaultSysmanTestProduct()) {
            return NEO::deviceDescriptorTable[i].deviceId;
        }
    }

    UNRECOVERABLE_IF(true);
    return 0;
}

} // namespace ult
} // namespace Sysman
} // namespace L0
