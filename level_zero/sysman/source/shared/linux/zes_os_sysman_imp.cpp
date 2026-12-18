/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/shared/linux/zes_os_sysman_imp.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/sleep.h"
#include "shared/source/helpers/string.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/os_interface/linux/drm_neo.h"
#include "shared/source/os_interface/linux/file_descriptor.h"
#include "shared/source/os_interface/linux/pci_path.h"
#include "shared/source/os_interface/linux/pmt_util.h"
#include "shared/source/os_interface/linux/system_info.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/directory.h"

#include "level_zero/core/source/driver/driver.h"
#include "level_zero/sysman/source/api/diagnostics/sysman_diagnostics.h"
#include "level_zero/sysman/source/api/ecc/sysman_ecc_imp.h"
#include "level_zero/sysman/source/api/engine/sysman_engine.h"
#include "level_zero/sysman/source/api/fan/sysman_fan.h"
#include "level_zero/sysman/source/api/firmware/sysman_firmware.h"
#include "level_zero/sysman/source/api/frequency/sysman_frequency.h"
#include "level_zero/sysman/source/api/global_operations/sysman_global_operations_imp.h"
#include "level_zero/sysman/source/api/memory/sysman_memory.h"
#include "level_zero/sysman/source/api/pci/linux/sysman_os_pci_imp.h"
#include "level_zero/sysman/source/api/pci/sysman_pci.h"
#include "level_zero/sysman/source/api/pci/sysman_pci_utils.h"
#include "level_zero/sysman/source/api/power/sysman_power.h"
#include "level_zero/sysman/source/api/ras/sysman_ras.h"
#include "level_zero/sysman/source/api/standby/sysman_standby.h"
#include "level_zero/sysman/source/api/temperature/sysman_temperature.h"
#include "level_zero/sysman/source/api/vf_management/sysman_vf_management.h"
#include "level_zero/sysman/source/device/sysman_device_imp.h"
#include "level_zero/sysman/source/shared/firmware_util/sysman_firmware_util.h"
#include "level_zero/sysman/source/shared/linux/kmd_interface/sysman_kmd_interface.h"
#include "level_zero/sysman/source/shared/linux/pmu/sysman_pmu.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/shared/linux/sysman_fs_access_interface.h"

#include <algorithm>
#include <cstdlib>

namespace L0 {
namespace Sysman {

const std::string LinuxSysmanImp::deviceDir("device");

const std::map<std::string, zes_device_power_event_reason_ext_flags_t> alertReasonToPowerEventReasonMap = {
    {"none", 0},
    {"unknown", 0},
    {"Firmware Download", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_FIRMWARE_DOWNLOAD},
    {"Thermal Trip", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_THERMAL_TRIP},
    {"OOB Request", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_OOB_REQUEST},
    {"OOB Reset", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_OOB_RESET},
    {"Catastrophic", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_CATASTROPHIC_ERROR}};

static_assert(static_cast<uint32_t>(ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_FIRMWARE_DOWNLOAD) == static_cast<uint32_t>(ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_FIRMWARE_DOWNLOAD));
static_assert(static_cast<uint32_t>(ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_THERMAL_TRIP) == static_cast<uint32_t>(ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_THERMAL_TRIP));
static_assert(static_cast<uint32_t>(ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_ALERT) == static_cast<uint32_t>(ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_OOB_REQUEST));
static_assert(static_cast<uint32_t>(ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_RESET) == static_cast<uint32_t>(ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_OOB_RESET));
static_assert(static_cast<uint32_t>(ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_CATASTROPHIC_ERROR) == static_cast<uint32_t>(ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_CATASTROPHIC_ERROR));

ze_result_t LinuxSysmanImp::init() {
    subDeviceCount = NEO::GfxCoreHelper::getSubDevicesCount(&pParentSysmanDeviceImp->getHardwareInfo());
    if (subDeviceCount == 1) {
        subDeviceCount = 0;
    }

    NEO::OSInterface &osInterface = *pParentSysmanDeviceImp->getRootDeviceEnvironment().osInterface;
    if (osInterface.getDriverModel()->getDriverModelType() != NEO::DriverModelType::drm) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    osInterface.getDriverModel()->cleanup();

    pSysmanProductHelper = SysmanProductHelper::create(getProductFamily());
    DEBUG_BREAK_IF(nullptr == pSysmanProductHelper);

    if (sysmanInitFromCore) {
        if (pSysmanProductHelper->isZesInitSupported()) {
            sysmanInitFromCore = false;
        } else {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                         "%s", "Sysman Initialization already happened via zeInit\n");
            return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        }
    }

    pSysmanKmdInterface = SysmanKmdInterface::create(*getDrm(), pSysmanProductHelper.get());
    auto result = pSysmanKmdInterface->initAllAccessInterfaces(*getDrm());
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }
    pSysmanKmdInterface->setSysmanDeviceDirName(getSysmanDeviceImp()->getRootDeviceEnvironment().getHardwareInfo()->capabilityTable.isIntegratedDevice);
    pFsAccess = pSysmanKmdInterface->getFsAccess();
    pProcfsAccess = pSysmanKmdInterface->getProcFsAccess();
    pSysfsAccess = pSysmanKmdInterface->getSysFsAccess();
    getPciUuid();

    devicePciBdf = pSysfsAccess->getDevicePciBdf();
    auto sysmanHwDeviceId = getSysmanHwDeviceIdInstance();
    int myDeviceFd = sysmanHwDeviceId.getFileDescriptor();
    rootPath = NEO::getPciRootPath(myDeviceFd).value_or("");
    pSysfsAccess->getRealPath(deviceDir, gtDevicePath);

