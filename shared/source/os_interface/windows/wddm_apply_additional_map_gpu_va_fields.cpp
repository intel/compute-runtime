/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"

namespace NEO {
void Wddm::applyAdditionalMapGPUVAFields(D3DDDI_MAPGPUVIRTUALADDRESS &mapGPUVA, Gmm *gmm, AllocationType type) {
    GMM_DRIVERPROTECTION driverProtection = {{0}};

    const auto &productHelper = rootDeviceEnvironment.getProductHelper();
    driverProtection.Value = gmm->gmmResourceInfo->getDriverProtectionBits();
    driverProtection.PATIndex = productHelper.overridePatIndex(CacheSettingsHelper::isUncachedType(gmm->gmmResourceInfo->getCachePolicyUsage()), driverProtection.PATIndex, type);

    if (auto overridePatIndex = debugManager.flags.OverridePatIndex.get(); overridePatIndex != -1) {
        if (debugManager.flags.OverridePatIndexForAllocations.get() != 0) {
            if ((1llu << (static_cast<int64_t>(type))) & debugManager.flags.OverridePatIndexForAllocations.get()) {
                driverProtection.PATIndex = overridePatIndex;
            }
        } else {
            driverProtection.PATIndex = overridePatIndex;
        }
    }

    if (rootDeviceEnvironment.isWddmOnLinux()) {
        driverProtection.Value |= rootDeviceEnvironment.getHardwareInfo()->caps.additionalDriverProtectionBitsForWSL;
    }

    mapGPUVA.DriverProtection = driverProtection.Value;
}
} // namespace NEO
