/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/test/common/test_macros/mock_method_macros.h"

#include "level_zero/sysman/source/shared/linux/kmd_interface/sysman_kmd_interface.h"

namespace L0 {
namespace Sysman {
namespace ult {
class MockSysmanKmdInterfaceXe : public L0::Sysman::SysmanKmdInterfaceXe {

  public:
    using BaseClass = L0::Sysman::SysmanKmdInterfaceXe;
    using L0::Sysman::SysmanKmdInterface::pFsAccess;
    using L0::Sysman::SysmanKmdInterface::pProcfsAccess;
    using L0::Sysman::SysmanKmdInterface::pSysfsAccess;
    using L0::Sysman::SysmanKmdInterfaceXe::nodeNameToFileMap;
    MockSysmanKmdInterfaceXe(SysmanProductHelper *pSysmanProductHelper) : SysmanKmdInterfaceXe(pSysmanProductHelper) {}
    ~MockSysmanKmdInterfaceXe() override = default;

    bool mockNodeFileNameUnavailable = false;
    std::string getNodeFileName(NodeName nodeName) override {
        if (mockNodeFileNameUnavailable) {
            return {};
        }
        return SysmanKmdInterfaceXe::getNodeFileName(nodeName);
    }

    ADDMETHOD_CONST(isLowPowerStateSupported, bool, true, true, (), ());
    ADDMETHOD(isDeviceRuntimeSuspended, bool, true, false, (), ());
    ADDMETHOD(areAllGtsInLowPower, bool, true, false, (uint32_t subDeviceCount), (subDeviceCount));
};

} // namespace ult
} // namespace Sysman
} // namespace L0
