/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/core/source/driver/driver.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/sysman/source/api/diagnostics/sysman_diagnostics.h"
#include "level_zero/sysman/source/api/engine/sysman_engine.h"
#include "level_zero/sysman/source/api/fabric_port/sysman_fabric_port.h"
#include "level_zero/sysman/source/api/fan/sysman_fan.h"
#include "level_zero/sysman/source/api/firmware/sysman_firmware.h"
#include "level_zero/sysman/source/api/frequency/sysman_frequency.h"
#include "level_zero/sysman/source/api/info_log/sysman_info_log.h"
#include "level_zero/sysman/source/api/info_log/sysman_info_log_decoder_context.h"
#include "level_zero/sysman/source/api/info_log/sysman_info_log_instance.h"
#include "level_zero/sysman/source/api/memory/sysman_memory.h"
#include "level_zero/sysman/source/api/performance/sysman_performance.h"
#include "level_zero/sysman/source/api/power/sysman_power.h"
#include "level_zero/sysman/source/api/ras/sysman_ras.h"
#include "level_zero/sysman/source/api/scheduler/sysman_scheduler.h"
#include "level_zero/sysman/source/api/standby/sysman_standby.h"
#include "level_zero/sysman/source/api/temperature/sysman_temperature.h"
#include "level_zero/sysman/source/api/vf_management/sysman_vf_management.h"
#include "level_zero/sysman/source/device/sysman_device.h"
#include "level_zero/sysman/source/driver/sysman_driver.h"
#include "level_zero/sysman/source/driver/sysman_driver_handle_imp.h"
#include "level_zero/tools/source/sysman/diagnostics/diagnostics.h"
#include "level_zero/tools/source/sysman/engine/engine.h"
#include "level_zero/tools/source/sysman/fabric_port/fabric_port.h"
#include "level_zero/tools/source/sysman/fan/fan.h"
#include "level_zero/tools/source/sysman/firmware/firmware.h"
#include "level_zero/tools/source/sysman/frequency/frequency.h"
#include "level_zero/tools/source/sysman/memory/memory.h"
#include "level_zero/tools/source/sysman/performance/performance.h"
#include "level_zero/tools/source/sysman/power/power.h"
#include "level_zero/tools/source/sysman/ras/ras.h"
#include "level_zero/tools/source/sysman/scheduler/scheduler.h"
#include "level_zero/tools/source/sysman/standby/standby.h"
#include "level_zero/tools/source/sysman/sysman.h"
#include "level_zero/tools/source/sysman/temperature/temperature.h"
#include "level_zero/tools/source/sysman/vf_management/vf_management.h"

namespace L0 {
namespace Sysman {

template <typename LegacyInitFunc, typename SysmanOnlyInitFunc>
inline ze_result_t dispatchSysmanApi(LegacyInitFunc legacyInitFunc, SysmanOnlyInitFunc sysmanOnlyInitFunc) {
    if (L0::sysmanInitFromCore) {
        return legacyInitFunc();
    } else if (L0::Sysman::sysmanOnlyInit) {
        return sysmanOnlyInitFunc();
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

} // namespace Sysman
} // namespace L0

namespace L0 {

ze_result_t ZE_APICALL zesInit(
    zes_init_flags_t flags) {
    return L0::Sysman::init(flags);
}

ze_result_t ZE_APICALL zesDriverGet(
    uint32_t *pCount,
    zes_driver_handle_t *phDrivers) {
    if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::driverHandleGet(pCount, phDrivers);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesDeviceGet(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_device_handle_t *phDevices) {
    if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getDevice(pCount, phDevices);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesDriverGetExtensionProperties(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_driver_extension_properties_t *pExtensionProperties) {
    if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getExtensionProperties(pCount, pExtensionProperties, L0::Sysman::SysmanDriverHandleImp::extensionsSupported);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesDriverGetExtensionFunctionAddress(
    zes_driver_handle_t hDriver,
    const char *name,
    void **ppFunctionAddress) {
    if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getExtensionFunctionAddress(name, ppFunctionAddress);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesDriverGetProperties(
    zes_driver_handle_t hDriver,
    zes_driver_properties_t *pDriverProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getDriverProperties(pDriverProperties); });
}

ze_result_t ZE_APICALL zesDeviceGetProperties(
    zes_device_handle_t hDevice,
    zes_device_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceGetProperties(hDevice, pProperties); },
        [&]() { return L0::Sysman::SysmanDevice::deviceGetProperties(hDevice, pProperties); });
}

ze_result_t ZE_APICALL zesDeviceGetState(
    zes_device_handle_t hDevice,
    zes_device_state_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceGetState(hDevice, pState); },
        [&]() { return L0::Sysman::SysmanDevice::deviceGetState(hDevice, pState); });
}

ze_result_t ZE_APICALL zesDeviceGetSubDevicePropertiesExp(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_subdevice_exp_properties_t *pSubdeviceProps) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::deviceGetSubDeviceProperties(hDevice, pCount, pSubdeviceProps); });
}

ze_result_t ZE_APICALL zesDriverGetDeviceByUuidExp(
    zes_driver_handle_t hDriver,
    zes_uuid_t uuid,
    zes_device_handle_t *phDevice,
    ze_bool_t *onSubdevice,
    uint32_t *subdeviceId) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getDeviceByUuid(uuid, phDevice, onSubdevice, subdeviceId); });
}

ze_result_t ZE_APICALL zesDeviceEnumSchedulers(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_sched_handle_t *phScheduler) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::schedulerGet(hDevice, pCount, phScheduler); },
        [&]() { return L0::Sysman::SysmanDevice::schedulerGet(hDevice, pCount, phScheduler); });
}

ze_result_t ZE_APICALL zesSchedulerGetProperties(
    zes_sched_handle_t hScheduler,
    zes_sched_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->schedulerGetProperties(pProperties); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->schedulerGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesSchedulerGetCurrentMode(
    zes_sched_handle_t hScheduler,
    zes_sched_mode_t *pMode) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->getCurrentMode(pMode); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->getCurrentMode(pMode); });
}

ze_result_t ZE_APICALL zesSchedulerGetTimeoutModeProperties(
    zes_sched_handle_t hScheduler,
    ze_bool_t getDefaults,
    zes_sched_timeout_properties_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->getTimeoutModeProperties(getDefaults, pConfig); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->getTimeoutModeProperties(getDefaults, pConfig); });
}

ze_result_t ZE_APICALL zesSchedulerGetTimesliceModeProperties(
    zes_sched_handle_t hScheduler,
    ze_bool_t getDefaults,
    zes_sched_timeslice_properties_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->getTimesliceModeProperties(getDefaults, pConfig); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->getTimesliceModeProperties(getDefaults, pConfig); });
}

ze_result_t ZE_APICALL zesSchedulerSetTimeoutMode(
    zes_sched_handle_t hScheduler,
    zes_sched_timeout_properties_t *pProperties,
    ze_bool_t *pNeedReload) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->setTimeoutMode(pProperties, pNeedReload); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->setTimeoutMode(pProperties, pNeedReload); });
}

ze_result_t ZE_APICALL zesSchedulerSetTimesliceMode(
    zes_sched_handle_t hScheduler,
    zes_sched_timeslice_properties_t *pProperties,
    ze_bool_t *pNeedReload) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->setTimesliceMode(pProperties, pNeedReload); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->setTimesliceMode(pProperties, pNeedReload); });
}

ze_result_t ZE_APICALL zesSchedulerSetExclusiveMode(
    zes_sched_handle_t hScheduler,
    ze_bool_t *pNeedReload) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->setExclusiveMode(pNeedReload); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->setExclusiveMode(pNeedReload); });
}

ze_result_t ZE_APICALL zesSchedulerSetComputeUnitDebugMode(
    zes_sched_handle_t hScheduler,
    ze_bool_t *pNeedReload) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Scheduler::fromHandle(hScheduler)->setComputeUnitDebugMode(pNeedReload); },
        [&]() { return L0::Sysman::Scheduler::fromHandle(hScheduler)->setComputeUnitDebugMode(pNeedReload); });
}

ze_result_t ZE_APICALL zesDeviceProcessesGetState(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_process_state_t *pProcesses) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::processesGetState(hDevice, pCount, pProcesses); },
        [&]() { return L0::Sysman::SysmanDevice::processesGetState(hDevice, pCount, pProcesses); });
}

ze_result_t ZE_APICALL zesDeviceReset(
    zes_device_handle_t hDevice,
    ze_bool_t force) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceReset(hDevice, force); },
        [&]() { return L0::Sysman::SysmanDevice::deviceReset(hDevice, force); });
}

ze_result_t ZE_APICALL zesDevicePciGetProperties(
    zes_device_handle_t hDevice,
    zes_pci_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::pciGetProperties(hDevice, pProperties); },
        [&]() { return L0::Sysman::SysmanDevice::pciGetProperties(hDevice, pProperties); });
}

ze_result_t ZE_APICALL zesDevicePciGetState(
    zes_device_handle_t hDevice,
    zes_pci_state_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::pciGetState(hDevice, pState); },
        [&]() { return L0::Sysman::SysmanDevice::pciGetState(hDevice, pState); });
}

ze_result_t ZE_APICALL zesDevicePciGetBars(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_pci_bar_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::pciGetBars(hDevice, pCount, pProperties); },
        [&]() { return L0::Sysman::SysmanDevice::pciGetBars(hDevice, pCount, pProperties); });
}

ze_result_t ZE_APICALL zesDevicePciGetStats(
    zes_device_handle_t hDevice,
    zes_pci_stats_t *pStats) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::pciGetStats(hDevice, pStats); },
        [&]() { return L0::Sysman::SysmanDevice::pciGetStats(hDevice, pStats); });
}

ze_result_t ZE_APICALL zesDevicePciLinkSpeedUpdateExt(
    zes_device_handle_t hDevice,
    ze_bool_t shouldDowngrade,
    zes_device_action_t *pendingAction) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::pciLinkSpeedUpdate(hDevice, shouldDowngrade, pendingAction); });
}

ze_result_t ZE_APICALL zesDeviceEnumPowerDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_pwr_handle_t *phPower) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::powerGet(hDevice, pCount, phPower); },
        [&]() { return L0::Sysman::SysmanDevice::powerGet(hDevice, pCount, phPower); });
}

ze_result_t ZE_APICALL zesDeviceGetCardPowerDomain(
    zes_device_handle_t hDevice,
    zes_pwr_handle_t *phPower) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::powerGetCardDomain(hDevice, phPower); },
        [&]() { return L0::Sysman::SysmanDevice::powerGetCardDomain(hDevice, phPower); });
}

ze_result_t ZE_APICALL zesPowerGetProperties(
    zes_pwr_handle_t hPower,
    zes_power_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerGetProperties(pProperties); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesPowerGetEnergyCounter(
    zes_pwr_handle_t hPower,
    zes_power_energy_counter_t *pEnergy) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerGetEnergyCounter(pEnergy); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerGetEnergyCounter(pEnergy); });
}

ze_result_t ZE_APICALL zesPowerGetLimits(
    zes_pwr_handle_t hPower,
    zes_power_sustained_limit_t *pSustained,
    zes_power_burst_limit_t *pBurst,
    zes_power_peak_limit_t *pPeak) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerGetLimits(pSustained, pBurst, pPeak); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerGetLimits(pSustained, pBurst, pPeak); });
}

ze_result_t ZE_APICALL zesPowerSetLimits(
    zes_pwr_handle_t hPower,
    const zes_power_sustained_limit_t *pSustained,
    const zes_power_burst_limit_t *pBurst,
    const zes_power_peak_limit_t *pPeak) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerSetLimits(pSustained, pBurst, pPeak); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerSetLimits(pSustained, pBurst, pPeak); });
}

