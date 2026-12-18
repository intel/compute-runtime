/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/mocks/mock_ostime.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/sysman/source/api/global_operations/windows/sysman_os_global_operations_imp.h"
#include "level_zero/sysman/test/unit_tests/sources/global_operations/windows/mock_global_operations.h"
#include "level_zero/sysman/test/unit_tests/sources/windows/mock_sysman_fixture.h"
#include "level_zero/zes_intel_gpu_sysman.h"

#include <algorithm>
#include <iomanip>

namespace L0 {
namespace Sysman {
namespace ult {

class SysmanGlobalOperationsFixture : public SysmanDeviceFixture {
  protected:
    L0::Sysman::OsGlobalOperations *pOsGlobalOperationsPrev = nullptr;
    L0::Sysman::GlobalOperations *pGlobalOperationsPrev = nullptr;
    L0::Sysman::GlobalOperationsImp *pGlobalOperationsImp;

    std::unique_ptr<MockGlobalOpsKmdSysManager> pKmdSysManager = nullptr;
    L0::Sysman::KmdSysManager *pOriginalKmdSysManager = nullptr;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();
        pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
        pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();
    }

    void init(bool allowSetCalls) {
        pKmdSysManager.reset(new MockGlobalOpsKmdSysManager);

        pKmdSysManager->allowSetCalls = allowSetCalls;

        pOriginalKmdSysManager = pWddmSysmanImp->pKmdSysManager;
        pWddmSysmanImp->pKmdSysManager = pKmdSysManager.get();

        pGlobalOperationsImp = static_cast<L0::Sysman::GlobalOperationsImp *>(pSysmanDeviceImp->pGlobalOperations);
        pOsGlobalOperationsPrev = pGlobalOperationsImp->pOsGlobalOperations;
        pGlobalOperationsImp->pOsGlobalOperations = nullptr;
    }

