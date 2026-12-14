/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"

namespace NEO {

static const Wddm *getWddmDriverModel(const RootDeviceEnvironment &rootDeviceEnvironment) {
    if (!rootDeviceEnvironment.osInterface) {
        return nullptr;
    }
    const auto driverModel = rootDeviceEnvironment.osInterface->getDriverModel();
    if (driverModel->getDriverModelType() != DriverModelType::wddm) {
        return nullptr;
    }
    return driverModel->as<Wddm>();
}

void Device::getAdapterLuid(std::array<uint8_t, CommonConstants::luidSize> &luid) {
    const auto wddm = getWddmDriverModel(getRootDeviceEnvironment());
    if (!wddm) {
        return;
    }
    const LUID adapterLuid = wddm->getAdapterLuid();
    memcpy_s(&luid, CommonConstants::luidSize, &adapterLuid, sizeof(luid));
}

bool Device::verifyAdapterLuid() {
    const auto wddm = getWddmDriverModel(getRootDeviceEnvironment());
    if (!wddm) {
        return false;
    }
    return wddm->verifyAdapterLuid(wddm->getAdapterLuid());
}
} // namespace NEO