ze_result_t ZE_APICALL zesPowerGetLimitsExt(
    zes_pwr_handle_t hPower,
    uint32_t *pCount,
    zes_power_limit_ext_desc_t *pSustained) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerGetLimitsExt(pCount, pSustained); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerGetLimitsExt(pCount, pSustained); });
}

ze_result_t ZE_APICALL zesPowerSetLimitsExt(
    zes_pwr_handle_t hPower,
    uint32_t *pCount,
    zes_power_limit_ext_desc_t *pSustained) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerSetLimitsExt(pCount, pSustained); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerSetLimitsExt(pCount, pSustained); });
}

ze_result_t ZE_APICALL zesPowerGetLimitsExt2(
    zes_pwr_handle_t hPower,
    uint32_t *pLimit) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerGetLimitsExt2(pLimit); });
}

ze_result_t ZE_APICALL zesPowerSetLimitsExt2(
    zes_pwr_handle_t hPower,
    const uint32_t limit) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerSetLimitsExt2(limit); });
}

ze_result_t ZE_APICALL zesPowerGetEnergyThreshold(
    zes_pwr_handle_t hPower,
    zes_energy_threshold_t *pThreshold) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerGetEnergyThreshold(pThreshold); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerGetEnergyThreshold(pThreshold); });
}

ze_result_t ZE_APICALL zesPowerSetEnergyThreshold(
    zes_pwr_handle_t hPower,
    double threshold) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Power::fromHandle(hPower)->powerSetEnergyThreshold(threshold); },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerSetEnergyThreshold(threshold); });
}

ze_result_t ZE_APICALL zesPowerGetUsage(
    zes_pwr_handle_t hPower,
    uint32_t *pInstantPower,
    uint32_t *pAveragePower) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Power::fromHandle(hPower)->powerGetUsage(pInstantPower, pAveragePower); });
}

ze_result_t ZE_APICALL zesDeviceEnumFrequencyDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_freq_handle_t *phFrequency) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::frequencyGet(hDevice, pCount, phFrequency); },
        [&]() { return L0::Sysman::SysmanDevice::frequencyGet(hDevice, pCount, phFrequency); });
}

ze_result_t ZE_APICALL zesFrequencyGetProperties(
    zes_freq_handle_t hFrequency,
    zes_freq_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyGetProperties(pProperties); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesFrequencyGetAvailableClocks(
    zes_freq_handle_t hFrequency,
    uint32_t *pCount,
    double *phFrequency) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyGetAvailableClocks(pCount, phFrequency); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyGetAvailableClocks(pCount, phFrequency); });
}

ze_result_t ZE_APICALL zesFrequencyGetRange(
    zes_freq_handle_t hFrequency,
    zes_freq_range_t *pLimits) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyGetRange(pLimits); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyGetRange(pLimits); });
}

ze_result_t ZE_APICALL zesFrequencySetRange(
    zes_freq_handle_t hFrequency,
    const zes_freq_range_t *pLimits) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencySetRange(pLimits); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencySetRange(pLimits); });
}

ze_result_t ZE_APICALL zesFrequencyGetState(
    zes_freq_handle_t hFrequency,
    zes_freq_state_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyGetState(pState); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyGetState(pState); });
}

ze_result_t ZE_APICALL zesFrequencyGetThrottleTime(
    zes_freq_handle_t hFrequency,
    zes_freq_throttle_time_t *pThrottleTime) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyGetThrottleTime(pThrottleTime); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyGetThrottleTime(pThrottleTime); });
}

ze_result_t ZE_APICALL zesFrequencyOcGetFrequencyTarget(
    zes_freq_handle_t hFrequency,
    double *pCurrentOcFrequency) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcGetFrequencyTarget(pCurrentOcFrequency); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcGetFrequencyTarget(pCurrentOcFrequency); });
}

ze_result_t ZE_APICALL zesFrequencyOcSetFrequencyTarget(
    zes_freq_handle_t hFrequency,
    double currentOcFrequency) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcSetFrequencyTarget(currentOcFrequency); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcSetFrequencyTarget(currentOcFrequency); });
}

ze_result_t ZE_APICALL zesFrequencyOcGetVoltageTarget(
    zes_freq_handle_t hFrequency,
    double *pCurrentVoltageTarget,
    double *pCurrentVoltageOffset) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcGetVoltageTarget(pCurrentVoltageTarget, pCurrentVoltageOffset); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcGetVoltageTarget(pCurrentVoltageTarget, pCurrentVoltageOffset); });
}

ze_result_t ZE_APICALL zesFrequencyOcSetVoltageTarget(
    zes_freq_handle_t hFrequency,
    double currentVoltageTarget,
    double currentVoltageOffset) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcSetVoltageTarget(currentVoltageTarget, currentVoltageOffset); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcSetVoltageTarget(currentVoltageTarget, currentVoltageOffset); });
}

ze_result_t ZE_APICALL zesFrequencyOcSetMode(
    zes_freq_handle_t hFrequency,
    zes_oc_mode_t currentOcMode) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcSetMode(currentOcMode); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcSetMode(currentOcMode); });
}

ze_result_t ZE_APICALL zesFrequencyOcGetMode(
    zes_freq_handle_t hFrequency,
    zes_oc_mode_t *pCurrentOcMode) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcGetMode(pCurrentOcMode); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcGetMode(pCurrentOcMode); });
}

ze_result_t ZE_APICALL zesFrequencyOcGetCapabilities(
    zes_freq_handle_t hFrequency,
    zes_oc_capabilities_t *pOcCapabilities) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcGetCapabilities(pOcCapabilities); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcGetCapabilities(pOcCapabilities); });
}

ze_result_t ZE_APICALL zesFrequencyOcGetIccMax(
    zes_freq_handle_t hFrequency,
    double *pOcIccMax) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcGetIccMax(pOcIccMax); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcGetIccMax(pOcIccMax); });
}

ze_result_t ZE_APICALL zesFrequencyOcSetIccMax(
    zes_freq_handle_t hFrequency,
    double ocIccMax) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcSetIccMax(ocIccMax); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcSetIccMax(ocIccMax); });
}

ze_result_t ZE_APICALL zesFrequencyOcGetTjMax(
    zes_freq_handle_t hFrequency,
    double *pOcTjMax) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcGeTjMax(pOcTjMax); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcGeTjMax(pOcTjMax); });
}

ze_result_t ZE_APICALL zesFrequencyOcSetTjMax(
    zes_freq_handle_t hFrequency,
    double ocTjMax) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Frequency::fromHandle(hFrequency)->frequencyOcSetTjMax(ocTjMax); },
        [&]() { return L0::Sysman::Frequency::fromHandle(hFrequency)->frequencyOcSetTjMax(ocTjMax); });
}

ze_result_t ZE_APICALL zesDeviceEnumEngineGroups(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_engine_handle_t *phEngine) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::engineGet(hDevice, pCount, phEngine); },
        [&]() { return L0::Sysman::SysmanDevice::engineGet(hDevice, pCount, phEngine); });
}

ze_result_t ZE_APICALL zesEngineGetProperties(
    zes_engine_handle_t hEngine,
    zes_engine_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Engine::fromHandle(hEngine)->engineGetProperties(pProperties); },
        [&]() { return L0::Sysman::Engine::fromHandle(hEngine)->engineGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesEngineGetActivity(
    zes_engine_handle_t hEngine,
    zes_engine_stats_t *pStats) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Engine::fromHandle(hEngine)->engineGetActivity(pStats); },
        [&]() { return L0::Sysman::Engine::fromHandle(hEngine)->engineGetActivity(pStats); });
}

ze_result_t ZE_APICALL zesDeviceEnumStandbyDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_standby_handle_t *phStandby) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::standbyGet(hDevice, pCount, phStandby); },
        [&]() { return L0::Sysman::SysmanDevice::standbyGet(hDevice, pCount, phStandby); });
}

ze_result_t ZE_APICALL zesStandbyGetProperties(
    zes_standby_handle_t hStandby,
    zes_standby_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Standby::fromHandle(hStandby)->standbyGetProperties(pProperties); },
        [&]() { return L0::Sysman::Standby::fromHandle(hStandby)->standbyGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesStandbyGetMode(
    zes_standby_handle_t hStandby,
    zes_standby_promo_mode_t *pMode) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Standby::fromHandle(hStandby)->standbyGetMode(pMode); },
        [&]() { return L0::Sysman::Standby::fromHandle(hStandby)->standbyGetMode(pMode); });
}

ze_result_t ZE_APICALL zesStandbySetMode(
    zes_standby_handle_t hStandby,
    zes_standby_promo_mode_t mode) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Standby::fromHandle(hStandby)->standbySetMode(mode); },
        [&]() { return L0::Sysman::Standby::fromHandle(hStandby)->standbySetMode(mode); });
}

ze_result_t ZE_APICALL zesDeviceEnumFirmwares(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_firmware_handle_t *phFirmware) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::firmwareGet(hDevice, pCount, phFirmware); },
        [&]() { return L0::Sysman::SysmanDevice::firmwareGet(hDevice, pCount, phFirmware); });
}

ze_result_t ZE_APICALL zesFirmwareGetProperties(
    zes_firmware_handle_t hFirmware,
    zes_firmware_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Firmware::fromHandle(hFirmware)->firmwareGetProperties(pProperties); },
        [&]() { return L0::Sysman::Firmware::fromHandle(hFirmware)->firmwareGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesFirmwareFlash(
    zes_firmware_handle_t hFirmware,
    void *pImage,
    uint32_t size) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Firmware::fromHandle(hFirmware)->firmwareFlash(pImage, size); },
        [&]() { return L0::Sysman::Firmware::fromHandle(hFirmware)->firmwareFlash(pImage, size); });
}

ze_result_t ZE_APICALL zesFirmwareGetFlashProgress(
    zes_firmware_handle_t hFirmware,
    uint32_t *pCompletionPercent) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Firmware::fromHandle(hFirmware)->firmwareGetFlashProgress(pCompletionPercent); },
        [&]() { return L0::Sysman::Firmware::fromHandle(hFirmware)->firmwareGetFlashProgress(pCompletionPercent); });
}

ze_result_t ZE_APICALL zesFirmwareGetSecurityVersionExp(
    zes_firmware_handle_t hFirmware,
    char *pVersion) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Firmware::fromHandle(hFirmware)->firmwareGetSecurityVersion(pVersion); });
}

ze_result_t ZE_APICALL zesFirmwareSetSecurityVersionExp(
    zes_firmware_handle_t hFirmware) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Firmware::fromHandle(hFirmware)->firmwareSetSecurityVersion(); });
}

ze_result_t ZE_APICALL zesFirmwareGetConsoleLogs(
    zes_firmware_handle_t hFirmware,
    size_t *pSize,
    char *pFirmwareLog) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Firmware::fromHandle(hFirmware)->firmwareGetConsoleLogs(pSize, pFirmwareLog); });
}

ze_result_t ZE_APICALL zesDeviceEnumActiveVFExp(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_vf_handle_t *phVFhandle) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesVFManagementGetVFPropertiesExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_exp_properties_t *pProperties) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesVFManagementGetVFMemoryUtilizationExp(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_mem_exp_t *pMemUtil) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesVFManagementGetVFEngineUtilizationExp(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_engine_exp_t *pEngineUtil) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesVFManagementSetVFTelemetryModeExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_info_util_exp_flags_t flags,
    ze_bool_t enable) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesVFManagementSetVFTelemetrySamplingIntervalExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_info_util_exp_flags_t flag,
    uint64_t samplingInterval) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceEnumEnabledVFExp(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_vf_handle_t *phVFhandle) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceEnumEnabledVF(hDevice, pCount, phVFhandle); },
        [&]() { return L0::Sysman::SysmanDevice::deviceEnumEnabledVF(hDevice, pCount, phVFhandle); });
}