    void TearDown() override {
        if (nullptr != pGlobalOperationsImp->pOsGlobalOperations) {
            delete pGlobalOperationsImp->pOsGlobalOperations;
        }
        pGlobalOperationsImp->pOsGlobalOperations = pOsGlobalOperationsPrev;
        pGlobalOperationsImp = nullptr;
        pWddmSysmanImp->pKmdSysManager = pOriginalKmdSysManager;
        SysmanDeviceFixture::TearDown();
    }
};

TEST_F(SysmanGlobalOperationsFixture, GivenForceTrueAndDeviceInUseWhenCallingResetThenSuccessIsReturned) {
    init(true);
    ze_result_t result = zesDeviceReset(pSysmanDevice->toHandle(), true);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(SysmanGlobalOperationsFixture, GivenWddmGlobalOperationsWhenCallingClearCachesThenCallSucceeds) {
    init(true);
    pGlobalOperationsImp->init();
    ASSERT_NE(nullptr, pGlobalOperationsImp->pOsGlobalOperations);

    // WddmGlobalOperationsImp does not override clearUuidCache, so this exercises the base no-op.
    pGlobalOperationsImp->clearCaches();
}

TEST_F(SysmanGlobalOperationsFixture, GivenNullOsGlobalOperationsWhenCallingClearCachesThenClearUuidCacheIsSkipped) {
    init(true);
    ASSERT_EQ(nullptr, pGlobalOperationsImp->pOsGlobalOperations);

    pGlobalOperationsImp->clearCaches();
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesDeviceGetStateThenFailureIsReturned) {
    init(true);
    zes_device_state_t pState = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetState(pSysmanDevice->toHandle(), &pState));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesDeviceProcessesGetStateThenFailureIsReturned) {
    init(true);
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceProcessesGetState(pSysmanDevice->toHandle(), &count, nullptr));
}

TEST_F(SysmanGlobalOperationsFixture, GivenProcessStartsMidResetWhenCallingResetThenSuccessIsReturned) {
    init(false);
    ze_result_t result = zesDeviceReset(pSysmanDevice->toHandle(), true);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

TEST_F(SysmanGlobalOperationsFixture, GivenDeviceInUseWhenCallingZesDeviceResetExtThenUnsupportedFeatureErrorIsReturned) {
    init(true);
    ze_result_t result = zesDeviceResetExt(pSysmanDevice->toHandle(), nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesDeviceGetSubDevicePropertiesExpThenUnsupportedIsReturned) {
    init(true);
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetSubDevicePropertiesExp(pSysmanDevice->toHandle(), &count, nullptr));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingzesDriverGetDeviceByUuidExpWithInvalidUuidThenInvalidArgumentErrorIsReturned) {
    init(true);
    zes_uuid_t uuid = {};
    zes_device_handle_t phDevice;
    ze_bool_t onSubdevice;
    uint32_t subdeviceId;
    ze_result_t result = zesDriverGetDeviceByUuidExp(driverHandle.get(), uuid, &phDevice, &onSubdevice, &subdeviceId);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingzesDriverGetDeviceByUuidExpWithValidUuidThenSuccessIsReturned) {
    init(true);
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    zes_uuid_t uuid;
    zes_device_handle_t phDevice;
    ze_bool_t onSubdevice;
    uint32_t subdeviceId;
    std::copy_n(std::begin(properties.core.uuid.id), ZE_MAX_DEVICE_UUID_SIZE, std::begin(uuid.id));
    result = zesDriverGetDeviceByUuidExp(driverHandle.get(), uuid, &phDevice, &onSubdevice, &subdeviceId);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingGetPropertiesThenCorrectCorePropertiesAreReturned) {
    init(true);
    auto pHwInfo = pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    pHwInfo->platform.usDeviceID = 0x1234;
    const std::string deviceName = "IntelTestDevice";
    pHwInfo->capabilityTable.deviceName = &deviceName[0];

    zes_device_properties_t properties = {};
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(properties.core.type, ZE_DEVICE_TYPE_GPU);
    EXPECT_EQ(properties.core.vendorId, static_cast<uint32_t>(0x8086));
    EXPECT_EQ(properties.core.deviceId, static_cast<uint32_t>(pHwInfo->platform.usDeviceID));
    EXPECT_EQ(properties.core.coreClockRate, static_cast<uint32_t>(pHwInfo->capabilityTable.maxRenderFrequency));
    EXPECT_EQ(properties.core.maxHardwareContexts, static_cast<uint32_t>(1024 * 64));
    EXPECT_EQ(properties.core.maxCommandQueuePriority, 0u);
    EXPECT_EQ(properties.core.numThreadsPerEU, static_cast<uint32_t>(pHwInfo->gtSystemInfo.ThreadCount / pHwInfo->gtSystemInfo.EUCount));
    EXPECT_EQ(properties.core.numEUsPerSubslice, static_cast<uint32_t>(pHwInfo->gtSystemInfo.MaxEuPerSubSlice));
    EXPECT_EQ(properties.core.numSlices, static_cast<uint32_t>(pHwInfo->gtSystemInfo.SliceCount));
    EXPECT_EQ(properties.core.timestampValidBits, static_cast<uint32_t>(pHwInfo->capabilityTable.timestampValidBits));
    EXPECT_EQ(properties.core.kernelTimestampValidBits, static_cast<uint32_t>(pHwInfo->capabilityTable.kernelTimestampValidBits));
    EXPECT_TRUE(0 == deviceName.compare(properties.core.name));

    // Check if default device name is proper when HwInfo deviceName is null
    std::stringstream expectedDeviceName;
    expectedDeviceName << "Intel(R) Graphics";
    expectedDeviceName << " [0x" << std::hex << std::setw(4) << std::setfill('0') << pSysmanDevice->getHardwareInfo().platform.usDeviceID << "]";

    pHwInfo->capabilityTable.deviceName = "";
    result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(0 == expectedDeviceName.str().compare(properties.core.name));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingGetPropertiesThenCorrectTimerResolutionInCorePropertiesAreReturned) {
    init(true);
    pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime.reset(new NEO::MockOSTimeWithConstTimestamp());
    double mockedTimerResolution = pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().osTime->getDynamicDeviceTimerResolution();

    zes_device_properties_t properties = {};
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(properties.core.timerResolution, static_cast<uint64_t>(mockedTimerResolution));

    properties = {};
    ze_device_properties_t coreProperties = {};
    coreProperties.stype = ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES_1_2;
    properties.core = coreProperties;
    result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(properties.core.timerResolution, static_cast<uint64_t>(1000000000.0 / mockedTimerResolution));

    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.UseCyclesPerSecondTimer.set(1);
    properties = {};
    result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(properties.core.timerResolution, static_cast<uint64_t>(1000000000.0 / mockedTimerResolution));
}

TEST_F(SysmanGlobalOperationsFixture, WhenGettingDevicePropertiesThenSubslicesPerSliceIsBasedOnSubslicesSupported) {
    init(true);
    auto pHwInfo = pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    pHwInfo->gtSystemInfo.MaxSubSlicesSupported = 48;
    pHwInfo->gtSystemInfo.MaxSlicesSupported = 3;
    pHwInfo->gtSystemInfo.SubSliceCount = 8;
    pHwInfo->gtSystemInfo.SliceCount = 1;

    zes_device_properties_t properties = {};
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(8u, properties.core.numSubslicesPerSlice);
}

TEST_F(SysmanGlobalOperationsFixture, GivenDebugApiUsedSetWhenGettingDevicePropertiesThenSubslicesPerSliceIsBasedOnMaxSubslicesSupported) {
    init(true);
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.DebugApiUsed.set(1);
    auto pHwInfo = pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    pHwInfo->gtSystemInfo.MaxSubSlicesSupported = 48;
    pHwInfo->gtSystemInfo.MaxSlicesSupported = 3;
    pHwInfo->gtSystemInfo.SubSliceCount = 8;
    pHwInfo->gtSystemInfo.SliceCount = 1;

    zes_device_properties_t properties = {};
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(16u, properties.core.numSubslicesPerSlice);
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesDeviceGetMemoryPageOfflineStateExtThenUnsupportedFeatureIsReturned) {
    init(true);
    uint64_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetMemoryPageOfflineStateExt(pSysmanDevice->toHandle(), &count, nullptr));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesDeviceGetHealthStatusExtThenUnsupportedFeatureIsReturned) {
    init(true);
    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetHealthStatusExt(pSysmanDevice->toHandle(), &health));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesDeviceSetHealthStatusExtThenUnsupportedFeatureIsReturned) {
    init(true);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceSetHealthStatusExt(pSysmanDevice->toHandle(), ZES_DEVICE_HEALTH_STATUS_EXT_OK));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesDeviceGetPowerEventReasonExtThenUnsupportedFeatureIsReturned) {
    init(true);
    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetPowerEventReasonExt(pSysmanDevice->toHandle(), &powerEventReason));
}

