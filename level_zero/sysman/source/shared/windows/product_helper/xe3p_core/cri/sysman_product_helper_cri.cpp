/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/shared/windows/pmt/sysman_pmt.h"
#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper_hw.h"
#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper_hw.inl"

#include <algorithm>
#include <bit>
#include <string>
#include <vector>

namespace L0 {
namespace Sysman {
constexpr static auto gfxProduct = IGFX_CRI;

#include "level_zero/sysman/source/shared/product_helper/sysman_os_agnostic_product_helper_xe2_and_later.inl"

constexpr static uint32_t maxVrTemperatureSensorCount = 4;
constexpr static uint32_t maxGpuBoardTemperatureSensorCount = 2;
constexpr static uint32_t temperatureNotAvailable = 0xFFFFFFFF;

constexpr static uint64_t xtalCountDiv1000Multiplier = 1000;
static const std::string xtalClockFrequencyKey("XTAL_CLK_FREQUENCY");
static const std::string xtalCountKey("XTAL_COUNT");
static const std::string xtalCountDiv1000Key("XTAL_COUNT_DIV1000");

static std::map<unsigned long, std::map<std::string, uint32_t>> guidToKeyOffsetMap = {
    {0x1e2fa030, // CRI PUNIT rev 0
     {{"ACCUM_PACKAGE_ENERGY", 12},
      {"ACCUM_PSYS_ENERGY", 13},
      {"AMB_TEMPERATURE", 22},
      {"COMPOSITE_TEMPERATURE", 68},
      {"VCCDDRQ_ENERGY_ACCUMULATOR", 50},
      {"VCCDDRQX_ENERGY_ACCUMULATOR", 51},
      {"VCCGT_ENERGY_ACCUMULATOR", 11},
      {"VR_TEMPERATURE_0", 56},
      {"VR_TEMPERATURE_1", 57},
      {"VR_TEMPERATURE_2", 58},
      {"VR_TEMPERATURE_3", 59},
      {"XTAL_COUNT", 64},
      {"XTAL_CLK_FREQUENCY", 1}}},
    {0x1e2fa031, // CRI PUNIT rev 1
     {{"ACCUM_PACKAGE_ENERGY", 12},
      {"ACCUM_PSYS_ENERGY", 13},
      {"AMB_TEMPERATURE", 22},
      {"COMPOSITE_TEMPERATURE", 68},
      {"VCCDDRQ_ENERGY_ACCUMULATOR", 50},
      {"VCCDDRQX_ENERGY_ACCUMULATOR", 51},
      {"VCCGT_ENERGY_ACCUMULATOR", 11},
      {"VR_TEMPERATURE_0", 56},
      {"VR_TEMPERATURE_1", 57},
      {"VR_TEMPERATURE_2", 58},
      {"VR_TEMPERATURE_3", 59},
      {"XTAL_COUNT_DIV1000", 212},
      {"XTAL_CLK_FREQUENCY", 1}}},
    {0x1e2fa032, // CRI PUNIT rev 2
     {{"ACCUM_PACKAGE_ENERGY", 12},
      {"ACCUM_PSYS_ENERGY", 13},
      {"AMB_TEMPERATURE", 22},
      {"COMPOSITE_TEMPERATURE", 68},
      {"VCCDDRQ_ENERGY_ACCUMULATOR", 50},
      {"VCCDDRQX_ENERGY_ACCUMULATOR", 51},
      {"VCCGT_ENERGY_ACCUMULATOR", 11},
      {"VR_TEMPERATURE_0", 56},
      {"VR_TEMPERATURE_1", 57},
      {"VR_TEMPERATURE_2", 58},
      {"VR_TEMPERATURE_3", 59},
      {"XTAL_COUNT_DIV1000", 212},
      {"XTAL_CLK_FREQUENCY", 1}}},
    {0x5e2fa230, // CRI OOBMSM Rev 0
     {{"SOC_TOPDIE_TEMPERATURE", 32},
      {"VRAM_TEMPERATURE", 33},
      {"PCIE_RECEIVE_BYTES", 65},
      {"PCIE_TRANSMIT_BYTES", 66},
      {"PCIE_RECEIVE_PACKETS", 67},
      {"PCIE_TRANSMIT_PACKETS", 68},
      {"LPDDR_TELEM_CAPTURE_TIMESTAMP", 83},
      {"PCIE_DNS_PARITY_ERRORS", 138},
      {"PCIE_UPS_PARITY_ERRORS", 139},
      {"SMLH_LTSSM_STATE", 140}}},
    {0x5e2fa231, // CRI OOBMSM Rev 1
     {{"SOC_TOPDIE_TEMPERATURE", 32},
      {"VRAM_TEMPERATURE", 33},
      {"PCIE_RECEIVE_BYTES", 65},
      {"PCIE_TRANSMIT_BYTES", 66},
      {"PCIE_RECEIVE_PACKETS", 67},
      {"PCIE_TRANSMIT_PACKETS", 68},
      {"LPDDR_TELEM_CAPTURE_TIMESTAMP", 83},
      {"PCIE_DNS_PARITY_ERRORS", 138},
      {"PCIE_UPS_PARITY_ERRORS", 139},
      {"SMLH_LTSSM_STATE", 140}}},
    {0x5e2fa270, {}} // CRI GFSP Rev 0
};

template <>
std::map<unsigned long, std::map<std::string, uint32_t>> *SysmanProductHelperHw<gfxProduct>::getGuidToKeyOffsetMap() {
    return &guidToKeyOffsetMap;
}

template <>
uint32_t SysmanProductHelperHw<gfxProduct>::getPmtMaxInterfaces() {
    return 3u; // PUNIT, OOBMSM, GFSP
}

template <>
void SysmanProductHelperHw<gfxProduct>::getSupportedSensors(std::map<zes_temp_sensors_t, uint32_t> &supportedSensorTypeMap) {
    supportedSensorTypeMap[ZES_TEMP_SENSORS_GLOBAL] = 1;
    supportedSensorTypeMap[ZES_TEMP_SENSORS_GPU] = 1;
    supportedSensorTypeMap[ZES_TEMP_SENSORS_MEMORY] = 1;
    supportedSensorTypeMap[ZES_TEMP_SENSORS_VOLTAGE_REGULATOR] = 1;
    supportedSensorTypeMap[ZES_TEMP_SENSORS_GPU_BOARD] = 1;
    supportedSensorTypeMap[ZES_TEMP_SENSORS_VOLTAGE_REGULATOR_SINGLE] = maxVrTemperatureSensorCount;
    supportedSensorTypeMap[ZES_TEMP_SENSORS_GPU_BOARD_SINGLE] = maxGpuBoardTemperatureSensorCount;
    supportedSensorTypeMap[ZES_TEMP_SENSORS_COMPOSITE] = 1;
}

static ze_result_t readVoltageRegulatorTemperature(PlatformMonitoringTech *pPmt, double *pTemperature, uint32_t sensorIndex) {
    std::string key = "VR_TEMPERATURE_" + std::to_string(sensorIndex);

    uint32_t rawVrTemperature = 0;
    ze_result_t result = pPmt->readValue(key, rawVrTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read VR temperature value for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }

    if (rawVrTemperature == temperatureNotAvailable) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): VR temperature is not available for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), ZE_RESULT_ERROR_NOT_AVAILABLE);
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    *pTemperature = static_cast<double>(std::bit_cast<float>(rawVrTemperature));
    return ZE_RESULT_SUCCESS;
}

