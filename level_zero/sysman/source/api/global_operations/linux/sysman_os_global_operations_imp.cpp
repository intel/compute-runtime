/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_imp.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/string.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/pmt_util.h"
#include "shared/source/os_interface/product_helper.h"

#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_netlink.h"
#include "level_zero/sysman/source/api/global_operations/sysman_global_operations_imp.h"
#include "level_zero/sysman/source/device/sysman_device_imp.h"
#include "level_zero/sysman/source/shared/firmware_util/sysman_firmware_util.h"
#include "level_zero/sysman/source/shared/linux/kmd_interface/sysman_kmd_interface.h"
#include "level_zero/sysman/source/shared/linux/pmt/sysman_pmt.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/shared/linux/sysman_fs_access_interface.h"
#include "level_zero/sysman/source/shared/linux/sysman_sysfs_engine_map.h"
#include "level_zero/sysman/source/sysman_const.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <limits>
#include <set>

namespace L0 {
namespace Sysman {

const std::string LinuxGlobalOperationsImp::deviceDir("device");
const std::string LinuxGlobalOperationsImp::vendorFile("device/vendor");
const std::string LinuxGlobalOperationsImp::subsystemVendorFile("device/subsystem_vendor");
const std::string LinuxGlobalOperationsImp::driverFile("device/driver");
const std::string LinuxGlobalOperationsImp::functionLevelReset("/reset");
const std::string LinuxGlobalOperationsImp::clientsDir("clients");
const std::string LinuxGlobalOperationsImp::ueventWedgedFile("/var/lib/libze_intel_gpu/wedged_file");
const std::string gpuHealthSysfsNode = "device/gpu_health";

// Map engine entries(numeric values) present in /sys/class/drm/card<n>/clients/<client_n>/busy,
// with engine enum defined in leve-zero spec
// Note that entries with int 2 and 3(represented by i915 as CLASS_VIDEO and CLASS_VIDEO_ENHANCE)
// are both mapped to MEDIA, as CLASS_VIDEO represents any media fixed-function hardware.
static const std::map<int, zes_engine_type_flags_t> engineMap = {
    {0, ZES_ENGINE_TYPE_FLAG_3D},
    {1, ZES_ENGINE_TYPE_FLAG_DMA},
    {2, ZES_ENGINE_TYPE_FLAG_MEDIA},
    {3, ZES_ENGINE_TYPE_FLAG_MEDIA},
    {4, ZES_ENGINE_TYPE_FLAG_COMPUTE}};

constexpr uint64_t unknownProcessStartTime = std::numeric_limits<uint64_t>::max();

struct GpuClientProcess {
    uint64_t startTime = unknownProcessStartTime;
    ::pid_t pid = 0;
    std::vector<int> fds;
};

bool LinuxGlobalOperationsImp::getSerialNumber(char (&serialNumber)[ZES_STRING_PROPERTY_SIZE]) {
    uint64_t offset = 0;
    std::string telemDir = {};

    if (!PlatformMonitoringTech::getTelemOffsetAndTelemDir(pLinuxSysmanImp, offset, telemDir)) {
        return false;
    }

    uint64_t containerOffset = 0;
    if (PlatformMonitoringTech::getTelemOffsetForContainer(pLinuxSysmanImp->getSysmanProductHelper(), telemDir, "PPIN", containerOffset) != ZE_RESULT_SUCCESS) {
        return false;
    }

    offset += containerOffset;

    uint64_t value;
    int errorNum = 0;
    ssize_t bytesRead = NEO::PmtUtil::readTelem(telemDir.data(), sizeof(uint64_t), offset, &value, errorNum);
    if (bytesRead == sizeof(uint64_t)) {
        std::ostringstream telemDataString;
        telemDataString << std::hex << std::showbase << value;
        memcpy_s(serialNumber, ZES_STRING_PROPERTY_SIZE, telemDataString.str().c_str(), telemDataString.str().size());
        return true;
    }
    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read serial number \n", NEO_FUNCTION_NAME);
    return false;
}

bool LinuxGlobalOperationsImp::getOemSerialNumber(std::array<uint8_t, IGSC_MAX_OEM_SN_LENGTH> &serialNumber, uint16_t &serialNumberLen) {
    auto pFwInterface = pLinuxSysmanImp->getFwUtilInterface();
    if (pFwInterface == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to get firmware interface\n", NEO_FUNCTION_NAME);
        return false;
    }

    ze_result_t result = pFwInterface->fwGetSerialNumber(serialNumber, serialNumberLen);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read serial number from firmware\n", NEO_FUNCTION_NAME);
        return false;
    }
    return true;
}

bool LinuxGlobalOperationsImp::getBoardNumber(char (&boardNumber)[ZES_STRING_PROPERTY_SIZE]) {
    uint64_t offset = 0;
    std::string telemDir = {};

    if (!PlatformMonitoringTech::getTelemOffsetAndTelemDir(pLinuxSysmanImp, offset, telemDir)) {
        return false;
    }

    uint64_t containerOffset = 0;
    if (PlatformMonitoringTech::getTelemOffsetForContainer(pLinuxSysmanImp->getSysmanProductHelper(), telemDir, "BoardNumber", containerOffset) != ZE_RESULT_SUCCESS) {
        return false;
    }

    offset += containerOffset;

    constexpr uint32_t boardNumberSize = 32;
    std::array<uint8_t, boardNumberSize> value;
    int errorNum = 0;
    ssize_t bytesRead = NEO::PmtUtil::readTelem(telemDir.data(), boardNumberSize, offset, value.data(), errorNum);
    if (bytesRead == boardNumberSize) {
        // Board Number from PMT is available as multiple uint32_t integers, We need to swap (i.e convert each uint32_t
        // to big endian) elements of each uint32_t to get proper board number string.
        // For instance, Board Number stored in PMT space is as follows (stored as uint32_t - Little endian):
        // 1. BoardNumber0 - 2PTW
        // 2. BoardNumber1 - 0503
        // 3. BoardNumber2 - 0130. BoardNumber is actual combination of all 0, 1 and 2 i.e WTP230500310.
        for (uint32_t i = 0; i < boardNumberSize; i += 4) {
            std::swap(value[i], value[i + 3]);
            std::swap(value[i + 1], value[i + 2]);
        }
        memcpy_s(boardNumber, ZES_STRING_PROPERTY_SIZE, value.data(), bytesRead);
        return true;
    }
    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read board number \n", NEO_FUNCTION_NAME);
    return false;
}

void LinuxGlobalOperationsImp::getBrandName(char (&brandName)[ZES_STRING_PROPERTY_SIZE]) {
    std::string strVal;
    ze_result_t result = pSysfsAccess->read(subsystemVendorFile, strVal);
    if (ZE_RESULT_SUCCESS != result) {
        std::strncpy(brandName, unknown.data(), ZES_STRING_PROPERTY_SIZE);
        return;
    }
    if (strVal.compare(intelPciId) == 0) {
        std::strncpy(brandName, vendorIntel.data(), ZES_STRING_PROPERTY_SIZE);
    } else {
        std::strncpy(brandName, unknown.data(), ZES_STRING_PROPERTY_SIZE);
    }
}

void LinuxGlobalOperationsImp::getModelName(char (&modelName)[ZES_STRING_PROPERTY_SIZE]) {
    auto &hwInfo = pLinuxSysmanImp->getParentSysmanDeviceImp()->getHardwareInfo();
    std::string deviceName = hwInfo.capabilityTable.deviceName;
    if (deviceName.empty()) {
        std::stringstream deviceNameDefault;
        deviceNameDefault << "Intel(R) Graphics";
        deviceNameDefault << " [0x" << std::hex << std::setw(4) << std::setfill('0') << hwInfo.platform.usDeviceID << "]";
        deviceName = deviceNameDefault.str();
    }

    const std::string productCodeName = pLinuxSysmanImp->getSysmanProductHelper()->getProductCodeName();
    if (!productCodeName.empty()) {
        deviceName += " " + productCodeName;
    }
    strncpy_s(modelName, ZES_STRING_PROPERTY_SIZE, deviceName.c_str(), ZES_STRING_PROPERTY_SIZE - 1);
}

void LinuxGlobalOperationsImp::getVendorName(char (&vendorName)[ZES_STRING_PROPERTY_SIZE]) {
    std::string strVal;
    ze_result_t result = pSysfsAccess->read(vendorFile, strVal);
    if (ZE_RESULT_SUCCESS != result) {
        std::strncpy(vendorName, unknown.data(), ZES_STRING_PROPERTY_SIZE);
        return;
    }
    if (strVal.compare(intelPciId) == 0) {
        std::strncpy(vendorName, vendorIntel.data(), ZES_STRING_PROPERTY_SIZE);
    } else {
        std::strncpy(vendorName, unknown.data(), ZES_STRING_PROPERTY_SIZE);
    }
}

void LinuxGlobalOperationsImp::getDriverVersion(char (&driverVersion)[ZES_STRING_PROPERTY_SIZE]) {
    auto pSysmanKmdInterface = pLinuxSysmanImp->getSysmanKmdInterface();
    pSysmanKmdInterface->getDriverVersion(driverVersion);
}

bool LinuxGlobalOperationsImp::generateUuidFromPciAndSubDeviceInfo(uint32_t subDeviceID, const NEO::PhysicalDevicePciBusInfo &pciBusInfo, std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    if (pciBusInfo.pciDomain != NEO::PhysicalDevicePciBusInfo::invalidValue) {
        uuid.fill(0);

        /* Device UUID uniquely identifies a device within a system.
         * We generate it based on device information along with PCI information
         * This guarantees uniqueness of UUIDs on a system even when multiple
         * identical Intel GPUs are present.
         */

        /* We want to have UUID matching between different GPU APIs (including outside
         * of compute_runtime project - i.e. other than L0 or OCL). This structure definition
         * has been agreed upon by various Intel driver teams.
         *
         * Consult other driver teams before changing this.
         */

        struct DeviceUUID {
            uint16_t vendorID;
            uint16_t deviceID;
            uint16_t revisionID;
            uint16_t pciDomain;
            uint8_t pciBus;
            uint8_t pciDev;
            uint8_t pciFunc;
            uint8_t reserved[4];
            uint8_t subDeviceID;
        };

        auto &hwInfo = pLinuxSysmanImp->getParentSysmanDeviceImp()->getHardwareInfo();
        DeviceUUID deviceUUID = {};
        deviceUUID.vendorID = 0x8086; // Intel
        deviceUUID.deviceID = hwInfo.platform.usDeviceID;
        deviceUUID.revisionID = hwInfo.platform.usRevId;
        deviceUUID.pciDomain = static_cast<uint16_t>(pciBusInfo.pciDomain);
        deviceUUID.pciBus = static_cast<uint8_t>(pciBusInfo.pciBus);
        deviceUUID.pciDev = static_cast<uint8_t>(pciBusInfo.pciDevice);
        deviceUUID.pciFunc = static_cast<uint8_t>(pciBusInfo.pciFunction);
        deviceUUID.subDeviceID = subDeviceID;

        static_assert(sizeof(DeviceUUID) == CommonConstants::uuidSize);

        memcpy_s(uuid.data(), CommonConstants::uuidSize, &deviceUUID, sizeof(DeviceUUID));

        return true;
    }
    return false;
}

bool LinuxGlobalOperationsImp::generateUuidFromPciBusInfo(const NEO::PhysicalDevicePciBusInfo &pciBusInfo, std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    return generateUuidFromPciAndSubDeviceInfo(0, pciBusInfo, uuid);
}

bool LinuxGlobalOperationsImp::getUuid(std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    return this->getUuidFromSubDeviceInfo(0, uuid);
}

bool LinuxGlobalOperationsImp::getUuidFromSubDeviceInfo(uint32_t subDeviceID, std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    if (this->uuid[subDeviceID].isValid) {
        uuid = this->uuid[subDeviceID].id;
        return this->uuid[subDeviceID].isValid;
    }
    if (pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironment().osInterface != nullptr) {
        auto driverModel = pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironment().osInterface->getDriverModel();
        auto &gfxCoreHelper = pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironment().getHelper<NEO::GfxCoreHelper>();
        auto &productHelper = pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironment().getHelper<NEO::ProductHelper>();
        auto subDeviceCount = pLinuxSysmanImp->getSubDeviceCount();
        if (NEO::debugManager.flags.EnableChipsetUniqueUUID.get() != 0) {
            if (gfxCoreHelper.isChipsetUniqueUUIDSupported()) {
                auto hwDeviceId = pLinuxSysmanImp->getSysmanHwDeviceIdInstance();
                this->uuid[subDeviceID].isValid = productHelper.getUuid(driverModel, subDeviceCount, subDeviceID, this->uuid[subDeviceID].id);
            }
        }

        if (!this->uuid[subDeviceID].isValid) {
            NEO::PhysicalDevicePciBusInfo pciBusInfo = driverModel->getPciBusInfo();
            this->uuid[subDeviceID].isValid = generateUuidFromPciAndSubDeviceInfo(subDeviceID, pciBusInfo, this->uuid[subDeviceID].id);
        }

        if (this->uuid[subDeviceID].isValid) {
            uuid = this->uuid[subDeviceID].id;
        }
    }

    return this->uuid[subDeviceID].isValid;
}

void LinuxGlobalOperationsImp::clearUuidCache() {
    for (uint32_t i = 0; i < maxUuidsPerDevice; i++) {
        uuid[i].isValid = false;
        uuid[i].id.fill(0);
    }
}

ze_bool_t LinuxGlobalOperationsImp::getDeviceInfoByUuid(zes_uuid_t uuid, ze_bool_t *onSubdevice, uint32_t *subdeviceId) {
    auto subDeviceCount = pLinuxSysmanImp->getSubDeviceCount();
    for (uint32_t index = 0; index < (subDeviceCount + 1); index++) {
        std::array<uint8_t, CommonConstants::uuidSize> deviceUuid;
        bool uuidValid = getUuidFromSubDeviceInfo(index, deviceUuid);
        if (uuidValid) {
            if (0 == std::memcmp(uuid.id, deviceUuid.data(), ZE_MAX_DEVICE_UUID_SIZE)) {
                *onSubdevice = (index > 0);
                *subdeviceId = (*onSubdevice == true) ? (index - 1) : 0;
                return true;
            }
        }
    }
    return false;
}

ze_result_t LinuxGlobalOperationsImp::getSubDeviceProperties(uint32_t *pCount, zes_subdevice_exp_properties_t *pSubdeviceProps) {
    auto subDeviceCount = pLinuxSysmanImp->getSubDeviceCount();
    if (*pCount == 0) {
        *pCount = subDeviceCount;
        return ZE_RESULT_SUCCESS;
    }
    if (*pCount > subDeviceCount) {
        *pCount = subDeviceCount;
    }

    for (uint32_t subDeviceIndex = 0; subDeviceIndex < *pCount; subDeviceIndex++) {
        pSubdeviceProps[subDeviceIndex].subdeviceId = subDeviceIndex;
        std::array<uint8_t, CommonConstants::uuidSize> subDeviceUuid;
        bool uuidValid = getUuidFromSubDeviceInfo(subDeviceIndex + 1, subDeviceUuid);
        if (uuidValid) {
            std::copy_n(std::begin(subDeviceUuid), ZE_MAX_DEVICE_UUID_SIZE, std::begin(pSubdeviceProps[subDeviceIndex].uuid.id));
        } else {
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
    }
    return ZE_RESULT_SUCCESS;
}

void LinuxGlobalOperationsImp::getDriverName(char (&driverVersion)[ZES_STRING_PROPERTY_SIZE]) {
    std::string version = pLinuxSysmanImp->getDriverName();
    if (!version.empty()) {
        std::strncpy(driverVersion, version.c_str(), ZES_STRING_PROPERTY_SIZE);
    } else {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to get driver name from drm \n", NEO_FUNCTION_NAME);
        std::strncpy(driverVersion, unknown.data(), ZES_STRING_PROPERTY_SIZE);
    }
}

ze_result_t LinuxGlobalOperationsImp::reset(ze_bool_t force) {
    auto hwInfo = pLinuxSysmanImp->getParentSysmanDeviceImp()->getHardwareInfo();
    auto resetType = hwInfo.capabilityTable.isIntegratedDevice ? ZES_RESET_TYPE_FLR : ZES_RESET_TYPE_WARM;

    return resetImpl(force, resetType);
}

ze_result_t LinuxGlobalOperationsImp::resetExt(zes_reset_properties_t *pProperties) {
    return resetImpl(pProperties->force, pProperties->resetType);
}

ze_result_t LinuxGlobalOperationsImp::resetImpl(ze_bool_t force, zes_reset_type_t resetType) {

    auto pSysmanKmdInterface = pLinuxSysmanImp->getSysmanKmdInterface();
    if (!pSysfsAccess->isRootUser()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Not running as root user and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS);
        return ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    }

    pLinuxSysmanImp->releaseSysmanDeviceResources();
    ze_result_t result = pLinuxSysmanImp->gpuProcessCleanup(force);
    if (ZE_RESULT_SUCCESS != result) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): gpuProcessCleanup() failed and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }

    std::string resetName;
    result = pSysfsAccess->getRealPath(deviceDir, resetName);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to get reset sysfs path and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }
    std::string flrPath = resetName + functionLevelReset;
    resetName = pFsAccess->getBaseName(resetName);

    if (resetType == ZES_RESET_TYPE_FLR || resetType == ZES_RESET_TYPE_COLD) {
        result = pSysfsAccess->unbindDevice(pSysmanKmdInterface->getGpuUnBindEntry(), resetName);
        if (ZE_RESULT_SUCCESS != result) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to unbind device:%s and returning error:0x%x \n", NEO_FUNCTION_NAME, resetName.c_str(), result);
            return result;
        }
    }

    std::vector<::pid_t> processes;
    result = pProcfsAccess->listProcesses(processes);
    if (ZE_RESULT_SUCCESS != result) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to list processes and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }
    std::vector<::pid_t> deviceUsingPids;
    deviceUsingPids.clear();
    for (auto &&pid : processes) {
        std::vector<int> fds;
        pLinuxSysmanImp->getPidFdsForOpenDevice(pid, fds);
        if (!fds.empty()) {
            // Kill all processes that have the device open.
            pProcfsAccess->kill(pid);
            deviceUsingPids.push_back(pid);
        }
    }

    // Wait for all the processes to exit
    // If they don't all exit within resetTimeout
    // just fail reset.
    auto start = std::chrono::steady_clock::now();
    auto end = start;
    for (auto &&pid : deviceUsingPids) {
        while (pProcfsAccess->isAlive(pid)) {
            if (std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count() > resetTimeout) {

                if (resetType == ZES_RESET_TYPE_FLR || resetType == ZES_RESET_TYPE_COLD) {
                    result = pSysfsAccess->bindDevice(pSysmanKmdInterface->getGpuBindEntry(), resetName);
                    if (ZE_RESULT_SUCCESS != result) {
                        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to bind the device to the kernel driver and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
                        return result;
                    }
                }

                result = pLinuxSysmanImp->reInitSysmanDeviceResources();
                if (ZE_RESULT_SUCCESS != result) {
                    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to init the device and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
                    return result;
                }

                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Timeout reached, device still in use and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE);
                return ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE;
            }
            struct ::timespec timeout = {.tv_sec = 0, .tv_nsec = 1000};
            ::nanosleep(&timeout, NULL);
            end = std::chrono::steady_clock::now();
        }
    }

    switch (resetType) {
    case ZES_RESET_TYPE_WARM:
        result = pLinuxSysmanImp->osWarmReset();
        break;
    case ZES_RESET_TYPE_COLD:
        result = pLinuxSysmanImp->osColdReset();
        break;
    case ZES_RESET_TYPE_FLR:
        result = pFsAccess->write(flrPath, "1");
        break;
    default:
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }

    if (ZE_RESULT_SUCCESS != result) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to reset the device and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }

    if (resetType == ZES_RESET_TYPE_FLR || resetType == ZES_RESET_TYPE_COLD) {
        result = pSysfsAccess->bindDevice(pSysmanKmdInterface->getGpuBindEntry(), resetName);
        if (ZE_RESULT_SUCCESS != result) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to bind the device to the kernel driver and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
            return result;
        }
    }

    result = pLinuxSysmanImp->reInitSysmanDeviceResources();
    if (ZE_RESULT_SUCCESS == result && resetType == ZES_RESET_TYPE_COLD) {
        pLinuxSysmanImp->isDeviceInWedgedState = false;
        pLinuxSysmanImp->getParentSysmanDeviceImp()->isDeviceInSurvivabilityMode = false;
    }
    return result;
}

