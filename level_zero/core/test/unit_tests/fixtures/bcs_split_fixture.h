/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/helpers/variable_backup.h"

#include <cstdint>
#include <memory>

namespace NEO {
struct HardwareInfo;
} // namespace NEO

namespace L0 {
namespace ult {

struct RecordedBcsSplitSetup {
    void setUp(uint32_t numCopyEngines);

    std::unique_ptr<VariableBackup<NEO::HardwareInfo>> hwInfoBackup;
};

} // namespace ult
} // namespace L0
