/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/test/unit_tests/fixtures/bcs_split_fixture.h"

#include "shared/source/command_stream/transfer_direction.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/test/common/helpers/default_hw_info.h"

namespace L0 {
namespace ult {

void RecordedBcsSplitSetup::setUp(uint32_t numCopyEngines) {
    NEO::debugManager.flags.SplitBcsCopy.set(1);
    NEO::debugManager.flags.SplitBcsAggregatedEventsMode.set(1);
    NEO::debugManager.flags.SplitBcsCopyOffloadOnly.set(0);
    NEO::debugManager.flags.SplitBcsRequiredTileCount.set(1);
    NEO::debugManager.flags.SplitBcsRequiredEnginesCount.set(static_cast<int32_t>(numCopyEngines));
    NEO::debugManager.flags.SplitBcsMask.set(0b11110);
    NEO::debugManager.flags.SplitBcsTransferDirectionMask.set(~(1 << static_cast<int32_t>(NEO::TransferDirection::localToLocal)));

    hwInfoBackup = std::make_unique<VariableBackup<NEO::HardwareInfo>>(NEO::defaultHwInfo.get());
    NEO::defaultHwInfo->capabilityTable.blitterOperationsSupported = true;
    NEO::defaultHwInfo->featureTable.ftrBcsInfo = 0b111111111;
}

} // namespace ult
} // namespace L0