static ze_result_t readVoltageRegulatorMaxTemperature(PlatformMonitoringTech *pPmt, double *pTemperature) {
    ze_result_t result = ZE_RESULT_ERROR_NOT_AVAILABLE;
    bool isAnySensorAvailable = false;
    double vrMaxTemperature = 0;
    for (uint32_t sensorIndex = 0; sensorIndex < maxVrTemperatureSensorCount; sensorIndex++) {
        double vrTemperature = 0;
        result = readVoltageRegulatorTemperature(pPmt, &vrTemperature, sensorIndex);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stdout, "Info@ %s(): VR temperature sensor %u is not available, ignoring it for the max VR temperature, error:0x%x \n", NEO_FUNCTION_NAME, sensorIndex, result);
            continue;
        }
        vrMaxTemperature = isAnySensorAvailable ? std::max(vrMaxTemperature, vrTemperature) : vrTemperature;
        isAnySensorAvailable = true;
    }

    if (!isAnySensorAvailable) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): None of the VR temperature sensors are available, returning error:0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }

    *pTemperature = vrMaxTemperature;
    return ZE_RESULT_SUCCESS;
}

static ze_result_t readGpuBoardTemperature(PlatformMonitoringTech *pPmt, double *pTemperature, uint32_t sensorIndex) {
    std::string key = "AMB_TEMPERATURE";

    uint64_t ambientTemperatureContainer = 0;
    ze_result_t result = pPmt->readValue(key, ambientTemperatureContainer);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read ambient temperature value for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }

    uint32_t rawAmbientTemperature = static_cast<uint32_t>((ambientTemperatureContainer >> (32 * sensorIndex)) & 0xFFFFFFFF);

    if (rawAmbientTemperature == temperatureNotAvailable) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Ambient temperature is not available for sensor index %u of key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, sensorIndex, key.c_str(), ZE_RESULT_ERROR_NOT_AVAILABLE);
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    *pTemperature = static_cast<double>(std::bit_cast<float>(rawAmbientTemperature));
    return ZE_RESULT_SUCCESS;
}

