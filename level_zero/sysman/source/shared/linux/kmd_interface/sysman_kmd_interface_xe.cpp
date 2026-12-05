/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/memory_manager/memory_banks.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/engine_info.h"
#include "shared/source/os_interface/linux/memory_info.h"
#include "shared/source/os_interface/linux/xe/xedrm.h"

#include "level_zero/sysman/source/api/engine/linux/sysman_os_engine_imp.h"
#include "level_zero/sysman/source/shared/linux/kmd_interface/sysman_kmd_interface.h"
#include "level_zero/sysman/source/shared/linux/pmu/sysman_pmu.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/shared/linux/sysman_fs_access_interface.h"
#include "level_zero/sysman/source/shared/linux/zes_os_sysman_imp.h"
#include "level_zero/sysman/source/sysman_const.h"

#include <algorithm>
#include <cctype>

namespace L0 {
namespace Sysman {

static const std::map<__u16, std::string> xeEngineClassToSysfsEngineMap = {
    {DRM_XE_ENGINE_CLASS_RENDER, "rcs"},
    {DRM_XE_ENGINE_CLASS_COMPUTE, "ccs"},
    {DRM_XE_ENGINE_CLASS_COPY, "bcs"},
    {DRM_XE_ENGINE_CLASS_VIDEO_DECODE, "vcs"},
    {DRM_XE_ENGINE_CLASS_VIDEO_ENHANCE, "vecs"}};

static const std::map<std::string, std::string> lateBindingSysfsFileToNameMap = {
    {"VRConfig", "device/lb_voltage_regulator_version"},
    {"FanTable", "device/lb_fan_control_version"}};

SysmanKmdInterfaceXe::SysmanKmdInterfaceXe(SysmanProductHelper *pSysmanProductHelper) {
    initSysfsNameToFileMap(pSysmanProductHelper);
    initNodeNameToFileMap();
    initSysfsNameToNativeUnitMap(pSysmanProductHelper);
}

SysmanKmdInterfaceXe::~SysmanKmdInterfaceXe() = default;

std::string SysmanKmdInterfaceXe::getTileBasePath(uint32_t subDeviceId) const {
    return "device/tile" + std::to_string(subDeviceId) + "/";
}

std::string SysmanKmdInterfaceXe::getBasePath(uint32_t subDeviceId) const {
    return getTileBasePath(subDeviceId) + "gt" + std::to_string(subDeviceId) + "/";
}

std::string SysmanKmdInterfaceXe::getBasePathForFreqDomain(uint32_t subDeviceId, zes_freq_domain_t frequencyDomainNumber) const {
    if (frequencyDomainNumber == ZES_FREQ_DOMAIN_MEDIA) {
        return getTileBasePath(subDeviceId) + "gt" + std::string(mediaDirSuffix) + "/";
    }
    if (frequencyDomainNumber == ZES_FREQ_DOMAIN_MEMORY) {
        return getTileBasePath(subDeviceId);
    }
    return getBasePath(subDeviceId);
}

/*
 *   Power related Syfs Nodes summary For XE supported platforms
 *     1. CARD
 *         BurstPowerLimit              = "power1_cap"
 *         BurstPowerLimitInterval      = "power1_cap_interval"
 *         SustainedPowerLimit          = "power1_max";
 *         SustainedPowerLimitInterval  = "power1_max_interval";
 *         DefaultPowerLimit            = "power1_cap_max";
 *         EnergyCounterNode            = "energy1_input";
 *         CriticalPowerLimit           = "power1_crit"
 *     2. PACKAGE
 *         BurstPowerLimit              = "power2_cap"
 *         BurstPowerLimitInterval      = "power2_cap_interval"
 *         SustainedPowerLimit          = "power2_max";
 *         SustainedPowerLimitInterval  = "power2_max_interval";
 *         DefaultPowerLimit            = "power2_cap_max";
 *         EnergyCounterNode            = "energy2_input";
 *         CriticalPowerLimit           = "power2_crit"
 */

void SysmanKmdInterfaceXe::initSysfsNameToFileMap(SysmanProductHelper *pSysmanProductHelper) {
    sysfsNameToFileMap[SysfsName::sysfsNameMinFrequency] = std::make_pair("freq0/min_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameMaxFrequency] = std::make_pair("freq0/max_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameCurrentFrequency] = std::make_pair("freq0/cur_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameActualFrequency] = std::make_pair("freq0/act_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameEfficientFrequency] = std::make_pair("freq0/rpe_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameMaxValueFrequency] = std::make_pair("freq0/rp0_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameMinValueFrequency] = std::make_pair("freq0/rpn_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameTdpFrequency] = std::make_pair("freq0/rpa_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameThrottleReasonStatus] = std::make_pair("freq0/throttle/status", "");
    sysfsNameToFileMap[SysfsName::sysfsNameThrottleReasonPL1] = std::make_pair("freq0/throttle/reason_pl1", "");
    sysfsNameToFileMap[SysfsName::sysfsNameThrottleReasonPL2] = std::make_pair("freq0/throttle/reason_pl2", "");
    sysfsNameToFileMap[SysfsName::sysfsNameThrottleReasonPL4] = std::make_pair("freq0/throttle/reason_pl4", "");
    sysfsNameToFileMap[SysfsName::sysfsNameThrottleReasonThermal] = std::make_pair("freq0/throttle/reason_thermal", "");
    sysfsNameToFileMap[SysfsName::sysfsNameCardEnergyCounterNode] = std::make_pair("", "energy1_input");
    sysfsNameToFileMap[SysfsName::sysfsNameCardBurstPowerLimit] = std::make_pair("", "power1_cap");
    sysfsNameToFileMap[SysfsName::sysfsNameCardBurstPowerLimitInterval] = std::make_pair("", "power1_cap_interval");
    sysfsNameToFileMap[SysfsName::sysfsNameCardSustainedPowerLimit] = std::make_pair("", "power1_max");
    sysfsNameToFileMap[SysfsName::sysfsNameCardSustainedPowerLimitInterval] = std::make_pair("", "power1_max_interval");
    sysfsNameToFileMap[SysfsName::sysfsNameCardDefaultPowerLimit] = std::make_pair("", "power1_cap_max");
    sysfsNameToFileMap[SysfsName::sysfsNameCardCriticalPowerLimit] = std::make_pair("", "power1_crit");
    sysfsNameToFileMap[SysfsName::sysfsNamePackageEnergyCounterNode] = std::make_pair("", "energy2_input");
    sysfsNameToFileMap[SysfsName::sysfsNamePackageBurstPowerLimit] = std::make_pair("", "power2_cap");
    sysfsNameToFileMap[SysfsName::sysfsNamePackageBurstPowerLimitInterval] = std::make_pair("", "power2_cap_interval");
    sysfsNameToFileMap[SysfsName::sysfsNamePackageSustainedPowerLimit] = std::make_pair("", "power2_max");
    sysfsNameToFileMap[SysfsName::sysfsNamePackageSustainedPowerLimitInterval] = std::make_pair("", "power2_max_interval");
    sysfsNameToFileMap[SysfsName::sysfsNamePackageDefaultPowerLimit] = std::make_pair("", "power2_cap_max");
    sysfsNameToFileMap[SysfsName::sysfsNamePackageCriticalPowerLimit] = std::make_pair("", "power2_crit");
    sysfsNameToFileMap[SysfsName::sysfsNameMemoryAddressRange] = std::make_pair("physical_vram_size_bytes", "");
    sysfsNameToFileMap[SysfsName::sysfsNameMaxMemoryFrequency] = std::make_pair("freq_vram_rp0", "");
    sysfsNameToFileMap[SysfsName::sysfsNameMinMemoryFrequency] = std::make_pair("freq_vram_rpn", "");
    sysfsNameToFileMap[SysfsName::sysfsNameMemoryDomainMaxFrequency] = std::make_pair("memory/max_freq", "");
    sysfsNameToFileMap[SysfsName::sysfsNameSchedulerTimeout] = std::make_pair("", "preempt_timeout_us");
    sysfsNameToFileMap[SysfsName::sysfsNameSchedulerTimeslice] = std::make_pair("", "timeslice_duration_us");
    sysfsNameToFileMap[SysfsName::sysfsNameSchedulerWatchDogTimeout] = std::make_pair("", "job_timeout_ms");
    sysfsNameToFileMap[SysfsName::sysfsNameSchedulerWatchDogTimeoutMaximum] = std::make_pair("", "job_timeout_max");
    sysfsNameToFileMap[SysfsName::sysfsNamePerformanceBaseFrequencyFactor] = std::make_pair("base_freq_factor", "");
    sysfsNameToFileMap[SysfsName::sysfsNamePerformanceBaseFrequencyFactorScale] = std::make_pair("base_freq_factor.scale", "");
    sysfsNameToFileMap[SysfsName::sysfsNamePerformanceMediaFrequencyFactor] = std::make_pair("media_freq_factor", "");
    sysfsNameToFileMap[SysfsName::sysfsNamePerformanceMediaFrequencyFactorScale] = std::make_pair("media_freq_factor.scale", "");
    sysfsNameToFileMap[SysfsName::sysfsNamePerformanceSystemPowerBalance] = std::make_pair("", "sys_pwr_balance");
    // Fan hwmon sysfs node suffixes (appended after fan/pwm channel number)
    sysfsNameToFileMap[SysfsName::sysfsNameFanInput] = std::make_pair("", "_input");        // fan[N]_input
    sysfsNameToFileMap[SysfsName::sysfsNameFanMax] = std::make_pair("", "_max");            // fan[N]_max
    sysfsNameToFileMap[SysfsName::sysfsNameFanPwm] = std::make_pair("", "");                // pwm[N]
    sysfsNameToFileMap[SysfsName::sysfsNameFanPwmEnable] = std::make_pair("", "_enable");   // pwm[N]_enable
    sysfsNameToFileMap[SysfsName::sysfsNameFanAutoPointTemp] = std::make_pair("", "_temp"); // pwm[N]_auto_point[P]_temp
    sysfsNameToFileMap[SysfsName::sysfsNameFanAutoPointPwm] = std::make_pair("", "_pwm");   // pwm[N]_auto_point[P]_pwm
}

void SysmanKmdInterfaceXe::initNodeNameToFileMap() {
    nodeNameToFileMap[NodeName::amcAlertReason] = "amc_alert_reason";
    nodeNameToFileMap[NodeName::packageTemperatureEmergency] = "temp2_emergency";
    nodeNameToFileMap[NodeName::packageTemperatureCritical] = "temp2_crit";
    nodeNameToFileMap[NodeName::memoryTemperatureEmergency] = "temp3_emergency";
    nodeNameToFileMap[NodeName::memoryTemperatureCritical] = "temp3_crit";
    nodeNameToFileMap[NodeName::memoryTemperature] = "temp3_input";
    nodeNameToFileMap[NodeName::gpuTemperature] = "temp2_input";
}

void SysmanKmdInterfaceXe::initSysfsNameToNativeUnitMap(SysmanProductHelper *pSysmanProductHelper) {
    sysfsNameToNativeUnitMap[SysfsName::sysfsNameSchedulerTimeout] = SysfsValueUnit::micro;
    sysfsNameToNativeUnitMap[SysfsName::sysfsNameSchedulerTimeslice] = SysfsValueUnit::micro;
    sysfsNameToNativeUnitMap[SysfsName::sysfsNameSchedulerWatchDogTimeout] = SysfsValueUnit::milli;
    sysfsNameToNativeUnitMap[SysfsName::sysfsNameSchedulerWatchDogTimeoutMaximum] = SysfsValueUnit::milli;
    sysfsNameToNativeUnitMap[SysfsName::sysfsNamePackageSustainedPowerLimit] = SysfsValueUnit::micro;
    sysfsNameToNativeUnitMap[SysfsName::sysfsNamePackageDefaultPowerLimit] = SysfsValueUnit::micro;
    sysfsNameToNativeUnitMap[SysfsName::sysfsNamePackageBurstPowerLimit] = SysfsValueUnit::micro;
    sysfsNameToNativeUnitMap[SysfsName::sysfsNamePackageCriticalPowerLimit] = pSysmanProductHelper->getPackageCriticalPowerLimitNativeUnit();
}

std::string SysmanKmdInterfaceXe::getSysfsFilePath(SysfsName sysfsName, uint32_t subDeviceId, bool prefixBaseDirectory) {
    if (auto it = sysfsNameToFileMap.find(sysfsName); it != sysfsNameToFileMap.end()) {
        std::string filePath = prefixBaseDirectory ? getBasePath(subDeviceId) + it->second.first : it->second.second;
        return filePath;
    }
    // All sysfs accesses are expected to be covered
    DEBUG_BREAK_IF(1);
    return {};
}

std::string SysmanKmdInterfaceXe::getNodeFileName(NodeName nodeName) {
    auto nodeFileName = nodeNameToFileMap.find(nodeName);
    if (nodeFileName != nodeNameToFileMap.end()) {
        return nodeFileName->second;
    }
    // All node accesses are expected to be covered
    DEBUG_BREAK_IF(1);
    return {};
}

std::string SysmanKmdInterfaceXe::getSysfsPathForFreqDomain(SysfsName sysfsName, uint32_t subDeviceId, bool prefixBaseDirectory,
                                                            zes_freq_domain_t frequencyDomainNumber) {
    if (auto it = sysfsNameToFileMap.find(sysfsName); it != sysfsNameToFileMap.end()) {
        return prefixBaseDirectory ? getBasePathForFreqDomain(subDeviceId, frequencyDomainNumber) + it->second.first : it->second.second;
    }
    // All sysfs accesses are expected to be covered
    DEBUG_BREAK_IF(1);
    return {};
}

std::vector<zes_power_domain_t> SysmanKmdInterfaceXe::getPowerDomains() const {
    return {ZES_POWER_DOMAIN_CARD, ZES_POWER_DOMAIN_PACKAGE, ZES_POWER_DOMAIN_GPU, ZES_POWER_DOMAIN_MEMORY};
}

std::string SysmanKmdInterfaceXe::getSysfsFilePathForPhysicalMemorySize(uint32_t subDeviceId) {
    return getTileBasePath(subDeviceId) + sysfsNameToFileMap[SysfsName::sysfsNameMemoryAddressRange].first;
}

ze_result_t SysmanKmdInterfaceXe::getPhysicalMemorySize(uint64_t &physicalMemSize, bool isSubdevice, uint32_t subDeviceId, LinuxSysmanImp *pLinuxSysmanImp) {
    ze_result_t status = ZE_RESULT_SUCCESS;
    auto pDrm = pLinuxSysmanImp->getDrm();
    auto memoryInfo = pDrm->getMemoryInfo();
    if (!memoryInfo) {
        physicalMemSize = 0;
        status = ZE_RESULT_ERROR_UNKNOWN;
        if (errno == ENODEV) {
            status = ZE_RESULT_ERROR_DEVICE_LOST;
        }
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "Error@ %s():getMemoryInfo() failed errno:%d \n", NEO_FUNCTION_NAME, errno);
        return status;
    }