struct FdInfoLine {
    std::string label;
    uint64_t value = 0;
    std::string unitOfSize;
};

static FdInfoLine parseFdInfoLine(const std::string &fileContents) {
    FdInfoLine parsedLine;
    std::istringstream iss(fileContents);
    iss >> parsedLine.label >> parsedLine.value >> parsedLine.unitOfSize;
    parsedLine.label = parsedLine.label.substr(0, parsedLine.label.length() - 1);
    return parsedLine;
}

ze_result_t LinuxGlobalOperationsImp::getMemoryStatsUsedByProcess(std::vector<std::string> &fdFileContents, uint64_t &memSize, uint64_t &sharedSize) {
    const std::string memSizeString("drm-total-vram");
    const std::string sharedSizeString("drm-shared-vram");

    auto convertToBytes = [](const std::string &unitOfSize) -> std::uint64_t {
        if (unitOfSize.empty()) {
            return 1;
        } else if (unitOfSize == "KiB") {
            return MemoryConstants::kiloByte;
        } else if (unitOfSize == "MiB") {
            return MemoryConstants::megaByte;
        }
        DEBUG_BREAK_IF(1); // Some unknowm unit is exposed by KMD, need a debug
        return 0;
    };

    for (const auto &fileContents : fdFileContents) {
        const auto parsedLine = parseFdInfoLine(fileContents);
        if (parsedLine.label.starts_with(memSizeString)) {
            memSize += parsedLine.value * convertToBytes(parsedLine.unitOfSize);
        } else if (parsedLine.label.starts_with(sharedSizeString)) {
            sharedSize += parsedLine.value * convertToBytes(parsedLine.unitOfSize);
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t LinuxGlobalOperationsImp::getListOfEnginesUsedByProcess(std::vector<std::string> &fdFileContents, uint32_t &activeEngines) {

    const std::string stringPrefix("drm-cycles-");
    for (const auto &fileContents : fdFileContents) {
        const auto parsedLine = parseFdInfoLine(fileContents);

        if (parsedLine.label.starts_with(stringPrefix) && (parsedLine.value != 0)) {

            std::string engineClass = parsedLine.label.substr(stringPrefix.length());
            auto it = sysfsEngineMapToLevel0EngineType.find(engineClass);
            if (it == sysfsEngineMapToLevel0EngineType.end()) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                             "Error@ %s(): unknown engine type: %s and returning error:0x%x \n", NEO_FUNCTION_NAME, parsedLine.label.c_str(),
                             ZE_RESULT_ERROR_UNKNOWN);
                DEBUG_BREAK_IF(1);
                return ZE_RESULT_ERROR_UNKNOWN;
            }
            activeEngines = activeEngines | it->second;
        }
    }
    return ZE_RESULT_SUCCESS;
}

bool LinuxGlobalOperationsImp::getClientIdFromFdInfo(const std::vector<std::string> &fdFileContents, uint64_t &clientId) {
    const std::string clientIdString("drm-client-id");

    for (const auto &fileContents : fdFileContents) {
        const auto parsedLine = parseFdInfoLine(fileContents);
        if (parsedLine.label == clientIdString) {
            clientId = parsedLine.value;
            return true;
        }
    }

    return false;
}

uint64_t LinuxGlobalOperationsImp::getProcessStartTime(const ::pid_t pid) {
    constexpr uint32_t fieldsBetweenProcessNameAndStartTime = 19u;

    std::vector<std::string> statFileContents;
    if ((ZE_RESULT_SUCCESS != pFsAccess->read("/proc/" + std::to_string(pid) + "/stat", statFileContents)) || statFileContents.empty()) {
        return unknownProcessStartTime;
    }

    const auto &statLine = statFileContents.front();
    const auto processNameEnd = statLine.rfind(')');
    if (std::string::npos == processNameEnd) {
        return unknownProcessStartTime;
    }

    std::istringstream stream(statLine.substr(processNameEnd + 1));
    std::string skippedField;
    for (uint32_t fieldIndex = 0; fieldIndex < fieldsBetweenProcessNameAndStartTime; fieldIndex++) {
        stream >> skippedField;
    }

    uint64_t startTime = unknownProcessStartTime;
    stream >> startTime;
    return stream.fail() ? unknownProcessStartTime : startTime;
}

// Example fdinfo format:
//
// # cat /proc/1383/fdinfo/8
// pos:    0
// flags:  02100002
// mnt_id: 27
// ino:    1386
// drm-driver:     xe
// drm-client-id:  173
// drm-pdev:       0000:4d:00.0
// drm-total-system:       0
// drm-shared-system:      0
// drm-active-system:      0
// drm-resident-system:    0
// drm-purgeable-system:   0
// drm-total-gtt:  264 KiB
// drm-shared-gtt: 0
// drm-active-gtt: 72 KiB
// drm-resident-gtt:       264 KiB
// drm-total-vram0:        65072580 KiB
// drm-shared-vram0:       0
// drm-active-vram0:       65069124 KiB
// drm-resident-vram0:     65072580 KiB
// drm-total-vram1:        63753540 KiB
// drm-shared-vram1:       0
// drm-active-vram1:       63751556 KiB
// drm-resident-vram1:     63753540 KiB
// drm-total-stolen:       0
// drm-shared-stolen:      0
// drm-active-stolen:      0
// drm-resident-stolen:    0
// drm-cycles-bcs: 395
// drm-total-cycles-bcs:   24339816184
// drm-engine-capacity-bcs:        16
// drm-cycles-ccs: 326
// drm-total-cycles-ccs:   24339816184
// drm-engine-capacity-ccs:        2
ze_result_t LinuxGlobalOperationsImp::readClientInfoFromFdInfo(std::map<uint64_t, EngineMemoryPairType> &pidClientMap) {
    std::vector<GpuClientProcess> gpuClientProcesses;
    ze_result_t result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;

    {
        std::vector<::pid_t> processes;
        result = pProcfsAccess->listProcesses(processes);
        if (ZE_RESULT_SUCCESS != result) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Unable to list processes and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
            return result;
        }

        for (auto &&pid : processes) {
            std::vector<int> fds;
            pLinuxSysmanImp->getPidFdsForOpenDevice(pid, fds);
            if (!fds.empty()) {
                gpuClientProcesses.push_back({getProcessStartTime(pid), pid, std::move(fds)});
            }
        }

        std::sort(gpuClientProcesses.begin(), gpuClientProcesses.end(), [](const GpuClientProcess &left, const GpuClientProcess &right) {
            if (left.startTime != right.startTime) {
                return left.startTime < right.startTime;
            }
            return left.pid < right.pid;
        });
    }

    std::set<uint64_t> accountedClientIds;

    // iterate for each process
    for (const auto &gpuClientProcess : gpuClientProcesses) {
        // iterate over all the opened GPU device file descriptors
        uint64_t pid = static_cast<uint64_t>(gpuClientProcess.pid);
        uint32_t activeEngines = 0u; // This contains bit fields of engines used by processes
        uint64_t memSize = 0u;
        uint64_t sharedSize = 0u;
        bool anyClientAccounted = false;
        bool anyClientInherited = false;
        for (const auto &fd : gpuClientProcess.fds) {
            std::string fdInfoPath = "/proc/" + std::to_string(static_cast<int>(pid)) + "/fdinfo/" + std::to_string(fd);
            std::vector<std::string> fdFileContents;
            result = pFsAccess->read(std::move(fdInfoPath), fdFileContents);
            if (ZE_RESULT_SUCCESS != result) {
                if (ZE_RESULT_ERROR_NOT_AVAILABLE == result) {
                    // update the result as Success as ZE_RESULT_ERROR_NOT_AVAILABLE is expected if process exited by the time we are reading it.
                    result = ZE_RESULT_SUCCESS;
                    continue;
                } else {
                    return result;
                }
            }

            uint64_t clientId = 0;
            if (getClientIdFromFdInfo(fdFileContents, clientId) && !accountedClientIds.insert(clientId).second) {
                anyClientInherited = true;
                continue;
            }
            anyClientAccounted = true;

            result = getListOfEnginesUsedByProcess(fdFileContents, activeEngines);
            if (result != ZE_RESULT_SUCCESS) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                             "Error@ %s(): List of engines used by process(%d) with fd(%d) could not be retrieved.\n", NEO_FUNCTION_NAME,
                             pid, fd);
                return result;
            }

            result = getMemoryStatsUsedByProcess(fdFileContents, memSize, sharedSize);
            if (result != ZE_RESULT_SUCCESS) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                             "Error@ %s(): Memory used by process(%d) with fd(%d) could not be retrieved.\n", NEO_FUNCTION_NAME,
                             pid, fd);
                return result;
            }
        }
        if (anyClientInherited && !anyClientAccounted) {
            continue;
        }

        DeviceMemStruct totalDeviceMem = {memSize, sharedSize};
        EngineMemoryPairType engineMemoryPair = {static_cast<int64_t>(activeEngines), totalDeviceMem};
        pidClientMap.emplace(pid, engineMemoryPair);
    }
    return result;
}

