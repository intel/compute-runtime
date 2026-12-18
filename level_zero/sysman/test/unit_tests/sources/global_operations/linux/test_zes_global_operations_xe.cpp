/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/drm_wrappers.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/sysman/test/unit_tests/sources/global_operations/linux/mock_global_operations.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/shared/linux/kmd_interface/mock_sysman_kmd_interface_xe.h"

#include "drm.h"

#include <algorithm>

namespace L0 {

namespace Sysman {

namespace ult {

static int mockDrmVersionIoctl(int fileDescriptor, unsigned long int request, void *arg) {
    const char *drmVersion = "xe";
    if (fileDescriptor < 0) {
        return -1;
    }
    if (request == DRM_IOCTL_VERSION) {
        auto pVersion = static_cast<NEO::DrmVersion *>(arg);
        memcpy_s(pVersion->name, pVersion->nameLen, drmVersion, std::min(pVersion->nameLen, strlen(drmVersion) + 1));
    }
    return 0;
}

class SysmanGlobalOperationsFixtureXe : public SysmanDeviceFixture {
  protected:
    MockGlobalOperationsFsAccess *pFsAccess = nullptr;
    MockGlobalOperationsProcfsAccess *pProcfsAccess = nullptr;
    MockGlobalOperationsSysfsAccess *pSysfsAccess = nullptr;
    L0::Sysman::SysmanDeviceImp *device = nullptr;
    MockSysmanKmdInterfaceXe *pSysmanKmdInterface = nullptr;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();
        pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
        pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();

        pSysmanKmdInterface = new MockSysmanKmdInterfaceXe(pLinuxSysmanImp->getSysmanProductHelper());
        pSysfsAccess = new MockGlobalOperationsSysfsAccess();
        pProcfsAccess = new MockGlobalOperationsProcfsAccess();
        pFsAccess = new MockGlobalOperationsFsAccess();
        pSysmanKmdInterface->pFsAccess.reset(pFsAccess);
        pSysmanKmdInterface->pProcfsAccess.reset(pProcfsAccess);
        pSysmanKmdInterface->pSysfsAccess.reset(pSysfsAccess);
        pLinuxSysmanImp->pSysmanKmdInterface.reset(pSysmanKmdInterface);

        auto pDrmLocal = new DrmGlobalOpsMock(const_cast<NEO::RootDeviceEnvironment &>(pSysmanDeviceImp->getRootDeviceEnvironment()));
        pDrmLocal->setupIoctlHelper(pSysmanDeviceImp->getRootDeviceEnvironment().getHardwareInfo()->platform.eProductFamily);
        auto &osInterfaceLocal = pSysmanDeviceImp->getRootDeviceEnvironment().osInterface;
        osInterfaceLocal->setDriverModel(std::unique_ptr<DrmGlobalOpsMock>(pDrmLocal));

        pLinuxSysmanImp->pSysfsAccess = pSysmanKmdInterface->pSysfsAccess.get();
        pLinuxSysmanImp->pProcfsAccess = pSysmanKmdInterface->pProcfsAccess.get();
        pLinuxSysmanImp->pFsAccess = pSysmanKmdInterface->pFsAccess.get();
        pFsAccess->mockReadVal = driverVersion;
        device = pSysmanDeviceImp;
    }

    void TearDown() override {
        SysmanDeviceFixture::TearDown();
    }
    void initGlobalOps() {
        zes_device_state_t deviceState = {};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetState(device, &deviceState));
    }

    void setUpTwoProcessesSharingSameDrmClient() {
        pProcfsAccess->ourDevicePid = pProcfsAccess->extraPid;
        pProcfsAccess->ourDeviceFd = pProcfsAccess->extraFd;
        pProcfsAccess->ourDeviceChildPid = pProcfsAccess->extraChildPid;
        pProcfsAccess->ourDeviceChildFd = pProcfsAccess->extraChildFd;
        pProcfsAccess->mockListProcessCall.push_back(DEVICE_IN_USE);
        pFsAccess->mockClientIdForChildFirstFd = pFsAccess->mockClientIdForFirstFd;
    }

    uint32_t getDeviceStateExtFlags() {
        zes_device_state_t deviceState = {};
        deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
        zes_device_ext_state_t extState = {};
        extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
        extState.pNext = nullptr;
        deviceState.pNext = &extState;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetState(device, &deviceState));
        return extState.flags;
    }
};