TEST_F(SysmanGlobalOperationsFixture, GivenPageOfflineExtPropertiesStructureWhenCallingZesDeviceGetPropertiesThenMaxLimitOfflinePagesIsZero) {
    init(true);
    zes_device_page_offline_ext_properties_t pageOfflineProperties = {ZES_STRUCTURE_TYPE_DEVICE_PAGE_OFFLINE_EXT_PROPERTIES, nullptr, 10};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &pageOfflineProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(0u, pageOfflineProperties.maxLimitOfflinePages);
}

class SysmanGlobalOperationsUuidFixture : public SysmanDeviceFixture {
  public:
    L0::Sysman::GlobalOperationsImp *pGlobalOperationsImp;
    L0::Sysman::SysmanDeviceImp *device = nullptr;
    void SetUp() override {
        SysmanDeviceFixture::SetUp();
        pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
        pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();
        pGlobalOperationsImp = static_cast<L0::Sysman::GlobalOperationsImp *>(pSysmanDeviceImp->pGlobalOperations);
        device = pSysmanDeviceImp;
    }

    void TearDown() override {
        SysmanDeviceFixture::TearDown();
    }

    void initGlobalOps() {
        zes_device_state_t deviceState = {};
        zesDeviceGetState(device, &deviceState);
    }
};

TEST_F(SysmanGlobalOperationsUuidFixture, GivenValidDeviceHandleWhenCallingGenerateUuidFromPciBusInfoThenValidUuidIsReturned) {
    initGlobalOps();

    auto pHwInfo = pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    pHwInfo->platform.usDeviceID = 0x1234;
    pHwInfo->platform.usRevId = 0x1;

    std::array<uint8_t, CommonConstants::uuidSize> uuid;
    NEO::PhysicalDevicePciBusInfo pciBusInfo = {};
    pciBusInfo.pciDomain = 0x5678;
    pciBusInfo.pciBus = 0x9;
    pciBusInfo.pciDevice = 0xA;
    pciBusInfo.pciFunction = 0xB;

    bool result = pGlobalOperationsImp->pOsGlobalOperations->generateUuidFromPciBusInfo(pciBusInfo, uuid);
    EXPECT_EQ(true, result);
    uint8_t *pUuid = (uint8_t *)uuid.data();
    EXPECT_EQ(*((uint16_t *)pUuid), (uint16_t)0x8086);
    EXPECT_EQ(*((uint16_t *)(pUuid + 2)), (uint16_t)pHwInfo->platform.usDeviceID);
    EXPECT_EQ(*((uint16_t *)(pUuid + 4)), (uint16_t)pHwInfo->platform.usRevId);
    EXPECT_EQ(*((uint16_t *)(pUuid + 6)), (uint16_t)pciBusInfo.pciDomain);
    EXPECT_EQ((*(pUuid + 8)), (uint8_t)pciBusInfo.pciBus);
    EXPECT_EQ((*(pUuid + 9)), (uint8_t)pciBusInfo.pciDevice);
    EXPECT_EQ((*(pUuid + 10)), (uint8_t)pciBusInfo.pciFunction);
}