// Processes in the form of clients are present in sysfs like this:
// # /sys/class/drm/card0/clients$ ls
// 4  5
// # /sys/class/drm/card0/clients/4$ ls
// busy  name  pid
// # /sys/class/drm/card0/clients/4/busy$ ls
// 0  1  2  3
//
// Number of processes(If one process opened drm device multiple times, then multiple entries will be
// present for same process in clients directory) will be the number of clients
// (For example from above example, processes dirs are 4,5)
// Thus total number of times drm connection opened with this device will be 2.
// process.pid = pid (from above example)
// process.engines -> For each client's busy dir, numbers 0,1,2,3 represent engines and they contain
// accumulated nanoseconds each client spent on engines.
// Thus we traverse each file in busy dir for non-zero time and if we find that file say 0,then we could say that
// this engine 0 is used by process.
ze_result_t LinuxGlobalOperationsImp::readClientInfoFromSysfs(std::map<uint64_t, EngineMemoryPairType> &pidClientMap) {
    std::vector<std::string> clientIds;
    ze_result_t result = pSysfsAccess->scanDirEntries(clientsDir, clientIds);
    if (ZE_RESULT_SUCCESS != result) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to scan directory entries from %s and returning error:0x%x \n", NEO_FUNCTION_NAME, clientsDir.c_str(), ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    for (const auto &clientId : clientIds) {
        // realClientPidPath will be something like: clients/<clientId>/pid
        std::string realClientPidPath = clientsDir + "/" + clientId + "/" + "pid";
        uint64_t pid;
        result = pSysfsAccess->read(realClientPidPath, pid);

        if (ZE_RESULT_SUCCESS != result) {
            std::string bPidString;
            result = pSysfsAccess->read(std::move(realClientPidPath), bPidString);
            if (result == ZE_RESULT_SUCCESS) {
                size_t start = bPidString.find('<');
                size_t end = bPidString.find('>');
                std::string bPid = bPidString.substr(start + 1, end - start - 1);
                pid = std::stoull(bPid, nullptr, 10);
            }
        }

        if (ZE_RESULT_SUCCESS != result) {
            if (ZE_RESULT_ERROR_NOT_AVAILABLE == result) {
                // update the result as Success as ZE_RESULT_ERROR_NOT_AVAILABLE is expected if the "realClientPidPath" folder is empty
                // this condition(when encountered) must not prevent the information accumulated for other clientIds
                // this situation occurs when there is no call modifying result,
                result = ZE_RESULT_SUCCESS;
                continue;
            } else {
                return result;
            }
        }
        // Traverse the clients/<clientId>/busy directory to get accelerator engines used by process
        std::vector<std::string> engineNums = {};
        int64_t engineType = 0;
        std::string busyDirForEngines = clientsDir + "/" + clientId + "/" + "busy";
        result = pSysfsAccess->scanDirEntries(busyDirForEngines, engineNums);
        if (ZE_RESULT_SUCCESS != result) {
            if (ZE_RESULT_ERROR_NOT_AVAILABLE == result) {
                // update the result as Success as ZE_RESULT_ERROR_NOT_AVAILABLE is expected if the "realClientPidPath" folder is empty
                // this condition(when encountered) must not prevent the information accumulated for other clientIds
                // this situation occurs when there is no call modifying result,
                // Here its seen when the last element of clientIds returns ZE_RESULT_ERROR_NOT_AVAILABLE for some reason.
                engineType = ZES_ENGINE_TYPE_FLAG_OTHER; // When busy node is absent assign engine type with ZES_ENGINE_TYPE_FLAG_OTHER
            } else {
                return result;
            }
        }
        // Scan all engine files present in /sys/class/drm/card0/clients/<ClientId>/busy and check
        // whether that engine is used by process
        for (const auto &engineNum : engineNums) {
            uint64_t timeSpent = 0;
            std::string engine = busyDirForEngines + "/" + engineNum;
            result = pSysfsAccess->read(std::move(engine), timeSpent);
            if (ZE_RESULT_SUCCESS != result) {
                if (ZE_RESULT_ERROR_NOT_AVAILABLE == result) {
                    continue;
                } else {
                    return result;
                }
            }
            if (timeSpent > 0) {
                int i915EnginNumber = stoi(engineNum);
                auto i915MapToL0EngineType = engineMap.find(i915EnginNumber);
                zes_engine_type_flags_t val = ZES_ENGINE_TYPE_FLAG_OTHER;
                if (i915MapToL0EngineType != engineMap.end()) {
                    // Found a valid map
                    val = i915MapToL0EngineType->second;
                }
                // In this for loop we want to retrieve the overall engines used by process
                engineType = engineType | val;
            }
        }

        uint64_t memSize = 0;
        std::string realClientTotalMemoryPath = clientsDir + "/" + clientId + "/" + "total_device_memory_buffer_objects" + "/" + "created_bytes";
        result = pSysfsAccess->read(realClientTotalMemoryPath, memSize);
        if (ZE_RESULT_SUCCESS != result) {
            if (ZE_RESULT_ERROR_NOT_AVAILABLE != result) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read memory size from:%s and returning error:0x%x \n", NEO_FUNCTION_NAME, realClientTotalMemoryPath.c_str(), result);
                return result;
            }
        }

        uint64_t sharedMemSize = 0;
        std::string realClientTotalSharedMemoryPath = clientsDir + "/" + clientId + "/" + "total_device_memory_buffer_objects" + "/" + "imported_bytes";
        result = pSysfsAccess->read(realClientTotalSharedMemoryPath, sharedMemSize);
        if (ZE_RESULT_SUCCESS != result) {
            if (ZE_RESULT_ERROR_NOT_AVAILABLE != result) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to read shared memory size from:%s and returning error:0x%x \n", NEO_FUNCTION_NAME, realClientTotalSharedMemoryPath.c_str(), result);
                return result;
            }
        }
        DeviceMemStruct totalDeviceMem = {memSize, sharedMemSize};
        EngineMemoryPairType engineMemoryPair = {engineType, totalDeviceMem};
        auto ret = pidClientMap.emplace(pid, engineMemoryPair);
        if (ret.second == false) {
            // insertion failed as entry with same pid already exists in map
            // Now update the EngineMemoryPairType field for the existing pid entry
            EngineMemoryPairType updateEngineMemoryPair;
            auto pidEntryFromMap = pidClientMap.find(pid);
            auto existingEngineType = pidEntryFromMap->second.engineTypeField;
            auto existingdeviceMemorySize = pidEntryFromMap->second.deviceMemStructField.deviceMemorySize;
            auto existingdeviceSharedMemorySize = pidEntryFromMap->second.deviceMemStructField.deviceSharedMemorySize;
            updateEngineMemoryPair.engineTypeField = existingEngineType | engineMemoryPair.engineTypeField;
            updateEngineMemoryPair.deviceMemStructField.deviceMemorySize = existingdeviceMemorySize + engineMemoryPair.deviceMemStructField.deviceMemorySize;
            updateEngineMemoryPair.deviceMemStructField.deviceSharedMemorySize = existingdeviceSharedMemorySize + engineMemoryPair.deviceMemStructField.deviceSharedMemorySize;
            pidClientMap[pid] = updateEngineMemoryPair;
        }
        result = ZE_RESULT_SUCCESS;
    }

    return result;
}