    // Populate pciBdfInfo from driver model for normal mode
    const auto pciBusInfo = pParentSysmanDeviceImp->getRootDeviceEnvironment().osInterface->getDriverModel()->getPciBusInfo();
    pciBdfInfo.pciDomain = static_cast<uint32_t>(pciBusInfo.pciDomain);
    pciBdfInfo.pciBus = static_cast<uint32_t>(pciBusInfo.pciBus);
    pciBdfInfo.pciDevice = static_cast<uint32_t>(pciBusInfo.pciDevice);
    pciBdfInfo.pciFunction = static_cast<uint32_t>(pciBusInfo.pciFunction);

    pPmuInterface = PmuInterface::create(this);
    setDriverName(getDrm()->getDrmVersion(getDrm()->getFileDescriptor()));

    return result;
}

ze_result_t LinuxSysmanImp::getResult(int err) {
    if ((EPERM == err) || (EACCES == err)) {
        return ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    } else if (ENOENT == err) {
        return ZE_RESULT_ERROR_NOT_AVAILABLE;
    } else if (EBUSY == err) {
        return ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE;
    } else if (EAGAIN == err) {
        return ZE_RESULT_NOT_READY;
    } else {
        return ZE_RESULT_ERROR_UNKNOWN;
    }
}

ze_result_t LinuxSysmanImp::getPmtResult(int err) {
    auto result = getResult(err);
    if (ZE_RESULT_ERROR_UNKNOWN == result) {
        if (ENODATA == err) {
            return ZE_RESULT_ERROR_DEVICE_IN_LOW_POWER_STATE;
        }
    }
    return result;
}

std::string &LinuxSysmanImp::getDriverName() {
    return driverName;
}

SysmanHwDeviceIdDrm::SingleInstance LinuxSysmanImp::getSysmanHwDeviceIdInstance() {
    UNRECOVERABLE_IF(!getDrm() || !getDrm()->getHwDeviceId());
    return static_cast<SysmanHwDeviceIdDrm *>(getDrm()->getHwDeviceId().get())->getSingleInstance();
}

NEO::Drm *LinuxSysmanImp::getDrm() {
    const auto &osInterface = *pParentSysmanDeviceImp->getRootDeviceEnvironment().osInterface;
    return osInterface.getDriverModel()->as<NEO::Drm>();
}

static std::string modifyPathOnLevel(std::string realPciPath, uint8_t nLevel) {
    size_t loc;
    // we need to change the absolute path to 'nLevel' levels up
    while (nLevel > 0) {
        loc = realPciPath.find_last_of('/');
        if (loc == std::string::npos) {
            break;
        }
        realPciPath = realPciPath.substr(0, loc);
        nLevel--;
    }
    return realPciPath;
}
std::string LinuxSysmanImp::getPciRootPortDirectoryPath(std::string realPciPath) {
    // the rootport is always the first pci folder after the pcie slot.
    //    +-[0000:89]-+-00.0
    // |           +-00.1
    // |           +-00.2
    // |           +-00.4
    // |           \-02.0-[8a-8e]----00.0-[8b-8e]--+-01.0-[8c-8d]----00.0
    // |                                           \-02.0-[8e]--+-00.0
    // |                                                        +-00.1
    // |                                                        \-00.2
    // /sys/devices/pci0000:89/0000:89:02.0/0000:8a:00.0/0000:8b:01.0/0000:8c:00.0
    // '/sys/devices/pci0000:89/0000:89:02.0/' will always be the same distance.
    // from 0000:8c:00.0 i.e the 3rd PCI address from the gt tile
    return modifyPathOnLevel(std::move(realPciPath), 3);
}

std::string LinuxSysmanImp::getAlertReasonFilePath() {
    const std::string alertReasonFile = getSysmanKmdInterface()->getNodeFileName(NodeName::amcAlertReason);
    if (alertReasonFile.empty()) {
        return {};
    }
    const std::string devicePciPath = pSysfsAccess->getDevicePciPath();
    if (devicePciPath.empty()) {
        return {};
    }
    return devicePciPath + "/" + alertReasonFile;
}

std::string LinuxSysmanImp::getIntelGraphicsHwmonDir(const std::string &hwmonName) {
    const std::lock_guard<std::mutex> lock(this->hwmonDirLock);
    if (auto it = this->hwmonNameToDir.find(hwmonName); it != this->hwmonNameToDir.end()) {
        return it->second;
    }

    const std::string devicePciPath = this->pSysmanKmdInterface->getSysFsAccess()->getDevicePciPath();
    if (devicePciPath.empty()) {
        return {};
    }

    auto pKmdFsAccess = this->pSysmanKmdInterface->getFsAccess();
    const std::string hwmonBaseDir = devicePciPath + "/hwmon";
    std::vector<std::string> listOfAllHwmonDirs = {};
    if (ZE_RESULT_SUCCESS != pKmdFsAccess->listDirectory(hwmonBaseDir, listOfAllHwmonDirs)) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to list directory %s \n", NEO_FUNCTION_NAME, hwmonBaseDir.c_str());
        return {};
    }

    for (const auto &hwmonDirEntry : listOfAllHwmonDirs) {
        const std::string hwmonNameFile = hwmonBaseDir + "/" + hwmonDirEntry + "/name";
        std::string name;
        if (ZE_RESULT_SUCCESS != pKmdFsAccess->read(hwmonNameFile, name)) {
            continue;
        }
        if (name == hwmonName) {
            const std::string hwmonDir = hwmonBaseDir + "/" + hwmonDirEntry;
            this->hwmonNameToDir[hwmonName] = hwmonDir;
            return hwmonDir;
        }
    }

    PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): hwmon directory not found\n", NEO_FUNCTION_NAME);
    return {};
}

void LinuxSysmanImp::clearHwmonDirCache() {
    const std::lock_guard<std::mutex> lock(this->hwmonDirLock);
    this->hwmonNameToDir.clear();
}