TEST_F(SysmanGlobalOperationsFixtureXe, GivenValidDeviceHandleWhenCallingDeviceGetStateThenVerifyDeviceIsNotWedged) {
    zes_device_state_t deviceState = {};
    ze_result_t result = zesDeviceGetState(pSysmanDevice, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, deviceState.reset & ZES_RESET_REASON_FLAG_WEDGED);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenValidDeviceHandleWhileRetrievingInformationAboutHostProcessesUsingDeviceThenSuccessIsReturned) {

    pProcfsAccess->ourDevicePid = pProcfsAccess->extraPid;
    pProcfsAccess->ourDeviceFd = pProcfsAccess->extraFd;
    pProcfsAccess->ourDeviceFd1 = pProcfsAccess->extraFd1;
    pProcfsAccess->mockListProcessCall.push_back(DEVICE_IN_USE);
    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
    constexpr int64_t expectedEngines = ZES_ENGINE_TYPE_FLAG_DMA | ZES_ENGINE_TYPE_FLAG_COMPUTE;
    EXPECT_EQ(processes[0].engines, expectedEngines);
    uint64_t expectedMemSize = (120 * MemoryConstants::megaByte) + (50 * MemoryConstants::kiloByte) + 534 + ((50 * MemoryConstants::megaByte));
    uint64_t expectedSharedSize = (120 * MemoryConstants::megaByte) + (80 * MemoryConstants::megaByte) + (120 * MemoryConstants::kiloByte) + 689;
    EXPECT_EQ(processes[0].memSize, expectedMemSize);
    EXPECT_EQ(processes[0].sharedSize, expectedSharedSize);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenMultipleFdsOfSameProcessReportingSameDrmClientIdWhenRetrievingProcessStateThenMemoryOfThatClientIsAccountedOnce) {

    pProcfsAccess->ourDevicePid = pProcfsAccess->extraPid;
    pProcfsAccess->ourDeviceFd = pProcfsAccess->extraFd;
    pProcfsAccess->ourDeviceFd1 = pProcfsAccess->extraFd1;
    pProcfsAccess->mockListProcessCall.push_back(DEVICE_IN_USE);
    pFsAccess->mockClientIdForSecondFd = pFsAccess->mockClientIdForFirstFd;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
    constexpr int64_t expectedEngines = ZES_ENGINE_TYPE_FLAG_DMA | ZES_ENGINE_TYPE_FLAG_COMPUTE;
    EXPECT_EQ(processes[0].engines, expectedEngines);
    uint64_t expectedMemSize = (120 * MemoryConstants::megaByte) + (50 * MemoryConstants::kiloByte);
    uint64_t expectedSharedSize = (120 * MemoryConstants::megaByte) + (80 * MemoryConstants::megaByte);
    EXPECT_EQ(processes[0].memSize, expectedMemSize);
    EXPECT_EQ(processes[0].sharedSize, expectedSharedSize);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenFdInfoWithoutDrmClientIdWhenRetrievingProcessStateThenMemoryOfEveryFdIsAccounted) {

    pProcfsAccess->ourDevicePid = pProcfsAccess->extraPid;
    pProcfsAccess->ourDeviceFd = pProcfsAccess->extraFd;
    pProcfsAccess->ourDeviceFd1 = pProcfsAccess->extraFd1;
    pProcfsAccess->mockListProcessCall.push_back(DEVICE_IN_USE);
    pFsAccess->mockExposeClientIdInFdInfo = false;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
    uint64_t expectedMemSize = (120 * MemoryConstants::megaByte) + (50 * MemoryConstants::kiloByte) + 534 + ((50 * MemoryConstants::megaByte));
    uint64_t expectedSharedSize = (120 * MemoryConstants::megaByte) + (80 * MemoryConstants::megaByte) + (120 * MemoryConstants::kiloByte) + 689;
    EXPECT_EQ(processes[0].memSize, expectedMemSize);
    EXPECT_EQ(processes[0].sharedSize, expectedSharedSize);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenForkedProcessHoldingOnlyInheritedDrmClientWhenRetrievingProcessStateThenOnlyProcessThatOpenedTheClientIsReported) {

    pProcfsAccess->ourDevicePid = pProcfsAccess->extraPid;
    pProcfsAccess->ourDeviceFd = pProcfsAccess->extraFd;
    pProcfsAccess->ourDeviceFd1 = pProcfsAccess->extraFd1;
    pProcfsAccess->ourDeviceChildPid = pProcfsAccess->extraChildPid;
    pProcfsAccess->ourDeviceChildFd = pProcfsAccess->extraChildFd;
    pProcfsAccess->mockListProcessCall.push_back(DEVICE_IN_USE);
    pFsAccess->mockClientIdForChildFirstFd = pFsAccess->mockClientIdForFirstFd;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
    uint64_t expectedMemSize = (120 * MemoryConstants::megaByte) + (50 * MemoryConstants::kiloByte) + 534 + (50 * MemoryConstants::megaByte);
    uint64_t expectedSharedSize = (120 * MemoryConstants::megaByte) + (80 * MemoryConstants::megaByte) + (120 * MemoryConstants::kiloByte) + 689;
    EXPECT_EQ(processes[0].memSize, expectedMemSize);
    EXPECT_EQ(processes[0].sharedSize, expectedSharedSize);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenForkedProcessHoldingInheritedAndOwnDrmClientWhenRetrievingProcessStateThenOnlyItsOwnClientIsAccountedToIt) {

    pProcfsAccess->ourDevicePid = pProcfsAccess->extraPid;
    pProcfsAccess->ourDeviceFd = pProcfsAccess->extraFd;
    pProcfsAccess->ourDeviceFd1 = pProcfsAccess->extraFd1;
    pProcfsAccess->ourDeviceChildPid = pProcfsAccess->extraChildPid;
    pProcfsAccess->ourDeviceChildFd = pProcfsAccess->extraChildFd;
    pProcfsAccess->ourDeviceChildFd1 = pProcfsAccess->extraChildFd1;
    pProcfsAccess->mockListProcessCall.push_back(DEVICE_IN_USE);
    pFsAccess->mockClientIdForChildFirstFd = pFsAccess->mockClientIdForFirstFd;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    ASSERT_EQ(count, 2u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));

    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
    uint64_t expectedMemSize = (120 * MemoryConstants::megaByte) + (50 * MemoryConstants::kiloByte) + 534 + (50 * MemoryConstants::megaByte);
    uint64_t expectedSharedSize = (120 * MemoryConstants::megaByte) + (80 * MemoryConstants::megaByte) + (120 * MemoryConstants::kiloByte) + 689;
    EXPECT_EQ(processes[0].memSize, expectedMemSize);
    EXPECT_EQ(processes[0].sharedSize, expectedSharedSize);

    EXPECT_EQ(processes[1].processId, static_cast<uint32_t>(pProcfsAccess->extraChildPid));
    EXPECT_EQ(processes[1].engines, static_cast<uint32_t>(ZES_ENGINE_TYPE_FLAG_COMPUTE));
    EXPECT_EQ(processes[1].memSize, 10 * MemoryConstants::megaByte);
    EXPECT_EQ(processes[1].sharedSize, 5 * MemoryConstants::megaByte);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenProcessThatOpenedDrmClientHasHigherPidThanTheProcessThatInheritedItWhenRetrievingProcessStateThenClientIsAccountedToTheProcessThatStartedFirst) {

    setUpTwoProcessesSharingSameDrmClient();
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraChildPid] = 1000;
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraPid] = 2000;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraChildPid));
    uint64_t expectedMemSize = (120 * MemoryConstants::megaByte) + (50 * MemoryConstants::kiloByte);
    uint64_t expectedSharedSize = (120 * MemoryConstants::megaByte) + (80 * MemoryConstants::megaByte);
    EXPECT_EQ(processes[0].memSize, expectedMemSize);
    EXPECT_EQ(processes[0].sharedSize, expectedSharedSize);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenProcessNameContainingSpacesAndParenthesesWhenRetrievingProcessStateThenProcessStartTimeIsParsedFromStatFile) {

    setUpTwoProcessesSharingSameDrmClient();
    pFsAccess->mockProcessName = "(gpu (app) 1 2 3)";
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraChildPid] = 1000;
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraPid] = 2000;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraChildPid));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenProcessesReportingEqualStartTimeAndListedWithHigherPidFirstWhenRetrievingProcessStateThenSharedDrmClientIsAccountedToTheProcessWithLowerPid) {

    pProcfsAccess->ourDevicePid = pProcfsAccess->extraChildPid;
    pProcfsAccess->ourDeviceFd = pProcfsAccess->extraChildFd;
    pProcfsAccess->ourDeviceChildPid = pProcfsAccess->extraPid;
    pProcfsAccess->ourDeviceChildFd = pProcfsAccess->extraFd;
    pProcfsAccess->mockListProcessCall.push_back(DEVICE_IN_USE);
    pFsAccess->mockClientIdForChildFirstFd = pFsAccess->mockClientIdForFirstFd;
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraChildPid] = 1000;
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraPid] = 1000;

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenProcessStartTimeIsNotAvailableWhenRetrievingProcessStateThenSharedDrmClientIsAccountedToTheProcessWithLowerPid) {

    setUpTwoProcessesSharingSameDrmClient();

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenEmptyStatFileWhenRetrievingProcessStateThenSharedDrmClientIsAccountedToTheProcessWithKnownStartTime) {

    setUpTwoProcessesSharingSameDrmClient();
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraPid] = 2000;
    pFsAccess->mockStatFileContents[pProcfsAccess->extraChildPid] = {};

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenStatFileWithoutParenthesisAroundProcessNameWhenRetrievingProcessStateThenSharedDrmClientIsAccountedToTheProcessWithKnownStartTime) {

    setUpTwoProcessesSharingSameDrmClient();
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraPid] = 2000;
    pFsAccess->mockStatFileContents[pProcfsAccess->extraChildPid] = {pFsAccess->buildStatFileLine(pProcfsAccess->extraChildPid, "gpu app", "1000")};

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenStatFileWithNonNumericStartTimeFieldWhenRetrievingProcessStateThenSharedDrmClientIsAccountedToTheProcessWithKnownStartTime) {

    setUpTwoProcessesSharingSameDrmClient();
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraPid] = 2000;
    pFsAccess->mockStatFileContents[pProcfsAccess->extraChildPid] = {pFsAccess->buildStatFileLine(pProcfsAccess->extraChildPid, pFsAccess->mockProcessName, "startTime")};

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenStatFileTruncatedBeforeStartTimeFieldWhenRetrievingProcessStateThenSharedDrmClientIsAccountedToTheProcessWithKnownStartTime) {

    setUpTwoProcessesSharingSameDrmClient();
    pFsAccess->mockProcessStartTime[pProcfsAccess->extraPid] = 2000;
    pFsAccess->mockStatFileContents[pProcfsAccess->extraChildPid] = {std::to_string(pProcfsAccess->extraChildPid) + " (gpu app) S 0 0 0"};

    uint32_t count = 0;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, nullptr));
    EXPECT_EQ(count, 1u);
    std::vector<zes_process_state_t> processes(count);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zesDeviceProcessesGetState(device, &count, processes.data()));
    EXPECT_EQ(processes[0].processId, static_cast<uint32_t>(pProcfsAccess->extraPid));
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSrcVersionFileIsPresentWhenCallingZesDeviceGetPropertiesForCheckingDriverVersionThenZesDeviceGetPropertiesCallSucceedsAndDriverVersionIsReturned) {
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    pFsAccess->mockReadVal = srcVersion;
    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(0 == srcVersion.compare(properties.driverVersion));
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSrcVersionFileIsAbsentWhenCallingZesDeviceGetPropertiesForCheckingDriverVersionThenZesDeviceGetPropertiesCallSucceedsAndUnknownDriverVersionIsReturned) {
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    ze_result_t result = zesDeviceGetProperties(device, &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_TRUE(0 == unknown.compare(properties.driverVersion));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenDeviceInFdoModeWhenCallingDeviceGetStateWithExtensionThenAllFlagsAreSet) {
    // Set device in FDO mode via sysfs mock - this is sufficient to set all three flags
    pFsAccess->mockFdoModeValue = "enabled";

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_SURVIVABILITY | ZES_DEVICE_STATE_EXT_FLAG_FLASH_OVERRIDE;
    EXPECT_EQ(expectedFlags, extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenDeviceInSurvivabilityModeButNotFdoWhenCallingDeviceGetStateWithExtensionThenWedgedAndSurvivabilityFlagsAreSet) {
    pFsAccess->mockFdoModeValue = "disabled";
    pFsAccess->mockSurvivabilityModeValue = "Runtime";

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    // In survivability mode (not FDO), wedged and survivability flags should be set
    uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_SURVIVABILITY;
    EXPECT_EQ(expectedFlags, extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenDeviceOnlyWedgedWhenCallingDeviceGetStateWithExtensionThenOnlyWedgedFlagIsSet) {
    pFsAccess->mockFdoModeValue = "disabled";
    pFsAccess->mockSurvivabilityModeValue = "";
    pFsAccess->mockDevicePciPathAccessible = true;
    pFsAccess->mockDriverLoaded = true;
    pLinuxSysmanImp->isDeviceInWedgedState = true;

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    // Only wedged flag should be set
    uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED;
    EXPECT_EQ(expectedFlags, extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenPciPathAccessibleAndSampleIoctlFailsWhenCallingDeviceGetStateWithExtensionThenWedgedFlagIsSet) {
    pFsAccess->mockFdoModeValue = "disabled";
    pFsAccess->mockSurvivabilityModeValue = "";
    pFsAccess->mockDevicePciPathAccessible = true;
    pFsAccess->mockDriverLoaded = true;
    pLinuxSysmanImp->isDeviceInWedgedState = false;
    // DRM get-version IOCTL fails
    VariableBackup<decltype(NEO::SysCalls::sysCallsIoctl)> mockIoctl(&NEO::SysCalls::sysCallsIoctl, [](int fileDescriptor, unsigned long int request, void *arg) -> int {
        return -1;
    });

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED;
    EXPECT_EQ(expectedFlags, extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenPciPathInaccessibleWhenCallingDeviceGetStateWithExtensionThenGpuLostFlagIsSet) {
    pFsAccess->mockFdoModeValue = "disabled";
    pFsAccess->mockSurvivabilityModeValue = "";
    pFsAccess->mockDevicePciPathAccessible = false;
    pLinuxSysmanImp->isDeviceInWedgedState = false;

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_GPU_LOST), extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenPciPathAccessibleButDriverNotLoadedWhenCallingDeviceGetStateWithExtensionThenDriverNotLoadedFlagIsSet) {
    pFsAccess->mockFdoModeValue = "disabled";
    pFsAccess->mockSurvivabilityModeValue = "";
    pFsAccess->mockDevicePciPathAccessible = true;
    pFsAccess->mockDriverLoaded = false;
    pLinuxSysmanImp->isDeviceInWedgedState = false;

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_DRIVER_NOT_LOADED), extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenPciPathAccessibleAndSampleIoctlSucceedsWhenCallingDeviceGetStateWithExtensionThenNormalFlagIsSet) {
    pFsAccess->mockFdoModeValue = "disabled";
    pFsAccess->mockSurvivabilityModeValue = "";
    pFsAccess->mockDevicePciPathAccessible = true;
    pFsAccess->mockDriverLoaded = true;
    pLinuxSysmanImp->isDeviceInWedgedState = false;
    // DRM get-version IOCTL succeeds and reports a supported driver.
    // The IOCTL only succeeds on a valid descriptor, mirroring the kernel: sysman
    // keeps the device node closed while idle, so the probe must open it first.
    VariableBackup<decltype(NEO::SysCalls::sysCallsIoctl)> mockIoctl(&NEO::SysCalls::sysCallsIoctl, mockDrmVersionIoctl);

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    // Only normal flag should be set in normal state
    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_NORMAL), extState.flags);
}

static MockSysmanKmdInterfaceXe *pKmdInterfaceForIoctlCheck = nullptr;

static int mockDrmVersionIoctlPuttingGtsInLowPower(int fileDescriptor, unsigned long int request, void *arg) {
    if (request == DRM_IOCTL_VERSION) {
        pKmdInterfaceForIoctlCheck->areAllGtsInLowPowerResult = true;
    }
    return mockDrmVersionIoctl(fileDescriptor, request, arg);
}

static int mockFailingIoctl(int fileDescriptor, unsigned long int request, void *arg) {
    return -1;
}

class SysmanGlobalOperationsLowPowerStateFixtureXe : public SysmanGlobalOperationsFixtureXe {
  protected:
    VariableBackup<decltype(NEO::SysCalls::sysCallsIoctl)> mockIoctl{&NEO::SysCalls::sysCallsIoctl};

    void SetUp() override {
        SysmanGlobalOperationsFixtureXe::SetUp();
        mockIoctl = mockDrmVersionIoctl;
        pSysmanKmdInterface->isDeviceRuntimeSuspendedCallBase = false;
        pSysmanKmdInterface->areAllGtsInLowPowerCallBase = false;
        pSysmanKmdInterface->areAllGtsInLowPowerResult = true;
    }
};

TEST_F(SysmanGlobalOperationsLowPowerStateFixtureXe, GivenRuntimeSuspendedDeviceWhenCallingDeviceGetStateWithExtensionThenNormalAndLowPowerFlagsAreSetWithoutDrmIoctl) {
    mockIoctl = mockFailingIoctl;
    pSysmanKmdInterface->isDeviceRuntimeSuspendedResult = true;
    constexpr uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_NORMAL | ZES_INTEL_DEVICE_STATE_EXP_FLAG_LOW_POWER;
    EXPECT_EQ(expectedFlags, getDeviceStateExtFlags());
    EXPECT_EQ(0u, pSysmanKmdInterface->areAllGtsInLowPowerCalled);
}

TEST_F(SysmanGlobalOperationsLowPowerStateFixtureXe, GivenActiveDeviceWithGtNotInC6WhenCallingDeviceGetStateWithExtensionThenOnlyNormalFlagIsSet) {
    pSysmanKmdInterface->areAllGtsInLowPowerResult = false;
    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_NORMAL), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsLowPowerStateFixtureXe, GivenActiveDeviceWithGtsInC6AfterDrmVersionIoctlWhenCallingDeviceGetStateWithExtensionThenNormalAndLowPowerFlagsAreSet) {
    VariableBackup<MockSysmanKmdInterfaceXe *> kmdInterfaceBackup(&pKmdInterfaceForIoctlCheck, pSysmanKmdInterface);
    mockIoctl = mockDrmVersionIoctlPuttingGtsInLowPower;
    pSysmanKmdInterface->areAllGtsInLowPowerResult = false;
    constexpr uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_NORMAL | ZES_INTEL_DEVICE_STATE_EXP_FLAG_LOW_POWER;
    EXPECT_EQ(expectedFlags, getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsLowPowerStateFixtureXe, GivenActiveDeviceWithAllGtsInC6AndDrmIoctlFailsWhenCallingDeviceGetStateWithExtensionThenOnlyWedgedFlagIsSet) {
    mockIoctl = mockFailingIoctl;
    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsLowPowerStateFixtureXe, GivenLowPowerStateIsNotSupportedWhenCallingDeviceGetStateWithExtensionThenOnlyNormalFlagIsSetAndLowPowerStateIsNotQueried) {
    pSysmanKmdInterface->isLowPowerStateSupportedCallBase = false;
    pSysmanKmdInterface->isLowPowerStateSupportedResult = false;
    pSysmanKmdInterface->isDeviceRuntimeSuspendedResult = true;
    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_NORMAL), getDeviceStateExtFlags());
    EXPECT_EQ(0u, pSysmanKmdInterface->isDeviceRuntimeSuspendedCalled);
    EXPECT_EQ(0u, pSysmanKmdInterface->areAllGtsInLowPowerCalled);
}