TEST_F(SysmanGlobalOperationsUuidFixture, GivenValidDeviceHandleWhenCallingGetUuidMultipleTimesThenSameUuidIsReturned) {
    initGlobalOps();

    auto pHwInfo = pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    pHwInfo->platform.usDeviceID = 0x1234;
    pHwInfo->platform.usRevId = 0x1;

    std::array<uint8_t, CommonConstants::uuidSize> uuid = {};

    bool result = pGlobalOperationsImp->pOsGlobalOperations->getUuid(uuid);
    EXPECT_EQ(true, result);

    uint8_t *pUuid = (uint8_t *)uuid.data();
    EXPECT_EQ(*((uint16_t *)pUuid), (uint16_t)0x8086);
    EXPECT_EQ(*((uint16_t *)(pUuid + 2)), (uint16_t)pHwInfo->platform.usDeviceID);
    EXPECT_EQ(*((uint16_t *)(pUuid + 4)), (uint16_t)pHwInfo->platform.usRevId);

    uuid = {};
    result = pGlobalOperationsImp->pOsGlobalOperations->getUuid(uuid);
    EXPECT_EQ(true, result);

    pUuid = (uint8_t *)uuid.data();
    EXPECT_EQ(*((uint16_t *)pUuid), (uint16_t)0x8086);
    EXPECT_EQ(*((uint16_t *)(pUuid + 2)), (uint16_t)pHwInfo->platform.usDeviceID);
    EXPECT_EQ(*((uint16_t *)(pUuid + 4)), (uint16_t)pHwInfo->platform.usRevId);
}

TEST_F(SysmanGlobalOperationsUuidFixture, GivenValidDeviceHandleWithInvalidPciDomainWhenCallingGenerateUuidFromPciBusInfoThenFalseIsReturned) {
    initGlobalOps();

    std::array<uint8_t, CommonConstants::uuidSize> uuid;
    NEO::PhysicalDevicePciBusInfo pciBusInfo = {};
    pciBusInfo.pciDomain = std::numeric_limits<uint32_t>::max();

    bool result = pGlobalOperationsImp->pOsGlobalOperations->generateUuidFromPciBusInfo(pciBusInfo, uuid);
    EXPECT_EQ(false, result);
}

TEST_F(SysmanGlobalOperationsUuidFixture, GivenNullOsInterfaceObjectWhenRetrievingUuidThenFalseIsReturned) {
    initGlobalOps();

    auto &rootDeviceEnvironment = (pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef());
    auto prevOsInterface = std::move(rootDeviceEnvironment.osInterface);
    rootDeviceEnvironment.osInterface = nullptr;

    std::array<uint8_t, CommonConstants::uuidSize> uuid;
    bool result = pGlobalOperationsImp->pOsGlobalOperations->getUuid(uuid);
    EXPECT_EQ(false, result);
    rootDeviceEnvironment.osInterface = std::move(prevOsInterface);
}

TEST_F(SysmanGlobalOperationsUuidFixture, GivenNullOsInterfaceObjectWhenRetrievingDeviceInfoByUuidThenFalseIsReturned) {
    initGlobalOps();

    auto &rootDeviceEnvironment = (pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef());
    auto prevOsInterface = std::move(rootDeviceEnvironment.osInterface);
    rootDeviceEnvironment.osInterface = nullptr;
    zes_uuid_t uuid = {};
    ze_bool_t onSubdevice = false;
    uint32_t subdeviceId = 0;
    bool result = pGlobalOperationsImp->pOsGlobalOperations->getDeviceInfoByUuid(uuid, &onSubdevice, &subdeviceId);
    EXPECT_FALSE(result);
    rootDeviceEnvironment.osInterface = std::move(prevOsInterface);
}

TEST_F(SysmanGlobalOperationsUuidFixture, GivenInvalidPciBusInfoWhenRetrievingUuidThenFalseIsReturned) {
    class SysmanMockWddm : public NEO::WddmMock {
      public:
        SysmanMockWddm(RootDeviceEnvironment &rootDeviceEnvironment) : WddmMock(rootDeviceEnvironment) {}
        PhysicalDevicePciBusInfo getPciBusInfo() const override {
            PhysicalDevicePciBusInfo pciBusInfo = {};
            pciBusInfo.pciDomain = std::numeric_limits<uint32_t>::max();
            return pciBusInfo;
        }
    };
    initGlobalOps();

    auto &rootDeviceEnvironment = (pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef());

    rootDeviceEnvironment.osInterface->setDriverModel(std::unique_ptr<DriverModel>(new SysmanMockWddm(rootDeviceEnvironment)));
    std::array<uint8_t, CommonConstants::uuidSize> uuid;
    bool result = pGlobalOperationsImp->pOsGlobalOperations->getUuid(uuid);
    EXPECT_EQ(false, result);
}