    auto region = memoryInfo->getMemoryRegion(MemoryBanks::getBankForLocalMemory(subDeviceId));
    physicalMemSize = region.probedSize;
    return status;
}

std::string SysmanKmdInterfaceXe::getEnergyCounterNodeFile(zes_power_domain_t powerDomain) {
    std::string filePath = {};
    if (powerDomain == ZES_POWER_DOMAIN_PACKAGE) {
        filePath = sysfsNameToFileMap[SysfsName::sysfsNamePackageEnergyCounterNode].second;
    } else if (powerDomain == ZES_POWER_DOMAIN_CARD) {
        filePath = sysfsNameToFileMap[SysfsName::sysfsNameCardEnergyCounterNode].second;
    }
    return filePath;
}

std::string SysmanKmdInterfaceXe::getBurstPowerLimitFile(SysfsName sysfsName, uint32_t subDeviceId, bool baseDirectoryExists) {
    return getSysfsFilePath(sysfsName, subDeviceId, false);
}

static ze_result_t getConfigs(PmuInterface *const &pPmuInterface,
                              const std::string &sysmanDeviceDir,
                              const SetOfEngineInstanceAndTileId &setEngineInstanceAndTileId,
                              zes_engine_group_t engineGroup,
                              const NEO::Drm *pDrm,
                              std::vector<uint64_t> &configs,
                              uint32_t numberOfVfs) {

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto engineClass = engineGroupToEngineClass.find(engineGroup);

    for (auto &engineInstanceAndTileId : setEngineInstanceAndTileId) {
        auto gtId = pDrm->getIoctlHelper()->getGtIdFromTileId(engineInstanceAndTileId.second, engineClass->second);
        uint64_t activeTicksConfig = UINT64_MAX;
        uint64_t totalTicksConfig = UINT64_MAX;

        auto ret = pPmuInterface->getPmuConfigs(sysmanDeviceDir, engineClass->second, engineInstanceAndTileId.first, gtId, activeTicksConfig, totalTicksConfig);
        if (ret < 0) {
            result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to get configs and returning error:0x%x\n", NEO_FUNCTION_NAME, result);
            return result;
        }

        configs.push_back(activeTicksConfig);
        configs.push_back(totalTicksConfig);

        if (numberOfVfs > 0) {
            for (uint32_t vfId = 1; vfId <= numberOfVfs; vfId++) {
                uint64_t vfActiveTicksConfig = activeTicksConfig;
                uint64_t vfTotalTicksConfig = totalTicksConfig;

                auto vfRet = pPmuInterface->getPmuConfigsForVf(sysmanDeviceDir, vfId,
                                                               vfActiveTicksConfig, vfTotalTicksConfig);
                if (vfRet < 0) {
                    result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
                    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to get configs for VF and returning error:0x%x\n", NEO_FUNCTION_NAME, result);
                    return result;
                }
                configs.push_back(vfActiveTicksConfig);
                configs.push_back(vfTotalTicksConfig);
            }
        }
    }

    return result;
}

static uint32_t getNumberOfEnabledVfs(SysFsAccessInterface *pSysFsAccess) {
    constexpr std::string_view pathForNumberOfVfs = "device/sriov_numvfs";
    uint32_t numberOfVfs = 0;
    auto result = pSysFsAccess->read(pathForNumberOfVfs.data(), numberOfVfs);
    if (result != ZE_RESULT_SUCCESS) {
        numberOfVfs = 0;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read Number Of Vfs with error 0x%x \n", NEO_FUNCTION_NAME, result);
    }
    return numberOfVfs;
}

ze_result_t SysmanKmdInterfaceXe::getPmuConfigsForGroupEngines(const MapOfEngineInfo &mapEngineInfo,
                                                               const std::string &sysmanDeviceDir,
                                                               const EngineGroupInfo &engineInfo,
                                                               PmuInterface *const &pPmuInterface,
                                                               const NEO::Drm *pDrm,
                                                               std::vector<uint64_t> &pmuConfigs) {

    const std::vector<zes_engine_group_t> singleMediaEngines = {
        ZES_ENGINE_GROUP_MEDIA_DECODE_SINGLE,
        ZES_ENGINE_GROUP_MEDIA_ENHANCEMENT_SINGLE};

    ze_result_t result = ZE_RESULT_SUCCESS;

    uint32_t numberOfVfs = getNumberOfEnabledVfs(getSysFsAccess());

    auto getConfigForEngine{
        [&](zes_engine_group_t engineGroup) {
            auto itrEngineInfo = mapEngineInfo.find(engineGroup);
            if (itrEngineInfo != mapEngineInfo.end()) {
                result = getConfigs(pPmuInterface, sysmanDeviceDir, itrEngineInfo->second, engineGroup, pDrm, pmuConfigs, numberOfVfs);
            }
            return result;
        }};

    switch (engineInfo.engineGroup) {
    case ZES_ENGINE_GROUP_MEDIA_ALL:
        for (auto &mediaEngineGroup : singleMediaEngines) {
            result = getConfigForEngine(mediaEngineGroup);
            if (result != ZE_RESULT_SUCCESS) {
                return result;
            }
        }
        break;

    case ZES_ENGINE_GROUP_COMPUTE_ALL:
        result = getConfigForEngine(ZES_ENGINE_GROUP_COMPUTE_SINGLE);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
        break;

    case ZES_ENGINE_GROUP_COPY_ALL:
        result = getConfigForEngine(ZES_ENGINE_GROUP_COPY_SINGLE);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
        break;

    case ZES_ENGINE_GROUP_RENDER_ALL:
        result = getConfigForEngine(ZES_ENGINE_GROUP_RENDER_SINGLE);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
        break;

    default:
        for (auto &itrMapEngineInfo : mapEngineInfo) {
            if (!isGroupEngineHandle(itrMapEngineInfo.first) && itrMapEngineInfo.first != ZES_ENGINE_GROUP_MEDIA_ENCODE_SINGLE) {
                result = getConfigForEngine(itrMapEngineInfo.first);
                if (result != ZE_RESULT_SUCCESS) {
                    return result;
                }
            }
        }
    }
    return result;
}

ze_result_t SysmanKmdInterfaceXe::getPmuConfigsForSingleEngines(const std::string &sysmanDeviceDir,
                                                                const EngineGroupInfo &engineInfo,
                                                                PmuInterface *const &pPmuInterface,
                                                                const NEO::Drm *pDrm,
                                                                std::vector<uint64_t> &pmuConfigs) {

    ze_result_t result = ZE_RESULT_SUCCESS;
    SetOfEngineInstanceAndTileId setEngineInstanceAndTileId = {{engineInfo.engineInstance, engineInfo.tileId}};

    uint32_t numberOfVfs = getNumberOfEnabledVfs(getSysFsAccess());

    result = getConfigs(pPmuInterface, sysmanDeviceDir, setEngineInstanceAndTileId, engineInfo.engineGroup, pDrm, pmuConfigs, numberOfVfs);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    return result;
}

ze_result_t SysmanKmdInterfaceXe::readBusynessFromGroupFd(PmuInterface *const &pPmuInterface, std::vector<int64_t> &fdList, zes_engine_stats_t *pStats) {

    constexpr uint32_t dataOffset = 2;
    constexpr uint32_t configTypes = 2;
    uint64_t dataCount = fdList.size();
    std::vector<uint64_t> readData(dataCount + dataOffset, 0);

    auto ret = pPmuInterface->pmuRead(static_cast<int>(fdList[0]), readData.data(), sizeof(uint64_t) * (dataCount + dataOffset));
    if (ret < 0) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s():pmuRead is returning value:%d and error:0x%x \n", NEO_FUNCTION_NAME, ret, ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    uint64_t activeTime = 0u;
    uint64_t timeStamp = 0u;

    for (uint32_t i = 0u; i < dataCount; i++) {
        i % configTypes ? timeStamp += (readData[dataOffset + i] ? readData[dataOffset + i] : SysmanDevice::getSysmanTimestamp()) : activeTime += readData[dataOffset + i];
    }

    uint64_t engineCount = fdList.size() / configTypes;
    pStats->activeTime = activeTime / engineCount;
    pStats->timestamp = timeStamp / engineCount;

    return ZE_RESULT_SUCCESS;
}

std::string SysmanKmdInterfaceXe::getHwmonName(uint32_t subDeviceId, bool isSubdevice) const {
    return "xe";
}

std::optional<std::string> SysmanKmdInterfaceXe::getEngineClassString(uint16_t engineClass) {
    auto sysfEngineString = xeEngineClassToSysfsEngineMap.find(engineClass);
    if (sysfEngineString == xeEngineClassToSysfsEngineMap.end()) {
        DEBUG_BREAK_IF(true);
        return {};
    }
    return sysfEngineString->second;
}

std::string SysmanKmdInterfaceXe::getEngineBasePath(uint32_t subDeviceId) const {
    return getBasePath(subDeviceId) + "engines";
}

ze_result_t SysmanKmdInterfaceXe::getNumEngineTypeAndInstances(std::map<zes_engine_type_flag_t, std::vector<std::string>> &mapOfEngines,
                                                               LinuxSysmanImp *pLinuxSysmanImp,
                                                               SysFsAccessInterface *pSysfsAccess,
                                                               ze_bool_t onSubdevice,
                                                               uint32_t subdeviceId) {
    if (onSubdevice) {
        return getNumEngineTypeAndInstancesForSubDevices(mapOfEngines,
                                                         pLinuxSysmanImp->getDrm(), subdeviceId);
    }
    return getNumEngineTypeAndInstancesForDevice(getEngineBasePath(subdeviceId), mapOfEngines, pSysfsAccess);
}

void SysmanKmdInterfaceXe::getDriverVersion(char (&driverVersion)[ZES_STRING_PROPERTY_SIZE]) {

    auto pFsAccess = getFsAccess();
    const std::string srcVersionFile("/sys/module/xe/srcversion");
    std::string strVal = {};
    ze_result_t result = pFsAccess->read(srcVersionFile, strVal);
    if (ZE_RESULT_SUCCESS != result) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read driver version from %s and returning error:0x%x\n", NEO_FUNCTION_NAME, srcVersionFile.c_str(), result);
        std::strncpy(driverVersion, unknown.data(), ZES_STRING_PROPERTY_SIZE);
    } else {
        std::strncpy(driverVersion, strVal.c_str(), ZES_STRING_PROPERTY_SIZE);
    }
    return;
}