ze_result_t LinuxGlobalOperationsImp::scanProcessesState(std::vector<zes_process_state_t> &pProcessList) {
    ze_result_t result = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    // Create a map with unique pid as key and EngineMemoryPairType as value
    std::map<uint64_t, EngineMemoryPairType> pidClientMap;

    result = pLinuxSysmanImp->getSysmanKmdInterface()->clientInfoAvailableInFdInfo() ? readClientInfoFromFdInfo(pidClientMap) : readClientInfoFromSysfs(pidClientMap);

    // iterate through all elements of pidClientMap
    for (auto itr = pidClientMap.begin(); itr != pidClientMap.end(); ++itr) {
        zes_process_state_t process{};
        process.processId = static_cast<uint32_t>(itr->first);
        process.memSize = itr->second.deviceMemStructField.deviceMemorySize;
        process.sharedSize = itr->second.deviceMemStructField.deviceSharedMemorySize;
        process.engines = static_cast<uint32_t>(itr->second.engineTypeField);
        pProcessList.push_back(process);
    }
    return result;
}

void LinuxGlobalOperationsImp::getRepairStatus(zes_device_state_t *pState) {
    SysmanProductHelper *pSysmanProductHelper = pLinuxSysmanImp->getSysmanProductHelper();
    if (pSysmanProductHelper->isRepairStatusSupported()) {
        bool ifrStatus = false;
        auto pFwInterface = pLinuxSysmanImp->getFwUtilInterface();
        if (pFwInterface != nullptr) {
            ze_result_t result = pFwInterface->fwIfrApplied(ifrStatus);
            if (result == ZE_RESULT_SUCCESS) {
                pState->repaired = ZES_REPAIR_STATUS_NOT_PERFORMED;
                if (ifrStatus) {
                    pState->reset |= ZES_RESET_REASON_FLAG_REPAIR;
                    pState->repaired = ZES_REPAIR_STATUS_PERFORMED;
                }
            }
        }
    }
}

