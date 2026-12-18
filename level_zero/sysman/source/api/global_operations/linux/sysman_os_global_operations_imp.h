/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/os_interface/driver_info.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/sysman/source/api/global_operations/linux/sysman_page_offline_util.h"
#include "level_zero/sysman/source/api/global_operations/sysman_os_global_operations.h"
#include "level_zero/sysman/source/shared/linux/zes_os_sysman_imp.h"

namespace NEO {
class ExecutionEnvironment;
struct PhysicalDevicePciBusInfo;
} // namespace NEO

namespace L0 {
namespace Sysman {
class SysFsAccessInterface;
class FsAccessInterface;
class ProcFsAccessInterface;
class SysmanKmdInterface;
class LinuxSysmanImp;
struct OsSysman;

constexpr uint32_t maxUuidsPerDevice = 3;

struct MemPageInfo {
    uint64_t pageAddress;
    uint32_t pageSize;
    zes_intel_mem_page_status_exp_t pageStatus;
};

class LinuxGlobalOperationsImp : public OsGlobalOperations, NEO::NonCopyableAndNonMovableClass {
  public:
    bool getSerialNumber(char (&serialNumber)[ZES_STRING_PROPERTY_SIZE]) override;
    bool getOemSerialNumber(std::array<uint8_t, IGSC_MAX_OEM_SN_LENGTH> &serialNumber, uint16_t &serialNumberLen) override;
    bool getBoardNumber(char (&boardNumber)[ZES_STRING_PROPERTY_SIZE]) override;
    void getBrandName(char (&brandName)[ZES_STRING_PROPERTY_SIZE]) override;
    void getModelName(char (&modelName)[ZES_STRING_PROPERTY_SIZE]) override;
    void getVendorName(char (&vendorName)[ZES_STRING_PROPERTY_SIZE]) override;
    void getDriverVersion(char (&driverVersion)[ZES_STRING_PROPERTY_SIZE]) override;
    void getDriverName(char (&driverName)[ZES_STRING_PROPERTY_SIZE]) override;
    void getRepairStatus(zes_device_state_t *pState) override;
    void getTimerResolution(double *pTimerResolution) override;
    ze_result_t reset(ze_bool_t force) override;
    ze_result_t scanProcessesState(std::vector<zes_process_state_t> &pProcessList) override;
    ze_result_t deviceGetState(zes_device_state_t *pState) override;
    ze_result_t resetExt(zes_reset_properties_t *pProperties) override;
    bool getUuid(std::array<uint8_t, CommonConstants::uuidSize> &uuid) override;
    bool generateUuidFromPciBusInfo(const NEO::PhysicalDevicePciBusInfo &pciBusInfo, std::array<uint8_t, CommonConstants::uuidSize> &uuid) override;
    ze_bool_t getDeviceInfoByUuid(zes_uuid_t uuid, ze_bool_t *onSubdevice, uint32_t *subdeviceId) override;
    bool generateUuidFromPciAndSubDeviceInfo(uint32_t subDeviceID, const NEO::PhysicalDevicePciBusInfo &pciBusInfo, std::array<uint8_t, CommonConstants::uuidSize> &uuid);
    ze_result_t getSubDeviceProperties(uint32_t *pCount, zes_subdevice_exp_properties_t *pSubdeviceProps) override;
    ze_result_t memoryGetPageOfflineStateExp(zes_intel_mem_page_status_exp_t pageStatus, uint32_t *pCount, zes_intel_mem_page_info_exp_t *pPageOfflineInfo) override;
    ze_result_t getMaxMemoryOfflinePagesExp(uint32_t *pMaxOfflinePages) override;
    ze_result_t memoryGetPageOfflineStateExt(uint64_t *pCount, zes_device_page_info_ext_t *pPageInfo) override;
    ze_result_t getMaxMemoryOfflinePagesExt(uint64_t *pMaxOfflinePages) override;
    ze_result_t getSocUid(zes_uuid_t *pSocUid) override;
    ze_result_t getDeviceHealthStatus(zes_device_health_status_ext_t *pHealth) override;
    ze_result_t setDeviceHealthStatus(zes_device_health_status_ext_t health) override;
    ze_result_t getPowerOffReasonExp(zes_intel_device_power_off_reason_exp_t *pReason) override;
    ze_result_t getPowerEventReasonExt(zes_device_power_event_reason_ext_t *pReason) override;
    std::string getGpuGeneration() override;
    void clearUuidCache() override;
    LinuxGlobalOperationsImp() = default;
    LinuxGlobalOperationsImp(OsSysman *pOsSysman);
    ~LinuxGlobalOperationsImp() override = default;

    struct {
        bool isValid = false;
        std::array<uint8_t, CommonConstants::uuidSize> id;
    } uuid[maxUuidsPerDevice];

  protected:
    struct DeviceMemStruct {
        uint64_t deviceMemorySize;
        uint64_t deviceSharedMemorySize;
    };
    struct EngineMemoryPairType {
        int64_t engineTypeField;
        DeviceMemStruct deviceMemStructField;
    };

    FsAccessInterface *pFsAccess = nullptr;
    ProcFsAccessInterface *pProcfsAccess = nullptr;
    SysFsAccessInterface *pSysfsAccess = nullptr;
    LinuxSysmanImp *pLinuxSysmanImp = nullptr;
    SysmanProductHelper *pSysmanProductHelper = nullptr;
    std::vector<MemPageInfo> memPageInfoList = {};
    std::unique_ptr<NetlinkPageOfflineUtil> pPageOfflineUtil;
    int resetTimeout = 10000; // in milliseconds
    void releaseSysmanDeviceResources();
    void releaseDeviceResources();
    ze_result_t initDevice();
    void reInitSysmanDeviceResources();
    ze_result_t readClientInfoFromSysfs(std::map<uint64_t, EngineMemoryPairType> &pidClientMap);
    ze_result_t readClientInfoFromFdInfo(std::map<uint64_t, EngineMemoryPairType> &pidClientMap);

  private:
    static const std::string deviceDir;
    static const std::string vendorFile;
    static const std::string subsystemVendorFile;
    static const std::string driverFile;
    static const std::string functionLevelReset;
    static const std::string clientsDir;
    static const std::string ueventWedgedFile;
    NEO::ExecutionEnvironment *executionEnvironment = nullptr;
    ze_result_t getListOfEnginesUsedByProcess(std::vector<std::string> &fdFileContents, uint32_t &activeEngines);
    ze_result_t getMemoryStatsUsedByProcess(std::vector<std::string> &fdFileContents, uint64_t &memSize, uint64_t &sharedSize);
    bool getClientIdFromFdInfo(const std::vector<std::string> &fdFileContents, uint64_t &clientId);
    uint64_t getProcessStartTime(const ::pid_t pid);
    ze_result_t resetImpl(ze_bool_t force, zes_reset_type_t resetType);
    bool getUuidFromSubDeviceInfo(uint32_t subDeviceID, std::array<uint8_t, CommonConstants::uuidSize> &uuid);
    zes_device_state_ext_flags_t getDeviceStateExtFlags();
    MOCKABLE_VIRTUAL bool isDevicePciPathAccessible();
    MOCKABLE_VIRTUAL bool isDrmIoctlOk();
};

} // namespace Sysman
} // namespace L0