void SysmanKmdInterfaceXe::getWedgedStatus(LinuxSysmanImp *pLinuxSysmanImp, zes_device_state_t *pState) {
    if (pLinuxSysmanImp->isDeviceInWedgedState) {
        pState->reset |= ZES_RESET_REASON_FLAG_WEDGED;

        // Fill extension if provided
        void *pNext = const_cast<void *>(pState->pNext);
        while (pNext) {
            auto *pBase = static_cast<zes_base_state_t *>(pNext);
            if (pBase->stype == ZES_INTEL_STRUCTURE_TYPE_DEVICE_STATE_PENDING_ACTION_EXP) {
                auto *pExt = reinterpret_cast<zes_intel_device_state_pending_action_exp_t *>(pBase);
                pExt->pendingAction = ZES_PENDING_ACTION_PENDING_COLD_RESET;
                break;
            }
            pNext = const_cast<void *>(pBase->pNext);
        }
    }
}

ze_result_t SysmanKmdInterfaceXe::getBusyAndTotalTicksConfigsForVf(PmuInterface *const &pPmuInterface,
                                                                   uint64_t fnNumber,
                                                                   uint64_t engineInstance,
                                                                   uint64_t engineClass,
                                                                   uint64_t gtId,
                                                                   std::pair<uint64_t, uint64_t> &configPair) {

    ze_result_t result = ZE_RESULT_SUCCESS;
    const std::string sysmanDeviceDir = std::string(sysDevicesDir) + getSysmanDeviceDirName();

    auto ret = pPmuInterface->getPmuConfigs(sysmanDeviceDir, engineClass, engineInstance, gtId, configPair.first, configPair.second);
    if (ret < 0) {
        result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to get configs and returning error:0x%x\n", NEO_FUNCTION_NAME, result);
        return result;
    }

    ret = pPmuInterface->getPmuConfigsForVf(sysmanDeviceDir, fnNumber, configPair.first, configPair.second);
    if (ret < 0) {
        result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to get configs for VF and returning error:0x%x\n", NEO_FUNCTION_NAME, result);
        return result;
    }

    return result;
}

