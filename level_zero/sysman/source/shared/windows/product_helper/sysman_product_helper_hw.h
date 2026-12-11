/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper.h"

namespace L0 {
namespace Sysman {

template <PRODUCT_FAMILY gfxProduct>
class SysmanProductHelperHw : public SysmanProductHelper {
  public:
    static std::unique_ptr<SysmanProductHelper> create() {
        return std::make_unique<SysmanProductHelperHw<gfxProduct>>();
    }

    ~SysmanProductHelperHw() override = default;

    // Temperature
    ze_result_t getSensorTemperature(double *pTemperature, zes_temp_sensors_t type, uint32_t sensorIndex, WddmSysmanImp *pWddmSysmanImp) override;
    bool isTempModuleSupported(zes_temp_sensors_t type, WddmSysmanImp *pWddmSysmanImp) override;
    void getSupportedSensors(std::map<zes_temp_sensors_t, uint32_t> &supportedSensorTypeMap) override;

    // Pci
    ze_result_t getPciStats(zes_pci_stats_t *pStats, WddmSysmanImp *pWddmSysmanImp) override;
    ze_result_t getPciProperties(zes_pci_properties_t *properties) override;
    ze_result_t getPciConfigState(zes_intel_pci_config_exp_state_t *pState, WddmSysmanImp *pWddmSysmanImp) override;

    // Memory
    ze_result_t getMemoryBandWidth(zes_mem_bandwidth_t *pBandwidth, WddmSysmanImp *pWddmSysmanImp) override;
    ze_result_t getMemoryVendorId(uint32_t *pVendorId, WddmSysmanImp *pWddmSysmanImp) override;

    // Power
    ze_result_t getPowerPropertiesFromPmt(zes_power_properties_t *pProperties) override;
    ze_result_t getPowerPropertiesExtFromPmt(zes_power_ext_properties_t *pExtPoperties, zes_power_domain_t powerDomain) override;
    ze_result_t getPowerEnergyCounter(zes_power_energy_counter_t *pEnergy, zes_power_domain_t powerDomain, WddmSysmanImp *pWddmSysmanImp) override;

    // Ecc
    bool isEccConfigurationSupported() override;
    ze_result_t getEccAvailable(WddmSysmanImp *pWddmSysmanImp, ze_bool_t *pAvailable) override;
    ze_result_t getEccConfigurable(WddmSysmanImp *pWddmSysmanImp, ze_bool_t *pConfigurable) override;
    ze_result_t getEccState(WddmSysmanImp *pWddmSysmanImp, zes_device_ecc_properties_t *pState) override;

    // Firmware
    bool isLateBindingSupported() override;

    // Pmt
    std::map<unsigned long, std::map<std::string, uint32_t>> *getGuidToKeyOffsetMap() override;
    uint32_t getPmtMaxInterfaces() override;

    // init
    bool isZesInitSupported() override;
};

template <PRODUCT_FAMILY gfxProduct>
struct EnableSysmanProductHelper {
    EnableSysmanProductHelper() {
        auto sysmanProductHelperCreateFunction = SysmanProductHelperHw<gfxProduct>::create;
        sysmanProductHelperFactory[gfxProduct] = sysmanProductHelperCreateFunction;
    }
};

} // namespace Sysman
} // namespace L0