using SysmanDevicePropertiesFixture = SysmanGlobalOperationsUuidFixture;

TEST_F(SysmanDevicePropertiesFixture,
       GivenValidDeviceHandleWhenCallingGetPropertiesThenDeviceTypeIsGpuInCoreProperties) {
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(ZE_DEVICE_TYPE_GPU, properties.core.type);
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenValidDeviceHandleWhenCallingGetPropertiesAndOnDemandPageFaultNotSupportedThenFlagIsNotSetInCoreProperties) {
    auto mockHardwareInfo = device->getHardwareInfo();
    mockHardwareInfo.capabilityTable.supportsOnDemandPageFaults = false;
    initSysmanTestRootDeviceEnvironment(*device->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()], &mockHardwareInfo);
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_FALSE(properties.core.flags & ZE_DEVICE_PROPERTY_FLAG_ONDEMANDPAGING);
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenValidDriverHandleWhenCallingZesDeviceGetPropertiesForCheckingDriverNameVerifyDriverNameIsReturned) {

    std::string driverName = "WDDM";
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_intel_driver_name_exp_properties_t drvName = {ZES_INTEL_DRIVER_NAME_EXP_PROPERTIES};
    properties.pNext = &drvName;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(0 == driverName.compare(drvName.driverName));
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenValidDeviceHandleWhenCallingZesDeviceGetPropertiesForDeviceIndexThenValidDeviceIndexIsReturned) {

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_device_index_ext_properties_t deviceIndexProperties = {ZES_STRUCTURE_TYPE_DEVICE_INDEX_EXT_PROPERTIES};
    properties.pNext = &deviceIndexProperties;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(device->getRootDeviceIndex(), deviceIndexProperties.deviceIndex);
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenValidDeviceHandleWhenCallingZesDeviceGetPropertiesForGpuTopologyGenerationNameThenUnknownGenerationNameIsReturned) {
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_device_gpu_topology_ext_properties_t gpuTopologyProperties = {ZES_STRUCTURE_TYPE_DEVICE_GPU_TOPOLOGY_EXT_PROPERTIES};
    properties.pNext = &gpuTopologyProperties;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_STREQ("unknown", gpuTopologyProperties.generationName);
}

TEST_F(SysmanDevicePropertiesFixture, GivenValidDeviceHandleWhenCallingGetPropertiesnAndIsNotIntegratedDeviceThenFlagIsNotSetInCoreProperties) {
    auto mockHardwareInfo = device->getHardwareInfo();
    mockHardwareInfo.capabilityTable.isIntegratedDevice = false;
    initSysmanTestRootDeviceEnvironment(*device->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()], &mockHardwareInfo);
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_FALSE(properties.core.flags & ZE_DEVICE_PROPERTY_FLAG_INTEGRATED);
}

TEST_F(SysmanDevicePropertiesFixture, GivenValidDeviceHandleWhenCallingGetPropertiesAndOnDemandPageFaultSupportedAndIsIntegratedDeviceThenFlagsAreSetInCoreProperties) {
    auto mockHardwareInfo = device->getHardwareInfo();
    mockHardwareInfo.capabilityTable.supportsOnDemandPageFaults = true;
    mockHardwareInfo.capabilityTable.isIntegratedDevice = true;
    initSysmanTestRootDeviceEnvironment(*device->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()], &mockHardwareInfo);
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(properties.core.flags & ZE_DEVICE_PROPERTY_FLAG_ONDEMANDPAGING);
    EXPECT_TRUE(properties.core.flags & ZE_DEVICE_PROPERTY_FLAG_INTEGRATED);
}

class SysmanGlobalOperationsSerialNumberFixture : public SysmanDeviceFixture {
  protected:
    std::unique_ptr<MockGlobalOpsFwInterface> pFwInterface;
    L0::Sysman::FirmwareUtil *pFwUtilInterfaceOld = nullptr;
    L0::Sysman::OsGlobalOperations *pOsGlobalOperationsPrev = nullptr;
    L0::Sysman::GlobalOperationsImp *pGlobalOperationsImp;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();

        pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
        pWddmSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();

        pFwInterface = std::make_unique<MockGlobalOpsFwInterface>();
        pFwUtilInterfaceOld = pWddmSysmanImp->pFwUtilInterface;
        pWddmSysmanImp->pFwUtilInterface = pFwInterface.get();