std::string SysmanKmdInterfaceXe::getFreqMediaDomainBasePath() {
    return "device/tile0/gt1/";
}

std::string SysmanKmdInterfaceXe::getGpuBindEntry() const {
    return "/sys/bus/pci/drivers/xe/bind";
}

std::string SysmanKmdInterfaceXe::getGpuUnBindEntry() const {
    return "/sys/bus/pci/drivers/xe/unbind";
}

void SysmanKmdInterfaceXe::setSysmanDeviceDirName(const bool isIntegratedDevice) {
    sysmanDeviceDirName = "xe";
    updateSysmanDeviceDirName(sysmanDeviceDirName);
}

ze_result_t SysmanKmdInterfaceXe::readPcieDowngradeAttribute(std::string sysfsName, uint32_t &val) {
    std::map<std::string, std::string_view> pciSysfsNameToFileMap = {{"pcieDowngradeCapable", "device/auto_link_downgrade_capable"}, {"pcieDowngradeStatus", "device/auto_link_downgrade_status"}};
    auto key = pciSysfsNameToFileMap.find(sysfsName);
    if (key == pciSysfsNameToFileMap.end()) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    ze_result_t result = pSysfsAccess->read(key->second.data(), val);
    return result;
}

void SysmanKmdInterfaceXe::getLateBindingSupportedFwTypes(std::vector<std::string> &fwTypes) {
    for (auto it = lateBindingSysfsFileToNameMap.begin(); it != lateBindingSysfsFileToNameMap.end(); ++it) {
        if (pSysfsAccess->canRead(it->second) == ZE_RESULT_SUCCESS) {
            fwTypes.push_back(it->first);
        }
    }
}