ze_result_t ZE_APICALL zesVFManagementGetVFCapabilitiesExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_exp_capabilities_t *pCapability) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesVFManagementGetVFMemoryUtilizationExp2(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_mem_exp2_t *pMemUtil) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::VfManagement::fromHandle(hVFhandle)->vfGetMemoryUtilization(pCount, pMemUtil); },
        [&]() { return L0::Sysman::VfManagement::fromHandle(hVFhandle)->vfGetMemoryUtilization(pCount, pMemUtil); });
}

ze_result_t ZE_APICALL zesVFManagementGetVFEngineUtilizationExp2(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_engine_exp2_t *pEngineUtil) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::VfManagement::fromHandle(hVFhandle)->vfGetEngineUtilization(pCount, pEngineUtil); },
        [&]() { return L0::Sysman::VfManagement::fromHandle(hVFhandle)->vfGetEngineUtilization(pCount, pEngineUtil); });
}

ze_result_t ZE_APICALL zesVFManagementGetVFCapabilitiesExp2(
    zes_vf_handle_t hVFhandle,
    zes_vf_exp2_capabilities_t *pCapability) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::VfManagement::fromHandle(hVFhandle)->vfGetCapabilities(pCapability); },
        [&]() { return L0::Sysman::VfManagement::fromHandle(hVFhandle)->vfGetCapabilities(pCapability); });
}

ze_result_t ZE_APICALL zesDeviceEnumMemoryModules(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_mem_handle_t *phMemory) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::memoryGet(hDevice, pCount, phMemory); },
        [&]() { return L0::Sysman::SysmanDevice::memoryGet(hDevice, pCount, phMemory); });
}

ze_result_t ZE_APICALL zesMemoryGetProperties(
    zes_mem_handle_t hMemory,
    zes_mem_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Memory::fromHandle(hMemory)->memoryGetProperties(pProperties); },
        [&]() { return L0::Sysman::Memory::fromHandle(hMemory)->memoryGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesMemoryGetState(
    zes_mem_handle_t hMemory,
    zes_mem_state_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Memory::fromHandle(hMemory)->memoryGetState(pState); },
        [&]() { return L0::Sysman::Memory::fromHandle(hMemory)->memoryGetState(pState); });
}

ze_result_t ZE_APICALL zesMemoryGetBandwidth(
    zes_mem_handle_t hMemory,
    zes_mem_bandwidth_t *pBandwidth) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Memory::fromHandle(hMemory)->memoryGetBandwidth(pBandwidth); },
        [&]() { return L0::Sysman::Memory::fromHandle(hMemory)->memoryGetBandwidth(pBandwidth); });
}

ze_result_t ZE_APICALL zesDeviceEnumFabricPorts(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_fabric_port_handle_t *phPort) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::fabricPortGet(hDevice, pCount, phPort); },
        [&]() { return L0::Sysman::SysmanDevice::fabricPortGet(hDevice, pCount, phPort); });
}

ze_result_t ZE_APICALL zesFabricPortGetProperties(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::FabricPort::fromHandle(hPort)->fabricPortGetProperties(pProperties); },
        [&]() { return L0::Sysman::FabricPort::fromHandle(hPort)->fabricPortGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesFabricPortGetLinkType(
    zes_fabric_port_handle_t hPort,
    zes_fabric_link_type_t *pLinkType) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::FabricPort::fromHandle(hPort)->fabricPortGetLinkType(pLinkType); },
        [&]() { return L0::Sysman::FabricPort::fromHandle(hPort)->fabricPortGetLinkType(pLinkType); });
}

ze_result_t ZE_APICALL zesFabricPortGetConfig(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_config_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::FabricPort::fromHandle(hPort)->fabricPortGetConfig(pConfig); },
        [&]() { return L0::Sysman::FabricPort::fromHandle(hPort)->fabricPortGetConfig(pConfig); });
}

ze_result_t ZE_APICALL zesFabricPortSetConfig(
    zes_fabric_port_handle_t hPort,
    const zes_fabric_port_config_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::FabricPort::fromHandle(hPort)->fabricPortSetConfig(pConfig); },
        [&]() { return L0::Sysman::FabricPort::fromHandle(hPort)->fabricPortSetConfig(pConfig); });
}

ze_result_t ZE_APICALL zesFabricPortGetState(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_state_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::FabricPort::fromHandle(hPort)->fabricPortGetState(pState); },
        [&]() { return L0::Sysman::FabricPort::fromHandle(hPort)->fabricPortGetState(pState); });
}

ze_result_t ZE_APICALL zesFabricPortGetThroughput(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_throughput_t *pThroughput) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::FabricPort::fromHandle(hPort)->fabricPortGetThroughput(pThroughput); },
        [&]() { return L0::Sysman::FabricPort::fromHandle(hPort)->fabricPortGetThroughput(pThroughput); });
}

ze_result_t ZE_APICALL zesDeviceEnumTemperatureSensors(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_temp_handle_t *phTemperature) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::temperatureGet(hDevice, pCount, phTemperature); },
        [&]() { return L0::Sysman::SysmanDevice::temperatureGet(hDevice, pCount, phTemperature); });
}

ze_result_t ZE_APICALL zesTemperatureGetProperties(
    zes_temp_handle_t hTemperature,
    zes_temp_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Temperature::fromHandle(hTemperature)->temperatureGetProperties(pProperties); },
        [&]() { return L0::Sysman::Temperature::fromHandle(hTemperature)->temperatureGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesTemperatureGetConfig(
    zes_temp_handle_t hTemperature,
    zes_temp_config_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Temperature::fromHandle(hTemperature)->temperatureGetConfig(pConfig); },
        [&]() { return L0::Sysman::Temperature::fromHandle(hTemperature)->temperatureGetConfig(pConfig); });
}

ze_result_t ZE_APICALL zesTemperatureSetConfig(
    zes_temp_handle_t hTemperature,
    const zes_temp_config_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Temperature::fromHandle(hTemperature)->temperatureSetConfig(pConfig); },
        [&]() { return L0::Sysman::Temperature::fromHandle(hTemperature)->temperatureSetConfig(pConfig); });
}

ze_result_t ZE_APICALL zesTemperatureGetState(
    zes_temp_handle_t hTemperature,
    double *pTemperature) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Temperature::fromHandle(hTemperature)->temperatureGetState(pTemperature); },
        [&]() { return L0::Sysman::Temperature::fromHandle(hTemperature)->temperatureGetState(pTemperature); });
}

ze_result_t ZE_APICALL zesDeviceEnumPsus(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_psu_handle_t *phPsu) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesPsuGetProperties(
    zes_psu_handle_t hPsu,
    zes_psu_properties_t *pProperties) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesPsuGetState(
    zes_psu_handle_t hPsu,
    zes_psu_state_t *pState) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceEnumFans(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_fan_handle_t *phFan) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::fanGet(hDevice, pCount, phFan); },
        [&]() { return L0::Sysman::SysmanDevice::fanGet(hDevice, pCount, phFan); });
}

ze_result_t ZE_APICALL zesFanGetProperties(
    zes_fan_handle_t hFan,
    zes_fan_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Fan::fromHandle(hFan)->fanGetProperties(pProperties); },
        [&]() { return L0::Sysman::Fan::fromHandle(hFan)->fanGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesFanGetConfig(
    zes_fan_handle_t hFan,
    zes_fan_config_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Fan::fromHandle(hFan)->fanGetConfig(pConfig); },
        [&]() { return L0::Sysman::Fan::fromHandle(hFan)->fanGetConfig(pConfig); });
}

ze_result_t ZE_APICALL zesFanSetDefaultMode(
    zes_fan_handle_t hFan) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Fan::fromHandle(hFan)->fanSetDefaultMode(); },
        [&]() { return L0::Sysman::Fan::fromHandle(hFan)->fanSetDefaultMode(); });
}

ze_result_t ZE_APICALL zesFanSetFixedSpeedMode(
    zes_fan_handle_t hFan,
    const zes_fan_speed_t *speed) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Fan::fromHandle(hFan)->fanSetFixedSpeedMode(speed); },
        [&]() { return L0::Sysman::Fan::fromHandle(hFan)->fanSetFixedSpeedMode(speed); });
}

ze_result_t ZE_APICALL zesFanSetSpeedTableMode(
    zes_fan_handle_t hFan,
    const zes_fan_speed_table_t *speedTable) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Fan::fromHandle(hFan)->fanSetSpeedTableMode(speedTable); },
        [&]() { return L0::Sysman::Fan::fromHandle(hFan)->fanSetSpeedTableMode(speedTable); });
}

ze_result_t ZE_APICALL zesFanGetState(
    zes_fan_handle_t hFan,
    zes_fan_speed_units_t units,
    int32_t *pSpeed) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Fan::fromHandle(hFan)->fanGetState(units, pSpeed); },
        [&]() { return L0::Sysman::Fan::fromHandle(hFan)->fanGetState(units, pSpeed); });
}

ze_result_t ZE_APICALL zesDeviceEnumLeds(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_led_handle_t *phLed) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesLedGetProperties(
    zes_led_handle_t hLed,
    zes_led_properties_t *pProperties) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesLedGetState(
    zes_led_handle_t hLed,
    zes_led_state_t *pState) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesLedSetState(
    zes_led_handle_t hLed,
    ze_bool_t enable) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesLedSetColor(
    zes_led_handle_t hLed,
    const zes_led_color_t *pColor) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceEnumRasErrorSets(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_ras_handle_t *phRas) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::rasGet(hDevice, pCount, phRas); },
        [&]() { return L0::Sysman::SysmanDevice::rasGet(hDevice, pCount, phRas); });
}

ze_result_t ZE_APICALL zesRasGetProperties(
    zes_ras_handle_t hRas,
    zes_ras_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasGetProperties(pProperties); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesRasGetConfig(
    zes_ras_handle_t hRas,
    zes_ras_config_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasGetConfig(pConfig); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasGetConfig(pConfig); });
}

ze_result_t ZE_APICALL zesRasSetConfig(
    zes_ras_handle_t hRas,
    const zes_ras_config_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasSetConfig(pConfig); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasSetConfig(pConfig); });
}

ze_result_t ZE_APICALL zesRasGetState(
    zes_ras_handle_t hRas,
    ze_bool_t clear,
    zes_ras_state_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasGetState(pState, clear); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasGetState(pState, clear); });
}

ze_result_t ZE_APICALL zesRasGetStateExp(
    zes_ras_handle_t hRas,
    uint32_t *pCount,
    zes_ras_state_exp_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasGetStateExp(pCount, pState); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasGetStateExp(pCount, pState); });
}

ze_result_t ZE_APICALL zesRasClearStateExp(
    zes_ras_handle_t hRas,
    zes_ras_error_category_exp_t category) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasClearStateExp(category); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasClearStateExp(category); });
}

ze_result_t ZE_APICALL zesRasGetSupportedCategoriesExp(
    zes_ras_handle_t hRas,
    uint32_t *pCount,
    zes_ras_error_category_exp_t *pCategories) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasGetSupportedCategoriesExp(pCount, pCategories); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasGetSupportedCategoriesExp(pCount, pCategories); });
}