std::string LinuxSysmanImp::getIntelGraphicsHwmonFile(uint32_t subdeviceId, bool isSubdevice, NodeName nodeName) {
    const std::string fileName = this->pSysmanKmdInterface->getNodeFileName(nodeName);
    if (fileName.empty()) {
        return {};
    }

    const std::string hwmonDir = this->getIntelGraphicsHwmonDir(this->pSysmanKmdInterface->getHwmonName(subdeviceId, isSubdevice));
    if (hwmonDir.empty()) {
        return {};
    }

    const std::string hwmonFile = hwmonDir + "/" + fileName;
    return this->pSysmanKmdInterface->getFsAccess()->fileExists(hwmonFile) ? hwmonFile : std::string{};
}

bool LinuxSysmanImp::isPowerEventPending() {
    if (getAlertReasonFilePath().empty()) {
        return false;
    }
    zes_device_power_event_reason_ext_flags_t reasons = 0;
    return (readPowerEventReasons(reasons) == ZE_RESULT_SUCCESS) && (reasons != 0);
}

ze_result_t LinuxSysmanImp::readAlertReasonLines(std::vector<std::string> &alertReasonLines) {
    const std::string alertReasonSysFsNodeName = getAlertReasonFilePath();
    if (alertReasonSysFsNodeName.empty()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Alert reason node is unavailable and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    ze_result_t result = pFsAccess->read(alertReasonSysFsNodeName, alertReasonLines);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): FsAccess->read() failed to read %s and returning error:0x%x \n", NEO_FUNCTION_NAME, alertReasonSysFsNodeName.c_str(), result);
    }
    return result;
}

ze_result_t LinuxSysmanImp::readPowerOffReasons(zes_intel_device_power_off_reason_exp_flags_t &reasons) {
    std::vector<std::string> alertReasonLines = {};
    ze_result_t result = readAlertReasonLines(alertReasonLines);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    if (alertReasonLines.empty()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): No alert reason reported \n", NEO_FUNCTION_NAME);
        DEBUG_BREAK_IF(1);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    const std::string &alertReason = alertReasonLines.front();
    auto alertReasonFlag = alertReasonToPowerEventReasonMap.find(alertReason);
    if (alertReasonFlag == alertReasonToPowerEventReasonMap.end()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Unrecognized alert reason %s reported \n", NEO_FUNCTION_NAME, alertReason.c_str());
        DEBUG_BREAK_IF(1);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    reasons = static_cast<zes_intel_device_power_off_reason_exp_flags_t>(alertReasonFlag->second);
    return ZE_RESULT_SUCCESS;
}

ze_result_t LinuxSysmanImp::readPowerEventReasons(zes_device_power_event_reason_ext_flags_t &reasons) {
    std::vector<std::string> alertReasonLines = {};
    ze_result_t result = readAlertReasonLines(alertReasonLines);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    reasons = 0;
    if (alertReasonLines.empty()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): No alert reason reported \n", NEO_FUNCTION_NAME);
        return ZE_RESULT_SUCCESS;
    }

    const std::string &alertReason = alertReasonLines.front();
    auto alertReasonFlag = alertReasonToPowerEventReasonMap.find(alertReason);
    if (alertReasonFlag == alertReasonToPowerEventReasonMap.end()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Unrecognized alert reason %s reported \n", NEO_FUNCTION_NAME, alertReason.c_str());
        return ZE_RESULT_SUCCESS;
    }

    reasons = alertReasonFlag->second;
    return ZE_RESULT_SUCCESS;
}

std::string LinuxSysmanImp::getPciCardBusDirectoryPath(std::string realPciPath) {
    // the cardbus is always the second pci folder after the pcie slot.
    //    +-[0000:89]-+-00.0
    // |           +-00.1
    // |           +-00.2
    // |           +-00.4
    // |           \-02.0-[8a-8e]----00.0-[8b-8e]--+-01.0-[8c-8d]----00.0
    // |                                           \-02.0-[8e]--+-00.0
    // |                                                        +-00.1
    // |                                                        \-00.2
    // /sys/devices/pci0000:89/0000:89:02.0/0000:8a:00.0/0000:8b:01.0/0000:8c:00.0
    // '/sys/devices/pci0000:89/0000:89:02.0/0000:8a:00.0/' will always be the same distance.
    // from 0000:8c:00.0 i.e the 2nd PCI address from the gt tile.
    return modifyPathOnLevel(std::move(realPciPath), 2);
}

FsAccessInterface &LinuxSysmanImp::getFsAccess() {
    UNRECOVERABLE_IF(nullptr == pFsAccess);
    return *pFsAccess;
}

ProcFsAccessInterface &LinuxSysmanImp::getProcfsAccess() {
    UNRECOVERABLE_IF(nullptr == pProcfsAccess);
    return *pProcfsAccess;
}

SysFsAccessInterface &LinuxSysmanImp::getSysfsAccess() {
    UNRECOVERABLE_IF(nullptr == pSysfsAccess);
    return *pSysfsAccess;
}

SysmanDeviceImp *LinuxSysmanImp::getSysmanDeviceImp() {
    return pParentSysmanDeviceImp;
}

const NEO::HardwareInfo &LinuxSysmanImp::getHardwareInfo() const {
    return pParentSysmanDeviceImp->getHardwareInfo();
}

PRODUCT_FAMILY LinuxSysmanImp::getProductFamily() const {
    return pParentSysmanDeviceImp->getProductFamily();
}

uint32_t LinuxSysmanImp::getSubDeviceCount() {
    return subDeviceCount;
}

SysmanProductHelper *LinuxSysmanImp::getSysmanProductHelper() {
    UNRECOVERABLE_IF(nullptr == pSysmanProductHelper);
    return pSysmanProductHelper.get();
}

LinuxSysmanImp::LinuxSysmanImp(SysmanDeviceImp *pParentSysmanDeviceImp) {
    this->pParentSysmanDeviceImp = pParentSysmanDeviceImp;
    executionEnvironment = pParentSysmanDeviceImp->getExecutionEnvironment();
    rootDeviceIndex = pParentSysmanDeviceImp->getRootDeviceIndex();
}