bool SysmanKmdInterfaceXe::isLateBindingVersionAvailable(std::string fwType, std::string &fwVersion) {
    auto key = lateBindingSysfsFileToNameMap.find(fwType);
    if (key == lateBindingSysfsFileToNameMap.end()) {
        return false;
    }
    ze_result_t result = pSysfsAccess->read(key->second.data(), fwVersion);
    return result == ZE_RESULT_SUCCESS ? true : false;
}

bool SysmanKmdInterfaceXe::isDeviceInFdoMode() {
    const std::string survivabilitySysFsNodeName = pSysfsAccess->getDevicePciPath() + "/survivability_info/fdo_mode";
    std::string survivabilityFdoNodeVal = {};
    ze_result_t result = pFsAccess->read(survivabilitySysFsNodeName, survivabilityFdoNodeVal);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): FsAccess->read() failed to read %s and returning error:0x%x \n", NEO_FUNCTION_NAME, survivabilitySysFsNodeName.c_str(), result);
        return false;
    }
    return survivabilityFdoNodeVal == "enabled";
}

bool SysmanKmdInterfaceXe::isDeviceInSurvivabilityMode() {
    const std::string survivabilityModeSysFsNodeName = pSysfsAccess->getDevicePciPath() + "/survivability_mode";
    std::string survivabilityModeVal = {};
    ze_result_t result = pFsAccess->read(survivabilityModeSysFsNodeName, survivabilityModeVal);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): SysfsAccess->read() failed to read %s and returning error:0x%x \n", NEO_FUNCTION_NAME, survivabilityModeSysFsNodeName.c_str(), result);
        return false;
    }
    return (survivabilityModeVal == "Boot" || survivabilityModeVal == "Runtime");
}