TEST_F(SysmanGlobalOperationsLowPowerStateFixtureXe, GivenDeviceFlaggedWedgedWhenCallingDeviceGetStateWithExtensionThenOnlyWedgedFlagIsSetAndLowPowerStateIsNotQueried) {
    pLinuxSysmanImp->isDeviceInWedgedState = true;
    pSysmanKmdInterface->isDeviceRuntimeSuspendedResult = true;
    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
    EXPECT_EQ(0u, pSysmanKmdInterface->isDeviceRuntimeSuspendedCalled);
    EXPECT_EQ(0u, pSysmanKmdInterface->areAllGtsInLowPowerCalled);
}

TEST_F(SysmanGlobalOperationsLowPowerStateFixtureXe, GivenNoExtensionStructureWhenCallingDeviceGetStateThenLowPowerStateIsNotQueried) {
    zes_device_state_t deviceState = {ZES_STRUCTURE_TYPE_DEVICE_STATE};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetState(device, &deviceState));
    EXPECT_EQ(0u, pSysmanKmdInterface->isDeviceRuntimeSuspendedCalled);
    EXPECT_EQ(0u, pSysmanKmdInterface->areAllGtsInLowPowerCalled);
}

class SysmanKmdInterfaceXeLowPowerStateTest : public SysmanGlobalOperationsFixtureXe {
  protected:
    void setGtIdleStatus(uint32_t tileId, const std::vector<std::pair<std::string, std::string>> &gtIdleStatuses) {
        const std::string tileDir = "device/tile" + std::to_string(tileId) + "/";
        auto &tileEntries = pSysfsAccess->mockDirEntries[tileDir];
        for (const auto &[gtName, idleStatus] : gtIdleStatuses) {
            tileEntries.push_back(gtName);
            pSysfsAccess->mockFileValues[tileDir + gtName + "/gtidle/idle_status"] = idleStatus;
        }
    }
};

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenRuntimeStatusIsSuspendedWhenCheckingIfDeviceIsRuntimeSuspendedThenTrueIsReturned) {
    pSysfsAccess->mockFileValues["device/power/runtime_status"] = "suspended";
    EXPECT_TRUE(pSysmanKmdInterface->isDeviceRuntimeSuspended());
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenRuntimeStatusIsActiveWhenCheckingIfDeviceIsRuntimeSuspendedThenFalseIsReturned) {
    pSysfsAccess->mockFileValues["device/power/runtime_status"] = "active";
    EXPECT_FALSE(pSysmanKmdInterface->isDeviceRuntimeSuspended());
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenRuntimeStatusIsUnreadableWhenCheckingIfDeviceIsRuntimeSuspendedThenFalseIsReturned) {
    EXPECT_FALSE(pSysmanKmdInterface->isDeviceRuntimeSuspended());
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenAllGtsAreInC6WhenCheckingIfAllGtsAreInLowPowerThenTrueIsReturned) {
    setGtIdleStatus(0, {{"gt0", "gt-c6"}, {"gt1", "gt-c6"}});
    EXPECT_TRUE(pSysmanKmdInterface->areAllGtsInLowPower(0));
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenTileHasNonGtEntriesWhenCheckingIfAllGtsAreInLowPowerThenOnlyGtEntriesAreChecked) {
    setGtIdleStatus(0, {{"gt0", "gt-c6"}});
    auto &tileEntries = pSysfsAccess->mockDirEntries["device/tile0/"];
    tileEntries.insert(tileEntries.end(), {"gt", "gtx", "gt1a", "physical_vram_size_bytes"});
    EXPECT_TRUE(pSysmanKmdInterface->areAllGtsInLowPower(0));
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenOneGtIsInC0WhenCheckingIfAllGtsAreInLowPowerThenFalseIsReturned) {
    setGtIdleStatus(0, {{"gt0", "gt-c6"}, {"gt1", "gt-c0"}});
    EXPECT_FALSE(pSysmanKmdInterface->areAllGtsInLowPower(0));
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenGtIdleStatusIsUnknownWhenCheckingIfAllGtsAreInLowPowerThenFalseIsReturned) {
    setGtIdleStatus(0, {{"gt0", "unknown"}});
    EXPECT_FALSE(pSysmanKmdInterface->areAllGtsInLowPower(0));
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenGtIdleStatusIsUnreadableWhenCheckingIfAllGtsAreInLowPowerThenFalseIsReturned) {
    pSysfsAccess->mockDirEntries["device/tile0/"] = {"gt0"};
    EXPECT_FALSE(pSysmanKmdInterface->areAllGtsInLowPower(0));
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenTileDirectoryScanFailsWhenCheckingIfAllGtsAreInLowPowerThenFalseIsReturned) {
    EXPECT_FALSE(pSysmanKmdInterface->areAllGtsInLowPower(0));
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenTileHasNoGtEntriesWhenCheckingIfAllGtsAreInLowPowerThenFalseIsReturned) {
    pSysfsAccess->mockDirEntries["device/tile0/"] = {"physical_vram_size_bytes"};
    EXPECT_FALSE(pSysmanKmdInterface->areAllGtsInLowPower(0));
}