        pGlobalOperationsImp = static_cast<L0::Sysman::GlobalOperationsImp *>(pSysmanDeviceImp->pGlobalOperations);
        pOsGlobalOperationsPrev = pGlobalOperationsImp->pOsGlobalOperations;
        pGlobalOperationsImp->pOsGlobalOperations = nullptr;
        pGlobalOperationsImp->pOsGlobalOperations = L0::Sysman::OsGlobalOperations::create(pWddmSysmanImp);
    }

    void TearDown() override {
        pWddmSysmanImp->pFwUtilInterface = pFwUtilInterfaceOld;
        if (pGlobalOperationsImp->pOsGlobalOperations != nullptr) {
            delete pGlobalOperationsImp->pOsGlobalOperations;
        }
        pGlobalOperationsImp->pOsGlobalOperations = pOsGlobalOperationsPrev;
        SysmanDeviceFixture::TearDown();
    }
};

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenValidFirmwareInterfaceWhenRetrievingSerialNumberThenValidSerialNumberIsReturned) {
    const std::string expectedSerialNumber = "VPBG2604WC331K9P";

    // Set up mock serial number data
    pFwInterface->mockSerialNumberLen = static_cast<uint16_t>(expectedSerialNumber.length());
    for (size_t i = 0; i < expectedSerialNumber.length(); i++) {
        pFwInterface->mockSerialNumberData[i] = static_cast<uint8_t>(expectedSerialNumber[i]);
    }

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, expectedSerialNumber.compare(oemSerialId.oemSerialId));
}

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenNullFirmwareInterfaceWhenRetrievingSerialNumberThenUnknownIsReturned) {
    pWddmSysmanImp->pFwUtilInterface = nullptr;

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(0 == unknown.compare(oemSerialId.oemSerialId));
}

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenFirmwareErrorWhenRetrievingSerialNumberThenUnknownIsReturned) {
    pFwInterface->mockSerialNumberError = ZE_RESULT_ERROR_UNINITIALIZED;

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(0 == unknown.compare(oemSerialId.oemSerialId));
}

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenSerialNumberWithNonPrintableCharactersWhenRetrievingSerialNumberThenOnlyPrintablePartIsReturned) {
    const std::string expectedSerialNumber = "VPBG2604";
    const std::string fullData = expectedSerialNumber + std::string(1, '\x00') + "ExtraData";

    // Set up mock serial number data with non-printable character
    pFwInterface->mockSerialNumberLen = static_cast<uint16_t>(fullData.length());
    for (size_t i = 0; i < fullData.length(); i++) {
        pFwInterface->mockSerialNumberData[i] = static_cast<uint8_t>(fullData[i]);
    }

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, expectedSerialNumber.compare(oemSerialId.oemSerialId));
}

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenSerialNumberExceedingBufferSizeWhenRetrievingSerialNumberThenTruncatedSerialNumberIsReturned) {
    // Create a serial number longer than IGSC_MAX_OEM_SN_LENGTH (firmware buffer limit is 512, which is less than API buffer of 1024)
    std::string longSerialNumber;
    for (size_t i = 0; i < IGSC_MAX_OEM_SN_LENGTH + 10; i++) {
        longSerialNumber += 'A';
    }

    // Set up mock serial number data - firmware reports more data than it can actually hold
    pFwInterface->mockSerialNumberLen = static_cast<uint16_t>(longSerialNumber.length());
    // But only IGSC_MAX_OEM_SN_LENGTH bytes can be stored in the firmware buffer
    for (size_t i = 0; i < IGSC_MAX_OEM_SN_LENGTH; i++) {
        pFwInterface->mockSerialNumberData[i] = static_cast<uint8_t>(longSerialNumber[i]);
    }

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    // Should be limited to IGSC_MAX_OEM_SN_LENGTH (512) since that's the firmware buffer size
    EXPECT_EQ(strlen(oemSerialId.oemSerialId), static_cast<size_t>(IGSC_MAX_OEM_SN_LENGTH));
    EXPECT_EQ('\0', oemSerialId.oemSerialId[IGSC_MAX_OEM_SN_LENGTH]);
}

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenEmptySerialNumberWhenRetrievingSerialNumberThenEmptyStringIsReturned) {
    pFwInterface->mockSerialNumberLen = 0;

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ('\0', oemSerialId.oemSerialId[0]);
}

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenSerialNumberWithMultipleFieldsWhenRetrievingSerialNumberThenOnlyFirstFieldIsReturned) {
    // Simulate OEM serial number format with multiple fields separated by non-printable chars
    const std::string expectedSerialNumber = "VPBG2604WC331K9PHRN76814-400";
    std::string fullData = expectedSerialNumber;
    fullData += '\x01';          // Non-printable separator
    fullData += "U5R7G92200450"; // Second field
    fullData += '\x02';          // Another separator
    fullData += "20260130";      // Third field

    // Set up mock serial number data
    pFwInterface->mockSerialNumberLen = static_cast<uint16_t>(fullData.length());
    for (size_t i = 0; i < fullData.length(); i++) {
        pFwInterface->mockSerialNumberData[i] = static_cast<uint8_t>(fullData[i]);
    }

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, expectedSerialNumber.compare(oemSerialId.oemSerialId));
}