static bool isGtDirectoryName(const std::string &name) {
    constexpr std::string_view gtDirectoryPrefix = "gt";
    return (name.size() > gtDirectoryPrefix.size()) && name.starts_with(gtDirectoryPrefix) &&
           std::all_of(name.begin() + gtDirectoryPrefix.size(), name.end(), [](unsigned char c) { return std::isdigit(c); });
}

bool SysmanKmdInterfaceXe::isDeviceRuntimeSuspended() {
    constexpr const char *runtimePmStatusFile = "device/power/runtime_status";
    constexpr std::string_view runtimePmStatusSuspended = "suspended";
    std::string runtimePmStatus;
    const ze_result_t result = this->pSysfsAccess->read(runtimePmStatusFile, runtimePmStatus);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): SysfsAccess->read() failed to read %s and returning error:0x%x \n", NEO_FUNCTION_NAME, runtimePmStatusFile, result);
        return false;
    }
    return (runtimePmStatus == runtimePmStatusSuspended);
}

bool SysmanKmdInterfaceXe::areAllGtsInLowPower(uint32_t subDeviceCount) {
    constexpr const char *gtIdleStatusFile = "/gtidle/idle_status";
    constexpr std::string_view gtIdleStatusC6 = "gt-c6";

    bool isGtFound = false;
    const uint32_t tileCount = std::max(1u, subDeviceCount);
    for (uint32_t tileId = 0; tileId < tileCount; tileId++) {
        const std::string tileDir = this->getTileBasePath(tileId);
        std::vector<std::string> tileEntries;
        ze_result_t result = this->pSysfsAccess->scanDirEntries(tileDir, tileEntries);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): SysfsAccess->scanDirEntries() failed to scan %s and returning error:0x%x \n", NEO_FUNCTION_NAME, tileDir.c_str(), result);
            return false;
        }

        for (const auto &entry : tileEntries) {
            if (!isGtDirectoryName(entry)) {
                continue;
            }
            const std::string gtIdleStatusPath = tileDir + entry + gtIdleStatusFile;
            std::string gtIdleStatus;
            result = this->pSysfsAccess->read(gtIdleStatusPath, gtIdleStatus);
            if (result != ZE_RESULT_SUCCESS) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): SysfsAccess->read() failed to read %s and returning error:0x%x \n", NEO_FUNCTION_NAME, gtIdleStatusPath.c_str(), result);
                return false;
            }
            if (gtIdleStatus != gtIdleStatusC6) {
                return false;
            }
            isGtFound = true;
        }
    }
    return isGtFound;
}