TEST_F(SysmanKmdInterfaceXeLowPowerStateTest, GivenMultipleTilesWhenCheckingIfAllGtsAreInLowPowerThenTrueIsReturnedOnlyIfGtsOfAllTilesAreInC6) {
    setGtIdleStatus(0, {{"gt0", "gt-c6"}});
    setGtIdleStatus(1, {{"gt0", "gt-c0"}});
    EXPECT_FALSE(pSysmanKmdInterface->areAllGtsInLowPower(2));

    pSysfsAccess->mockFileValues["device/tile1/gt0/gtidle/idle_status"] = "gt-c6";
    EXPECT_TRUE(pSysmanKmdInterface->areAllGtsInLowPower(2));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenNullExtensionPointerWhenCallingDeviceGetStateThenSuccessIsReturned) {
    pFsAccess->mockFdoModeValue = "disabled";
    pFsAccess->mockSurvivabilityModeValue = "";
    pLinuxSysmanImp->isDeviceInWedgedState = false;

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    deviceState.pNext = nullptr;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenExtensionInPNextChainWhenCallingDeviceGetStateThenExtensionIsPopulated) {
    pFsAccess->mockFdoModeValue = "enabled";

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;
    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_DEVICE_EXT_STATE;
    extState.pNext = nullptr;
    extState.flags = 0xFFFFFFFF; // Set to non-zero to verify it gets initialized

    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    // Verify flags were initialized and then set correctly
    uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_SURVIVABILITY | ZES_DEVICE_STATE_EXT_FLAG_FLASH_OVERRIDE;
    EXPECT_EQ(expectedFlags, extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenNonMatchingExtensionInPNextChainWhenCallingDeviceGetStateThenExtensionIsSkipped) {
    pFsAccess->mockFdoModeValue = "enabled";

    zes_device_state_t deviceState = {};
    deviceState.stype = ZES_STRUCTURE_TYPE_DEVICE_STATE;

    zes_device_ext_state_t extState = {};
    extState.stype = ZES_STRUCTURE_TYPE_FORCE_UINT32;
    extState.pNext = nullptr;
    extState.flags = 0xFFFFFFFF; // Set to verify it doesn't get modified

    deviceState.pNext = &extState;

    ze_result_t result = zesDeviceGetState(device, &deviceState);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0xFFFFFFFFu, extState.flags);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenSurvivabilityModeStringIsBootWhenCallingIsDeviceInSurvivabilityModeThenTrueIsReturned) {
    pFsAccess->mockSurvivabilityModeValue = "Boot";
    bool result = pSysmanKmdInterface->isDeviceInSurvivabilityMode();
    EXPECT_TRUE(result);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenSurvivabilityModeStringIsEmptyWhenCallingIsDeviceInSurvivabilityModeThenFalseIsReturned) {
    pFsAccess->mockSurvivabilityModeValue = "";
    bool result = pSysmanKmdInterface->isDeviceInSurvivabilityMode();
    EXPECT_FALSE(result);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenSysfsReadFailsWhenCallingIsDeviceInSurvivabilityModeThenFalseIsReturned) {
    pFsAccess->mockReadError = ZE_RESULT_ERROR_NOT_AVAILABLE;
    bool result = pSysmanKmdInterface->isDeviceInSurvivabilityMode();
    EXPECT_FALSE(result);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSysfsReturnsOkWhenCallingZesDeviceGetHealthStatusExtThenOkStatusIsReturned) {
    pSysfsAccess->mockGpuHealthVal = "ok";
    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetHealthStatusExt(device->toHandle(), &health));
    EXPECT_EQ(ZES_DEVICE_HEALTH_STATUS_EXT_OK, health);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSysfsReturnsWarningWhenCallingZesDeviceGetHealthStatusExtThenWarningStatusIsReturned) {
    pSysfsAccess->mockGpuHealthVal = "warning";
    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetHealthStatusExt(device->toHandle(), &health));
    EXPECT_EQ(ZES_DEVICE_HEALTH_STATUS_EXT_WARNING, health);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSysfsReturnsCriticalWhenCallingZesDeviceGetHealthStatusExtThenCriticalStatusIsReturned) {
    pSysfsAccess->mockGpuHealthVal = "critical";
    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetHealthStatusExt(device->toHandle(), &health));
    EXPECT_EQ(ZES_DEVICE_HEALTH_STATUS_EXT_CRITICAL, health);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSysfsReturnsFailedWhenCallingZesDeviceGetHealthStatusExtThenFailedStatusIsReturned) {
    pSysfsAccess->mockGpuHealthVal = "failed";
    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetHealthStatusExt(device->toHandle(), &health));
    EXPECT_EQ(ZES_DEVICE_HEALTH_STATUS_EXT_FAILED, health);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSysfsReadFailsWhenCallingZesDeviceGetHealthStatusExtThenErrorIsReturned) {
    pSysfsAccess->mockReadError = ZE_RESULT_ERROR_NOT_AVAILABLE;
    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, zesDeviceGetHealthStatusExt(device->toHandle(), &health));
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSysfsReturnsUnknownStringWhenCallingZesDeviceGetHealthStatusExtThenUnknownErrorIsReturned) {
    pSysfsAccess->mockGpuHealthVal = "unknown_value";
    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zesDeviceGetHealthStatusExt(device->toHandle(), &health));
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenOkHealthStatusWhenCallingZesDeviceSetHealthStatusExtThenOkIsWrittenToSysfs) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceSetHealthStatusExt(device->toHandle(), ZES_DEVICE_HEALTH_STATUS_EXT_OK));
    EXPECT_EQ("ok", pSysfsAccess->mockGpuHealthWrittenVal);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenWarningHealthStatusWhenCallingZesDeviceSetHealthStatusExtThenWarningIsWrittenToSysfs) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceSetHealthStatusExt(device->toHandle(), ZES_DEVICE_HEALTH_STATUS_EXT_WARNING));
    EXPECT_EQ("warning", pSysfsAccess->mockGpuHealthWrittenVal);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenCriticalHealthStatusWhenCallingZesDeviceSetHealthStatusExtThenCriticalIsWrittenToSysfs) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceSetHealthStatusExt(device->toHandle(), ZES_DEVICE_HEALTH_STATUS_EXT_CRITICAL));
    EXPECT_EQ("critical", pSysfsAccess->mockGpuHealthWrittenVal);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenFailedHealthStatusWhenCallingZesDeviceSetHealthStatusExtThenFailedIsWrittenToSysfs) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceSetHealthStatusExt(device->toHandle(), ZES_DEVICE_HEALTH_STATUS_EXT_FAILED));
    EXPECT_EQ("failed", pSysfsAccess->mockGpuHealthWrittenVal);
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenInvalidHealthEnumWhenCallingZesDeviceSetHealthStatusExtThenInvalidArgumentIsReturned) {
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zesDeviceSetHealthStatusExt(device->toHandle(), static_cast<zes_device_health_status_ext_t>(0xFF)));
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenSysfsWriteFailsWhenCallingZesDeviceSetHealthStatusExtThenErrorIsPropagated) {
    pSysfsAccess->mockWriteError = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, zesDeviceSetHealthStatusExt(device->toHandle(), ZES_DEVICE_HEALTH_STATUS_EXT_OK));
}