void LinuxSysmanImp::createFwUtilInterface() {
    if (isDeviceInSurvivabilityMode()) {
        pFwUtilInterface = FirmwareUtil::create(pciBdfInfo.pciDomain, pciBdfInfo.pciBus, pciBdfInfo.pciDevice, pciBdfInfo.pciFunction);
    } else {
        const auto pciBusInfo = pParentSysmanDeviceImp->getRootDeviceEnvironment().osInterface->getDriverModel()->getPciBusInfo();
        const uint16_t domain = static_cast<uint16_t>(pciBusInfo.pciDomain);
        const uint8_t bus = static_cast<uint8_t>(pciBusInfo.pciBus);
        const uint8_t device = static_cast<uint8_t>(pciBusInfo.pciDevice);
        const uint8_t function = static_cast<uint8_t>(pciBusInfo.pciFunction);

        pFwUtilInterface = FirmwareUtil::create(domain, bus, device, function);
    }
}

FirmwareUtil *LinuxSysmanImp::getFwUtilInterface() {
    const std::lock_guard<std::mutex> lock(this->fwLock);
    if (pFwUtilInterface == nullptr) {
        createFwUtilInterface();
    }
    return pFwUtilInterface;
}

void LinuxSysmanImp::releaseFwUtilInterface() {
    if (nullptr != pFwUtilInterface) {
        delete pFwUtilInterface;
        pFwUtilInterface = nullptr;
    }
}

LinuxSysmanImp::~LinuxSysmanImp() {
    if (nullptr != pPmuInterface) {
        delete pPmuInterface;
        pPmuInterface = nullptr;
    }
    releaseFwUtilInterface();
}

void LinuxSysmanImp::getPidFdsForOpenDevice(const ::pid_t pid, std::vector<int> &deviceFds) {
    // Return a list of all the file descriptors of this process that point to this device
    std::vector<int> fds;
    deviceFds.clear();
    if (ZE_RESULT_SUCCESS != pProcfsAccess->getFileDescriptors(pid, fds)) {
        // Process exited. Not an error. Just ignore.
        return;
    }
    for (auto &&fd : fds) {
        std::string file;
        if (pProcfsAccess->getFileName(pid, fd, file) != ZE_RESULT_SUCCESS) {
            // Process closed this file. Not an error. Just ignore.
            continue;
        }
        if (pSysfsAccess->isMyDeviceFile(std::move(file))) {
            deviceFds.push_back(fd);
        }
    }
}

ze_result_t LinuxSysmanImp::gpuProcessCleanup(ze_bool_t force) {
    ::pid_t myPid = pProcfsAccess->myProcessId();
    std::vector<::pid_t> processes;
    std::vector<int> myPidFds;
    ze_result_t result = pProcfsAccess->listProcesses(processes);
    if (ZE_RESULT_SUCCESS != result) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                     "gpuProcessCleanup: listProcesses() failed with error code: %ld\n", result);
        return result;
    }

    for (auto &&pid : processes) {
        std::vector<int> fds;
        getPidFdsForOpenDevice(pid, fds);
        if (pid == myPid) {
            // L0 is expected to have this file open.
            // Keep list of fds. Close before unbind.
            myPidFds = fds;
            continue;
        }
        if (!fds.empty()) {
            if (force) {
                pProcfsAccess->kill(pid);
            } else {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Device in use by another process, returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE);
                return ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE;
            }
        }
    }

    for (auto &&fd : myPidFds) {
        // Close open filedescriptors to the device
        // before unbinding device.
        // From this point forward, there is no
        // graceful way to fail the reset call.
        // All future ze calls by this process for this
        // device will fail.
        NEO::SysCalls::close(fd);
    }
    return ZE_RESULT_SUCCESS;
}

void LinuxSysmanImp::releaseSysmanDeviceResources() {
    this->clearHwmonDirCache();
    getSysmanDeviceImp()->pEngineHandleContext->releaseEngines();
    getSysmanDeviceImp()->pRasHandleContext->releaseRasHandles();
    getSysmanDeviceImp()->pMemoryHandleContext->releaseMemoryHandles();
    getSysmanDeviceImp()->pTempHandleContext->releaseTemperatureHandles();
    getSysmanDeviceImp()->pPowerHandleContext->releasePowerHandles();
    if (!diagnosticsReset) {
        getSysmanDeviceImp()->pDiagnosticsHandleContext->releaseDiagnosticsHandles();
    }
    getSysmanDeviceImp()->pFirmwareHandleContext->releaseFwHandles();
    if (!diagnosticsReset) {
        releaseFwUtilInterface();
    }
}

ze_result_t LinuxSysmanImp::reInitSysmanDeviceResources() {
    if (!diagnosticsReset) {
        if (pFwUtilInterface == nullptr) {
            createFwUtilInterface();
        }
    }
    if (getSysmanDeviceImp()->pRasHandleContext->isRasInitDone()) {
        getSysmanDeviceImp()->pRasHandleContext->init(getSubDeviceCount());
    }
    if (getSysmanDeviceImp()->pEngineHandleContext->isEngineInitDone()) {
        getSysmanDeviceImp()->pEngineHandleContext->init(getSubDeviceCount());
    }
    if (!diagnosticsReset) {
        if (getSysmanDeviceImp()->pDiagnosticsHandleContext->isDiagnosticsInitDone()) {
            getSysmanDeviceImp()->pDiagnosticsHandleContext->init();
        }
    }
    diagnosticsReset = false;
    isMemoryDiagnostics = false;
    if (getSysmanDeviceImp()->pFirmwareHandleContext->isFirmwareInitDone()) {
        getSysmanDeviceImp()->pFirmwareHandleContext->init();
    }
    if (getSysmanDeviceImp()->pMemoryHandleContext->isMemoryInitDone()) {
        getSysmanDeviceImp()->pMemoryHandleContext->init(getSubDeviceCount());
    }
    if (getSysmanDeviceImp()->pTempHandleContext->isTempInitDone()) {
        getSysmanDeviceImp()->pTempHandleContext->init(getSubDeviceCount());
    }
    if (getSysmanDeviceImp()->pPowerHandleContext->isPowerInitDone()) {
        getSysmanDeviceImp()->pPowerHandleContext->init(getSubDeviceCount());
    }
    return ZE_RESULT_SUCCESS;
}