ze_result_t SysmanKmdInterfaceXe::getVfLocalMemoryQuota(uint64_t &lMemQuota, const uint32_t vfId) {
    const std::string pathForDeviceMemQuota = "device/sriov_admin/vf" + std::to_string(vfId) + "/profile/vram_quota";
    auto result = pSysfsAccess->read(pathForDeviceMemQuota, lMemQuota);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read Local Memory Quota with error 0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }
    return ZE_RESULT_SUCCESS;
}

std::string SysmanKmdInterfaceXe::getFanInputNode(const std::string &hwmonDir, uint32_t channel) {
    return hwmonDir + "/fan" + std::to_string(channel) + getSysfsFilePath(SysfsName::sysfsNameFanInput, 0, false);
}

std::string SysmanKmdInterfaceXe::getFanMaxNode(const std::string &hwmonDir, uint32_t channel) {
    return hwmonDir + "/fan" + std::to_string(channel) + getSysfsFilePath(SysfsName::sysfsNameFanMax, 0, false);
}

std::string SysmanKmdInterfaceXe::getPwmNode(const std::string &hwmonDir, uint32_t channel) {
    return hwmonDir + "/pwm" + std::to_string(channel) + getSysfsFilePath(SysfsName::sysfsNameFanPwm, 0, false);
}

std::string SysmanKmdInterfaceXe::getPwmEnableNode(const std::string &hwmonDir, uint32_t channel) {
    return hwmonDir + "/pwm" + std::to_string(channel) + getSysfsFilePath(SysfsName::sysfsNameFanPwmEnable, 0, false);
}

std::string SysmanKmdInterfaceXe::getPwmAutoPointTempNode(const std::string &hwmonDir, uint32_t channel, uint32_t point) {
    return hwmonDir + "/pwm" + std::to_string(channel) + "_auto_point" + std::to_string(point + 1) + getSysfsFilePath(SysfsName::sysfsNameFanAutoPointTemp, 0, false);
}

std::string SysmanKmdInterfaceXe::getPwmAutoPointPwmNode(const std::string &hwmonDir, uint32_t channel, uint32_t point) {
    return hwmonDir + "/pwm" + std::to_string(channel) + "_auto_point" + std::to_string(point + 1) + getSysfsFilePath(SysfsName::sysfsNameFanAutoPointPwm, 0, false);
}

} // namespace Sysman
} // namespace L0