void LinuxGlobalOperationsImp::getTimerResolution(double *pTimerResolution) {
    auto hwDeviceId = pLinuxSysmanImp->getSysmanHwDeviceIdInstance();
    *pTimerResolution = pLinuxSysmanImp->getParentSysmanDeviceImp()->getTimerResolution();
}

ze_result_t LinuxGlobalOperationsImp::deviceGetState(zes_device_state_t *pState) {
    pState->repaired = ZES_REPAIR_STATUS_UNSUPPORTED;
    auto pSysmanKmdInterface = pLinuxSysmanImp->getSysmanKmdInterface();
    pSysmanKmdInterface->getWedgedStatus(pLinuxSysmanImp, pState);
    getRepairStatus(pState);

    // Fill extension structures if provided in pNext chain
    void *pNext = const_cast<void *>(pState->pNext);
    while (pNext) {
        auto *pBase = static_cast<zes_base_state_t *>(pNext);
        if (pBase->stype == ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE) {
            auto *pExt = reinterpret_cast<zes_device_ext_state_t *>(pBase);
            pExt->flags = getDeviceStateExtFlags();
            break;
        }
        pNext = const_cast<void *>(pBase->pNext);
    }

    return ZE_RESULT_SUCCESS;
}

bool LinuxGlobalOperationsImp::isDevicePciPathAccessible() {
    // The device PCI path (e.g. /sys/bus/pci/devices/0000:03:00.0) must be reachable
    // to be able to probe the device. If it cannot be accessed, the device state
    // cannot be determined.
    const std::string devicePciPath = pSysfsAccess->getDevicePciPath();
    return pFsAccess->directoryExists(devicePciPath);
}

