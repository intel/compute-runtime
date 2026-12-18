/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/driver/driver.h"
#include "level_zero/sysman/source/api/engine/sysman_engine.h"
#include "level_zero/sysman/source/api/memory/sysman_memory.h"
#include "level_zero/sysman/source/device/sysman_device.h"
#include "level_zero/sysman/source/driver/sysman_driver.h"
#include "level_zero/sysman/source/driver/sysman_driver_handle_imp.h"
#include "level_zero/tools/source/sysman/sysman.h"
#include "level_zero/zes_intel_gpu_sysman.h"

#include <vector>

static_assert(static_cast<uint32_t>(ZES_INTEL_MEM_PAGE_STATUS_EXP_UNKNOWN) == static_cast<uint32_t>(ZES_DEVICE_PAGE_STATUS_EXT_UNKNOWN));
static_assert(static_cast<uint32_t>(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE) == static_cast<uint32_t>(ZES_DEVICE_PAGE_STATUS_EXT_OFFLINE));
static_assert(static_cast<uint32_t>(ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE) == static_cast<uint32_t>(ZES_DEVICE_PAGE_STATUS_EXT_PENDING_OFFLINE));
static_assert(static_cast<uint32_t>(ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE) == static_cast<uint32_t>(ZES_DEVICE_PAGE_STATUS_EXT_ERROR_OFFLINE));
static_assert(static_cast<uint32_t>(ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_DOUBLE_BIT_ECC_ERROR) == static_cast<uint32_t>(ZES_DEVICE_PAGE_OFFLINE_CAUSE_EXT_DOUBLE_BIT_ECC_ERROR));

namespace L0 {

ze_result_t ZE_APICALL zesIntelDevicePciLinkSpeedUpdateExp(zes_device_handle_t hDevice, ze_bool_t downgradeUpgrade, zes_device_action_t *pendingAction) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDevice::pciLinkSpeedUpdate(hDevice, downgradeUpgrade, pendingAction);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelDeviceMemoryGetPageOfflineStateExp(zes_device_handle_t hDevice, zes_intel_mem_page_status_exp_t pageStatus, uint32_t *pCount, zes_intel_mem_page_info_exp_t *pPageOfflineInfo) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDevice::memoryGetPageOfflineStateExp(hDevice, pageStatus, pCount, pPageOfflineInfo);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelDeviceMemoryGetPageOfflineStateExp2(zes_device_handle_t hDevice, uint32_t *pCount, zes_intel_mem_page_info_exp2_t *pPageOfflineInfo) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        if ((*pCount == 0) || (pPageOfflineInfo == nullptr)) {
            uint64_t pageCount = 0;
            const ze_result_t result = L0::Sysman::SysmanDevice::memoryGetPageOfflineStateExt(hDevice, &pageCount, nullptr);
            if (result == ZE_RESULT_SUCCESS) {
                *pCount = static_cast<uint32_t>(pageCount);
            }
            return result;
        }

        uint64_t pageCount = *pCount;
        std::vector<zes_device_page_info_ext_t> pageInfo(*pCount, {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT});
        const ze_result_t result = L0::Sysman::SysmanDevice::memoryGetPageOfflineStateExt(hDevice, &pageCount, pageInfo.data());
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }

        const uint32_t filledPageCount = static_cast<uint32_t>(pageCount);
        for (uint32_t index = 0; index < filledPageCount; index++) {
            if (pPageOfflineInfo[index].pNext != nullptr) {
                return ZE_RESULT_ERROR_INVALID_ARGUMENT;
            }
        }

        *pCount = filledPageCount;
        for (uint32_t index = 0; index < filledPageCount; index++) {
            pPageOfflineInfo[index].pageAddress = pageInfo[index].pageAddress;
            pPageOfflineInfo[index].pageSize = pageInfo[index].pageSize;
            pPageOfflineInfo[index].pageStatus = static_cast<zes_intel_mem_page_status_exp_t>(pageInfo[index].pageStatus);
            pPageOfflineInfo[index].pageOfflineCause = static_cast<zes_intel_mem_page_offline_cause_exp_t>(pageInfo[index].pageOfflineCause);
        }
        return ZE_RESULT_SUCCESS;
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelDriverRescanDevicesExp2(zes_driver_handle_t hDriver, zes_intel_device_rescan_mode_exp_t mode, uint32_t *pCount, zes_device_handle_t *phDevices) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        if (mode > ZES_INTEL_DEVICE_RESCAN_MODE_EXP_ALL_DEVICES) {
            return ZE_RESULT_ERROR_INVALID_ENUMERATION;
        }
        const auto rescanMode = (mode == ZES_INTEL_DEVICE_RESCAN_MODE_EXP_ALL_DEVICES) ? L0::Sysman::DeviceRescanMode::allDevices
                                                                                       : L0::Sysman::DeviceRescanMode::existingDevices;
        return L0::Sysman::SysmanDriverHandle::fromHandle(hDriver)->getDeviceRescan(rescanMode, pCount, phDevices);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelDriverRescanDevicesExp(zes_driver_handle_t hDriver, uint32_t *pCount, zes_device_handle_t *phDevices) {
    return L0::zesIntelDriverRescanDevicesExp2(hDriver, ZES_INTEL_DEVICE_RESCAN_MODE_EXP_EXISTING_DEVICES, pCount, phDevices);
}