TEST_F(SysmanGlobalOperationsFixtureXe,
       GivenDeviceInSurvivabilityModeWhenCallingHealthStatusExtApisThenSurvivabilityModeDetectedErrorIsReturned) {
    pSysmanDeviceImp->isDeviceInSurvivabilityMode = true;

    zes_device_health_status_ext_t health = ZES_DEVICE_HEALTH_STATUS_EXT_FORCE_UINT32;
    EXPECT_EQ(ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED, zesDeviceGetHealthStatusExt(device->toHandle(), &health));
    EXPECT_EQ(ZE_RESULT_ERROR_SURVIVABILITY_MODE_DETECTED, zesDeviceSetHealthStatusExt(device->toHandle(), ZES_DEVICE_HEALTH_STATUS_EXT_OK));

    pSysmanDeviceImp->isDeviceInSurvivabilityMode = false;
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeReportsAlertReasonWhenCallingDeviceGetStateWithExtensionThenWedgedAndPowerEventPendingFlagsAreSet) {
    pFsAccess->mockAlertReason = "Thermal Trip";

    const uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_POWER_EVENT_PENDING;
    EXPECT_EQ(expectedFlags, getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsUnreadableWhenCallingDeviceGetStateWithExtensionThenPowerEventPendingFlagIsNotSet) {
    pFsAccess->mockAlertReason = "Thermal Trip";
    pFsAccess->mockAlertReasonReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
    pLinuxSysmanImp->isDeviceInWedgedState = true;

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeReportsNoneWhenCallingDeviceGetStateWithExtensionThenPowerEventPendingFlagIsNotSet) {
    pFsAccess->mockAlertReason = "none";
    pLinuxSysmanImp->isDeviceInWedgedState = true;

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeReportsUnknownWhenCallingDeviceGetStateWithExtensionThenPowerEventPendingFlagIsNotSet) {
    pFsAccess->mockAlertReason = "unknown";
    pLinuxSysmanImp->isDeviceInWedgedState = true;

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeReportsUnknownWhenCallingZesDeviceGetPowerEventReasonExtThenNoReasonIsReturned) {
    pFsAccess->mockAlertReason = "unknown";

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_THERMAL_TRIP};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
    EXPECT_EQ(static_cast<zes_device_power_event_reason_ext_flags_t>(0u), powerEventReason.reasons);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenUnrecognizedAlertReasonWhenCallingDeviceGetStateWithExtensionThenPowerEventPendingFlagIsNotSet) {
    pFsAccess->mockAlertReason = "Some Unknown Reason";
    pLinuxSysmanImp->isDeviceInWedgedState = true;

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenEachSupportedAlertReasonWhenCallingZesDeviceGetPowerEventReasonExtThenMatchingReasonIsReturned) {
    const std::map<std::string, zes_device_power_event_reason_ext_flags_t> alertReasonToReason = {
        {"Firmware Download", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_FIRMWARE_DOWNLOAD},
        {"Thermal Trip", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_THERMAL_TRIP},
        {"OOB Request", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_OOB_REQUEST},
        {"OOB Reset", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_OOB_RESET},
        {"Catastrophic", ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_CATASTROPHIC_ERROR}};

    for (const auto &[alertReason, expectedReason] : alertReasonToReason) {
        pFsAccess->mockAlertReason = alertReason;
        zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, 0};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
        EXPECT_EQ(expectedReason, powerEventReason.reasons);
    }
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonIsReportedOnAnOtherwiseHealthyDeviceWhenCallingDeviceGetStateWithExtensionThenNormalFlagIsNotSet) {
    pFsAccess->mockAlertReason = "Thermal Trip";

    VariableBackup<decltype(NEO::SysCalls::sysCallsIoctl)> mockIoctl(&NEO::SysCalls::sysCallsIoctl, mockDrmVersionIoctl);

    uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_POWER_EVENT_PENDING;
    EXPECT_EQ(expectedFlags, getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenDriverNotLoadedAndAlertReasonNodeReportsAlertReasonWhenCallingDeviceGetStateWithExtensionThenOnlyPowerEventPendingFlagsAreSet) {
    pFsAccess->mockDriverLoaded = false;
    pFsAccess->mockAlertReason = "Thermal Trip";

    uint32_t expectedFlags = ZES_DEVICE_STATE_EXT_FLAG_WEDGED | ZES_DEVICE_STATE_EXT_FLAG_POWER_EVENT_PENDING;
    EXPECT_EQ(expectedFlags, getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenNoAlertReasonAndDriverNotLoadedWhenCallingDeviceGetStateWithExtensionThenDriverNotLoadedFlagIsSet) {
    pFsAccess->mockDriverLoaded = false;
    pFsAccess->mockAlertReason = "none";

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_DRIVER_NOT_LOADED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenNoAlertReasonWhenCallingDeviceGetStateWithExtensionThenPowerEventPendingFlagIsNotSet) {
    pFsAccess->mockAlertReason = "none";
    pLinuxSysmanImp->isDeviceInWedgedState = true;

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsNotExposedByKmdWhenCallingDeviceGetStateWithExtensionThenPowerEventPendingFlagIsNotSet) {
    pSysmanKmdInterface->mockNodeFileNameUnavailable = true;
    pFsAccess->mockAlertReason = "Thermal Trip";
    pLinuxSysmanImp->isDeviceInWedgedState = true;

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_WEDGED), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsNotExposedByKmdWhenCallingZesDeviceGetPowerEventReasonExtThenUnsupportedFeatureIsReturned) {
    pSysmanKmdInterface->mockNodeFileNameUnavailable = true;

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenDevicePciPathIsUnavailableWhenCallingZesDeviceGetPowerEventReasonExtThenUnsupportedFeatureIsReturned) {
    pSysfsAccess->mockDeviceUnbound = true;

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsUnreadableWhenCallingZesDeviceGetPowerEventReasonExtThenReadErrorIsReturned) {
    pFsAccess->mockAlertReasonReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsNotReadableByUserWhenCallingZesDeviceGetPowerEventReasonExtThenInsufficientPermissionsIsReturned) {
    pFsAccess->mockAlertReasonReadResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenEmptyAlertReasonNodeWhenCallingZesDeviceGetPowerEventReasonExtThenSuccessAndNoReasonIsReturned) {
    pFsAccess->mockAlertReason = "";

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_THERMAL_TRIP};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
    EXPECT_EQ(static_cast<zes_device_power_event_reason_ext_flags_t>(0u), powerEventReason.reasons);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeReportsNoneWhenCallingZesDeviceGetPowerEventReasonExtThenNoReasonIsReturned) {
    pFsAccess->mockAlertReason = "none";

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_THERMAL_TRIP};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
    EXPECT_EQ(static_cast<zes_device_power_event_reason_ext_flags_t>(0u), powerEventReason.reasons);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenUnrecognizedAlertReasonWhenCallingZesDeviceGetPowerEventReasonExtThenSuccessAndNoReasonIsReturned) {
    pFsAccess->mockAlertReason = "Some Unknown Reason";

    zes_device_power_event_reason_ext_t powerEventReason = {ZES_STRUCTURE_TYPE_DEVICE_POWER_EVENT_REASON_EXT, nullptr, ZES_DEVICE_POWER_EVENT_REASON_EXT_FLAG_THERMAL_TRIP};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetPowerEventReasonExt(device->toHandle(), &powerEventReason));
    EXPECT_EQ(static_cast<zes_device_power_event_reason_ext_flags_t>(0u), powerEventReason.reasons);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenPciPathIsInaccessibleWhenCallingDeviceGetStateWithExtensionThenOnlyGpuLostFlagIsSet) {
    pFsAccess->mockDevicePciPathAccessible = false;
    pFsAccess->mockAlertReason = "Thermal Trip";

    EXPECT_EQ(static_cast<uint32_t>(ZES_DEVICE_STATE_EXT_FLAG_GPU_LOST), getDeviceStateExtFlags());
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeReportsUnknownWhenCallingZesIntelDeviceGetPowerOffReasonExpThenNoReasonIsReturned) {
    pFsAccess->mockAlertReason = "unknown";

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_THERMAL_TRIP};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
    EXPECT_EQ(static_cast<zes_intel_device_power_off_reason_exp_flags_t>(ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_NONE), powerOffReason.reasons);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenEachSupportedAlertReasonWhenCallingZesIntelDeviceGetPowerOffReasonExpThenMatchingReasonIsReturned) {
    const std::map<std::string, zes_intel_device_power_off_reason_exp_flags_t> alertReasonToReason = {
        {"Firmware Download", ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_FIRMWARE_DOWNLOAD},
        {"Thermal Trip", ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_THERMAL_TRIP},
        {"OOB Request", ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_ALERT},
        {"OOB Reset", ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_OOB_RESET},
        {"Catastrophic", ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_CATASTROPHIC_ERROR}};

    for (const auto &[alertReason, expectedReason] : alertReasonToReason) {
        pFsAccess->mockAlertReason = alertReason;
        zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
        EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
        EXPECT_EQ(expectedReason, powerOffReason.reasons);
    }
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsNotExposedByKmdWhenCallingZesIntelDeviceGetPowerOffReasonExpThenUnsupportedFeatureIsReturned) {
    pSysmanKmdInterface->mockNodeFileNameUnavailable = true;

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenDevicePciPathIsUnavailableWhenCallingZesIntelDeviceGetPowerOffReasonExpThenUnsupportedFeatureIsReturned) {
    pSysfsAccess->mockDeviceUnbound = true;

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsUnreadableWhenCallingZesIntelDeviceGetPowerOffReasonExpThenReadErrorIsReturned) {
    pFsAccess->mockAlertReasonReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeIsNotReadableByUserWhenCallingZesIntelDeviceGetPowerOffReasonExpThenInsufficientPermissionsIsReturned) {
    pFsAccess->mockAlertReasonReadResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenEmptyAlertReasonNodeWhenCallingZesIntelDeviceGetPowerOffReasonExpThenUnknownErrorIsReturned) {
    pFsAccess->mockAlertReason = "";

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenAlertReasonNodeReportsNoneWhenCallingZesIntelDeviceGetPowerOffReasonExpThenNoReasonIsReturned) {
    pFsAccess->mockAlertReason = "none";

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_THERMAL_TRIP};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
    EXPECT_EQ(static_cast<zes_intel_device_power_off_reason_exp_flags_t>(ZES_INTEL_DEVICE_POWER_OFF_REASON_EXP_FLAG_NONE), powerOffReason.reasons);
}

TEST_F(SysmanGlobalOperationsFixtureXe, GivenUnrecognizedAlertReasonWhenCallingZesIntelDeviceGetPowerOffReasonExpThenUnknownErrorIsReturned) {
    pFsAccess->mockAlertReason = "Some Unknown Reason";

    zes_intel_device_power_off_reason_exp_t powerOffReason = {ZES_INTEL_STRUCTURE_TYPE_DEVICE_POWER_OFF_REASON_EXP, nullptr, 0};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zesIntelDeviceGetPowerOffReasonExp(device->toHandle(), &powerOffReason));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