bool LinuxGlobalOperationsImp::isDrmIoctlOk() {
    // Probe device health with a DRM get-version IOCTL.
    // A device that is wedged returns an error for this IOCTL.
    // Sysman keeps the device node closed while idle, so the file descriptor is
    // only valid for the lifetime of this scoped instance. Without it the
    // descriptor is -1 and the IOCTL would fail on a perfectly healthy device.
    auto hwDeviceId = pLinuxSysmanImp->getSysmanHwDeviceIdInstance();
    return NEO::Drm::isDrmSupported(hwDeviceId.getFileDescriptor());
}

zes_device_state_ext_flags_t LinuxGlobalOperationsImp::getDeviceStateExtFlags() {
    auto pSysmanKmdInterface = pLinuxSysmanImp->getSysmanKmdInterface();

    // If the device PCI path cannot be accessed, the GPU is lost.
    if (!isDevicePciPathAccessible()) {
        return ZES_INTEL_DEVICE_STATE_EXP_FLAG_GPU_LOST;
    }

    if (pSysmanKmdInterface->isDeviceInFdoMode()) {
        return ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_SURVIVABILITY | ZES_DEVICE_STATE_EXT_FLAG_FLASH_OVERRIDE;
    }

    if (pSysmanKmdInterface->isDeviceInSurvivabilityMode()) {
        return ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_SURVIVABILITY;
    }

    if (pLinuxSysmanImp->isPowerOffPending()) {
        return ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_INTEL_DEVICE_STATE_EXP_FLAG_POWER_OFF_PENDING;
    }

    // The PCI path exists but no kernel driver is bound to the device.
    if (!pSysmanKmdInterface->isDriverLoaded()) {
        return ZES_INTEL_DEVICE_STATE_EXP_FLAG_DRIVER_NOT_LOADED;
    }

    // PCI path is available: probe the device with a DRM get-version IOCTL.
    // If it fails (or the device was already flagged wedged), the device is wedged;
    // otherwise it is operating normally.
    if (pLinuxSysmanImp->isDeviceInWedgedState || !isDrmIoctlOk()) {
        return ZES_DEVICE_STATE_EXT_FLAG_WEDGED;
    }

    return ZES_DEVICE_STATE_EXT_FLAG_NORMAL;
}