void LinuxSysmanImp::reInitSysmanDeviceCache() {
    if (getSysmanDeviceImp()->pGlobalOperations != nullptr) {
        auto pGlobalOpsImp = static_cast<L0::Sysman::GlobalOperationsImp *>(getSysmanDeviceImp()->pGlobalOperations);
        pGlobalOpsImp->clearCaches();
    }

    if (getSysmanDeviceImp()->pTempHandleContext->isTempInitDone()) {
        getSysmanDeviceImp()->pTempHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pPowerHandleContext->isPowerInitDone()) {
        getSysmanDeviceImp()->pPowerHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pEngineHandleContext->isEngineInitDone()) {
        getSysmanDeviceImp()->pEngineHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pFrequencyHandleContext->isFrequencyInitDone()) {
        getSysmanDeviceImp()->pFrequencyHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pFanHandleContext->isFanInitDone()) {
        getSysmanDeviceImp()->pFanHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pStandbyHandleContext->isStandbyInitDone()) {
        getSysmanDeviceImp()->pStandbyHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pPci != nullptr) {
        getSysmanDeviceImp()->pPci->init();
    }
    if (getSysmanDeviceImp()->pEcc != nullptr) {
        getSysmanDeviceImp()->pEcc->reInit();
    }
    if (getSysmanDeviceImp()->pDiagnosticsHandleContext->isDiagnosticsInitDone()) {
        getSysmanDeviceImp()->pDiagnosticsHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pFirmwareHandleContext->isFirmwareInitDone()) {
        getSysmanDeviceImp()->pFirmwareHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pRasHandleContext->isRasInitDone()) {
        getSysmanDeviceImp()->pRasHandleContext->reInit();
    }
    if (getSysmanDeviceImp()->pVfManagementHandleContext->isVfManagementInitDone()) {
        getSysmanDeviceImp()->pVfManagementHandleContext->reInit();
    }
}

uint16_t LinuxSysmanImp::getSlotControlPos(int fd) {
    std::vector<uint8_t> configMemory(PCI_CFG_SPACE_SIZE);
    const auto bytesRead = this->preadFunction(fd, configMemory.data(), PCI_CFG_SPACE_SIZE, 0);
    if (bytesRead != PCI_CFG_SPACE_SIZE) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): pread of PCI config space on fd=%d returned %zd instead of %d bytes, errno=%d \n", NEO_FUNCTION_NAME, fd, bytesRead, PCI_CFG_SPACE_SIZE, errno);
        return 0;
    }
    const auto pcieCapabilityPos = L0::Sysman::LinuxPciImp::getPcieCapabilityPos(configMemory.data());
    if (!pcieCapabilityPos) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): PCI Express capability not found in PCI config space on fd=%d \n", NEO_FUNCTION_NAME, fd);
        return 0;
    }
    return pcieCapabilityPos + PCI_EXP_SLTCTL;
}

// function to clear Hot-Plug interrupt enable bit in the slot control register
// this is required to prevent interrupts from being raised in the warm reset path.
ze_result_t LinuxSysmanImp::clearHPIE(int fd, uint16_t slotControlPos, bool &isHotPlugInterruptEnabled) {
    isHotPlugInterruptEnabled = false;
    uint8_t value = 0x00;
    if (this->preadFunction(fd, &value, 0x01, slotControlPos) != 0x01) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): pread of slot control register at offset 0x%x on fd=%d failed, errno=%d \n", NEO_FUNCTION_NAME, slotControlPos, fd, errno);
        return ZE_RESULT_ERROR_UNKNOWN;
    }
    if (!(value & PCI_EXP_SLTCTL_HPIE)) {
        return ZE_RESULT_SUCCESS;
    }
    const uint8_t resetValue = value & (~PCI_EXP_SLTCTL_HPIE);
    if (this->pwriteFunction(fd, &resetValue, 0x01, slotControlPos) != 0x01) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): pwrite of slot control register at offset 0x%x on fd=%d failed, errno=%d \n", NEO_FUNCTION_NAME, slotControlPos, fd, errno);
        return ZE_RESULT_ERROR_UNKNOWN;
    }
    NEO::sleep(std::chrono::seconds(10)); // Sleep for 10seconds just to make sure the change is propagated.
    isHotPlugInterruptEnabled = true;
    return ZE_RESULT_SUCCESS;
}

ze_result_t LinuxSysmanImp::restoreHPIE(int fd, uint16_t slotControlPos) {
    uint8_t value = 0x00;
    if (this->preadFunction(fd, &value, 0x01, slotControlPos) != 0x01) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): pread of slot control register at offset 0x%x on fd=%d failed, errno=%d \n", NEO_FUNCTION_NAME, slotControlPos, fd, errno);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    const uint16_t slotStatusPos = slotControlPos - PCI_EXP_SLTCTL + PCI_EXP_SLTSTA;
    const uint16_t resetEventsMask = PCI_EXP_SLTSTA_PDC | PCI_EXP_SLTSTA_DLLSC;
    if (this->pwriteFunction(fd, &resetEventsMask, sizeof(resetEventsMask), slotStatusPos) != sizeof(resetEventsMask)) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): pwrite of slot status register at offset 0x%x on fd=%d failed, errno=%d \n", NEO_FUNCTION_NAME, slotStatusPos, fd, errno);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    value |= PCI_EXP_SLTCTL_HPIE;
    if (this->pwriteFunction(fd, &value, 0x01, slotControlPos) != 0x01) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): pwrite of slot control register at offset 0x%x on fd=%d failed, errno=%d \n", NEO_FUNCTION_NAME, slotControlPos, fd, errno);
        return ZE_RESULT_ERROR_UNKNOWN;
    }
    return ZE_RESULT_SUCCESS;
}