ze_result_t ZE_APICALL zesIntelDeviceGetPowerOffReasonExp(zes_device_handle_t hDevice, zes_intel_device_power_off_reason_exp_t *pReason) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDevice::getPowerOffReasonExp(hDevice, pReason);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelEngineStartActivityCollectionExp(zes_engine_handle_t hEngine) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::Engine::fromHandle(hEngine)->engineStartActivityCollection();
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelEngineStopActivityCollectionExp(zes_engine_handle_t hEngine) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::Engine::fromHandle(hEngine)->engineStopActivityCollection();
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelDeviceRasGetCperOnQueryExp(zes_device_handle_t hDevice, ze_bool_t *pEnabled) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDevice::rasGetCperOnQueryExt(hDevice, pEnabled);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelDeviceRasSetCperOnQueryExp(zes_device_handle_t hDevice, ze_bool_t enable) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::SysmanDevice::rasSetCperOnQueryExt(hDevice, enable);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelMemoryBandwidthSampleGetExp(zes_mem_handle_t hMemory, size_t sampleSize, void *pSample) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        return L0::Sysman::Memory::fromHandle(hMemory)->memoryGetBandwidthSample(sampleSize, pSample);
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

ze_result_t ZE_APICALL zesIntelMemoryBandwidthSampleCalculateExp(zes_mem_handle_t hMemory, size_t sampleSize, const void *pSampleStart, const void *pSampleEnd, zes_intel_mem_bandwidth_exp_t *pBandwidth) {
    if (L0::sysmanInitFromCore) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    } else if (L0::Sysman::sysmanOnlyInit) {
        zes_mem_bandwidth_sample_result_t bandwidth = {ZES_STRUCTURE_TYPE_MEM_BANDWIDTH_SAMPLE_RESULT, nullptr};
        const ze_result_t result = L0::Sysman::Memory::fromHandle(hMemory)->memoryCalculateBandwidthFromSamples(sampleSize, pSampleStart, pSampleEnd, &bandwidth);
        if (result == ZE_RESULT_SUCCESS) {
            pBandwidth->readBandwidth = bandwidth.readBandwidth;
            pBandwidth->writeBandwidth = bandwidth.writeBandwidth;
            pBandwidth->intervalUs = bandwidth.intervalUs;
        }
        return result;
    } else {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }
}

} // namespace L0

extern "C" {

ze_result_t ZE_APICALL zesIntelDevicePciLinkSpeedUpdateExp(zes_device_handle_t hDevice, ze_bool_t downgradeUpgrade, zes_device_action_t *pendingAction) {
    return L0::zesIntelDevicePciLinkSpeedUpdateExp(hDevice, downgradeUpgrade, pendingAction);
};

ze_result_t ZE_APICALL zesIntelDeviceMemoryGetPageOfflineStateExp(zes_device_handle_t hDevice, zes_intel_mem_page_status_exp_t pageStatus, uint32_t *pCount, zes_intel_mem_page_info_exp_t *pPageOfflineInfo) {
    return L0::zesIntelDeviceMemoryGetPageOfflineStateExp(hDevice, pageStatus, pCount, pPageOfflineInfo);
}

ze_result_t ZE_APICALL zesIntelDeviceMemoryGetPageOfflineStateExp2(zes_device_handle_t hDevice, uint32_t *pCount, zes_intel_mem_page_info_exp2_t *pPageOfflineInfo) {
    return L0::zesIntelDeviceMemoryGetPageOfflineStateExp2(hDevice, pCount, pPageOfflineInfo);
}

ze_result_t ZE_APICALL zesIntelDeviceGetPowerOffReasonExp(zes_device_handle_t hDevice, zes_intel_device_power_off_reason_exp_t *pReason) {
    return L0::zesIntelDeviceGetPowerOffReasonExp(hDevice, pReason);
}

ze_result_t ZE_APICALL zesIntelDriverRescanDevicesExp(zes_driver_handle_t hDriver, uint32_t *pCount, zes_device_handle_t *phDevices) {
    return L0::zesIntelDriverRescanDevicesExp(hDriver, pCount, phDevices);
}

ze_result_t ZE_APICALL zesIntelDriverRescanDevicesExp2(zes_driver_handle_t hDriver, zes_intel_device_rescan_mode_exp_t mode, uint32_t *pCount, zes_device_handle_t *phDevices) {
    return L0::zesIntelDriverRescanDevicesExp2(hDriver, mode, pCount, phDevices);
}

ze_result_t ZE_APICALL zesIntelEngineStartActivityCollectionExp(zes_engine_handle_t hEngine) {
    return L0::zesIntelEngineStartActivityCollectionExp(hEngine);
}

ze_result_t ZE_APICALL zesIntelEngineStopActivityCollectionExp(zes_engine_handle_t hEngine) {
    return L0::zesIntelEngineStopActivityCollectionExp(hEngine);
}

ze_result_t ZE_APICALL zesIntelDeviceRasGetCperOnQueryExp(zes_device_handle_t hDevice, ze_bool_t *pEnabled) {
    return L0::zesIntelDeviceRasGetCperOnQueryExp(hDevice, pEnabled);
}

ze_result_t ZE_APICALL zesIntelDeviceRasSetCperOnQueryExp(zes_device_handle_t hDevice, ze_bool_t enable) {
    return L0::zesIntelDeviceRasSetCperOnQueryExp(hDevice, enable);
}

ze_result_t ZE_APICALL zesIntelMemoryBandwidthSampleGetExp(zes_mem_handle_t hMemory, size_t sampleSize, void *pSample) {
    return L0::zesIntelMemoryBandwidthSampleGetExp(hMemory, sampleSize, pSample);
}

ze_result_t ZE_APICALL zesIntelMemoryBandwidthSampleCalculateExp(zes_mem_handle_t hMemory, size_t sampleSize, const void *pSampleStart, const void *pSampleEnd, zes_intel_mem_bandwidth_exp_t *pBandwidth) {
    return L0::zesIntelMemoryBandwidthSampleCalculateExp(hMemory, sampleSize, pSampleStart, pSampleEnd, pBandwidth);
}

} // extern "C"