ze_result_t LinuxGlobalOperationsImp::getPowerOffReasonExp(zes_intel_device_power_off_reason_exp_t *pReason) {
    zes_intel_device_power_off_reason_exp_flags_t reasons = 0;
    ze_result_t result = pLinuxSysmanImp->readPowerOffReasons(reasons);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    pReason->reasons = reasons;
    return ZE_RESULT_SUCCESS;
}

std::string LinuxGlobalOperationsImp::getGpuGeneration() {
    return pLinuxSysmanImp->getSysmanProductHelper()->getGpuGeneration();
}

ze_result_t LinuxGlobalOperationsImp::memoryGetPageOfflineStateExp(zes_intel_mem_page_status_exp_t pageStatus, uint32_t *pCount, zes_intel_mem_page_info_exp_t *pPageOfflineInfo) {
    std::vector<MemPageInfo> pageList;
    ze_result_t result = NetlinkRetiredPages::getPages(pLinuxSysmanImp->getDevicePciBdf(), pageList);
    if (result == ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
        return pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess, pageStatus, pCount, memPageInfoList, pPageOfflineInfo);
    }
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint32_t pageCount = static_cast<uint32_t>(std::count_if(pageList.begin(), pageList.end(),
                                                             [pageStatus](const MemPageInfo &info) { return info.pageStatus == pageStatus; }));
    if (*pCount == 0) {
        *pCount = pageCount;
        return ZE_RESULT_SUCCESS;
    }
    *pCount = std::min(*pCount, pageCount);

    uint32_t index = 0;
    for (auto it = pageList.begin(); it != pageList.end() && index < *pCount; ++it) {
        if (it->pageStatus == pageStatus) {
            pPageOfflineInfo[index].pageAddress = it->pageAddress;
            pPageOfflineInfo[index].pageSize = it->pageSize;
            index++;
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t LinuxGlobalOperationsImp::getMaxMemoryOfflinePages(uint32_t *pMaxOfflinePages) {
    ze_result_t result = NetlinkRetiredPages::getMaxPages(pLinuxSysmanImp->getDevicePciBdf(), pMaxOfflinePages);
    if (result == ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
        return pSysmanProductHelper->getMaxMemoryOfflinePages(pSysfsAccess, pMaxOfflinePages);
    }
    return result;
}

ze_result_t LinuxGlobalOperationsImp::getSocUid(zes_uuid_t *pSocUid) {
    return pSysmanProductHelper->getSocUid(pSysfsAccess, pSocUid);
}

ze_result_t LinuxGlobalOperationsImp::getDeviceHealthStatus(zes_device_health_status_ext_t *pHealth) {
    std::string healthStr;
    ze_result_t result = pSysfsAccess->read(gpuHealthSysfsNode, healthStr);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    if (healthStr == "ok") {
        *pHealth = ZES_DEVICE_HEALTH_STATUS_EXT_OK;
    } else if (healthStr == "warning") {
        *pHealth = ZES_DEVICE_HEALTH_STATUS_EXT_WARNING;
    } else if (healthStr == "critical") {
        *pHealth = ZES_DEVICE_HEALTH_STATUS_EXT_CRITICAL;
    } else if (healthStr == "failed") {
        *pHealth = ZES_DEVICE_HEALTH_STATUS_EXT_FAILED;
    } else {
        return ZE_RESULT_ERROR_UNKNOWN;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t LinuxGlobalOperationsImp::setDeviceHealthStatus(zes_device_health_status_ext_t health) {
    std::string_view healthStr;
    switch (health) {
    case ZES_DEVICE_HEALTH_STATUS_EXT_OK:
        healthStr = "ok";
        break;
    case ZES_DEVICE_HEALTH_STATUS_EXT_WARNING:
        healthStr = "warning";
        break;
    case ZES_DEVICE_HEALTH_STATUS_EXT_CRITICAL:
        healthStr = "critical";
        break;
    case ZES_DEVICE_HEALTH_STATUS_EXT_FAILED:
        healthStr = "failed";
        break;
    default:
        return ZE_RESULT_ERROR_INVALID_ARGUMENT;
    }
    return pSysfsAccess->write(gpuHealthSysfsNode, healthStr);
}

LinuxGlobalOperationsImp::LinuxGlobalOperationsImp(OsSysman *pOsSysman) {
    pLinuxSysmanImp = static_cast<LinuxSysmanImp *>(pOsSysman);
    pSysfsAccess = &pLinuxSysmanImp->getSysfsAccess();
    pProcfsAccess = &pLinuxSysmanImp->getProcfsAccess();
    pFsAccess = &pLinuxSysmanImp->getFsAccess();
    pSysmanProductHelper = pLinuxSysmanImp->getSysmanProductHelper();
}

OsGlobalOperations *OsGlobalOperations::create(OsSysman *pOsSysman) {
    LinuxGlobalOperationsImp *pLinuxGlobalOperationsImp = new LinuxGlobalOperationsImp(pOsSysman);
    return static_cast<OsGlobalOperations *>(pLinuxGlobalOperationsImp);
}

} // namespace Sysman
} // namespace L0