// A 'warm reset' is a conventional reset that is triggered across a PCI express link.
// A warm reset is triggered either when a link is forced into electrical idle or
// by sending TS1 and TS2 ordered sets with the hot reset bit set.
// Software can initiate a warm reset by setting and then clearing the secondary bus reset bit
// in the bridge control register in the PCI configuration space of the bridge port upstream of the device.
ze_result_t LinuxSysmanImp::osWarmReset() {
    std::string rootPortPath;
    rootPortPath = getPciRootPortDirectoryPath(gtDevicePath);

    std::string configFilePath = rootPortPath + '/' + "config";
    auto fd = NEO::FileDescriptor(configFilePath.c_str(), O_RDWR);
    if (fd < 0) {
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    const auto slotControlPos = getSlotControlPos(fd);
    if (!slotControlPos) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): failed to get slot control register position from %s and returning error:0x%x \n", NEO_FUNCTION_NAME, configFilePath.c_str(), ZE_RESULT_ERROR_UNKNOWN);
        return ZE_RESULT_ERROR_UNKNOWN;
    }

    bool isHotPlugInterruptEnabled = false;
    ze_result_t result = this->clearHPIE(fd, slotControlPos, isHotPlugInterruptEnabled);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    std::string devicePath = {};
    if (pSysmanProductHelper->isUpstreamPortConnected()) {
        devicePath = getPciCardBusDirectoryPath(gtDevicePath);
    } else {
        devicePath = gtDevicePath;
    }

    result = pFsAccess->write(devicePath + '/' + "remove", "1");
    if (result != ZE_RESULT_SUCCESS) {
        if (isHotPlugInterruptEnabled) {
            this->restoreHPIE(fd, slotControlPos);
        }
        return result;
    }
    NEO::sleep(std::chrono::seconds(10)); // Sleep for 10seconds to make sure that the config spaces of all devices are saved correctly.

    uint8_t offset = PCI_BRIDGE_CONTROL; // Bridge control offset in Header of PCI config space
    uint8_t value = 0x00;
    uint8_t resetValue = 0x00;

    this->preadFunction(fd, &value, 0x01, offset);
    resetValue = value | PCI_BRIDGE_CTL_BUS_RESET;
    this->pwriteFunction(fd, &resetValue, 0x01, offset);
    NEO::sleep(std::chrono::seconds(10)); // Sleep for 10seconds just to make sure the change is propagated.
    this->pwriteFunction(fd, &value, 0x01, offset);

    if (isMemoryDiagnostics) {
        int32_t delayDurationForPPR = 6; // Sleep for 6 minutes to allow PPR to complete.
        if (NEO::debugManager.flags.DebugSetMemoryDiagnosticsDelay.get() != -1) {
            delayDurationForPPR = NEO::debugManager.flags.DebugSetMemoryDiagnosticsDelay.get();
        }
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stdout,
                     "Delay of %d mins introduced to allow HBM IFR to complete\n", delayDurationForPPR);
        NEO::sleep(std::chrono::seconds(delayDurationForPPR * 60));
    } else {
        NEO::sleep(std::chrono::seconds(10)); // Sleep for 10 seconds to make sure writing to bridge control offset is propagated.
    }

    result = pFsAccess->write(rootPortPath + '/' + "rescan", "1");
    if (ZE_RESULT_SUCCESS == result) {
        NEO::sleep(std::chrono::seconds(10)); // Sleep for 10seconds, allows the rescan to complete on all devices attached to the root port.
    }

    if (isHotPlugInterruptEnabled) {
        const auto restoreResult = this->restoreHPIE(fd, slotControlPos);
        if (result == ZE_RESULT_SUCCESS) {
            result = restoreResult;
        }
    }
    return result;
}

std::string LinuxSysmanImp::getAddressFromPath(std::string &cardBusPath) {
    size_t loc;
    loc = cardBusPath.find_last_of('/'); // we get the pci address of the upstream port from card bus Path
    auto uspAddress = cardBusPath.substr(loc + 1, std::string::npos);
    loc = uspAddress.find_last_of('.'); // we remove the function number from the pci address
    return uspAddress.substr(0, loc);
}

ze_result_t LinuxSysmanImp::osColdReset() {
    const std::string slotPath("/sys/bus/pci/slots/");        // holds the directories matching to the number of slots in the PC
    std::string cardBusPath;                                  // will hold the PCIe upstream port path (the address of the PCIe slot).
                                                              // will hold the absolute real path (not symlink) to the selected Device
    cardBusPath = getPciCardBusDirectoryPath(gtDevicePath);   // e.g cardBusPath=/sys/devices/pci0000:89/0000:89:02.0/0000:8a:00.0
    std::string uspAddress = getAddressFromPath(cardBusPath); // e.g upstreamPortAddress = 0000:8a:00

    std::vector<std::string> dir;
    ze_result_t result = pFsAccess->listDirectory(slotPath, dir); // get list of slot directories from  /sys/bus/pci/slots/
    if (ZE_RESULT_SUCCESS != result) {
        return result;
    }
    for (auto &slot : dir) {
        std::string slotAddress;
        result = pFsAccess->read((slotPath + slot + "/address"), slotAddress); // extract slot address from the slot directory /sys/bus/pci/slots/<slot num>/address
        if (ZE_RESULT_SUCCESS != result) {
            return result;
        }
        if (slotAddress.compare(uspAddress) == 0) {                       // compare slot address to upstream port address
            result = pFsAccess->write((slotPath + slot + "/power"), "0"); // turn off power
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
            NEO::sleep(std::chrono::milliseconds(100));                   // Sleep for 100 milliseconds just to make sure, 1 ms is defined as part of spec
            result = pFsAccess->write((slotPath + slot + "/power"), "1"); // turn on power
            if (ZE_RESULT_SUCCESS != result) {
                return result;
            }
            return ZE_RESULT_SUCCESS;
        }
    }
    return ZE_RESULT_ERROR_DEVICE_LOST; // in case the reset fails inform upper layers.
}