ze_result_t ZE_APICALL zesRasGetStateExp2(
    zes_ras_handle_t hRas,
    const uint32_t count,
    const zes_ras_error_category_exp_t *pCategories,
    zes_ras_state_exp2_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasGetStateExp2(count, pCategories, pState); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasGetStateExp2(count, pCategories, pState); });
}

ze_result_t ZE_APICALL zesRasGetConfigExp(
    zes_ras_handle_t hRas,
    const uint32_t count,
    zes_ras_config_exp_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasGetConfigExp(count, pConfig); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasGetConfigExp(count, pConfig); });
}

ze_result_t ZE_APICALL zesRasSetConfigExp(
    zes_ras_handle_t hRas,
    const uint32_t count,
    const zes_ras_config_exp_t *pConfig) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Ras::fromHandle(hRas)->rasSetConfigExp(count, pConfig); },
        [&]() { return L0::Sysman::Ras::fromHandle(hRas)->rasSetConfigExp(count, pConfig); });
}

ze_result_t ZE_APICALL zesDeviceEventRegister(
    zes_device_handle_t hDevice,
    zes_event_type_flags_t events) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceEventRegister(hDevice, events); },
        [&]() { return L0::Sysman::SysmanDevice::deviceEventRegister(hDevice, events); });
}

ze_result_t ZE_APICALL zesDriverEventListen(
    ze_driver_handle_t hDriver,
    uint32_t timeout,
    uint32_t count,
    zes_device_handle_t *phDevices,
    uint32_t *pNumDeviceEvents,
    zes_event_type_flags_t *pEvents) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::DriverHandle::fromHandle(hDriver)->sysmanEventsListen(timeout, count, phDevices, pNumDeviceEvents, pEvents); },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->sysmanEventsListen(timeout, count, phDevices, pNumDeviceEvents, pEvents); });
}

ze_result_t ZE_APICALL zesDriverEventListenEx(
    ze_driver_handle_t hDriver,
    uint64_t timeout,
    uint32_t count,
    zes_device_handle_t *phDevices,
    uint32_t *pNumDeviceEvents,
    zes_event_type_flags_t *pEvents) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::DriverHandle::fromHandle(hDriver)->sysmanEventsListenEx(timeout, count, phDevices, pNumDeviceEvents, pEvents); },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->sysmanEventsListenEx(timeout, count, phDevices, pNumDeviceEvents, pEvents); });
}

ze_result_t ZE_APICALL zesDriverEventRegisterExt(
    zes_driver_handle_t hDriver,
    zes_event_type_flags_t events) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->driverEventRegister(events); });
}

ze_result_t ZE_APICALL zesDriverEventListenExt(
    zes_driver_handle_t hDriver,
    uint64_t timeout,
    uint32_t count,
    zes_device_handle_t *phDevices,
    uint32_t *pNumDeviceEvents,
    zes_event_type_flags_t *pEvents,
    zes_event_type_flags_t *pDriverEvents) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->sysmanDriverEventsListen(timeout, count, phDevices, pNumDeviceEvents, pEvents, pDriverEvents); });
}

ze_result_t ZE_APICALL zesDeviceEnumDiagnosticTestSuites(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_diag_handle_t *phDiagnostics) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::diagnosticsGet(hDevice, pCount, phDiagnostics); },
        [&]() { return L0::Sysman::SysmanDevice::diagnosticsGet(hDevice, pCount, phDiagnostics); });
}

ze_result_t ZE_APICALL zesDiagnosticsGetProperties(
    zes_diag_handle_t hDiagnostics,
    zes_diag_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Diagnostics::fromHandle(hDiagnostics)->diagnosticsGetProperties(pProperties); },
        [&]() { return L0::Sysman::Diagnostics::fromHandle(hDiagnostics)->diagnosticsGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesDiagnosticsGetTests(
    zes_diag_handle_t hDiagnostics,
    uint32_t *pCount,
    zes_diag_test_t *pTests) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Diagnostics::fromHandle(hDiagnostics)->diagnosticsGetTests(pCount, pTests); },
        [&]() { return L0::Sysman::Diagnostics::fromHandle(hDiagnostics)->diagnosticsGetTests(pCount, pTests); });
}

ze_result_t ZE_APICALL zesDiagnosticsRunTests(
    zes_diag_handle_t hDiagnostics,
    uint32_t startIndex,
    uint32_t endIndex,
    zes_diag_result_t *pResult) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Diagnostics::fromHandle(hDiagnostics)->diagnosticsRunTests(startIndex, endIndex, pResult); },
        [&]() { return L0::Sysman::Diagnostics::fromHandle(hDiagnostics)->diagnosticsRunTests(startIndex, endIndex, pResult); });
}

ze_result_t ZE_APICALL zesDeviceEnumPerformanceFactorDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_perf_handle_t *phPerf) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::performanceGet(hDevice, pCount, phPerf); },
        [&]() { return L0::Sysman::SysmanDevice::performanceGet(hDevice, pCount, phPerf); });
}

ze_result_t ZE_APICALL zesPerformanceFactorGetProperties(
    zes_perf_handle_t hPerf,
    zes_perf_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Performance::fromHandle(hPerf)->performanceGetProperties(pProperties); },
        [&]() { return L0::Sysman::Performance::fromHandle(hPerf)->performanceGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesPerformanceFactorGetConfig(
    zes_perf_handle_t hPerf,
    double *pFactor) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Performance::fromHandle(hPerf)->performanceGetConfig(pFactor); },
        [&]() { return L0::Sysman::Performance::fromHandle(hPerf)->performanceGetConfig(pFactor); });
}

ze_result_t ZE_APICALL zesPerformanceFactorSetConfig(
    zes_perf_handle_t hPerf,
    double factor) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Performance::fromHandle(hPerf)->performanceSetConfig(factor); },
        [&]() { return L0::Sysman::Performance::fromHandle(hPerf)->performanceSetConfig(factor); });
}

ze_result_t ZE_APICALL zesDeviceEccAvailable(
    zes_device_handle_t hDevice,
    ze_bool_t *pAvailable) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceEccAvailable(hDevice, pAvailable); },
        [&]() { return L0::Sysman::SysmanDevice::deviceEccAvailable(hDevice, pAvailable); });
}

ze_result_t ZE_APICALL zesDeviceEccConfigurable(
    zes_device_handle_t hDevice,
    ze_bool_t *pConfigurable) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceEccConfigurable(hDevice, pConfigurable); },
        [&]() { return L0::Sysman::SysmanDevice::deviceEccConfigurable(hDevice, pConfigurable); });
}

ze_result_t ZE_APICALL zesDeviceGetEccState(
    zes_device_handle_t hDevice,
    zes_device_ecc_properties_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceGetEccState(hDevice, pState); },
        [&]() { return L0::Sysman::SysmanDevice::deviceGetEccState(hDevice, pState); });
}

ze_result_t ZE_APICALL zesDeviceSetEccState(
    zes_device_handle_t hDevice,
    const zes_device_ecc_desc_t *newState,
    zes_device_ecc_properties_t *pState) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceSetEccState(hDevice, newState, pState); },
        [&]() { return L0::Sysman::SysmanDevice::deviceSetEccState(hDevice, newState, pState); });
}

ze_result_t ZE_APICALL zesOverclockGetDomainProperties(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_properties_t *pDomainProperties) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockGetDomainVFProperties(
    zes_overclock_handle_t hDomainHandle,
    zes_vf_property_t *pVFProperties) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockGetDomainControlProperties(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    zes_control_property_t *pControlProperties) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockGetControlCurrentValue(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    double *pValue) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockGetControlPendingValue(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    double *pValue) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockSetControlUserValue(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    double pValue,
    zes_pending_action_t *pPendingAction) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockGetControlState(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    zes_control_state_t *pControlState,
    zes_pending_action_t *pPendingAction) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockGetVFPointValues(
    zes_overclock_handle_t hDomainHandle,
    zes_vf_type_t vfType,
    zes_vf_array_type_t vfArrayType,
    uint32_t pointIndex,
    uint32_t *pointValue) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesOverclockSetVFPointValues(
    zes_overclock_handle_t hDomainHandle,
    zes_vf_type_t vfType,
    uint32_t pointIndex,
    uint32_t pointValue) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceSetOverclockWaiver(
    zes_device_handle_t hDevice) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceGetOverclockDomains(
    zes_device_handle_t hDevice,
    uint32_t *pOverclockDomains) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceGetOverclockControls(
    zes_device_handle_t hDevice,
    zes_overclock_domain_t domainType,
    uint32_t *pAvailableControls) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceResetOverclockSettings(
    zes_device_handle_t hDevice,
    ze_bool_t onShippedState) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceReadOverclockState(
    zes_device_handle_t hDevice,
    zes_overclock_mode_t *pOverclockMode,
    ze_bool_t *pWaiverSetting,
    ze_bool_t *pOverclockState,
    zes_pending_action_t *pPendingAction,
    ze_bool_t *pPendingReset) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceEnumOverclockDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_overclock_handle_t *phDomainHandle) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t ZE_APICALL zesDeviceResetExt(
    zes_device_handle_t hDevice,
    zes_reset_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::deviceResetExt(hDevice, pProperties); },
        [&]() { return L0::Sysman::SysmanDevice::deviceResetExt(hDevice, pProperties); });
}

ze_result_t ZE_APICALL zesDeviceGetHealthStatusExt(
    zes_device_handle_t hDevice,
    zes_device_health_status_ext_t *pHealth) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::getDeviceHealthStatus(hDevice, pHealth); });
}

ze_result_t ZE_APICALL zesDeviceSetHealthStatusExt(
    zes_device_handle_t hDevice,
    zes_device_health_status_ext_t health) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::setDeviceHealthStatus(hDevice, health); });
}

ze_result_t ZE_APICALL zesEngineGetActivityExt(
    zes_engine_handle_t hEngine,
    uint32_t *pCount,
    zes_engine_stats_t *pStats) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::Engine::fromHandle(hEngine)->engineGetActivityExt(pCount, pStats); },
        [&]() { return L0::Sysman::Engine::fromHandle(hEngine)->engineGetActivityExt(pCount, pStats); });
}

ze_result_t ZE_APICALL zesFabricPortGetFabricErrorCounters(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_error_counters_t *pErrors) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::FabricPort::fromHandle(hPort)->fabricPortGetErrorCounters(pErrors); },
        [&]() { return L0::Sysman::FabricPort::fromHandle(hPort)->fabricPortGetErrorCounters(pErrors); });
}

ze_result_t ZE_APICALL zesFabricPortGetMultiPortThroughput(
    zes_device_handle_t hDevice,
    uint32_t numPorts,
    zes_fabric_port_handle_t *phPort,
    zes_fabric_port_throughput_t **pThroughput) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return L0::SysmanDevice::fabricPortGetMultiPortThroughput(hDevice, numPorts, phPort, pThroughput); },
        [&]() { return L0::Sysman::SysmanDevice::fabricPortGetMultiPortThroughput(hDevice, numPorts, phPort, pThroughput); });
}

ze_result_t ZE_APICALL zesDriverEnumInfoLogsExt(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_info_log_handle_t *phInfoLogs) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->enumInfoLogs(pCount, phInfoLogs); });
}

ze_result_t ZE_APICALL zesInfoLogGetPropertiesExt(
    zes_info_log_handle_t hInfoLog,
    zes_info_log_ext_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLog::fromHandle(hInfoLog)->infoLogGetProperties(pProperties); });
}

