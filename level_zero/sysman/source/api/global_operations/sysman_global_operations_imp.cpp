/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/api/global_operations/sysman_global_operations_imp.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/string.h"

#include "level_zero/sysman/source/shared/firmware_util/sysman_igsc_wrapper.h"
#include "level_zero/sysman/source/sysman_const.h"
#include "level_zero/zes_intel_gpu_sysman.h"

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <sstream>

namespace L0 {
namespace Sysman {

ze_result_t GlobalOperationsImp::processesGetState(uint32_t *pCount, zes_process_state_t *pProcesses) {
    initGlobalOperations();
    std::vector<zes_process_state_t> pProcessList;
    ze_result_t result = pOsGlobalOperations->scanProcessesState(pProcessList);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    if ((*pCount > 0) && (*pCount < pProcessList.size())) {
        result = ZE_RESULT_ERROR_INVALID_SIZE;
    }
    if (pProcesses != nullptr) {
        uint32_t limit = std::min(*pCount, static_cast<uint32_t>(pProcessList.size()));
        for (uint32_t i = 0; i < limit; i++) {
            pProcesses[i].processId = pProcessList[i].processId;
            pProcesses[i].engines = pProcessList[i].engines;
            pProcesses[i].memSize = pProcessList[i].memSize;
            pProcesses[i].sharedSize = pProcessList[i].sharedSize;
        }
    }
    *pCount = static_cast<uint32_t>(pProcessList.size());

    return result;
}

ze_result_t GlobalOperationsImp::deviceGetProperties(zes_device_properties_t *pProperties) {
    initGlobalOperations();
    pProperties->numSubdevices = pOsSysman->getSubDeviceCount();

    auto &hardwareInfo = pOsSysman->getHardwareInfo();
    pProperties->core.type = ZE_DEVICE_TYPE_GPU;
    pProperties->core.vendorId = vendorIdIntel;
    pProperties->core.deviceId = hardwareInfo.platform.usDeviceID;

    if (hardwareInfo.capabilityTable.isIntegratedDevice) {
        pProperties->core.flags |= ZE_DEVICE_PROPERTY_FLAG_INTEGRATED;
    }
    if (hardwareInfo.capabilityTable.supportsOnDemandPageFaults) {
        pProperties->core.flags |= ZE_DEVICE_PROPERTY_FLAG_ONDEMANDPAGING;
    }
    pProperties->core.coreClockRate = hardwareInfo.capabilityTable.maxRenderFrequency;
    pProperties->core.maxHardwareContexts = 1024 * 64;
    pProperties->core.maxCommandQueuePriority = 0;
    pProperties->core.numThreadsPerEU = hardwareInfo.gtSystemInfo.ThreadCount / hardwareInfo.gtSystemInfo.EUCount;
    pProperties->core.numEUsPerSubslice = hardwareInfo.gtSystemInfo.MaxEuPerSubSlice;
    if (NEO::debugManager.flags.DebugApiUsed.get() == 1) {
        pProperties->core.numSubslicesPerSlice = hardwareInfo.gtSystemInfo.MaxSubSlicesSupported / hardwareInfo.gtSystemInfo.MaxSlicesSupported;
    } else {
        pProperties->core.numSubslicesPerSlice = hardwareInfo.gtSystemInfo.SubSliceCount / hardwareInfo.gtSystemInfo.SliceCount;
    }
    pProperties->core.numSlices = hardwareInfo.gtSystemInfo.SliceCount;

    double timerResolution = 0;
    pOsGlobalOperations->getTimerResolution(&timerResolution);
    if ((NEO::debugManager.flags.UseCyclesPerSecondTimer.get() == 1) ||
        (pProperties->core.stype == ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES_1_2)) {
        pProperties->core.timerResolution = static_cast<uint64_t>(1000000000.0 / timerResolution);
    } else {
        pProperties->core.timerResolution = static_cast<uint64_t>(timerResolution);
    }

    pProperties->core.timestampValidBits = hardwareInfo.capabilityTable.timestampValidBits;
    pProperties->core.kernelTimestampValidBits = hardwareInfo.capabilityTable.kernelTimestampValidBits;

    std::array<uint8_t, CommonConstants::uuidSize> deviceUuid;
    bool uuidValid = pOsGlobalOperations->getUuid(deviceUuid);
    if (uuidValid) {
        std::copy_n(std::begin(deviceUuid), ZE_MAX_DEVICE_UUID_SIZE, std::begin(pProperties->core.uuid.id));
    }

    memset(pProperties->core.name, 0, ZE_MAX_DEVICE_NAME);
    std::string name = hardwareInfo.capabilityTable.deviceName;
    if (name.empty()) {
        std::stringstream deviceNameDefault;
        deviceNameDefault << "Intel(R) Graphics";
        deviceNameDefault << " [0x" << std::hex << std::setw(4) << std::setfill('0') << hardwareInfo.platform.usDeviceID << "]";
        name = deviceNameDefault.str();
    }
    memcpy_s(pProperties->core.name, ZE_MAX_DEVICE_NAME, name.c_str(), name.length() + 1);

    zes_base_properties_t *pNext = static_cast<zes_base_properties_t *>(pProperties->pNext);
    while (pNext) {

        if (pNext->stype == ZES_STRUCTURE_TYPE_DEVICE_EXT_PROPERTIES) {
            auto extendedProperties = reinterpret_cast<zes_device_ext_properties_t *>(pNext);

            extendedProperties->type = ZES_DEVICE_TYPE_GPU;

            if (hardwareInfo.capabilityTable.isIntegratedDevice) {
                extendedProperties->flags |= ZES_DEVICE_PROPERTY_FLAG_INTEGRATED;
            }

            if (hardwareInfo.capabilityTable.supportsOnDemandPageFaults) {
                extendedProperties->flags |= ZES_DEVICE_PROPERTY_FLAG_ONDEMANDPAGING;
            }

            if (uuidValid) {
                std::copy_n(std::begin(deviceUuid), ZE_MAX_DEVICE_UUID_SIZE, std::begin(extendedProperties->uuid.id));
            }
        } else if (pNext->stype == ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES) {
            auto driverNameProperties = reinterpret_cast<zes_intel_driver_name_exp_properties_t *>(pNext);
            pOsGlobalOperations->getDriverName(driverNameProperties->driverName);
        } else if (pNext->stype == ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES) {
            auto oemSerialIdProperties = reinterpret_cast<zes_oem_serial_id_ext_properties_t *>(pNext);
            memset(oemSerialIdProperties->oemSerialId, 0, ZES_OEM_SERIAL_ID_SIZE);
            oemSerialIdProperties->length = 0;

            std::array<uint8_t, IGSC_MAX_OEM_SN_LENGTH> oemSerialNumber = {};
            uint16_t serialNumberLen = 0;

            if (pOsGlobalOperations->getOemSerialNumber(oemSerialNumber, serialNumberLen)) {
                // Limit to the minimum of firmware buffer size, firmware reported length, and API buffer size
                size_t maxLen = std::min({static_cast<size_t>(IGSC_MAX_OEM_SN_LENGTH),
                                          static_cast<size_t>(serialNumberLen),
                                          static_cast<size_t>(ZES_OEM_SERIAL_ID_SIZE - 1)});
                size_t actualLen = 0;
                for (size_t i = 0; i < maxLen; i++) {
                    if (oemSerialNumber[i] == 0 || !isprint(oemSerialNumber[i])) {
                        break;
                    }
                    oemSerialIdProperties->oemSerialId[actualLen++] = static_cast<char>(oemSerialNumber[i]);
                }
                oemSerialIdProperties->oemSerialId[actualLen] = '\0';
                oemSerialIdProperties->length = static_cast<uint16_t>(actualLen);
            } else {
                memcpy_s(oemSerialIdProperties->oemSerialId, ZES_OEM_SERIAL_ID_SIZE, unknown.data(), unknown.length() + 1);
                oemSerialIdProperties->length = static_cast<uint16_t>(unknown.length());
            }
        } else if (pNext->stype == ZES_STRUCTURE_TYPE_DEVICE_INDEX_EXT_PROPERTIES) {
            auto deviceIndexProperties = reinterpret_cast<zes_device_index_ext_properties_t *>(pNext);
            deviceIndexProperties->deviceIndex = pOsSysman->getRootDeviceIndex();
        } else if (pNext->stype == ZES_STRUCTURE_TYPE_DEVICE_GPU_TOPOLOGY_EXT_PROPERTIES) {
            auto gpuTopologyProperties = reinterpret_cast<zes_device_gpu_topology_ext_properties_t *>(pNext);
            const uint32_t numEUs = hardwareInfo.gtSystemInfo.EUCount;
            gpuTopologyProperties->numSlices = hardwareInfo.gtSystemInfo.SliceCount;
            gpuTopologyProperties->numXeCores = hardwareInfo.gtSystemInfo.SubSliceCount;
            gpuTopologyProperties->numVectorEngines = numEUs;
            gpuTopologyProperties->numMatrixEngines = hardwareInfo.caps.dotProductAccumulateSystolicSupported ? numEUs : 0;
            gpuTopologyProperties->numThreads = hardwareInfo.gtSystemInfo.ThreadCount;
            const std::string generationName = pOsGlobalOperations->getGpuGeneration();
            auto length = std::min(generationName.length(), static_cast<size_t>(ZES_STRING_PROPERTY_SIZE - 1));
            memset(gpuTopologyProperties->generationName, 0, ZES_STRING_PROPERTY_SIZE);
            memcpy_s(gpuTopologyProperties->generationName, ZES_STRING_PROPERTY_SIZE, generationName.data(), length);
        } else if (pNext->stype == ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP) {
            auto memPageOfflineProperties = reinterpret_cast<zes_intel_mem_page_offline_properties_exp_t *>(pNext);
            ze_result_t result = pOsGlobalOperations->getMaxMemoryOfflinePagesExp(&memPageOfflineProperties->maxOfflinePages);
            if (result != ZE_RESULT_SUCCESS) {
                memPageOfflineProperties->maxOfflinePages = 0;
            }
        } else if (pNext->stype == ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP2) {
            auto memPageOfflineProperties = reinterpret_cast<zes_intel_mem_page_offline_properties_exp2_t *>(pNext);
            ze_result_t result = pOsGlobalOperations->getMaxMemoryOfflinePagesExt(&memPageOfflineProperties->maxOfflinePages);
            if (result != ZE_RESULT_SUCCESS) {
                memPageOfflineProperties->maxOfflinePages = 0;
            }
        } else if (pNext->stype == ZES_STRUCTURE_TYPE_DEVICE_PAGE_OFFLINE_EXT_PROPERTIES) {
            auto pageOfflineProperties = reinterpret_cast<zes_device_page_offline_ext_properties_t *>(pNext);
            ze_result_t result = pOsGlobalOperations->getMaxMemoryOfflinePagesExt(&pageOfflineProperties->maxLimitOfflinePages);
            if (result != ZE_RESULT_SUCCESS) {
                pageOfflineProperties->maxLimitOfflinePages = 0;
            }
        } else if (pNext->stype == ZES_STRUCTURE_TYPE_DEVICE_SOC_UID_EXT_PROPERTIES) {
            auto socUidProperties = reinterpret_cast<zes_device_soc_uid_ext_properties_t *>(pNext);
            socUidProperties->socUid = {};
            pOsGlobalOperations->getSocUid(&socUidProperties->socUid);
        }

        pNext = static_cast<zes_base_properties_t *>(pNext->pNext);
    }

    pOsGlobalOperations->getVendorName(pProperties->vendorName);
    pOsGlobalOperations->getDriverVersion(pProperties->driverVersion);
    pOsGlobalOperations->getModelName(pProperties->modelName);
    pOsGlobalOperations->getBrandName(pProperties->brandName);
    memset(pProperties->boardNumber, 0, ZES_STRING_PROPERTY_SIZE);
    if (!pOsGlobalOperations->getBoardNumber(pProperties->boardNumber)) {
        memcpy_s(pProperties->boardNumber, ZES_STRING_PROPERTY_SIZE, unknown.data(), unknown.length() + 1);
    }
    memset(pProperties->serialNumber, 0, ZES_STRING_PROPERTY_SIZE);
    if (!pOsGlobalOperations->getSerialNumber(pProperties->serialNumber)) {
        memcpy_s(pProperties->serialNumber, ZES_STRING_PROPERTY_SIZE, unknown.data(), unknown.length() + 1);
    }

    return ZE_RESULT_SUCCESS;
}

bool GlobalOperationsImp::getDeviceInfoByUuid(zes_uuid_t uuid, ze_bool_t *onSubdevice, uint32_t *subdeviceId) {
    initGlobalOperations();
    return pOsGlobalOperations->getDeviceInfoByUuid(uuid, onSubdevice, subdeviceId);
}

ze_result_t GlobalOperationsImp::deviceGetSubDeviceProperties(uint32_t *pCount, zes_subdevice_exp_properties_t *pSubdeviceProps) {
    initGlobalOperations();
    return pOsGlobalOperations->getSubDeviceProperties(pCount, pSubdeviceProps);
}

ze_result_t GlobalOperationsImp::reset(ze_bool_t force) {
    initGlobalOperations();
    return pOsGlobalOperations->reset(force);
}

ze_result_t GlobalOperationsImp::resetExt(zes_reset_properties_t *pProperties) {
    initGlobalOperations();
    return pOsGlobalOperations->resetExt(pProperties);
}

ze_result_t GlobalOperationsImp::deviceGetState(zes_device_state_t *pState) {
    initGlobalOperations();
    return pOsGlobalOperations->deviceGetState(pState);
}

ze_result_t GlobalOperationsImp::memoryGetPageOfflineStateExp(zes_intel_mem_page_status_exp_t pageStatus, uint32_t *pCount, zes_intel_mem_page_info_exp_t *pPageOfflineInfo) {
    initGlobalOperations();
    return pOsGlobalOperations->memoryGetPageOfflineStateExp(pageStatus, pCount, pPageOfflineInfo);
}

ze_result_t GlobalOperationsImp::memoryGetPageOfflineStateExt(uint64_t *pCount, zes_device_page_info_ext_t *pPageInfo) {
    initGlobalOperations();
    return pOsGlobalOperations->memoryGetPageOfflineStateExt(pCount, pPageInfo);
}

ze_result_t GlobalOperationsImp::getDeviceHealthStatus(zes_device_health_status_ext_t *pHealth) {
    initGlobalOperations();
    return pOsGlobalOperations->getDeviceHealthStatus(pHealth);
}

ze_result_t GlobalOperationsImp::setDeviceHealthStatus(zes_device_health_status_ext_t health) {
    initGlobalOperations();
    return pOsGlobalOperations->setDeviceHealthStatus(health);
}

ze_result_t GlobalOperationsImp::getPowerOffReasonExp(zes_intel_device_power_off_reason_exp_t *pReason) {
    initGlobalOperations();
    return pOsGlobalOperations->getPowerOffReasonExp(pReason);
}

ze_result_t GlobalOperationsImp::getPowerEventReasonExt(zes_device_power_event_reason_ext_t *pReason) {
    initGlobalOperations();
    return pOsGlobalOperations->getPowerEventReasonExt(pReason);
}

void GlobalOperationsImp::init() {
    if (pOsGlobalOperations == nullptr) {
        pOsGlobalOperations = OsGlobalOperations::create(pOsSysman);
    }
    UNRECOVERABLE_IF(nullptr == pOsGlobalOperations);
}

void GlobalOperationsImp::clearCaches() {
    if (pOsGlobalOperations != nullptr) {
        pOsGlobalOperations->clearUuidCache();
    }
}

void GlobalOperationsImp::initGlobalOperations() {
    std::call_once(initGlobalOpOnce, [this]() {
        this->init();
    });
}
GlobalOperationsImp::~GlobalOperationsImp() {
    if (nullptr != pOsGlobalOperations) {
        delete pOsGlobalOperations;
    }
}

} // namespace Sysman
} // namespace L0
