/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/test/unit_tests/common/sysman_test_hw_info.h"

#include "shared/source/command_stream/preemption_mode.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/tests_configuration.h"

#include "hw_cmds.h"

void setAdapterInfo(const NEO::HardwareInfo *hwInfo);

namespace L0::Sysman::ult {

PRODUCT_FAMILY activeSysmanTestProduct = IGFX_UNKNOWN;

PRODUCT_FAMILY defaultSysmanTestProduct() {
    return NEO::DEFAULT_TEST_PLATFORM::hwInfo.platform.eProductFamily;
}

bool isSysmanTestProductSupported(PRODUCT_FAMILY product) {
    return std::find(supportedProductFamilies.begin(), supportedProductFamilies.end(), product) != supportedProductFamilies.end();
}

NEO::HardwareInfo createSysmanTestHwInfo(PRODUCT_FAMILY product) {
    UNRECOVERABLE_IF(NEO::hardwareInfoTable[product] == nullptr);
    NEO::HardwareInfo hwInfo = *NEO::hardwareInfoTable[product];
    NEO::adjustHwInfoForTests(hwInfo, 0u, 0u, 0u, 0);
    // mid-thread preemption needs a SIP kernel, which the sysman ULT main does not mock
    hwInfo.capabilityTable.defaultPreemptionMode = NEO::PreemptionMode::Disabled;
    return hwInfo;
}

NEO::HardwareInfo createGenericSysmanTestHwInfo() {
    NEO::HardwareInfo hwInfo{};
    hwInfo.gtSystemInfo.SliceCount = 1;
    hwInfo.gtSystemInfo.MaxSlicesSupported = 1;
    hwInfo.gtSystemInfo.SubSliceCount = 1;
    hwInfo.gtSystemInfo.MaxSubSlicesSupported = 1;
    hwInfo.gtSystemInfo.MaxEuPerSubSlice = 8;
    hwInfo.gtSystemInfo.EUCount = 8;
    hwInfo.gtSystemInfo.ThreadCount = 56;
    hwInfo.capabilityTable.deviceName = "";
    return hwInfo;
}

ScopedDefaultHwInfo::ScopedDefaultHwInfo(PRODUCT_FAMILY product) {
    NEO::defaultHwInfo = std::make_unique<NEO::HardwareInfo>(createSysmanTestHwInfo(product));
    setAdapterInfo(NEO::defaultHwInfo.get());
}

ScopedDefaultHwInfo::~ScopedDefaultHwInfo() {
    *NEO::defaultHwInfo = {};
    setAdapterInfo(NEO::defaultHwInfo.get());
    NEO::defaultHwInfo.reset();
}

void initSysmanTestRootDeviceEnvironment(NEO::RootDeviceEnvironment &rootDeviceEnvironment, const NEO::HardwareInfo *hwInfo) {
    if (hwInfo->platform.eProductFamily != IGFX_UNKNOWN) {
        rootDeviceEnvironment.setHwInfoAndInitHelpers(hwInfo);
        return;
    }
    rootDeviceEnvironment.setHwInfo(hwInfo);
    rootDeviceEnvironment.productHelper = std::make_unique<NEO::MockProductHelper>();
    rootDeviceEnvironment.gfxCoreHelper = NEO::GfxCoreHelper::create(NEO::DEFAULT_TEST_PLATFORM::hwInfo.platform.eRenderCoreFamily);
}

} // namespace L0::Sysman::ult