ze_result_t ZE_APICALL zesInfoLogCreateInstanceExt(
    zes_info_log_handle_t hInfoLog,
    const char *pInstanceName,
    zes_info_log_instance_ext_desc_t *pDesc,
    zes_info_log_instance_handle_t *phInfoLogInstance) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLog::fromHandle(hInfoLog)->infoLogCreateInstance(pInstanceName, pDesc, phInfoLogInstance); });
}

ze_result_t ZE_APICALL zesInfoLogInstanceReadWithMetadataExt(
    zes_info_log_instance_handle_t hInfoLogInstance,
    uint64_t timeout,
    uint32_t *pSize,
    uint8_t *pBuffer,
    uint32_t *pRecordCount,
    zes_info_log_metadata_ext_t *pDescriptors,
    zes_info_log_read_status_ext_t *pReadStatus) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLogInstance::fromHandle(hInfoLogInstance)->readWithMetadata(timeout, pSize, pBuffer, pRecordCount, pDescriptors, pReadStatus); });
}

ze_result_t ZE_APICALL zesInfoLogInstancePeekWithMetadataExt(
    zes_info_log_instance_handle_t hInfoLogInstance,
    uint64_t timeout,
    uint32_t *pSize,
    uint8_t *pBuffer,
    uint32_t *pRecordCount,
    zes_info_log_metadata_ext_t *pDescriptors,
    zes_info_log_read_status_ext_t *pReadStatus) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLogInstance::fromHandle(hInfoLogInstance)->peekWithMetadata(timeout, pSize, pBuffer, pRecordCount, pDescriptors, pReadStatus); });
}

ze_result_t ZE_APICALL zesInfoLogInstanceDeleteExt(
    zes_info_log_instance_handle_t hInfoLogInstance) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLogInstance::fromHandle(hInfoLogInstance)->destroy(); });
}

ze_result_t ZE_APICALL zesDriverGetPciDeviceProperties(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_driver_pci_device_properties_t *pProperties) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getPciDeviceProperties(pCount, pProperties); });
}

ze_result_t ZE_APICALL zesDriverGetApiVersion(
    zes_driver_handle_t hDriver,
    zes_api_version_t *pVersion) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getApiVersion(pVersion); });
}

ze_result_t ZE_APICALL zesInfoLogDecoderContextCreateExt(
    zes_info_log_handle_t hInfoLog,
    zes_info_log_decoder_context_handle_t *phDecoderContext) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLog::fromHandle(hInfoLog)->infoLogCreateDecoderContext(phDecoderContext); });
}

ze_result_t ZE_APICALL zesInfoLogDecoderContextGetFieldInfoExt(
    zes_info_log_decoder_context_handle_t hDecoderContext,
    uint32_t *pCount,
    zes_info_log_decodable_field_info_ext_t *pFieldInfos) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLogDecoderContext::fromHandle(hDecoderContext)->getFieldInfo(pCount, pFieldInfos); });
}

ze_result_t ZE_APICALL zesInfoLogDecoderContextDecodeStartExt(
    zes_info_log_decoder_context_handle_t hDecoderContext,
    uint32_t size,
    const uint8_t *pBuffer,
    uint32_t recordCount,
    const zes_info_log_metadata_ext_t *pDescriptors) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLogDecoderContext::fromHandle(hDecoderContext)->decodeStart(size, pBuffer, recordCount, pDescriptors); });
}

ze_result_t ZE_APICALL zesInfoLogDecoderContextReadFieldExt(
    zes_info_log_decoder_context_handle_t hDecoderContext,
    uint32_t fieldId,
    uint32_t recordId,
    void *pOutBuffer,
    size_t bufferLen,
    size_t *pBytesCopied) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLogDecoderContext::fromHandle(hDecoderContext)->readField(fieldId, recordId, pOutBuffer, bufferLen, pBytesCopied); });
}

ze_result_t ZE_APICALL zesInfoLogDecoderContextDecodeStopExt(
    zes_info_log_decoder_context_handle_t hDecoderContext) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLogDecoderContext::fromHandle(hDecoderContext)->decodeStop(); });
}

ze_result_t ZE_APICALL zesInfoLogDecoderContextDeleteExt(
    zes_info_log_handle_t hInfoLog,
    zes_info_log_decoder_context_handle_t hDecoderContext) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::InfoLog::fromHandle(hInfoLog)->infoLogDeleteDecoderContext(hDecoderContext); });
}

ze_result_t ZE_APICALL zesMemoryBandwidthSampleGet(
    zes_mem_handle_t hMemory,
    size_t sampleSize,
    void *pSample) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Memory::fromHandle(hMemory)->memoryGetBandwidthSample(sampleSize, pSample); });
}

ze_result_t ZE_APICALL zesMemoryBandwidthSampleCalculate(
    zes_mem_handle_t hMemory,
    size_t sampleSize,
    const void *pSampleStart,
    const void *pSampleEnd,
    zes_mem_bandwidth_sample_result_t *pBandwidth) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::Memory::fromHandle(hMemory)->memoryCalculateBandwidthFromSamples(sampleSize, pSampleStart, pSampleEnd, pBandwidth); });
}

ze_result_t ZE_APICALL zesDeviceGetPowerEventReasonExt(
    zes_device_handle_t hDevice,
    zes_device_power_event_reason_ext_t *pReason) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::getPowerEventReasonExt(hDevice, pReason); });
}

ze_result_t ZE_APICALL zesDeviceGetMemoryPageOfflineStateExt(
    zes_device_handle_t hDevice,
    uint64_t *pCount,
    zes_device_page_info_ext_t *pPageInfo) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::memoryGetPageOfflineStateExt(hDevice, pCount, pPageInfo); });
}

ze_result_t ZE_APICALL zesDeviceRasGetCperOnQueryExt(
    zes_device_handle_t hDevice,
    ze_bool_t *pEnabled) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::rasGetCperOnQueryExt(hDevice, pEnabled); });
}

ze_result_t ZE_APICALL zesDeviceRasSetCperOnQueryExt(
    zes_device_handle_t hDevice,
    ze_bool_t enable) {
    return L0::Sysman::dispatchSysmanApi(
        [&]() { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; },
        [&]() { return L0::Sysman::SysmanDevice::rasSetCperOnQueryExt(hDevice, enable); });
}

} // namespace L0