NEO::SystemInfo *LinuxSysmanImp::querySystemInfo(NEO::Drm &drm) {
    if (!drm.querySystemInfo()) {
        return nullptr;
    }
    return drm.getSystemInfo();
}

uint32_t LinuxSysmanImp::getMemoryType() {
    if (memType == unknownMemoryType) {
        auto hwDeviceIdInstance = getSysmanHwDeviceIdInstance();

        auto memSystemInfo = querySystemInfo(*getDrm());
        if (memSystemInfo != nullptr) {
            memType = memSystemInfo->getMemoryType();
        }
    }
    return memType;
}

ze_result_t LinuxSysmanImp::getTelemData(uint32_t subDeviceId, std::string &telemDir, std::string &guid, uint64_t &offset) {

    if (auto it = mapOfSubDeviceIdToTelemData.find(subDeviceId); it != mapOfSubDeviceIdToTelemData.end()) {
        auto pTelemData = it->second.get();
        telemDir = pTelemData->telemDir;
        guid = pTelemData->guid;
        offset = pTelemData->offset;
        return ZE_RESULT_SUCCESS;
    }

    if (telemNodesInPciPath.empty()) {
        NEO::PmtUtil::getTelemNodesInPciPath(std::string_view(rootPath), telemNodesInPciPath);
    }

    uint32_t deviceCount = getSubDeviceCount() + 1;
    if (telemNodesInPciPath.size() < deviceCount) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Number of telemetry nodes:%d is less than device count: %d \n", NEO_FUNCTION_NAME, telemNodesInPciPath.size(), deviceCount);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    ze_result_t result;
    if (telemNodesInPciPath.size() == 1) {
        result = PlatformMonitoringTech::getTelemData(telemNodesInPciPath, telemDir, guid, offset);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
    } else {
        result = PlatformMonitoringTech::getTelemDataForTileAggregator(telemNodesInPciPath, subDeviceId, telemDir, guid, offset);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
    }

    pTelemData = std::make_unique<PlatformMonitoringTech::TelemData>();
    pTelemData->telemDir = telemDir;
    pTelemData->offset = offset;
    pTelemData->guid = guid;
    mapOfSubDeviceIdToTelemData[subDeviceId] = std::move(pTelemData);
    return ZE_RESULT_SUCCESS;
}

void LinuxSysmanImp::getDeviceUuids(std::vector<std::string> &deviceUuids) {
    constexpr uint32_t rootDeviceCount = 1;
    uint32_t totalUuidCountForDevice = this->getSubDeviceCount() + rootDeviceCount;
    deviceUuids.clear();
    for (uint32_t index = 0; index < totalUuidCountForDevice; index++) {
        std::array<uint8_t, CommonConstants::uuidSize> deviceUuid{};
        bool uuidValid = this->getUuidFromSubDeviceInfo(index, deviceUuid);
        if (uuidValid) {
            uint8_t uuid[ZE_MAX_DEVICE_UUID_SIZE] = {};
            std::copy_n(std::begin(deviceUuid), ZE_MAX_DEVICE_UUID_SIZE, std::begin(uuid));
            std::string uuidString(reinterpret_cast<char const *>(uuid), ZES_MAX_UUID_SIZE);
            deviceUuids.push_back(uuidString);
        }
    }
}

std::string LinuxSysmanImp::getPciUuid() {
    if (!pciUuid.empty()) {
        return pciUuid;
    }

    std::string pciUuidPath = "device/device_uid";
    std::string uuidStr;
    ze_result_t result = pSysfsAccess->read(pciUuidPath, uuidStr);
    if (result != ZE_RESULT_SUCCESS) {
        return "";
    }

    pciUuid = uuidStr;
    return pciUuid;
}

