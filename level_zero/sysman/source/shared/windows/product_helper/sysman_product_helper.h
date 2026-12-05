/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/sysman/source/shared/windows/sysman_kmd_sys.h"
#include <level_zero/ze_api.h>
#include <level_zero/zes_api.h>
#include <level_zero/zes_intel_gpu_sysman.h>

#include "neo_igfxfmid.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace NEO {
class Drm;
}

namespace L0 {
namespace Sysman {

class SysmanProductHelper;
class WddmSysmanImp;

using SysmanProductHelperCreateFunctionType = std::unique_ptr<SysmanProductHelper> (*)();
extern SysmanProductHelperCreateFunctionType sysmanProductHelperFactory[NEO::maxProductEnumValue];
static const std::map<zes_power_domain_t, KmdSysman::PowerDomainsType> powerGroupToDomainTypeMap = {
    {ZES_POWER_DOMAIN_CARD, KmdSysman::PowerDomainsType::powerDomainCard},
    {ZES_POWER_DOMAIN_PACKAGE, KmdSysman::PowerDomainsType::powerDomainPackage},
};

class SysmanProductHelper {
  public:
    static std::unique_ptr<SysmanProductHelper> create(PRODUCT_FAMILY product) {
        auto productHelperCreateFunction = sysmanProductHelperFactory[product];
        if (productHelperCreateFunction == nullptr) {
            return nullptr;
        }
        auto productHelper = productHelperCreateFunction();
        return productHelper;
    }

    virtual ~SysmanProductHelper() = default;
    // Temperature
    virtual ze_result_t getSensorTemperature(double *pTemperature, zes_temp_sensors_t type, uint32_t sensorIndex, WddmSysmanImp *pWddmSysmanImp) = 0;
    virtual bool isTempModuleSupported(zes_temp_sensors_t type, WddmSysmanImp *pWddmSysmanImp) = 0;
    virtual void getSupportedSensors(std::map<zes_temp_sensors_t, uint32_t> &supportedSensorTypeMap) = 0;

    // Pci
    virtual ze_result_t getPciStats(zes_pci_stats_t *pStats, WddmSysmanImp *pWddmSysmanImp) = 0;
    virtual ze_result_t getPciProperties(zes_pci_properties_t *properties) = 0;
    virtual ze_result_t getPciConfigState(zes_intel_pci_config_exp_state_t *pState, WddmSysmanImp *pWddmSysmanImp) = 0;

    // Memory
    virtual ze_result_t getMemoryBandWidth(zes_mem_bandwidth_t *pBandwidth, WddmSysmanImp *pWddmSysmanImp) = 0;
    virtual ze_result_t getMemoryVendorId(uint32_t *pVendorId, WddmSysmanImp *pWddmSysmanImp) = 0;

    // Power
    virtual ze_result_t getPowerPropertiesFromPmt(zes_power_properties_t *pProperties) = 0;
    virtual ze_result_t getPowerPropertiesExtFromPmt(zes_power_ext_properties_t *pExtPoperties, zes_power_domain_t powerDomain) = 0;
    virtual ze_result_t getPowerEnergyCounter(zes_power_energy_counter_t *pEnergy, zes_power_domain_t powerDomain, WddmSysmanImp *pWddmSysmanImp) = 0;

    // Ecc
    virtual bool isEccConfigurationSupported() = 0;
    virtual ze_result_t getEccAvailable(WddmSysmanImp *pWddmSysmanImp, ze_bool_t *pAvailable) = 0;
    virtual ze_result_t getEccConfigurable(WddmSysmanImp *pWddmSysmanImp, ze_bool_t *pConfigurable) = 0;
    virtual ze_result_t getEccState(WddmSysmanImp *pWddmSysmanImp, zes_device_ecc_properties_t *pState) = 0;

    // Firmware
    virtual bool isLateBindingSupported() = 0;

    // Pmt
    virtual std::map<unsigned long, std::map<std::string, uint32_t>> *getGuidToKeyOffsetMap() = 0;
    virtual uint32_t getPmtMaxInterfaces() = 0;

    // init
    virtual bool isZesInitSupported() = 0;

  protected:
    SysmanProductHelper() = default;
};

} // namespace Sysman
} // namespace L0