static ze_result_t readGpuBoardMaxTemperature(PlatformMonitoringTech *pPmt, double *pTemperature) {
    ze_result_t result = ZE_RESULT_ERROR_NOT_AVAILABLE;
    bool isAnySensorAvailable = false;
    double gpuBoardMaxTemperature = 0;
    for (uint32_t sensorIndex = 0; sensorIndex < maxGpuBoardTemperatureSensorCount; sensorIndex++) {
        double gpuBoardTemperature = 0;
        result = readGpuBoardTemperature(pPmt, &gpuBoardTemperature, sensorIndex);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stdout, "Info@ %s(): GPU board temperature sensor %u is not available, ignoring it for the max GPU board temperature, error:0x%x \n", NEO_FUNCTION_NAME, sensorIndex, result);
            continue;
        }
        gpuBoardMaxTemperature = isAnySensorAvailable ? std::max(gpuBoardMaxTemperature, gpuBoardTemperature) : gpuBoardTemperature;
        isAnySensorAvailable = true;
    }

    if (!isAnySensorAvailable) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): None of the GPU board temperature sensors are available, returning error:0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }

    *pTemperature = gpuBoardMaxTemperature;
    return ZE_RESULT_SUCCESS;
}

static ze_result_t readGpuMaxTemperature(PlatformMonitoringTech *pPmt, double *pTemperature) {
    uint32_t rawGpuMaxTemperature = 0;
    std::string key("SOC_TOPDIE_TEMPERATURE");
    ze_result_t result = pPmt->readValue(key, rawGpuMaxTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read value for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }

    if (rawGpuMaxTemperature == temperatureNotAvailable) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): GPU temperature is not available for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), ZE_RESULT_ERROR_NOT_AVAILABLE);
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    *pTemperature = static_cast<double>(std::bit_cast<float>(rawGpuMaxTemperature));

    return ZE_RESULT_SUCCESS;
}

static ze_result_t readMemoryMaxTemperature(PlatformMonitoringTech *pPmt, double *pTemperature) {
    uint32_t memoryMaxTemperature = 0;
    std::string key("VRAM_TEMPERATURE");
    ze_result_t result = pPmt->readValue(key, memoryMaxTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read value for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }
    memoryMaxTemperature &= 0xFFu; // Extract least significant 8 bits
    *pTemperature = static_cast<double>(memoryMaxTemperature);

    return ZE_RESULT_SUCCESS;
}

static ze_result_t readCompositeTemperature(PlatformMonitoringTech *pPmt, double *pTemperature) {
    uint32_t compositeTemperature = 0;
    std::string key("COMPOSITE_TEMPERATURE");
    ze_result_t result = pPmt->readValue(key, compositeTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read value for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }

    if (compositeTemperature == temperatureNotAvailable) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Composite temperature is not reported by the hardware, returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_NOT_AVAILABLE);
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    }

    *pTemperature = static_cast<double>(std::bit_cast<float>(compositeTemperature));

    return ZE_RESULT_SUCCESS;
}