bool LinuxSysmanImp::generateUuidFromPciAndSubDeviceInfo(uint32_t subDeviceID, const NEO::PhysicalDevicePciBusInfo &pciBusInfo, std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    if (pciBusInfo.pciDomain != NEO::PhysicalDevicePciBusInfo::invalidValue) {
        uuid.fill(0);

        // Device UUID uniquely identifies a device within a system.
        // We generate it based on device information along with PCI information
        // This guarantees uniqueness of UUIDs on a system even when multiple
        // identical Intel GPUs are present.

        // We want to have UUID matching between different GPU APIs (including outside
        // of compute_runtime project - i.e. other than L0 or OCL). This structure definition
        // has been agreed upon by various Intel driver teams.
        //
        // Consult other driver teams before changing this.
        //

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

        auto &hwInfo = getParentSysmanDeviceImp()->getHardwareInfo();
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

bool LinuxSysmanImp::getUuidFromSubDeviceInfo(uint32_t subDeviceID, std::array<uint8_t, CommonConstants::uuidSize> &uuid) {
    auto subDeviceCount = getSubDeviceCount();
    if (uuidVec.size() == 0) {
        constexpr uint32_t rootDeviceCount = 1;
        uuidVec.resize(subDeviceCount + rootDeviceCount);
    }
    if (getParentSysmanDeviceImp()->getRootDeviceEnvironment().osInterface != nullptr) {
        auto driverModel = getParentSysmanDeviceImp()->getRootDeviceEnvironment().osInterface->getDriverModel();
        auto &gfxCoreHelper = getParentSysmanDeviceImp()->getRootDeviceEnvironment().getHelper<NEO::GfxCoreHelper>();
        auto &productHelper = getParentSysmanDeviceImp()->getRootDeviceEnvironment().getHelper<NEO::ProductHelper>();
        if (NEO::debugManager.flags.EnableChipsetUniqueUUID.get() != 0) {
            if (gfxCoreHelper.isChipsetUniqueUUIDSupported()) {
                auto hwDeviceId = getSysmanHwDeviceIdInstance();
                this->uuidVec[subDeviceID].isValid = productHelper.getUuid(driverModel, subDeviceCount, subDeviceID, this->uuidVec[subDeviceID].id);
            }
        }

        if (!this->uuidVec[subDeviceID].isValid) {
            NEO::PhysicalDevicePciBusInfo pciBusInfo = driverModel->getPciBusInfo();
            this->uuidVec[subDeviceID].isValid = generateUuidFromPciAndSubDeviceInfo(subDeviceID, pciBusInfo, this->uuidVec[subDeviceID].id);
        }

        if (this->uuidVec[subDeviceID].isValid) {
            uuid = this->uuidVec[subDeviceID].id;
        }
    }

    return this->uuidVec[subDeviceID].isValid;
}

static NEO::PhysicalDevicePciBusInfo getPciBufInfo(const char *bdfString) {
    constexpr int bdfTokensNum = 4;
    uint16_t domain = -1;
    uint8_t bus = -1, device = -1, function = -1;
    if (NEO::parseBdfString(bdfString, domain, bus, device, function) != bdfTokensNum) {
        return NEO::PhysicalDevicePciBusInfo{};
    }
    return NEO::PhysicalDevicePciBusInfo{domain, bus, device, function};
}

PRODUCT_FAMILY LinuxSysmanImp::getProductFamilyFromDeviceId(uint32_t deviceId) {
    for (size_t i = 0; NEO::deviceDescriptorTable[i].deviceId != 0; i++) {
        if (deviceId == NEO::deviceDescriptorTable[i].deviceId) {
            return NEO::deviceDescriptorTable[i].productFamily;
        }
    }
    return IGFX_UNKNOWN;
}

ze_result_t LinuxSysmanImp::initSurvivabilityMode(std::unique_ptr<NEO::HwDeviceId> hwDeviceId) {
    const auto hwDeviceIdDrm = static_cast<NEO::HwDeviceIdDrm *>(hwDeviceId.get());
    pciBdfInfo = getPciBufInfo(hwDeviceIdDrm->getPciPath());
    if (pciBdfInfo.pciDomain == pciBdfInfo.invalidValue) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    // Construct the base PCI device path in sysfs
    std::string pciDevicePath = "/sys/bus/pci/devices/" + std::string(hwDeviceIdDrm->getPciPath());
    std::string deviceIdFile = pciDevicePath + "/device";

    int fd = NEO::SysCalls::open(deviceIdFile.c_str(), O_RDONLY);
    if (fd < 0) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    char deviceIdStr[16] = {};
    ssize_t bytesRead = NEO::SysCalls::read(fd, deviceIdStr, sizeof(deviceIdStr) - 1);
    NEO::SysCalls::close(fd);

    if (bytesRead <= 0) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    uint32_t deviceId = static_cast<uint32_t>(std::strtoul(deviceIdStr, nullptr, 16));
    PRODUCT_FAMILY productFamily = getProductFamilyFromDeviceId(deviceId);
    if (productFamily == IGFX_UNKNOWN) {
        return ZE_RESULT_ERROR_UNINITIALIZED;
    }

    pSysmanProductHelper = SysmanProductHelper::create(productFamily);
    DEBUG_BREAK_IF(nullptr == pSysmanProductHelper);

    pSysmanKmdInterface = std::make_unique<SysmanKmdInterfaceXe>(pSysmanProductHelper.get());
    pSysmanKmdInterface->initAllAccessInterfaces(pciDevicePath);

    pFsAccess = pSysmanKmdInterface->getFsAccess();
    pProcfsAccess = pSysmanKmdInterface->getProcFsAccess();
    pSysfsAccess = pSysmanKmdInterface->getSysFsAccess();

    return ZE_RESULT_SUCCESS;
}

bool LinuxSysmanImp::isDeviceInSurvivabilityMode() {
    return pParentSysmanDeviceImp->isDeviceInSurvivabilityMode;
}

ze_result_t LinuxSysmanImp::updateBdfDependentData() {
    pFsAccess->clearFdCache();
    pSysfsAccess->clearFdCache();

    // Rediscover sysfs device directory from updated file descriptor.
    auto sysmanHwDeviceId = getSysmanHwDeviceIdInstance();
    int myDeviceFd = sysmanHwDeviceId.getFileDescriptor();
    std::string devNodePath;
    auto result = pProcfsAccess->getFileName(
        pProcfsAccess->myProcessId(),
        myDeviceFd,
        devNodePath);

    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): getFileName() failed to resolve device node for fd %d and returning error:0x%x \n", NEO_FUNCTION_NAME, myDeviceFd, result);
        return result;
    }
    pSysfsAccess->reinit(devNodePath);

    pSysmanKmdInterface->setSysmanDeviceDirName(
        getSysmanDeviceImp()->getRootDeviceEnvironment().getHardwareInfo()->capabilityTable.isIntegratedDevice);

    devicePciBdf = pSysfsAccess->getDevicePciBdf();

    rootPath = NEO::getPciRootPath(myDeviceFd).value_or("");
    pSysfsAccess->getRealPath(deviceDir, gtDevicePath);
    pciBdfInfo = getDrm()->getPciBusInfo();

    uuidVec.clear();
    telemNodesInPciPath.clear();
    mapOfSubDeviceIdToTelemData.clear();
    this->clearHwmonDirCache();

    releaseFwUtilInterface();
    reInitSysmanDeviceCache();

    return ZE_RESULT_SUCCESS;
}

OsSysman *OsSysman::create(SysmanDeviceImp *pParentSysmanDeviceImp) {
    LinuxSysmanImp *pLinuxSysmanImp = new LinuxSysmanImp(pParentSysmanDeviceImp);
    return static_cast<OsSysman *>(pLinuxSysmanImp);
}

} // namespace Sysman
} // namespace L0