TEST_F(SysmanGlobalOperationsSerialNumberFixture, GivenSerialNumberWithControlCharactersWhenRetrievingSerialNumberThenStopsAtFirstControlChar) {
    const std::string expectedSerialNumber = "TEST123";
    std::string fullData = expectedSerialNumber + "\x0A" + "MoreData";

    // Set up mock serial number data with control character
    pFwInterface->mockSerialNumberLen = static_cast<uint16_t>(fullData.length());
    for (size_t i = 0; i < fullData.length(); i++) {
        pFwInterface->mockSerialNumberData[i] = static_cast<uint8_t>(fullData[i]);
    }

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_oem_serial_id_ext_properties_t oemSerialId = {ZES_STRUCTURE_TYPE_OEM_SERIAL_ID_EXT_PROPERTIES};
    properties.pNext = &oemSerialId;
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, expectedSerialNumber.compare(oemSerialId.oemSerialId));
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenValidDeviceHandleWhenCallingZesDeviceGetPropertiesForGpuTopologyThenValidGpuTopologyIsReturned) {
    auto mockHardwareInfo = device->getHardwareInfo();
    mockHardwareInfo.gtSystemInfo.SliceCount = 2;
    mockHardwareInfo.gtSystemInfo.SubSliceCount = 8;
    mockHardwareInfo.gtSystemInfo.MaxEuPerSubSlice = 8;
    mockHardwareInfo.gtSystemInfo.EUCount = 64;
    mockHardwareInfo.gtSystemInfo.ThreadCount = 512;
    mockHardwareInfo.caps.dotProductAccumulateSystolicSupported = true;
    initSysmanTestRootDeviceEnvironment(*device->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()], &mockHardwareInfo);

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_device_gpu_topology_ext_properties_t gpuTopologyProperties = {ZES_STRUCTURE_TYPE_DEVICE_GPU_TOPOLOGY_EXT_PROPERTIES};
    properties.pNext = &gpuTopologyProperties;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2u, gpuTopologyProperties.numSlices);
    EXPECT_EQ(8u, gpuTopologyProperties.numXeCores);
    EXPECT_EQ(64u, gpuTopologyProperties.numVectorEngines);
    EXPECT_EQ(64u, gpuTopologyProperties.numMatrixEngines);
    EXPECT_EQ(512u, gpuTopologyProperties.numThreads);
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenMatrixMultiplyAccumulateNotSupportedWhenCallingZesDeviceGetPropertiesForGpuTopologyThenNumMatrixEnginesIsZero) {
    auto mockHardwareInfo = device->getHardwareInfo();
    mockHardwareInfo.gtSystemInfo.SliceCount = 2;
    mockHardwareInfo.gtSystemInfo.SubSliceCount = 8;
    mockHardwareInfo.gtSystemInfo.MaxEuPerSubSlice = 8;
    mockHardwareInfo.gtSystemInfo.EUCount = 64;
    mockHardwareInfo.gtSystemInfo.ThreadCount = 512;
    mockHardwareInfo.caps.dotProductAccumulateSystolicSupported = false;
    initSysmanTestRootDeviceEnvironment(*device->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()], &mockHardwareInfo);

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_device_gpu_topology_ext_properties_t gpuTopologyProperties = {ZES_STRUCTURE_TYPE_DEVICE_GPU_TOPOLOGY_EXT_PROPERTIES};
    properties.pNext = &gpuTopologyProperties;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2u, gpuTopologyProperties.numSlices);
    EXPECT_EQ(8u, gpuTopologyProperties.numXeCores);
    EXPECT_EQ(64u, gpuTopologyProperties.numVectorEngines);
    EXPECT_EQ(0u, gpuTopologyProperties.numMatrixEngines);
    EXPECT_EQ(512u, gpuTopologyProperties.numThreads);
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenFusedSubslicesAndEUsWhenCallingZesDeviceGetPropertiesForGpuTopologyThenEnabledTotalsAreReturned) {
    auto mockHardwareInfo = device->getHardwareInfo();
    mockHardwareInfo.gtSystemInfo.SliceCount = 2;
    mockHardwareInfo.gtSystemInfo.SubSliceCount = 7;
    mockHardwareInfo.gtSystemInfo.MaxEuPerSubSlice = 8;
    mockHardwareInfo.gtSystemInfo.EUCount = 52;
    mockHardwareInfo.gtSystemInfo.ThreadCount = 416;
    mockHardwareInfo.caps.dotProductAccumulateSystolicSupported = true;
    initSysmanTestRootDeviceEnvironment(*device->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()], &mockHardwareInfo);

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_device_gpu_topology_ext_properties_t gpuTopologyProperties = {ZES_STRUCTURE_TYPE_DEVICE_GPU_TOPOLOGY_EXT_PROPERTIES};
    properties.pNext = &gpuTopologyProperties;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(2u, gpuTopologyProperties.numSlices);
    EXPECT_EQ(7u, gpuTopologyProperties.numXeCores);
    EXPECT_EQ(52u, gpuTopologyProperties.numVectorEngines);
    EXPECT_EQ(52u, gpuTopologyProperties.numMatrixEngines);
    EXPECT_EQ(416u, gpuTopologyProperties.numThreads);
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenDebugApiUsedWhenCallingZesDeviceGetPropertiesForGpuTopologyThenEnabledTotalsAreReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.DebugApiUsed.set(1);
    auto mockHardwareInfo = device->getHardwareInfo();
    mockHardwareInfo.gtSystemInfo.SliceCount = 0;
    mockHardwareInfo.gtSystemInfo.MaxSlicesSupported = 2;
    mockHardwareInfo.gtSystemInfo.MaxSubSlicesSupported = 8;
    mockHardwareInfo.gtSystemInfo.SubSliceCount = 7;
    mockHardwareInfo.gtSystemInfo.EUCount = 52;
    mockHardwareInfo.gtSystemInfo.ThreadCount = 416;
    initSysmanTestRootDeviceEnvironment(*device->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()], &mockHardwareInfo);

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_device_gpu_topology_ext_properties_t gpuTopologyProperties = {ZES_STRUCTURE_TYPE_DEVICE_GPU_TOPOLOGY_EXT_PROPERTIES};
    properties.pNext = &gpuTopologyProperties;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, gpuTopologyProperties.numSlices);
    EXPECT_EQ(7u, gpuTopologyProperties.numXeCores);
    EXPECT_EQ(52u, gpuTopologyProperties.numVectorEngines);
    EXPECT_EQ(416u, gpuTopologyProperties.numThreads);
}

