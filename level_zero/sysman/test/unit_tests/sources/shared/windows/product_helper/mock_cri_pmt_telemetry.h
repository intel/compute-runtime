/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/windows/mock_sys_calls.h"

#include "level_zero/sysman/test/unit_tests/sources/windows/pmt/mock_pmt.h"

namespace L0 {
namespace Sysman {
namespace ult {

inline constexpr uint32_t criPunitTelemetryIndex = 0;
inline constexpr uint32_t criOobmsmTelemetryIndex = 1;
inline constexpr uint32_t criGfspTelemetryIndex = 2;
inline constexpr uint32_t criCompositeTemperatureOffset = 68;
inline constexpr uint32_t criSocTopDieTemperatureOffset = 32;

class MockCriPmtTelemetry {
  protected:
    MockCriPmtTelemetry() {
        mockPmtTelemetry.clear();
    }

    ~MockCriPmtTelemetry() {
        mockPmtTelemetry.clear();
    }

    void setPunitValue(uint32_t offset, uint64_t value) {
        mockPmtTelemetry[MockPmtTelemetryKey(criPunitTelemetryIndex, offset)] = value;
    }

    void removePunitValue(uint32_t offset) {
        mockPmtTelemetry.erase(MockPmtTelemetryKey(criPunitTelemetryIndex, offset));
    }

    void setOobmsmValue(uint32_t offset, uint64_t value) {
        mockPmtTelemetry[MockPmtTelemetryKey(criOobmsmTelemetryIndex, offset)] = value;
    }

    void removeOobmsmValue(uint32_t offset) {
        mockPmtTelemetry.erase(MockPmtTelemetryKey(criOobmsmTelemetryIndex, offset));
    }

    void setGfspValue(uint32_t offset, uint64_t value) {
        mockPmtTelemetry[MockPmtTelemetryKey(criGfspTelemetryIndex, offset)] = value;
    }

    void removeGfspValue(uint32_t offset) {
        mockPmtTelemetry.erase(MockPmtTelemetryKey(criGfspTelemetryIndex, offset));
    }

    VariableBackup<decltype(NEO::SysCalls::sysCallsCreateFile)> createFileBackup{&NEO::SysCalls::sysCallsCreateFile, mockPmtTelemetryCreateFile};
    VariableBackup<decltype(NEO::SysCalls::sysCallsDeviceIoControl)> deviceIoControlBackup{&NEO::SysCalls::sysCallsDeviceIoControl, mockPmtTelemetryDeviceIoControl};
};

} // namespace ult
} // namespace Sysman
} // namespace L0