static ze_result_t readGlobalMaxTemperature(PlatformMonitoringTech *pPmt, double *pTemperature) {
    double gpuMaxTemperature = 0;
    ze_result_t result = readGpuMaxTemperature(pPmt, &gpuMaxTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    double memoryMaxTemperature = 0;
    result = readMemoryMaxTemperature(pPmt, &memoryMaxTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    double vrMaxTemperature = 0;
    result = readVoltageRegulatorMaxTemperature(pPmt, &vrMaxTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    double gpuBoardMaxTemperature = 0;
    result = readGpuBoardMaxTemperature(pPmt, &gpuBoardMaxTemperature);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    *pTemperature = std::max({gpuMaxTemperature, memoryMaxTemperature, vrMaxTemperature, gpuBoardMaxTemperature});
    return result;
}

template <>
ze_result_t SysmanProductHelperHw<gfxProduct>::getSensorTemperature(double *pTemperature, zes_temp_sensors_t type, uint32_t sensorIndex, WddmSysmanImp *pWddmSysmanImp) {
    PlatformMonitoringTech *pPmt = pWddmSysmanImp->getSysmanPmt();
    if (pPmt == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): PMT interface is not available, returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    ze_result_t result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;

    switch (type) {
    case ZES_TEMP_SENSORS_GLOBAL:
        result = readGlobalMaxTemperature(pPmt, pTemperature);
        break;
    case ZES_TEMP_SENSORS_GPU:
        result = readGpuMaxTemperature(pPmt, pTemperature);
        break;
    case ZES_TEMP_SENSORS_MEMORY:
        result = readMemoryMaxTemperature(pPmt, pTemperature);
        break;
    case ZES_TEMP_SENSORS_VOLTAGE_REGULATOR:
        result = readVoltageRegulatorMaxTemperature(pPmt, pTemperature);
        break;
    case ZES_TEMP_SENSORS_GPU_BOARD:
        result = readGpuBoardMaxTemperature(pPmt, pTemperature);
        break;
    case ZES_TEMP_SENSORS_VOLTAGE_REGULATOR_SINGLE:
        result = readVoltageRegulatorTemperature(pPmt, pTemperature, sensorIndex);
        break;
    case ZES_TEMP_SENSORS_GPU_BOARD_SINGLE:
        result = readGpuBoardTemperature(pPmt, pTemperature, sensorIndex);
        break;
    case ZES_TEMP_SENSORS_COMPOSITE:
        result = readCompositeTemperature(pPmt, pTemperature);
        break;
    default:
        *pTemperature = 0;
        result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        break;
    }

    return result;
}

static const std::map<zes_power_domain_t, std::vector<std::string>> powerDomainToEnergyCounterKeysMap = {
    {ZES_POWER_DOMAIN_PACKAGE, {"ACCUM_PACKAGE_ENERGY"}},
    {ZES_POWER_DOMAIN_CARD, {"ACCUM_PSYS_ENERGY"}},
    {ZES_POWER_DOMAIN_GPU, {"VCCGT_ENERGY_ACCUMULATOR"}},
    {ZES_POWER_DOMAIN_MEMORY, {"VCCDDRQ_ENERGY_ACCUMULATOR", "VCCDDRQX_ENERGY_ACCUMULATOR"}}};

static ze_result_t readEnergyCounters(PlatformMonitoringTech *pPmt, zes_power_domain_t powerDomain, std::vector<uint32_t> &energyCounters) {
    const auto energyCounterKeys = powerDomainToEnergyCounterKeysMap.find(powerDomain);
    if (energyCounterKeys == powerDomainToEnergyCounterKeysMap.end()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Power domain is not supported for energy counter, returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    for (const auto &key : energyCounterKeys->second) {
        uint32_t energyCounter = 0;
        const ze_result_t result = pPmt->readValue(key, energyCounter);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read energy counter for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
            return result;
        }
        energyCounters.push_back(energyCounter);
    }

    return ZE_RESULT_SUCCESS;
}

static ze_result_t readXtalCount(PlatformMonitoringTech *pPmt, uint64_t &xtalCount) {
    const bool isXtalCountDiv1000 = pPmt->isKeyAvailable(xtalCountDiv1000Key);
    const std::string &key = isXtalCountDiv1000 ? xtalCountDiv1000Key : xtalCountKey;

    ze_result_t result = ZE_RESULT_SUCCESS;
    if (isXtalCountDiv1000) {
        uint32_t xtalCountDiv1000 = 0;
        result = pPmt->readValue(key, xtalCountDiv1000);
        xtalCount = static_cast<uint64_t>(xtalCountDiv1000) * xtalCountDiv1000Multiplier;
    } else {
        result = pPmt->readValue(key, xtalCount);
    }

    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read value for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
    }
    return result;
}

template <>
ze_result_t SysmanProductHelperHw<gfxProduct>::getPowerEnergyCounter(zes_power_energy_counter_t *pEnergy, zes_power_domain_t powerDomain, WddmSysmanImp *pWddmSysmanImp) {
    PlatformMonitoringTech *pPmt = pWddmSysmanImp->getSysmanPmt();
    if (pPmt == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): PMT interface is not available, returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    std::vector<uint32_t> energyCounters;
    ze_result_t result = readEnergyCounters(pPmt, powerDomain, energyCounters);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint32_t xtalClockFrequencyIndex = 0;
    result = pPmt->readValue(xtalClockFrequencyKey, xtalClockFrequencyIndex);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read value for key: %s, returning error:0x%x \n", NEO_FUNCTION_NAME, xtalClockFrequencyKey.c_str(), result);
        return result;
    }

    uint64_t xtalCount = 0;
    result = readXtalCount(pPmt, xtalCount);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    double energyInJoules = 0.0;
    for (const auto energyCounter : energyCounters) {
        energyInJoules += convertU18p14(energyCounter);
    }

    pEnergy->energy = static_cast<uint64_t>(energyInJoules * convertJouleToMicroJoule);
    pEnergy->timestamp = static_cast<uint64_t>(xtalCount / indexToXtalClockFrequencyMap[xtalClockFrequencyIndex & xtalClockFrequencyIndexMask]);
    return ZE_RESULT_SUCCESS;
}

template <>
ze_result_t SysmanProductHelperHw<gfxProduct>::getPowerPropertiesFromPmt(zes_power_properties_t *pProperties) {
    pProperties->onSubdevice = false;
    pProperties->subdeviceId = 0;
    pProperties->canControl = false;
    pProperties->isEnergyThresholdSupported = false;
    pProperties->defaultLimit = -1;
    pProperties->minLimit = -1;
    pProperties->maxLimit = -1;
    return ZE_RESULT_SUCCESS;
}

template <>
ze_result_t SysmanProductHelperHw<gfxProduct>::getPowerPropertiesExtFromPmt(zes_power_ext_properties_t *pExtPoperties, zes_power_domain_t powerDomain) {
    pExtPoperties->domain = powerDomain;
    if (pExtPoperties->defaultLimit) {
        pExtPoperties->defaultLimit->limit = -1;
        pExtPoperties->defaultLimit->limitUnit = ZES_LIMIT_UNIT_POWER;
        pExtPoperties->defaultLimit->enabledStateLocked = true;
        pExtPoperties->defaultLimit->intervalValueLocked = true;
        pExtPoperties->defaultLimit->limitValueLocked = true;
        pExtPoperties->defaultLimit->source = ZES_POWER_SOURCE_ANY;
        pExtPoperties->defaultLimit->level = ZES_POWER_LEVEL_UNKNOWN;
    }
    return ZE_RESULT_SUCCESS;
}

template <>
bool SysmanProductHelperHw<gfxProduct>::isTempModuleSupported(zes_temp_sensors_t type, WddmSysmanImp *pWddmSysmanImp) {
    bool result = (pWddmSysmanImp->getSysmanPmt() != nullptr);

    switch (type) {
    case ZES_TEMP_SENSORS_GLOBAL:
    case ZES_TEMP_SENSORS_GPU:
    case ZES_TEMP_SENSORS_MEMORY:
    case ZES_TEMP_SENSORS_VOLTAGE_REGULATOR:
    case ZES_TEMP_SENSORS_GPU_BOARD:
    case ZES_TEMP_SENSORS_VOLTAGE_REGULATOR_SINGLE:
    case ZES_TEMP_SENSORS_GPU_BOARD_SINGLE:
    case ZES_TEMP_SENSORS_COMPOSITE:
        break;
    default:
        result = false;
        break;
    }
    return result;
}

template <>
ze_result_t SysmanProductHelperHw<gfxProduct>::getPciProperties(zes_pci_properties_t *pProperties) {
    pProperties->haveBandwidthCounters = true;
    pProperties->havePacketCounters = true;
    pProperties->haveReplayCounters = false;
    return ZE_RESULT_SUCCESS;
}

template <>
ze_result_t SysmanProductHelperHw<gfxProduct>::getPciStats(zes_pci_stats_t *pStats, WddmSysmanImp *pWddmSysmanImp) {
    PlatformMonitoringTech *pPmt = pWddmSysmanImp->getSysmanPmt();
    if (pPmt == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): PMT interface is not available, returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    uint64_t rxCounter = 0;
    ze_result_t result = pPmt->readValue("PCIE_RECEIVE_BYTES", rxCounter);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint64_t txCounter = 0;
    result = pPmt->readValue("PCIE_TRANSMIT_BYTES", txCounter);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint64_t rxPacketCounter = 0;
    result = pPmt->readValue("PCIE_RECEIVE_PACKETS", rxPacketCounter);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint64_t txPacketCounter = 0;
    result = pPmt->readValue("PCIE_TRANSMIT_PACKETS", txPacketCounter);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint64_t timestamp = 0;
    result = pPmt->readValue("LPDDR_TELEM_CAPTURE_TIMESTAMP", timestamp);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    pStats->speed.gen = -1;
    pStats->speed.width = -1;
    pStats->speed.maxBandwidth = -1;
    pStats->replayCounter = 0;
    pStats->rxCounter = rxCounter;
    pStats->txCounter = txCounter;
    pStats->packetCounter = rxPacketCounter + txPacketCounter;
    // on CRI LPDDR_TELEM_CAPTURE_TIMESTAMP ticks at ~10 kHz, i.e. one tick is 100 us.
    constexpr uint64_t lpddrTelemCaptureTimestampTickToMicroSecs = 100;
    pStats->timestamp = timestamp * lpddrTelemCaptureTimestampTickToMicroSecs;

    return ZE_RESULT_SUCCESS;
}

template <>
ze_result_t SysmanProductHelperHw<gfxProduct>::getPciConfigState(zes_intel_pci_config_exp_state_t *pState, WddmSysmanImp *pWddmSysmanImp) {
    PlatformMonitoringTech *pPmt = pWddmSysmanImp->getSysmanPmt();
    if (pPmt == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): PMT interface is not available, returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    // Lower 16 bits hold the command parity error count and upper 16 bits hold the data parity error count
    std::string key = "PCIE_DNS_PARITY_ERRORS";
    uint32_t dsParityErrors = 0;
    ze_result_t result = pPmt->readValue(key, dsParityErrors);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read %s from telemetry, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }

    key = "PCIE_UPS_PARITY_ERRORS";
    uint32_t usParityErrors = 0;
    result = pPmt->readValue(key, usParityErrors);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read %s from telemetry, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }

    key = "SMLH_LTSSM_STATE";
    uint32_t ltssmState = 0;
    result = pPmt->readValue(key, ltssmState);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read %s from telemetry, returning error:0x%x \n", NEO_FUNCTION_NAME, key.c_str(), result);
        return result;
    }

    pState->dsCommandParityErrors = bits(dsParityErrors, 0, 16);
    pState->dsDataParityErrors = bits(dsParityErrors, 16, 16);
    pState->usCommandParityErrors = bits(usParityErrors, 0, 16);
    pState->usDataParityErrors = bits(usParityErrors, 16, 16);
    pState->linkPresentState = bits(ltssmState, 0, 6);

    return ZE_RESULT_SUCCESS;
}

template class SysmanProductHelperHw<gfxProduct>;

static EnableSysmanProductHelper<gfxProduct> enableCri;

} // namespace Sysman
} // namespace L0