TEST_F(SysmanDevicePropertiesFixture,
       GivenValidDeviceHandleWhenCallingZesDeviceGetPropertiesForSocUidPropertiesThenSocUidIsZero) {
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    zes_device_soc_uid_ext_properties_t socUidProperties = {ZES_STRUCTURE_TYPE_DEVICE_SOC_UID_EXT_PROPERTIES};
    memset(socUidProperties.socUid.id, 0xff, ZES_MAX_UUID_SIZE);
    properties.pNext = &socUidProperties;

    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    const uint8_t expectedSocUid[ZES_MAX_UUID_SIZE] = {};
    EXPECT_EQ(0, memcmp(expectedSocUid, socUidProperties.socUid.id, ZES_MAX_UUID_SIZE));

    ASSERT_NE(nullptr, pGlobalOperationsImp->pOsGlobalOperations);
    zes_uuid_t socUid = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pGlobalOperationsImp->pOsGlobalOperations->getSocUid(&socUid));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesIntelDeviceMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    init(true);
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {};
    ze_result_t result = zesIntelDeviceMemoryGetPageOfflineStateExp(pSysmanDevice->toHandle(), pageStatus, &count, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesIntelDeviceMemoryGetPageOfflineStateExp2ThenUnsupportedFeatureIsReturned) {
    init(true);
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, nullptr));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidDeviceHandleWhenCallingZesIntelDeviceGetPowerOffReasonExpThenUnsupportedFeatureIsReturned) {
    init(true);
    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesIntelDeviceGetPowerOffReasonExp(pSysmanDevice->toHandle(), &powerOffReason));
}

TEST_F(SysmanGlobalOperationsFixture, GivenValidExtensionStructureWhenCallingZesDeviceGetPropertiesThenProperValuesAndSuccessIsReturned) {
    uint32_t expectedMaxOfflinePages = 0;
    init(true);
    zes_intel_mem_page_offline_properties_exp_t memPageOfflineProperties = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP, nullptr, 10};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &memPageOfflineProperties};
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(expectedMaxOfflinePages, memPageOfflineProperties.maxOfflinePages);
}

TEST_F(SysmanGlobalOperationsFixture, GivenPageOfflinePropertiesExp2StructureWhenCallingZesDeviceGetPropertiesThenMaxOfflinePagesIsZero) {
    init(true);
    zes_intel_mem_page_offline_properties_exp2_t memPageOfflineProperties = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP2, nullptr, 10};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &memPageOfflineProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(0u, memPageOfflineProperties.maxOfflinePages);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