extern "C" {
ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetProperties(
    zes_device_handle_t hDevice,
    zes_device_properties_t *pProperties) {
    return L0::zesDeviceGetProperties(
        hDevice,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetState(
    zes_device_handle_t hDevice,
    zes_device_state_t *pState) {
    return L0::zesDeviceGetState(
        hDevice,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceReset(
    zes_device_handle_t hDevice,
    ze_bool_t force) {
    return L0::zesDeviceReset(
        hDevice,
        force);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceProcessesGetState(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_process_state_t *pProcesses) {
    return L0::zesDeviceProcessesGetState(
        hDevice,
        pCount,
        pProcesses);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDevicePciGetProperties(
    zes_device_handle_t hDevice,
    zes_pci_properties_t *pProperties) {
    return L0::zesDevicePciGetProperties(
        hDevice,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDevicePciGetState(
    zes_device_handle_t hDevice,
    zes_pci_state_t *pState) {
    return L0::zesDevicePciGetState(
        hDevice,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDevicePciGetBars(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_pci_bar_properties_t *pProperties) {
    return L0::zesDevicePciGetBars(
        hDevice,
        pCount,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDevicePciGetStats(
    zes_device_handle_t hDevice,
    zes_pci_stats_t *pStats) {
    return L0::zesDevicePciGetStats(
        hDevice,
        pStats);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDevicePciLinkSpeedUpdateExt(
    zes_device_handle_t hDevice,
    ze_bool_t shouldDowngrade,
    zes_device_action_t *pendingAction) {
    return L0::zesDevicePciLinkSpeedUpdateExt(hDevice, shouldDowngrade, pendingAction);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumDiagnosticTestSuites(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_diag_handle_t *phDiagnostics) {
    return L0::zesDeviceEnumDiagnosticTestSuites(
        hDevice,
        pCount,
        phDiagnostics);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDiagnosticsGetProperties(
    zes_diag_handle_t hDiagnostics,
    zes_diag_properties_t *pProperties) {
    return L0::zesDiagnosticsGetProperties(
        hDiagnostics,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDiagnosticsGetTests(
    zes_diag_handle_t hDiagnostics,
    uint32_t *pCount,
    zes_diag_test_t *pTests) {
    return L0::zesDiagnosticsGetTests(
        hDiagnostics,
        pCount,
        pTests);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDiagnosticsRunTests(
    zes_diag_handle_t hDiagnostics,
    uint32_t startIndex,
    uint32_t endIndex,
    zes_diag_result_t *pResult) {
    return L0::zesDiagnosticsRunTests(
        hDiagnostics,
        startIndex,
        endIndex,
        pResult);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEccAvailable(
    zes_device_handle_t hDevice,
    ze_bool_t *pAvailable) {
    return L0::zesDeviceEccAvailable(
        hDevice,
        pAvailable);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEccConfigurable(
    zes_device_handle_t hDevice,
    ze_bool_t *pConfigurable) {
    return L0::zesDeviceEccConfigurable(
        hDevice,
        pConfigurable);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetEccState(
    zes_device_handle_t hDevice,
    zes_device_ecc_properties_t *pState) {
    return L0::zesDeviceGetEccState(
        hDevice,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceSetEccState(
    zes_device_handle_t hDevice,
    const zes_device_ecc_desc_t *newState,
    zes_device_ecc_properties_t *pState) {
    return L0::zesDeviceSetEccState(
        hDevice,
        newState,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumEngineGroups(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_engine_handle_t *phEngine) {
    return L0::zesDeviceEnumEngineGroups(
        hDevice,
        pCount,
        phEngine);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesEngineGetProperties(
    zes_engine_handle_t hEngine,
    zes_engine_properties_t *pProperties) {
    return L0::zesEngineGetProperties(
        hEngine,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesEngineGetActivity(
    zes_engine_handle_t hEngine,
    zes_engine_stats_t *pStats) {
    return L0::zesEngineGetActivity(
        hEngine,
        pStats);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEventRegister(
    zes_device_handle_t hDevice,
    zes_event_type_flags_t events) {
    return L0::zesDeviceEventRegister(
        hDevice,
        events);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverEventListen(
    ze_driver_handle_t hDriver,
    uint32_t timeout,
    uint32_t count,
    zes_device_handle_t *phDevices,
    uint32_t *pNumDeviceEvents,
    zes_event_type_flags_t *pEvents) {
    return L0::zesDriverEventListen(
        hDriver,
        timeout,
        count,
        phDevices,
        pNumDeviceEvents,
        pEvents);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverEventListenEx(
    ze_driver_handle_t hDriver,
    uint64_t timeout,
    uint32_t count,
    zes_device_handle_t *phDevices,
    uint32_t *pNumDeviceEvents,
    zes_event_type_flags_t *pEvents) {
    return L0::zesDriverEventListenEx(
        hDriver,
        timeout,
        count,
        phDevices,
        pNumDeviceEvents,
        pEvents);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverEventRegisterExt(
    zes_driver_handle_t hDriver,
    zes_event_type_flags_t events) {
    return L0::zesDriverEventRegisterExt(
        hDriver,
        events);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverEventListenExt(
    zes_driver_handle_t hDriver,
    uint64_t timeout,
    uint32_t count,
    zes_device_handle_t *phDevices,
    uint32_t *pNumDeviceEvents,
    zes_event_type_flags_t *pEvents,
    zes_event_type_flags_t *pDriverEvents) {
    return L0::zesDriverEventListenExt(
        hDriver,
        timeout,
        count,
        phDevices,
        pNumDeviceEvents,
        pEvents,
        pDriverEvents);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumFabricPorts(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_fabric_port_handle_t *phPort) {
    return L0::zesDeviceEnumFabricPorts(
        hDevice,
        pCount,
        phPort);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortGetProperties(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_properties_t *pProperties) {
    return L0::zesFabricPortGetProperties(
        hPort,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortGetLinkType(
    zes_fabric_port_handle_t hPort,
    zes_fabric_link_type_t *pLinkType) {
    return L0::zesFabricPortGetLinkType(
        hPort,
        pLinkType);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortGetConfig(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_config_t *pConfig) {
    return L0::zesFabricPortGetConfig(
        hPort,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortSetConfig(
    zes_fabric_port_handle_t hPort,
    const zes_fabric_port_config_t *pConfig) {
    return L0::zesFabricPortSetConfig(
        hPort,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortGetState(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_state_t *pState) {
    return L0::zesFabricPortGetState(
        hPort,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortGetThroughput(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_throughput_t *pThroughput) {
    return L0::zesFabricPortGetThroughput(
        hPort,
        pThroughput);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumFans(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_fan_handle_t *phFan) {
    return L0::zesDeviceEnumFans(
        hDevice,
        pCount,
        phFan);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFanGetProperties(
    zes_fan_handle_t hFan,
    zes_fan_properties_t *pProperties) {
    return L0::zesFanGetProperties(
        hFan,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFanGetConfig(
    zes_fan_handle_t hFan,
    zes_fan_config_t *pConfig) {
    return L0::zesFanGetConfig(
        hFan,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFanSetDefaultMode(
    zes_fan_handle_t hFan) {
    return L0::zesFanSetDefaultMode(
        hFan);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFanSetFixedSpeedMode(
    zes_fan_handle_t hFan,
    const zes_fan_speed_t *speed) {
    return L0::zesFanSetFixedSpeedMode(
        hFan,
        speed);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFanSetSpeedTableMode(
    zes_fan_handle_t hFan,
    const zes_fan_speed_table_t *speedTable) {
    return L0::zesFanSetSpeedTableMode(
        hFan,
        speedTable);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFanGetState(
    zes_fan_handle_t hFan,
    zes_fan_speed_units_t units,
    int32_t *pSpeed) {
    return L0::zesFanGetState(
        hFan,
        units,
        pSpeed);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumFirmwares(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_firmware_handle_t *phFirmware) {
    return L0::zesDeviceEnumFirmwares(
        hDevice,
        pCount,
        phFirmware);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFirmwareGetProperties(
    zes_firmware_handle_t hFirmware,
    zes_firmware_properties_t *pProperties) {
    return L0::zesFirmwareGetProperties(
        hFirmware,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFirmwareFlash(
    zes_firmware_handle_t hFirmware,
    void *pImage,
    uint32_t size) {
    return L0::zesFirmwareFlash(
        hFirmware,
        pImage,
        size);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFirmwareGetFlashProgress(
    zes_firmware_handle_t hFirmware,
    uint32_t *pCompletionPercent) {
    return L0::zesFirmwareGetFlashProgress(
        hFirmware,
        pCompletionPercent);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumActiveVFExp(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_vf_handle_t *phVFhandle) {
    return L0::zesDeviceEnumActiveVFExp(hDevice, pCount, phVFhandle);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementGetVFPropertiesExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_exp_properties_t *pProperties) {
    return L0::zesVFManagementGetVFPropertiesExp(hVFhandle, pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementGetVFMemoryUtilizationExp(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_mem_exp_t *pMemUtil) {
    return L0::zesVFManagementGetVFMemoryUtilizationExp(hVFhandle, pCount, pMemUtil);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementGetVFEngineUtilizationExp(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_engine_exp_t *pEngineUtil) {
    return L0::zesVFManagementGetVFEngineUtilizationExp(hVFhandle, pCount, pEngineUtil);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumEnabledVFExp(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_vf_handle_t *phVFhandle) {
    return L0::zesDeviceEnumEnabledVFExp(hDevice, pCount, phVFhandle);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementGetVFCapabilitiesExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_exp_capabilities_t *pCapability) {
    return L0::zesVFManagementGetVFCapabilitiesExp(hVFhandle, pCapability);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementGetVFMemoryUtilizationExp2(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_mem_exp2_t *pMemUtil) {
    return L0::zesVFManagementGetVFMemoryUtilizationExp2(hVFhandle, pCount, pMemUtil);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementGetVFEngineUtilizationExp2(
    zes_vf_handle_t hVFhandle,
    uint32_t *pCount,
    zes_vf_util_engine_exp2_t *pEngineUtil) {
    return L0::zesVFManagementGetVFEngineUtilizationExp2(hVFhandle, pCount, pEngineUtil);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementGetVFCapabilitiesExp2(
    zes_vf_handle_t hVFhandle,
    zes_vf_exp2_capabilities_t *pCapability) {
    return L0::zesVFManagementGetVFCapabilitiesExp2(hVFhandle, pCapability);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementSetVFTelemetryModeExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_info_util_exp_flags_t flags,
    ze_bool_t enable) {
    return L0::zesVFManagementSetVFTelemetryModeExp(hVFhandle, flags, enable);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesVFManagementSetVFTelemetrySamplingIntervalExp(
    zes_vf_handle_t hVFhandle,
    zes_vf_info_util_exp_flags_t flag,
    uint64_t samplingInterval) {
    return L0::zesVFManagementSetVFTelemetrySamplingIntervalExp(hVFhandle, flag, samplingInterval);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFirmwareGetSecurityVersionExp(
    zes_firmware_handle_t hFirmware,
    char *pVersion) {
    return L0::zesFirmwareGetSecurityVersionExp(hFirmware, pVersion);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFirmwareSetSecurityVersionExp(
    zes_firmware_handle_t hFirmware) {
    return L0::zesFirmwareSetSecurityVersionExp(hFirmware);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetSubDevicePropertiesExp(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_subdevice_exp_properties_t *pSubdeviceProps) {
    return L0::zesDeviceGetSubDevicePropertiesExp(hDevice, pCount, pSubdeviceProps);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverGetDeviceByUuidExp(
    zes_driver_handle_t hDriver,
    zes_uuid_t uuid,
    zes_device_handle_t *phDevice,
    ze_bool_t *onSubdevice,
    uint32_t *subdeviceId) {
    return L0::zesDriverGetDeviceByUuidExp(hDriver, uuid, phDevice, onSubdevice, subdeviceId);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFirmwareGetConsoleLogs(
    zes_firmware_handle_t hFirmware,
    size_t *pSize,
    char *pFirmwareLog) {
    return L0::zesFirmwareGetConsoleLogs(hFirmware, pSize, pFirmwareLog);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumFrequencyDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_freq_handle_t *phFrequency) {
    return L0::zesDeviceEnumFrequencyDomains(
        hDevice,
        pCount,
        phFrequency);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyGetProperties(
    zes_freq_handle_t hFrequency,
    zes_freq_properties_t *pProperties) {
    return L0::zesFrequencyGetProperties(
        hFrequency,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyGetAvailableClocks(
    zes_freq_handle_t hFrequency,
    uint32_t *pCount,
    double *phFrequency) {
    return L0::zesFrequencyGetAvailableClocks(
        hFrequency,
        pCount,
        phFrequency);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyGetRange(
    zes_freq_handle_t hFrequency,
    zes_freq_range_t *pLimits) {
    return L0::zesFrequencyGetRange(
        hFrequency,
        pLimits);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencySetRange(
    zes_freq_handle_t hFrequency,
    const zes_freq_range_t *pLimits) {
    return L0::zesFrequencySetRange(
        hFrequency,
        pLimits);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyGetState(
    zes_freq_handle_t hFrequency,
    zes_freq_state_t *pState) {
    return L0::zesFrequencyGetState(
        hFrequency,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyGetThrottleTime(
    zes_freq_handle_t hFrequency,
    zes_freq_throttle_time_t *pThrottleTime) {
    return L0::zesFrequencyGetThrottleTime(
        hFrequency,
        pThrottleTime);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcGetCapabilities(
    zes_freq_handle_t hFrequency,
    zes_oc_capabilities_t *pOcCapabilities) {
    return L0::zesFrequencyOcGetCapabilities(
        hFrequency,
        pOcCapabilities);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcGetFrequencyTarget(
    zes_freq_handle_t hFrequency,
    double *pCurrentOcFrequency) {
    return L0::zesFrequencyOcGetFrequencyTarget(
        hFrequency,
        pCurrentOcFrequency);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcSetFrequencyTarget(
    zes_freq_handle_t hFrequency,
    double currentOcFrequency) {
    return L0::zesFrequencyOcSetFrequencyTarget(
        hFrequency,
        currentOcFrequency);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcGetVoltageTarget(
    zes_freq_handle_t hFrequency,
    double *pCurrentVoltageTarget,
    double *pCurrentVoltageOffset) {
    return L0::zesFrequencyOcGetVoltageTarget(
        hFrequency,
        pCurrentVoltageTarget,
        pCurrentVoltageOffset);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcSetVoltageTarget(
    zes_freq_handle_t hFrequency,
    double currentVoltageTarget,
    double currentVoltageOffset) {
    return L0::zesFrequencyOcSetVoltageTarget(
        hFrequency,
        currentVoltageTarget,
        currentVoltageOffset);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcSetMode(
    zes_freq_handle_t hFrequency,
    zes_oc_mode_t currentOcMode) {
    return L0::zesFrequencyOcSetMode(
        hFrequency,
        currentOcMode);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcGetMode(
    zes_freq_handle_t hFrequency,
    zes_oc_mode_t *pCurrentOcMode) {
    return L0::zesFrequencyOcGetMode(
        hFrequency,
        pCurrentOcMode);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcGetIccMax(
    zes_freq_handle_t hFrequency,
    double *pOcIccMax) {
    return L0::zesFrequencyOcGetIccMax(
        hFrequency,
        pOcIccMax);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcSetIccMax(
    zes_freq_handle_t hFrequency,
    double ocIccMax) {
    return L0::zesFrequencyOcSetIccMax(
        hFrequency,
        ocIccMax);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcGetTjMax(
    zes_freq_handle_t hFrequency,
    double *pOcTjMax) {
    return L0::zesFrequencyOcGetTjMax(
        hFrequency,
        pOcTjMax);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFrequencyOcSetTjMax(
    zes_freq_handle_t hFrequency,
    double ocTjMax) {
    return L0::zesFrequencyOcSetTjMax(
        hFrequency,
        ocTjMax);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumLeds(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_led_handle_t *phLed) {
    return L0::zesDeviceEnumLeds(
        hDevice,
        pCount,
        phLed);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesLedGetProperties(
    zes_led_handle_t hLed,
    zes_led_properties_t *pProperties) {
    return L0::zesLedGetProperties(
        hLed,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesLedGetState(
    zes_led_handle_t hLed,
    zes_led_state_t *pState) {
    return L0::zesLedGetState(
        hLed,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesLedSetState(
    zes_led_handle_t hLed,
    ze_bool_t enable) {
    return L0::zesLedSetState(
        hLed,
        enable);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesLedSetColor(
    zes_led_handle_t hLed,
    const zes_led_color_t *pColor) {
    return L0::zesLedSetColor(
        hLed,
        pColor);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumMemoryModules(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_mem_handle_t *phMemory) {
    return L0::zesDeviceEnumMemoryModules(
        hDevice,
        pCount,
        phMemory);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesMemoryGetProperties(
    zes_mem_handle_t hMemory,
    zes_mem_properties_t *pProperties) {
    return L0::zesMemoryGetProperties(
        hMemory,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesMemoryGetState(
    zes_mem_handle_t hMemory,
    zes_mem_state_t *pState) {
    return L0::zesMemoryGetState(
        hMemory,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesMemoryGetBandwidth(
    zes_mem_handle_t hMemory,
    zes_mem_bandwidth_t *pBandwidth) {
    return L0::zesMemoryGetBandwidth(
        hMemory,
        pBandwidth);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumPerformanceFactorDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_perf_handle_t *phPerf) {
    return L0::zesDeviceEnumPerformanceFactorDomains(
        hDevice,
        pCount,
        phPerf);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPerformanceFactorGetProperties(
    zes_perf_handle_t hPerf,
    zes_perf_properties_t *pProperties) {
    return L0::zesPerformanceFactorGetProperties(
        hPerf,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPerformanceFactorGetConfig(
    zes_perf_handle_t hPerf,
    double *pFactor) {
    return L0::zesPerformanceFactorGetConfig(
        hPerf,
        pFactor);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPerformanceFactorSetConfig(
    zes_perf_handle_t hPerf,
    double factor) {
    return L0::zesPerformanceFactorSetConfig(
        hPerf,
        factor);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumPowerDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_pwr_handle_t *phPower) {
    return L0::zesDeviceEnumPowerDomains(
        hDevice,
        pCount,
        phPower);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetCardPowerDomain(
    zes_device_handle_t hDevice,
    zes_pwr_handle_t *phPower) {
    return L0::zesDeviceGetCardPowerDomain(
        hDevice,
        phPower);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerGetProperties(
    zes_pwr_handle_t hPower,
    zes_power_properties_t *pProperties) {
    return L0::zesPowerGetProperties(
        hPower,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerGetEnergyCounter(
    zes_pwr_handle_t hPower,
    zes_power_energy_counter_t *pEnergy) {
    return L0::zesPowerGetEnergyCounter(
        hPower,
        pEnergy);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerGetLimits(
    zes_pwr_handle_t hPower,
    zes_power_sustained_limit_t *pSustained,
    zes_power_burst_limit_t *pBurst,
    zes_power_peak_limit_t *pPeak) {
    return L0::zesPowerGetLimits(
        hPower,
        pSustained,
        pBurst,
        pPeak);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerSetLimits(
    zes_pwr_handle_t hPower,
    const zes_power_sustained_limit_t *pSustained,
    const zes_power_burst_limit_t *pBurst,
    const zes_power_peak_limit_t *pPeak) {
    return L0::zesPowerSetLimits(
        hPower,
        pSustained,
        pBurst,
        pPeak);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerGetLimitsExt(
    zes_pwr_handle_t hPower,
    uint32_t *pCount,
    zes_power_limit_ext_desc_t *pSustained) {
    return L0::zesPowerGetLimitsExt(
        hPower,
        pCount,
        pSustained);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerSetLimitsExt(
    zes_pwr_handle_t hPower,
    uint32_t *pCount,
    zes_power_limit_ext_desc_t *pSustained) {
    return L0::zesPowerSetLimitsExt(
        hPower,
        pCount,
        pSustained);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerGetLimitsExt2(
    zes_pwr_handle_t hPower,
    uint32_t *pLimit) {
    return L0::zesPowerGetLimitsExt2(
        hPower,
        pLimit);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerSetLimitsExt2(
    zes_pwr_handle_t hPower,
    const uint32_t limit) {
    return L0::zesPowerSetLimitsExt2(
        hPower,
        limit);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerGetEnergyThreshold(
    zes_pwr_handle_t hPower,
    zes_energy_threshold_t *pThreshold) {
    return L0::zesPowerGetEnergyThreshold(
        hPower,
        pThreshold);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerSetEnergyThreshold(
    zes_pwr_handle_t hPower,
    double threshold) {
    return L0::zesPowerSetEnergyThreshold(
        hPower,
        threshold);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPowerGetUsage(
    zes_pwr_handle_t hPower,
    uint32_t *pInstantPower,
    uint32_t *pAveragePower) {
    return L0::zesPowerGetUsage(
        hPower,
        pInstantPower,
        pAveragePower);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumPsus(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_psu_handle_t *phPsu) {
    return L0::zesDeviceEnumPsus(
        hDevice,
        pCount,
        phPsu);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPsuGetProperties(
    zes_psu_handle_t hPsu,
    zes_psu_properties_t *pProperties) {
    return L0::zesPsuGetProperties(
        hPsu,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesPsuGetState(
    zes_psu_handle_t hPsu,
    zes_psu_state_t *pState) {
    return L0::zesPsuGetState(
        hPsu,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumRasErrorSets(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_ras_handle_t *phRas) {
    return L0::zesDeviceEnumRasErrorSets(
        hDevice,
        pCount,
        phRas);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasGetProperties(
    zes_ras_handle_t hRas,
    zes_ras_properties_t *pProperties) {
    return L0::zesRasGetProperties(
        hRas,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasGetConfig(
    zes_ras_handle_t hRas,
    zes_ras_config_t *pConfig) {
    return L0::zesRasGetConfig(
        hRas,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasSetConfig(
    zes_ras_handle_t hRas,
    const zes_ras_config_t *pConfig) {
    return L0::zesRasSetConfig(
        hRas,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasGetState(
    zes_ras_handle_t hRas,
    ze_bool_t clear,
    zes_ras_state_t *pState) {
    return L0::zesRasGetState(
        hRas,
        clear,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasGetStateExp(
    zes_ras_handle_t hRas,
    uint32_t *pCount,
    zes_ras_state_exp_t *pState) {
    return L0::zesRasGetStateExp(
        hRas,
        pCount,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasClearStateExp(
    zes_ras_handle_t hRas,
    zes_ras_error_category_exp_t category) {
    return L0::zesRasClearStateExp(
        hRas,
        category);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasGetSupportedCategoriesExp(
    zes_ras_handle_t hRas,
    uint32_t *pCount,
    zes_ras_error_category_exp_t *pCategories) {
    return L0::zesRasGetSupportedCategoriesExp(
        hRas,
        pCount,
        pCategories);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasGetStateExp2(
    zes_ras_handle_t hRas,
    const uint32_t count,
    const zes_ras_error_category_exp_t *pCategories,
    zes_ras_state_exp2_t *pState) {
    return L0::zesRasGetStateExp2(
        hRas,
        count,
        pCategories,
        pState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasGetConfigExp(
    zes_ras_handle_t hRas,
    const uint32_t count,
    zes_ras_config_exp_t *pConfig) {
    return L0::zesRasGetConfigExp(
        hRas,
        count,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesRasSetConfigExp(
    zes_ras_handle_t hRas,
    const uint32_t count,
    const zes_ras_config_exp_t *pConfig) {
    return L0::zesRasSetConfigExp(
        hRas,
        count,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumSchedulers(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_sched_handle_t *phScheduler) {
    return L0::zesDeviceEnumSchedulers(
        hDevice,
        pCount,
        phScheduler);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerGetProperties(
    zes_sched_handle_t hScheduler,
    zes_sched_properties_t *pProperties) {
    return L0::zesSchedulerGetProperties(
        hScheduler,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerGetCurrentMode(
    zes_sched_handle_t hScheduler,
    zes_sched_mode_t *pMode) {
    return L0::zesSchedulerGetCurrentMode(
        hScheduler,
        pMode);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerGetTimeoutModeProperties(
    zes_sched_handle_t hScheduler,
    ze_bool_t getDefaults,
    zes_sched_timeout_properties_t *pConfig) {
    return L0::zesSchedulerGetTimeoutModeProperties(
        hScheduler,
        getDefaults,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerGetTimesliceModeProperties(
    zes_sched_handle_t hScheduler,
    ze_bool_t getDefaults,
    zes_sched_timeslice_properties_t *pConfig) {
    return L0::zesSchedulerGetTimesliceModeProperties(
        hScheduler,
        getDefaults,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerSetTimeoutMode(
    zes_sched_handle_t hScheduler,
    zes_sched_timeout_properties_t *pProperties,
    ze_bool_t *pNeedReload) {
    return L0::zesSchedulerSetTimeoutMode(
        hScheduler,
        pProperties,
        pNeedReload);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerSetTimesliceMode(
    zes_sched_handle_t hScheduler,
    zes_sched_timeslice_properties_t *pProperties,
    ze_bool_t *pNeedReload) {
    return L0::zesSchedulerSetTimesliceMode(
        hScheduler,
        pProperties,
        pNeedReload);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerSetExclusiveMode(
    zes_sched_handle_t hScheduler,
    ze_bool_t *pNeedReload) {
    return L0::zesSchedulerSetExclusiveMode(
        hScheduler,
        pNeedReload);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesSchedulerSetComputeUnitDebugMode(
    zes_sched_handle_t hScheduler,
    ze_bool_t *pNeedReload) {
    return L0::zesSchedulerSetComputeUnitDebugMode(
        hScheduler,
        pNeedReload);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumStandbyDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_standby_handle_t *phStandby) {
    return L0::zesDeviceEnumStandbyDomains(
        hDevice,
        pCount,
        phStandby);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesStandbyGetProperties(
    zes_standby_handle_t hStandby,
    zes_standby_properties_t *pProperties) {
    return L0::zesStandbyGetProperties(
        hStandby,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesStandbyGetMode(
    zes_standby_handle_t hStandby,
    zes_standby_promo_mode_t *pMode) {
    return L0::zesStandbyGetMode(
        hStandby,
        pMode);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesStandbySetMode(
    zes_standby_handle_t hStandby,
    zes_standby_promo_mode_t mode) {
    return L0::zesStandbySetMode(
        hStandby,
        mode);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumTemperatureSensors(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_temp_handle_t *phTemperature) {
    return L0::zesDeviceEnumTemperatureSensors(
        hDevice,
        pCount,
        phTemperature);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesTemperatureGetProperties(
    zes_temp_handle_t hTemperature,
    zes_temp_properties_t *pProperties) {
    return L0::zesTemperatureGetProperties(
        hTemperature,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesTemperatureGetConfig(
    zes_temp_handle_t hTemperature,
    zes_temp_config_t *pConfig) {
    return L0::zesTemperatureGetConfig(
        hTemperature,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesTemperatureSetConfig(
    zes_temp_handle_t hTemperature,
    const zes_temp_config_t *pConfig) {
    return L0::zesTemperatureSetConfig(
        hTemperature,
        pConfig);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesTemperatureGetState(
    zes_temp_handle_t hTemperature,
    double *pTemperature) {
    return L0::zesTemperatureGetState(
        hTemperature,
        pTemperature);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockGetDomainProperties(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_properties_t *pDomainProperties) {
    return L0::zesOverclockGetDomainProperties(
        hDomainHandle,
        pDomainProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockGetDomainVFProperties(
    zes_overclock_handle_t hDomainHandle,
    zes_vf_property_t *pVFProperties) {
    return L0::zesOverclockGetDomainVFProperties(
        hDomainHandle,
        pVFProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockGetDomainControlProperties(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    zes_control_property_t *pControlProperties) {
    return L0::zesOverclockGetDomainControlProperties(
        hDomainHandle,
        domainControl,
        pControlProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockGetControlCurrentValue(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    double *pValue) {
    return L0::zesOverclockGetControlCurrentValue(
        hDomainHandle,
        domainControl,
        pValue);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockGetControlPendingValue(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    double *pValue) {
    return L0::zesOverclockGetControlPendingValue(
        hDomainHandle,
        domainControl,
        pValue);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockSetControlUserValue(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    double pValue,
    zes_pending_action_t *pPendingAction) {
    return L0::zesOverclockSetControlUserValue(
        hDomainHandle,
        domainControl,
        pValue,
        pPendingAction);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockGetControlState(
    zes_overclock_handle_t hDomainHandle,
    zes_overclock_control_t domainControl,
    zes_control_state_t *pControlState,
    zes_pending_action_t *pPendingAction) {
    return L0::zesOverclockGetControlState(
        hDomainHandle,
        domainControl,
        pControlState,
        pPendingAction);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockGetVFPointValues(
    zes_overclock_handle_t hDomainHandle,
    zes_vf_type_t vfType,
    zes_vf_array_type_t vfArrayType,
    uint32_t pointIndex,
    uint32_t *pointValue) {
    return L0::zesOverclockGetVFPointValues(
        hDomainHandle,
        vfType,
        vfArrayType,
        pointIndex,
        pointValue);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesOverclockSetVFPointValues(
    zes_overclock_handle_t hDomainHandle,
    zes_vf_type_t vfType,
    uint32_t pointIndex,
    uint32_t pointValue) {
    return L0::zesOverclockSetVFPointValues(
        hDomainHandle,
        vfType,
        pointIndex,
        pointValue);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInit(
    zes_init_flags_t flags) {
    return L0::zesInit(
        flags);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGet(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_device_handle_t *phDevices) {
    return L0::zesDeviceGet(
        hDriver,
        pCount,
        phDevices);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverGet(
    uint32_t *pCount,
    zes_driver_handle_t *phDrivers) {
    return L0::zesDriverGet(
        pCount,
        phDrivers);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverGetExtensionProperties(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_driver_extension_properties_t *pExtensionProperties) {
    return L0::zesDriverGetExtensionProperties(
        hDriver,
        pCount,
        pExtensionProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL
zesDriverGetExtensionFunctionAddress(
    zes_driver_handle_t hDriver,
    const char *name,
    void **ppFunctionAddress) {
    return L0::zesDriverGetExtensionFunctionAddress(
        hDriver,
        name,
        ppFunctionAddress);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverGetProperties(
    zes_driver_handle_t hDriver,
    zes_driver_properties_t *pDriverProperties) {
    return L0::zesDriverGetProperties(
        hDriver,
        pDriverProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceSetOverclockWaiver(
    zes_device_handle_t hDevice) {
    return L0::zesDeviceSetOverclockWaiver(
        hDevice);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetOverclockDomains(
    zes_device_handle_t hDevice,
    uint32_t *pOverclockDomains) {
    return L0::zesDeviceGetOverclockDomains(
        hDevice,
        pOverclockDomains);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetOverclockControls(
    zes_device_handle_t hDevice,
    zes_overclock_domain_t domainType,
    uint32_t *pAvailableControls) {
    return L0::zesDeviceGetOverclockControls(
        hDevice,
        domainType,
        pAvailableControls);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceResetOverclockSettings(
    zes_device_handle_t hDevice,
    ze_bool_t onShippedState) {
    return L0::zesDeviceResetOverclockSettings(
        hDevice,
        onShippedState);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceReadOverclockState(
    zes_device_handle_t hDevice,
    zes_overclock_mode_t *pOverclockMode,
    ze_bool_t *pWaiverSetting,
    ze_bool_t *pOverclockState,
    zes_pending_action_t *pPendingAction,
    ze_bool_t *pPendingReset) {
    return L0::zesDeviceReadOverclockState(
        hDevice,
        pOverclockMode,
        pWaiverSetting,
        pOverclockState,
        pPendingAction,
        pPendingReset);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceEnumOverclockDomains(
    zes_device_handle_t hDevice,
    uint32_t *pCount,
    zes_overclock_handle_t *phDomainHandle) {
    return L0::zesDeviceEnumOverclockDomains(
        hDevice,
        pCount,
        phDomainHandle);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceResetExt(
    zes_device_handle_t hDevice,
    zes_reset_properties_t *pProperties) {
    return L0::zesDeviceResetExt(
        hDevice,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetHealthStatusExt(
    zes_device_handle_t hDevice,
    zes_device_health_status_ext_t *pHealth) {
    return L0::zesDeviceGetHealthStatusExt(
        hDevice,
        pHealth);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceSetHealthStatusExt(
    zes_device_handle_t hDevice,
    zes_device_health_status_ext_t health) {
    return L0::zesDeviceSetHealthStatusExt(
        hDevice,
        health);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesEngineGetActivityExt(
    zes_engine_handle_t hEngine,
    uint32_t *pCount,
    zes_engine_stats_t *pStats) {
    return L0::zesEngineGetActivityExt(
        hEngine,
        pCount,
        pStats);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortGetFabricErrorCounters(
    zes_fabric_port_handle_t hPort,
    zes_fabric_port_error_counters_t *pErrors) {
    return L0::zesFabricPortGetFabricErrorCounters(
        hPort,
        pErrors);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesFabricPortGetMultiPortThroughput(
    zes_device_handle_t hDevice,
    uint32_t numPorts,
    zes_fabric_port_handle_t *phPort,
    zes_fabric_port_throughput_t **pThroughput) {
    return L0::zesFabricPortGetMultiPortThroughput(
        hDevice,
        numPorts,
        phPort,
        pThroughput);
}
ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverEnumInfoLogsExt(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_info_log_handle_t *phInfoLogs) {
    return L0::zesDriverEnumInfoLogsExt(
        hDriver,
        pCount,
        phInfoLogs);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogGetPropertiesExt(
    zes_info_log_handle_t hInfoLog,
    zes_info_log_ext_properties_t *pProperties) {
    return L0::zesInfoLogGetPropertiesExt(
        hInfoLog,
        pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogCreateInstanceExt(
    zes_info_log_handle_t hInfoLog,
    const char *pInstanceName,
    zes_info_log_instance_ext_desc_t *pDesc,
    zes_info_log_instance_handle_t *phInfoLogInstance) {
    return L0::zesInfoLogCreateInstanceExt(
        hInfoLog,
        pInstanceName,
        pDesc,
        phInfoLogInstance);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogInstanceReadWithMetadataExt(
    zes_info_log_instance_handle_t hInfoLogInstance,
    uint64_t timeout,
    uint32_t *pSize,
    uint8_t *pBuffer,
    uint32_t *pRecordCount,
    zes_info_log_metadata_ext_t *pDescriptors,
    zes_info_log_read_status_ext_t *pReadStatus) {
    return L0::zesInfoLogInstanceReadWithMetadataExt(
        hInfoLogInstance,
        timeout,
        pSize,
        pBuffer,
        pRecordCount,
        pDescriptors,
        pReadStatus);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogInstancePeekWithMetadataExt(
    zes_info_log_instance_handle_t hInfoLogInstance,
    uint64_t timeout,
    uint32_t *pSize,
    uint8_t *pBuffer,
    uint32_t *pRecordCount,
    zes_info_log_metadata_ext_t *pDescriptors,
    zes_info_log_read_status_ext_t *pReadStatus) {
    return L0::zesInfoLogInstancePeekWithMetadataExt(
        hInfoLogInstance,
        timeout,
        pSize,
        pBuffer,
        pRecordCount,
        pDescriptors,
        pReadStatus);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogInstanceDeleteExt(
    zes_info_log_instance_handle_t hInfoLogInstance) {
    return L0::zesInfoLogInstanceDeleteExt(
        hInfoLogInstance);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverGetPciDeviceProperties(
    zes_driver_handle_t hDriver,
    uint32_t *pCount,
    zes_driver_pci_device_properties_t *pProperties) {
    return L0::zesDriverGetPciDeviceProperties(hDriver, pCount, pProperties);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDriverGetApiVersion(
    zes_driver_handle_t hDriver,
    zes_api_version_t *pVersion) {
    return L0::zesDriverGetApiVersion(hDriver, pVersion);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogDecoderContextCreateExt(
    zes_info_log_handle_t hInfoLog,
    zes_info_log_decoder_context_handle_t *phDecoderContext) {
    return L0::zesInfoLogDecoderContextCreateExt(
        hInfoLog,
        phDecoderContext);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogDecoderContextGetFieldInfoExt(
    zes_info_log_decoder_context_handle_t hDecoderContext,
    uint32_t *pCount,
    zes_info_log_decodable_field_info_ext_t *pFieldInfos) {
    return L0::zesInfoLogDecoderContextGetFieldInfoExt(
        hDecoderContext,
        pCount,
        pFieldInfos);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogDecoderContextDecodeStartExt(
    zes_info_log_decoder_context_handle_t hDecoderContext,
    uint32_t size,
    const uint8_t *pBuffer,
    uint32_t recordCount,
    const zes_info_log_metadata_ext_t *pDescriptors) {
    return L0::zesInfoLogDecoderContextDecodeStartExt(
        hDecoderContext,
        size,
        pBuffer,
        recordCount,
        pDescriptors);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogDecoderContextReadFieldExt(
    zes_info_log_decoder_context_handle_t hDecoderContext,
    uint32_t fieldId,
    uint32_t recordId,
    void *pOutBuffer,
    size_t bufferLen,
    size_t *pBytesCopied) {
    return L0::zesInfoLogDecoderContextReadFieldExt(
        hDecoderContext,
        fieldId,
        recordId,
        pOutBuffer,
        bufferLen,
        pBytesCopied);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogDecoderContextDecodeStopExt(
    zes_info_log_decoder_context_handle_t hDecoderContext) {
    return L0::zesInfoLogDecoderContextDecodeStopExt(
        hDecoderContext);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesInfoLogDecoderContextDeleteExt(
    zes_info_log_handle_t hInfoLog,
    zes_info_log_decoder_context_handle_t hDecoderContext) {
    return L0::zesInfoLogDecoderContextDeleteExt(
        hInfoLog,
        hDecoderContext);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesMemoryBandwidthSampleGet(
    zes_mem_handle_t hMemory,
    size_t sampleSize,
    void *pSample) {
    return L0::zesMemoryBandwidthSampleGet(
        hMemory,
        sampleSize,
        pSample);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesMemoryBandwidthSampleCalculate(
    zes_mem_handle_t hMemory,
    size_t sampleSize,
    const void *pSampleStart,
    const void *pSampleEnd,
    zes_mem_bandwidth_sample_result_t *pBandwidth) {
    return L0::zesMemoryBandwidthSampleCalculate(
        hMemory,
        sampleSize,
        pSampleStart,
        pSampleEnd,
        pBandwidth);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetPowerEventReasonExt(
    zes_device_handle_t hDevice,
    zes_device_power_event_reason_ext_t *pReason) {
    return L0::zesDeviceGetPowerEventReasonExt(
        hDevice,
        pReason);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceGetMemoryPageOfflineStateExt(
    zes_device_handle_t hDevice,
    uint64_t *pCount,
    zes_device_page_info_ext_t *pPageInfo) {
    return L0::zesDeviceGetMemoryPageOfflineStateExt(
        hDevice,
        pCount,
        pPageInfo);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceRasGetCperOnQueryExt(
    zes_device_handle_t hDevice,
    ze_bool_t *pEnabled) {
    return L0::zesDeviceRasGetCperOnQueryExt(
        hDevice,
        pEnabled);
}

ZE_APIEXPORT ze_result_t ZE_APICALL zesDeviceRasSetCperOnQueryExt(
    zes_device_handle_t hDevice,
    ze_bool_t enable) {
    return L0::zesDeviceRasSetCperOnQueryExt(
        hDevice,
        enable);
}
}
