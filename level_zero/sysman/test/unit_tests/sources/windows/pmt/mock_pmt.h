/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/test/common/os_interface/windows/mock_sys_calls.h"

#include "level_zero/sysman/source/shared/windows/pmt/sysman_pmt.h"

#include <map>
#include <utility>

namespace L0 {
namespace Sysman {
namespace ult {

const std::wstring deviceInterface = L"TEST_INTC_PMT\0";

using MockPmtTelemetryKey = std::pair<unsigned long, unsigned long>;
inline std::map<MockPmtTelemetryKey, uint64_t> mockPmtTelemetry;

inline HANDLE mockPmtTelemetryCreateFile(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x7));
}

inline BOOL mockPmtTelemetryDeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode, LPVOID lpInBuffer, DWORD nInBufferSize, LPVOID lpOutBuffer, DWORD nOutBufferSize, LPDWORD lpBytesReturned, LPOVERLAPPED lpOverlapped) {
    auto readRequest = static_cast<PmtSysman::PmtTelemetryRead *>(lpInBuffer);
    auto telemetryEntry = mockPmtTelemetry.find(MockPmtTelemetryKey(readRequest->index, readRequest->offset));
    if (telemetryEntry == mockPmtTelemetry.end()) {
        return FALSE;
    }
    if (dwIoControlCode == PmtSysman::ioctlPmtGetTelemetryQword) {
        *static_cast<uint64_t *>(lpOutBuffer) = telemetryEntry->second;
        *lpBytesReturned = sizeof(uint64_t);
    } else {
        *static_cast<uint32_t *>(lpOutBuffer) = static_cast<uint32_t>(telemetryEntry->second);
        *lpBytesReturned = sizeof(uint32_t);
    }
    return TRUE;
}

class PublicPlatformMonitoringTech : public L0::Sysman::PlatformMonitoringTech {
  public:
    PublicPlatformMonitoringTech(SysmanProductHelper *pSysmanProductHelper, uint32_t bus, uint32_t device, uint32_t function) : PlatformMonitoringTech(pSysmanProductHelper, bus, device, function) {}
    using PlatformMonitoringTech::deviceInterface;
    using PlatformMonitoringTech::guidToIndexList;
    using PlatformMonitoringTech::keyOffsetMap;
    using PlatformMonitoringTech::pcreateFile;
    using PlatformMonitoringTech::pdeviceIoControl;
};

} // namespace ult
} // namespace Sysman
} // namespace L0
