/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/string.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_driver_info.h"
#include "shared/test/common/mocks/mock_driver_model.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/sysman/source/driver/sysman_driver.h"
#include "level_zero/sysman/source/driver/sysman_driver_handle_imp.h"
#include "level_zero/sysman/source/shared/linux/kmd_interface/sysman_kmd_interface.h"
#include "level_zero/sysman/source/shared/linux/sysman_fs_access_interface.h"
#include "level_zero/sysman/test/unit_tests/sources/firmware_util/mock_fw_util_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_drm.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mocks/mock_sysman_product_helper.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

namespace NEO {
namespace SysCalls {
extern bool allowFakeDevicePath;
} // namespace SysCalls
} // namespace NEO

namespace L0 {
extern bool sysmanInitFromCore;
namespace Sysman {
namespace ult {

SysmanDeviceFixture::SysmanDeviceFixture() = default;
SysmanDeviceFixture::~SysmanDeviceFixture() = default;

void SysmanDeviceFixture::SetUp() {
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:02.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:02.0");
        return buf;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        std::string str = "../../devices/pci0000:37/0000:37:01.0/0000:38:00.0/0000:39:01.0/0000:3a:00.0/drm/renderD128";
        std::memcpy(buf, str.c_str(), str.size());
        return static_cast<int>(str.size());
    });

    execEnv = new NEO::ExecutionEnvironment();
    execEnv->prepareRootDeviceEnvironments(numRootDevices);
    for (auto i = 0u; i < execEnv->rootDeviceEnvironments.size(); i++) {
        initSysmanTestRootDeviceEnvironment(*execEnv->rootDeviceEnvironments[i], &sysmanHwInfo);
        execEnv->rootDeviceEnvironments[i]->osInterface = std::make_unique<NEO::OSInterface>();
        execEnv->rootDeviceEnvironments[i]->osInterface->setDriverModel(std::make_unique<SysmanMockDrm>(*execEnv->rootDeviceEnvironments[i]));
    }

    driverHandle = std::make_unique<L0::Sysman::SysmanDriverHandleImp>();
    driverHandle->initialize(*execEnv);
    pSysmanDevice = driverHandle->sysmanDevices[0];
    L0::Sysman::globalSysmanDriver = driverHandle.get();

    L0::Sysman::sysmanOnlyInit = true;

    pSysmanDeviceImp = static_cast<L0::Sysman::SysmanDeviceImp *>(pSysmanDevice);
    pOsSysman = pSysmanDeviceImp->pOsSysman;
    pLinuxSysmanImp = static_cast<PublicLinuxSysmanImp *>(pOsSysman);
    pLinuxSysmanImp->pFwUtilInterface = new MockFwUtilInterface();
}

void SysmanDeviceFixture::TearDown() {
    L0::Sysman::globalSysmanDriver = nullptr;
    L0::Sysman::sysmanOnlyInit = false;
}

struct dirent mockEntries[] = {
    {0, 0, 0, 0, "."},
    {0, 0, 0, 0, "mockDir1"},
    {0, 0, 0, 0, "mockDir2"},
};

inline static int mockStatFailure(const std::string &filePath, struct stat *statbuf) noexcept {
    return -1;
}

inline static int mockStatFailure2(const std::string &filePath, struct stat *statbuf) noexcept {
    statbuf->st_mode = S_IWUSR | S_IRUSR;
    return 0;
}

inline static int mockStatSuccess(const std::string &filePath, struct stat *statbuf) noexcept {
    statbuf->st_mode = S_IWUSR | S_IRUSR | S_IFREG;
    return 0;
}

inline static int mockStatNoPermissions(const std::string &filePath, struct stat *statbuf) noexcept {
    statbuf->st_mode = 0;
    return 0;
}

TEST_F(SysmanDeviceFixture, GivenValidSysmanKmdInterfaceWhenCallingListDirectoriesThenSuccessIsReturned) {

    auto pSysmanKmdInterface = pLinuxSysmanImp->getSysmanKmdInterface();
    auto pFsAccess = pSysmanKmdInterface->getFsAccess();
    const uint32_t numEntries = sizeof(mockEntries) / sizeof(mockEntries[0]);

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpendir)> mockOpendir(&NEO::SysCalls::sysCallsOpendir, [](const char *name) -> DIR * {
        return reinterpret_cast<DIR *>(0xc001);
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsReaddir)> mockReaddir(
        &NEO::SysCalls::sysCallsReaddir, [](DIR *dir) -> struct dirent * {
            static uint32_t entryIndex = 0u;
            if (entryIndex >= numEntries) {
                entryIndex = 0;
                return nullptr;
            }
            return &mockEntries[entryIndex++];
        });

    VariableBackup<decltype(NEO::SysCalls::sysCallsClosedir)> mockClosedir(&NEO::SysCalls::sysCallsClosedir, [](DIR *dir) -> int {
        return 0;
    });

    std::vector<std::string> listFiles;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pFsAccess->listDirectory("MockDir", listFiles));
}

TEST_F(SysmanDeviceFixture, GivenPublicFsAccessClassWhenCallingDirectoryExistsWithValidAndInvalidPathThenSuccessAndFailureAreReturnedRespectively) {
    auto tempFsAccess = FsAccessInterface::create();
    NEO::SysCalls::allowFakeDevicePath = true;
    char cwd[PATH_MAX];
    std::string path = getcwd(cwd, PATH_MAX);
    EXPECT_TRUE(tempFsAccess->directoryExists(path));
    NEO::SysCalls::allowFakeDevicePath = false;
    path = "invalidDiretory";
    EXPECT_FALSE(tempFsAccess->directoryExists(path));
}

TEST_F(SysmanDeviceFixture, GivenPublicFsAccessClassWhenCallingDirectoryExistsWithInvalidPathThenFalseIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    std::string path = "invalidDiretory";
    EXPECT_FALSE(tempFsAccess->directoryExists(path));
}

TEST_F(SysmanDeviceFixture, GivenPublicFsAccessClassWhenCallingCanWriteWithUserHavingWritePermissionsThenSuccessIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    char cwd[PATH_MAX];
    std::string path = getcwd(cwd, PATH_MAX);
    EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->canWrite(path));
}

TEST_F(SysmanDeviceFixture, GivenValidSysmanDeviceHandleWhenCallingSysmanFromHandleThenValidSysmanDeviceIsReturned) {
    zes_device_handle_t validHandle = pSysmanDevice->toHandle();
    SysmanDevice *sysmanDevice = SysmanDevice::fromHandle(validHandle);
    EXPECT_NE(nullptr, sysmanDevice);
    EXPECT_EQ(pSysmanDevice, sysmanDevice);
}

TEST_F(SysmanDeviceFixture, GivenInvalidSysmanDeviceHandleWhenCallingSysmanFromHandleThenNullptrIsReturned) {
    zes_device_handle_t invalidHandle = nullptr;
    EXPECT_EQ(nullptr, SysmanDevice::fromHandle(invalidHandle));
}

TEST_F(SysmanDeviceFixture, GivenValidSysmanDeviceHandleAndGivenGlobalSysmanDriverIsNullptrWhenCallingSysmanFromHandleThenValidSysmanDeviceIsReturned) {
    zes_device_handle_t validHandle = pSysmanDevice->toHandle();
    L0::Sysman::globalSysmanDriver = nullptr;
    EXPECT_EQ(nullptr, SysmanDevice::fromHandle(validHandle));
}

TEST_F(SysmanDeviceFixture, GivenPublicFsAccessClassWhenCallingCanReadWithUserHavingReadPermissionsThenSuccessIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    char cwd[PATH_MAX];
    std::string path = getcwd(cwd, PATH_MAX);
    EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->canRead(path));
}

TEST_F(SysmanMultiDeviceFixture, GivenInvalidSysmanDeviceHandleWhenCallingSysmanDeviceFunctionsforMultipleDevicesThenUninitializedErrorIsReturned) {
    zes_device_handle_t invalidHandle = nullptr;
    uint32_t count = 0;

    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::performanceGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::powerGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::powerGetCardDomain(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::frequencyGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::fabricPortGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::temperatureGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::standbyGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetProperties(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetSubDeviceProperties(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::processesGetState(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceReset(invalidHandle, false));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetState(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::engineGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetProperties(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetState(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetBars(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciLinkSpeedUpdate(invalidHandle, true, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetStats(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::schedulerGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::rasGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::memoryGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::fanGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::diagnosticsGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::firmwareGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceEventRegister(invalidHandle, u_int32_t(0)));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceEccAvailable(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceEccConfigurable(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetEccState(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceSetEccState(invalidHandle, nullptr, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceResetExt(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::fabricPortGetMultiPortThroughput(invalidHandle, count, nullptr, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceEnumEnabledVF(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::memoryGetPageOfflineStateExp(invalidHandle, zes_intel_mem_page_status_exp_t(1), &count, nullptr));
    uint64_t pageCount = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::memoryGetPageOfflineStateExt(invalidHandle, &pageCount, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::getDeviceHealthStatus(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::setDeviceHealthStatus(invalidHandle, ZES_DEVICE_HEALTH_STATUS_EXT_OK));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::getPowerOffReasonExp(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::getPowerEventReasonExt(invalidHandle, nullptr));
}

TEST_F(SysmanDeviceFixture, GivenInvalidSysmanDeviceHandleWhenCallingSysmanDeviceFunctionsThenUninitializedErrorIsReturned) {
    zes_device_handle_t invalidHandle = nullptr;
    uint32_t count = 0;

    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::performanceGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::powerGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::powerGetCardDomain(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::frequencyGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::fabricPortGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::temperatureGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::standbyGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetProperties(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetSubDeviceProperties(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::processesGetState(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetState(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceReset(invalidHandle, false));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::engineGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetProperties(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetState(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetBars(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::pciGetStats(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::schedulerGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::rasGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::memoryGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::fanGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::diagnosticsGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::firmwareGet(invalidHandle, &count, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceEventRegister(invalidHandle, u_int32_t(0)));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceEccAvailable(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceEccConfigurable(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceGetEccState(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceSetEccState(invalidHandle, nullptr, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::deviceResetExt(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::fabricPortGetMultiPortThroughput(invalidHandle, count, nullptr, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::memoryGetPageOfflineStateExp(invalidHandle, zes_intel_mem_page_status_exp_t(1), &count, nullptr));
    uint64_t pageCount = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::memoryGetPageOfflineStateExt(invalidHandle, &pageCount, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::getDeviceHealthStatus(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::setDeviceHealthStatus(invalidHandle, ZES_DEVICE_HEALTH_STATUS_EXT_OK));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::getPowerOffReasonExp(invalidHandle, nullptr));
    EXPECT_EQ(ZE_RESULT_ERROR_UNINITIALIZED, SysmanDevice::getPowerEventReasonExt(invalidHandle, nullptr));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenCallingCanWriteWithUserNotHavingWritePermissionsThenInsufficientIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatNoPermissions);
    char cwd[PATH_MAX];
    std::string path = getcwd(cwd, PATH_MAX);
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, tempFsAccess->canWrite(path));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenCallingCanReadWithUserNotHavingReadPermissionsThenInsufficientIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatNoPermissions);
    char cwd[PATH_MAX];
    std::string path = getcwd(cwd, PATH_MAX);
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, tempFsAccess->canRead(path));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenCallingCanReadWithInvalidPathThenErrorIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatFailure);
    std::string path = "invalidPath";
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, tempFsAccess->canRead(path));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenCallingCanWriteWithInvalidPathThenErrorIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatFailure);
    std::string path = "invalidPath";
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, tempFsAccess->canWrite(path));
}

TEST_F(SysmanDeviceFixture, GivenValidPathnameWhenCallingFsAccessExistsThenSuccessIsReturned) {
    VariableBackup<bool> allowFakeDevicePathBackup(&SysCalls::allowFakeDevicePath, true);
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    auto fsAccess = &pLinuxSysmanImp->getFsAccess();

    char cwd[PATH_MAX];
    std::string path = getcwd(cwd, PATH_MAX);
    EXPECT_TRUE(fsAccess->fileExists(path));
}

TEST_F(SysmanDeviceFixture, GivenStatCallFailsWhenCallingFsAccessExistsThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatFailure);
    auto fsAccess = &pLinuxSysmanImp->getSysfsAccess();

    std::string path = "";
    EXPECT_FALSE(fsAccess->fileExists(path));
}

TEST_F(SysmanDeviceFixture, GivenPathIsNotOfFileTypeWhenCallingFsAccessExistsThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatFailure2);
    auto fsAccess = &pLinuxSysmanImp->getSysfsAccess();

    std::string path = "";
    EXPECT_FALSE(fsAccess->fileExists(path));
}

TEST_F(SysmanDeviceFixture, GivenInvalidPathnameWhenCallingFsAccessExistsThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    auto fsAccess = &pLinuxSysmanImp->getFsAccess();

    std::string path = "noSuchFileOrDirectory";
    EXPECT_FALSE(fsAccess->fileExists(path));
}

TEST_F(SysmanDeviceFixture, GivenInvalidPathnameWhenCallingSysFsAccessScanDirEntriesThenErrorIsReturned) {
    auto pSysFsAccess = &pLinuxSysmanImp->getSysfsAccess();

    std::string path = "noSuchDirectory";
    std::vector<std::string> listFiles;
    EXPECT_NE(ZE_RESULT_SUCCESS, pSysFsAccess->scanDirEntries(path, listFiles));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassAndIntegerWhenCallingReadOnMultipleFilesThenSuccessIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::string value = "123";
        memcpy(buf, value.data(), value.size());
        return value.size();
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::string fileName = {};
    int iVal32;
    for (auto i = 0; i < L0::Sysman::FdCacheInterface::maxSize + 2; i++) {
        fileName = "mockfile" + std::to_string(i) + ".txt";
        EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->read(fileName, iVal32));
    }
}

TEST_F(SysmanDeviceFixture, GivenSysFsAccessClassWhenCallingReadInt32ThenSuccessIsReturned) {
    // Stub opendir so SysFsAccessInterface construction skips sysfs discovery.
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpendir)> mockOpendir(&NEO::SysCalls::sysCallsOpendir, [](const char *name) -> DIR * {
        return nullptr;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr std::string_view value = "42";
        auto size = std::min(count, value.size());
        memcpy(buf, value.data(), size);
        return static_cast<ssize_t>(size);
    });

    auto tempSysFsAccess = SysFsAccessInterface::create("");
    int32_t val = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, tempSysFsAccess->read("mockFile.txt", val));
    EXPECT_EQ(42, val);
}

TEST_F(SysmanDeviceFixture, GivenValidMockMutexFsAccessWhenCallingReadThenMutexLockCounterMatchesNumberOfReadCalls) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::string value = "123";
        memcpy(buf, value.data(), value.size());
        return value.size();
    });

    class MockMutexFsAccess : public L0::Sysman::FsAccessInterface {
      public:
        uint32_t mutexLockCounter = 0;
        std::unique_lock<std::mutex> obtainMutex() override {
            mutexLockCounter++;
            std::unique_lock<std::mutex> mutexLock = L0::Sysman::FsAccessInterface::obtainMutex();
            EXPECT_TRUE(mutexLock.owns_lock());
            return mutexLock;
        }
    };
    MockMutexFsAccess *tempFsAccess = new MockMutexFsAccess();
    std::string fileName = {};
    uint32_t iVal32;
    uint32_t testReadCount = 10;
    for (uint32_t i = 0; i < testReadCount; i++) {
        fileName = "mockfile" + std::to_string(i) + ".txt";
        EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->read(fileName, iVal32));
    }
    EXPECT_EQ(tempFsAccess->mutexLockCounter, testReadCount);
    delete tempFsAccess;
}

TEST(FdCacheTest, GivenValidFdCacheWhenCallingGetFdOnSameFileThenVerifyCacheIsUpdatedProperly) {

    class MockFdCache : public FdCacheInterface {
      public:
        using FdCacheInterface::fdMap;
    };

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    std::unique_ptr<MockFdCache> pFdCache = std::make_unique<MockFdCache>();
    std::string fileName = {};
    for (auto i = 0; i < L0::Sysman::FdCacheInterface::maxSize; i++) {
        fileName = "mockfile" + std::to_string(i) + ".txt";
        EXPECT_LE(0, pFdCache->getFd(fileName));
    }

    fileName = "mockfile0.txt";
    for (auto i = 0; i < 3; i++) {
        EXPECT_LE(0, pFdCache->getFd(fileName));
    }

    for (auto i = 1; i < L0::Sysman::FdCacheInterface::maxSize - 1; i++) {
        fileName = "mockfile" + std::to_string(i) + ".txt";
        EXPECT_LE(0, pFdCache->getFd(fileName));
    }

    // Get Fd after the cache is full.
    EXPECT_LE(0, pFdCache->getFd("dummy.txt"));

    // Verify Cache have the elements that are accessed more number of times
    EXPECT_TRUE(pFdCache->fdMap.contains("mockfile0.txt"));

    // Verify cache doesn't have an element that is accessed less number of times.
    EXPECT_FALSE(pFdCache->fdMap.contains("mockfile9.txt"));
}

TEST(FdCacheTest, GivenValidFdCacheWhenClearingCacheThenVerifyProperFdsAreClosedAndCacheIsUpdatedProperly) {

    class MockFdCache : public FdCacheInterface {
      public:
        using FdCacheInterface::fdMap;
    };

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        EXPECT_EQ(fileDescriptor, 1);
        return 0;
    });

    MockFdCache *pFdCache = new MockFdCache();
    std::string fileName = {};
    for (auto i = 0; i < L0::Sysman::FdCacheInterface::maxSize; i++) {
        fileName = "mockfile" + std::to_string(i) + ".txt";
        EXPECT_LE(0, pFdCache->getFd(fileName));
    }

    fileName = "mockfile0.txt";
    for (auto i = 0; i < 3; i++) {
        EXPECT_LE(0, pFdCache->getFd(fileName));
    }

    for (auto i = 1; i < L0::Sysman::FdCacheInterface::maxSize - 1; i++) {
        fileName = "mockfile" + std::to_string(i) + ".txt";
        EXPECT_LE(0, pFdCache->getFd(fileName));
    }

    // Get Fd after the cache is full.
    EXPECT_LE(0, pFdCache->getFd("dummy.txt"));

    // Verify Cache have the elements that are accessed more number of times
    EXPECT_TRUE(pFdCache->fdMap.contains("mockfile0.txt"));

    // Verify cache doesn't have an element that is accessed less number of times.
    EXPECT_FALSE(pFdCache->fdMap.contains("mockfile9.txt"));

    delete pFdCache;
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassAndOpenSysCallFailsWhenCallingReadThenFailureIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return -1;
    });

    auto tempFsAccess = FsAccessInterface::create();
    const std::string fileName = "mockFile.txt";
    int iVal32;

    errno = ENOENT;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, tempFsAccess->read(fileName, iVal32));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenCallingReadStringThenSuccessIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::readFuncCalled)> readCalledBackup{&NEO::SysCalls::readFuncCalled, 0u};
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        if (++NEO::SysCalls::readFuncCalled == 1) {
            constexpr std::string_view val = "mockValue\n";
            auto size = std::min(count, val.size());
            memcpy(buf, val.data(), size);
            return static_cast<ssize_t>(size);
        }
        return 0;
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::string sVal;
    EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->read("mockFile.txt", sVal));
    EXPECT_EQ("mockValue", sVal);
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenTokenSpansMultipleReadCallsThenReadStringSucceeds) {
    // Token spans two read() calls: first fills the entire read buffer, second delivers the tail.
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::readFuncCalled)> readCalledBackup{&NEO::SysCalls::readFuncCalled, 0u};
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        const auto call = ++NEO::SysCalls::readFuncCalled;
        if (call == 1) {
            memset(buf, 'a', count);
            return static_cast<ssize_t>(count);
        }
        if (call == 2) {
            constexpr std::string_view tail = "aaaaaaaaaaaaaaaaaaaaaa\n"; // 22 'a' + newline
            auto size = std::min(count, tail.size());
            memcpy(buf, tail.data(), size);
            return static_cast<ssize_t>(size);
        }
        return 0;
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::string sVal;
    EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->read("mockFile.txt", sVal));
    EXPECT_EQ(FsAccessInterface::readBufSize + 22u, sVal.size());
    EXPECT_TRUE(sVal.find_first_not_of('a') == std::string::npos);
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenFileHasLeadingWhitespaceThenReadStringReturnsToken) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::readFuncCalled)> readCalledBackup{&NEO::SysCalls::readFuncCalled, 0u};
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        if (++NEO::SysCalls::readFuncCalled == 1) {
            constexpr std::string_view content = "  \t mockValue\n";
            auto size = std::min(count, content.size());
            memcpy(buf, content.data(), size);
            return static_cast<ssize_t>(size);
        }
        return 0;
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::string sVal;
    EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->read("mockFile.txt", sVal));
    EXPECT_EQ("mockValue", sVal);
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenFileIsEmptyThenReadStringReturnsError) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        return 0;
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::string sVal;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, tempFsAccess->read("mockFile.txt", sVal));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenFirstChunkIsWhitespaceOnlyThenReadStringReturnsToken) {
    // First read() chunk is all whitespace; second read() chunk delivers the actual token.
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::readFuncCalled)> readCalledBackup{&NEO::SysCalls::readFuncCalled, 0u};
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        const auto call = ++NEO::SysCalls::readFuncCalled;
        if (call == 1) {
            constexpr std::string_view whitespace = "  \t\n  \n";
            auto size = std::min(count, whitespace.size());
            memcpy(buf, whitespace.data(), size);
            return static_cast<ssize_t>(size);
        }
        if (call == 2) {
            constexpr std::string_view val = "42\n";
            auto size = std::min(count, val.size());
            memcpy(buf, val.data(), size);
            return static_cast<ssize_t>(size);
        }
        return 0;
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::string sVal;
    EXPECT_EQ(ZE_RESULT_SUCCESS, tempFsAccess->read("mockFile.txt", sVal));
    EXPECT_EQ("42", sVal);
}

TEST_F(SysmanDeviceFixture, GivenFsAccessClassWhenReadFailsAndCloseClObbersErrnoThenReadStringReturnsReadError) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        errno = ENOENT;
        return -1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        errno = EBUSY;
        return 0;
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::string sVal;
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, tempFsAccess->read("mockFile.txt", sVal));
}

TEST_F(SysmanDeviceFixture, GivenValidPidWhenCallingProcfsAccessIsAliveThenSuccessIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsStat)> mockStat(&NEO::SysCalls::sysCallsStat, &mockStatSuccess);
    VariableBackup<bool> allowFakeDevicePathBackup(&SysCalls::allowFakeDevicePath, true);
    auto procfsAccess = &pLinuxSysmanImp->getProcfsAccess();

    EXPECT_TRUE(procfsAccess->isAlive(getpid()));
}

TEST_F(SysmanDeviceFixture, GivenInvalidPidWhenCallingProcfsAccessIsAliveThenErrorIsReturned) {
    auto procfsAccess = &pLinuxSysmanImp->getProcfsAccess();

    EXPECT_FALSE(procfsAccess->isAlive(reinterpret_cast<::pid_t>(-1)));
}

TEST_F(SysmanDeviceFixture, GivenValidPciPathWhileGettingCardBusPortThenReturnedPathIs1LevelUpThenTheCurrentPath) {
    const std::string mockBdf = "0000:00:02.0";
    const std::string mockRealPath = "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/" + mockBdf;
    const std::string mockRealPath1LevelUp = "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0";

    std::string pciRootPort1 = pLinuxSysmanImp->getPciCardBusDirectoryPath(mockRealPath);
    EXPECT_EQ(pciRootPort1, mockRealPath1LevelUp);

    std::string pciRootPort2 = pLinuxSysmanImp->getPciCardBusDirectoryPath("device");
    EXPECT_EQ(pciRootPort2, "device");
}

TEST_F(SysmanDeviceFixture, GivenSysfsAccessAndValidDeviceNameWhenCallingBindDeviceThenSuccessIsReturned) {

    std::string_view deviceName = "card0";

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPwrite)> mockPwrite(&NEO::SysCalls::sysCallsPwrite, [](int fd, const void *buf, size_t count, off_t offset) -> ssize_t {
        std::string_view deviceName = "card0";
        return static_cast<ssize_t>(deviceName.size());
    });

    auto pSysfsAccess = &pLinuxSysmanImp->getSysfsAccess();
    auto pSysmanKmdInterface = pLinuxSysmanImp->pSysmanKmdInterface.get();
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysfsAccess->bindDevice(pSysmanKmdInterface->getGpuBindEntry(), deviceName.data()));
}

TEST_F(SysmanDeviceFixture, GivenSysfsAccessAndValidDeviceNameWhenCallingUnbindDeviceThenSuccessIsReturned) {

    std::string_view deviceName = "card0";

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPwrite)> mockPwrite(&NEO::SysCalls::sysCallsPwrite, [](int fd, const void *buf, size_t count, off_t offset) -> ssize_t {
        std::string_view deviceName = "card0";
        return static_cast<ssize_t>(deviceName.size());
    });

    auto pSysfsAccess = &pLinuxSysmanImp->getSysfsAccess();
    auto pSysmanKmdInterface = pLinuxSysmanImp->pSysmanKmdInterface.get();
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysfsAccess->unbindDevice(pSysmanKmdInterface->getGpuUnBindEntry(), deviceName.data()));
}

TEST_F(SysmanDeviceFixture, GivenFsAccessWhenCallingWriteWithTypedValuesThenValuesAreFormattedAndWritten) {
    static std::string writtenValue;
    writtenValue.clear();

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPwrite)> mockPwrite(&NEO::SysCalls::sysCallsPwrite, [](int fd, const void *buf, size_t count, off_t offset) -> ssize_t {
        writtenValue.assign(static_cast<const char *>(buf), count);
        return static_cast<ssize_t>(count);
    });

    auto pFsAccess = &pLinuxSysmanImp->getFsAccess();

    EXPECT_EQ(ZE_RESULT_SUCCESS, pFsAccess->write("/mockDir/mockFile.txt", static_cast<int>(-42)));
    EXPECT_EQ("-42", writtenValue);

    EXPECT_EQ(ZE_RESULT_SUCCESS, pFsAccess->write("/mockDir/mockFile.txt", static_cast<uint64_t>(4200000000ull)));
    EXPECT_EQ("4200000000", writtenValue);
}

TEST_F(SysmanDeviceFixture, GivenFsAccessWhenCallingWriteWithTypedValuesAndSysCallsFailThenErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });

    auto pFsAccess = &pLinuxSysmanImp->getFsAccess();

    {
        VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
            errno = ENOENT;
            return -1;
        });
        EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pFsAccess->write("/mockDir/mockFile.txt", static_cast<int>(1)));
    }

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPwrite)> mockPwrite(&NEO::SysCalls::sysCallsPwrite, [](int fd, const void *buf, size_t count, off_t offset) -> ssize_t {
        errno = EBUSY;
        return -1;
    });
    EXPECT_EQ(ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE, pFsAccess->write("/mockDir/mockFile.txt", static_cast<uint64_t>(1ull)));
}

TEST_F(SysmanMultiDeviceFixture, GivenValidEffectiveUserIdCheckWhetherPermissionsReturnedByIsRootUserAreCorrect) {
    int euid = geteuid();
    auto pFsAccess = &pLinuxSysmanImp->getFsAccess();
    if (euid == 0) {
        EXPECT_EQ(true, pFsAccess->isRootUser());
    } else {
        EXPECT_EQ(false, pFsAccess->isRootUser());
    }
}

TEST_F(SysmanDeviceFixture, GivenValidEffectiveUserIdCheckWhetherPermissionsReturnedBySysfsAccessIsRootUserAreCorrect) {
    int euid = geteuid();
    auto pSysfsAccess = &pLinuxSysmanImp->getSysfsAccess();
    if (euid == 0) {
        EXPECT_EQ(true, pSysfsAccess->isRootUser());
    } else {
        EXPECT_EQ(false, pSysfsAccess->isRootUser());
    }
}

using SysmanUnknownDriverModelTest = SysmanHwInfoTest;
TEST_F(SysmanUnknownDriverModelTest, GivenDriverModelTypeIsNotDrmWhenExecutingSysmanOnLinuxThenErrorIsReturned) {
    auto execEnv = new NEO::ExecutionEnvironment();
    execEnv->prepareRootDeviceEnvironments(1);
    initSysmanTestRootDeviceEnvironment(*execEnv->rootDeviceEnvironments[0], &sysmanHwInfo);
    execEnv->rootDeviceEnvironments[0]->osInterface = std::make_unique<NEO::OSInterface>();
    execEnv->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModel>());

    auto pSysmanDeviceImp = std::make_unique<L0::Sysman::SysmanDeviceImp>(execEnv, 0);
    auto pLinuxSysmanImp = static_cast<PublicLinuxSysmanImp *>(pSysmanDeviceImp->pOsSysman);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pLinuxSysmanImp->init());
}

using SysmanTest = SysmanHwInfoTest;
TEST_F(SysmanTest, GivenDrmDriverModelWhenInitFailsDueToMissingZesInitSupportThenCleanupIsCalled) {
    VariableBackup<SysmanProductHelperCreateFunctionType> sysmanProductHelperBackup(&sysmanProductHelperFactory[sysmanHwInfo.platform.eProductFamily], []() -> std::unique_ptr<SysmanProductHelper> { return std::make_unique<MockSysmanProductHelper>(); });
    VariableBackup<bool> sysmanInitFromCoreBackup(&sysmanInitFromCore, true);
    auto execEnv = std::make_unique<NEO::ExecutionEnvironment>();
    execEnv->prepareRootDeviceEnvironments(1);
    initSysmanTestRootDeviceEnvironment(*execEnv->rootDeviceEnvironments[0], &sysmanHwInfo);
    execEnv->rootDeviceEnvironments[0]->osInterface = std::make_unique<NEO::OSInterface>();
    execEnv->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModel>(NEO::DriverModelType::drm));

    auto driverModel = static_cast<NEO::MockDriverModel *>(execEnv->rootDeviceEnvironments[0]->osInterface->getDriverModel());

    auto pSysmanDeviceImp = std::make_unique<L0::Sysman::SysmanDeviceImp>(execEnv.release(), 0);
    auto pLinuxSysmanImp = static_cast<PublicLinuxSysmanImp *>(pSysmanDeviceImp->pOsSysman);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pLinuxSysmanImp->init());
    EXPECT_EQ(1u, driverModel->cleanupCalled);
}

TEST(SysmanErrorCodeTest, GivenDifferentErrorCodesWhenCallingGetResultThenVerifyProperZeResultErrorIsReturned) {
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, LinuxSysmanImp::getResult(EPERM));
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, LinuxSysmanImp::getResult(EACCES));
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, LinuxSysmanImp::getResult(ENOENT));
    EXPECT_EQ(ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE, LinuxSysmanImp::getResult(EBUSY));
    EXPECT_EQ(ZE_RESULT_NOT_READY, LinuxSysmanImp::getResult(EAGAIN));
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, LinuxSysmanImp::getResult(ENODATA));
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, LinuxSysmanImp::getResult(EEXIST));
}

TEST(SysmanErrorCodeTest, GivenDifferentErrorCodesWhenCallingGetPmtResultThenVerifyProperZeResultErrorIsReturned) {
    EXPECT_EQ(ZE_RESULT_ERROR_DEVICE_IN_LOW_POWER_STATE, LinuxSysmanImp::getPmtResult(ENODATA));
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, LinuxSysmanImp::getPmtResult(EPERM));
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, LinuxSysmanImp::getPmtResult(EACCES));
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, LinuxSysmanImp::getPmtResult(ENOENT));
    EXPECT_EQ(ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE, LinuxSysmanImp::getPmtResult(EBUSY));
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, LinuxSysmanImp::getPmtResult(EEXIST));
}

TEST_F(SysmanDeviceFixture, GivenValidDeviceHandleWithInvalidPciDomainWhenCallingGenerateUuidFromPciBusInfoThenFalseIsReturned) {
    std::array<uint8_t, CommonConstants::uuidSize> uuid{};
    NEO::PhysicalDevicePciBusInfo pciBusInfo = {};
    pciBusInfo.pciDomain = std::numeric_limits<uint32_t>::max();
    uint32_t subDeviceId = 0;
    bool result = pLinuxSysmanImp->generateUuidFromPciAndSubDeviceInfo(subDeviceId, pciBusInfo, uuid);
    EXPECT_FALSE(result);
}

TEST_F(SysmanDeviceFixture, GivenValidDeviceHandleWithValidBdfInfoWhenCallingGetPciBdfInfoThenValidValuesAreReturned) {
    PhysicalDevicePciBusInfo testPciBusInfo = {};
    testPciBusInfo.pciDomain = 0x4D;
    testPciBusInfo.pciBus = 0x1;
    testPciBusInfo.pciDevice = 0x2A;
    testPciBusInfo.pciFunction = 0xF;
    pLinuxSysmanImp->pciBdfInfo = testPciBusInfo;

    auto pPciBdfInfo = pLinuxSysmanImp->getPciBdfInfo();
    EXPECT_EQ(testPciBusInfo.pciDomain, pPciBdfInfo->pciDomain);
    EXPECT_EQ(testPciBusInfo.pciBus, pPciBdfInfo->pciBus);
    EXPECT_EQ(testPciBusInfo.pciDevice, pPciBdfInfo->pciDevice);
    EXPECT_EQ(testPciBusInfo.pciFunction, pPciBdfInfo->pciFunction);
}

TEST_F(SysmanDeviceFixture, GivenNullOsInterfaceObjectWhenRetrievingUuidsOfDeviceThenNoUuidsAreReturned) {
    auto execEnv = new NEO::ExecutionEnvironment();
    execEnv->prepareRootDeviceEnvironments(1);
    initSysmanTestRootDeviceEnvironment(*execEnv->rootDeviceEnvironments[0], &sysmanHwInfo);
    execEnv->rootDeviceEnvironments[0]->osInterface = std::make_unique<NEO::OSInterface>();
    execEnv->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModel>());

    auto pSysmanDeviceImp = std::make_unique<L0::Sysman::SysmanDeviceImp>(execEnv, 0);
    auto pLinuxSysmanImp = static_cast<PublicLinuxSysmanImp *>(pSysmanDeviceImp->pOsSysman);

    auto &rootDeviceEnvironment = (pLinuxSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef());
    rootDeviceEnvironment.osInterface = nullptr;

    std::vector<std::string> uuids;
    pLinuxSysmanImp->getDeviceUuids(uuids);
    EXPECT_EQ(0u, uuids.size());
}

TEST_F(SysmanDeviceFixture, GivenInvalidPciBusInfoWhenRetrievingUuidThenFalseIsReturned) {
    DebugManagerStateRestore restore;
    auto execEnv = new NEO::ExecutionEnvironment();
    execEnv->prepareRootDeviceEnvironments(1);
    initSysmanTestRootDeviceEnvironment(*execEnv->rootDeviceEnvironments[0], &sysmanHwInfo);
    execEnv->rootDeviceEnvironments[0]->osInterface = std::make_unique<NEO::OSInterface>();

    auto driverModel = std::make_unique<NEO::MockDriverModel>();
    driverModel->pciSpeedInfo = {1, 1, 1};
    PhysicalDevicePciBusInfo pciBusInfo = {};
    pciBusInfo.pciDomain = std::numeric_limits<uint32_t>::max();
    driverModel->pciBusInfo = pciBusInfo;
    execEnv->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::move(driverModel));

    auto pSysmanDeviceImp = std::make_unique<L0::Sysman::SysmanDeviceImp>(execEnv, 0);
    auto pLinuxSysmanImp = static_cast<PublicLinuxSysmanImp *>(pSysmanDeviceImp->pOsSysman);

    debugManager.flags.EnableChipsetUniqueUUID.set(0);

    std::array<uint8_t, CommonConstants::uuidSize> uuid{};
    uint32_t subDeviceId = 0;
    bool result = pLinuxSysmanImp->getUuidFromSubDeviceInfo(subDeviceId, uuid);
    EXPECT_FALSE(result);
}

struct MockSysmanLinuxProductHelper : public ProductHelperHw<IGFX_UNKNOWN> {
    MockSysmanLinuxProductHelper() = default;
    bool getUuid(DriverModel *driverModel, const uint32_t subDeviceCount, const uint32_t deviceIndex, std::array<uint8_t, CommonConstants::uuidSize> &uuid) const override {
        auto pDrm = driverModel->as<Drm>();
        if (pDrm->getFileDescriptor() >= 0) {
            return true;
        }
        return false;
    }
};

TEST_F(SysmanDeviceFixture, GivenValidDeviceWhenRetrievingUuidThenValidFdIsVerifiedInProductHelper) {
    std::unique_ptr<ProductHelper> mockProductHelper = std::make_unique<MockSysmanLinuxProductHelper>();
    auto pSysmanDeviceImp = std::make_unique<L0::Sysman::SysmanDeviceImp>(execEnv, 0);
    auto pLinuxSysmanImp = static_cast<PublicLinuxSysmanImp *>(pSysmanDeviceImp->pOsSysman);

    auto &rootDeviceEnvironment = (pLinuxSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironmentRef());
    std::swap(rootDeviceEnvironment.productHelper, mockProductHelper);

    std::array<uint8_t, CommonConstants::uuidSize> uuid{};
    uint32_t subDeviceId = 0;
    bool result = pLinuxSysmanImp->getUuidFromSubDeviceInfo(subDeviceId, uuid);
    EXPECT_TRUE(result);

    std::swap(rootDeviceEnvironment.productHelper, mockProductHelper);
}

TEST_F(SysmanDeviceFixture, GivenValidSysFsAccessWhenCallingGetDevicePciBdfThenCorrectBdfIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:02.0/0000:01:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:02.0/0000:01:00.0");
        return buf;
    });

    auto pSysFsAccess = SysFsAccessInterface::create("/dev/dri/card0");
    ASSERT_NE(nullptr, pSysFsAccess);

    std::string bdf = pSysFsAccess->getDevicePciBdf();
    EXPECT_EQ("0000:01:00.0", bdf);
}

TEST_F(SysmanDeviceFixture, GivenValidSysFsAccessWhenCallingGetDevicePciBdfWithDifferentBdfThenCorrectBdfIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:4a/0000:4a:02.0/0000:4b:00.0/0000:4c:01.0/0000:4d:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:4a/0000:4a:02.0/0000:4b:00.0/0000:4c:01.0/0000:4d:00.0");
        return buf;
    });

    auto pSysFsAccess = SysFsAccessInterface::create("/dev/dri/card0");
    ASSERT_NE(nullptr, pSysFsAccess);

    std::string bdf = pSysFsAccess->getDevicePciBdf();
    EXPECT_EQ("0000:4d:00.0", bdf);
}

TEST_F(SysmanDeviceFixture, GivenValidSysFsAccessWhenCallingGetDevicePciBdfAndGetRealPathFailsThenEmptyStringIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        return nullptr;
    });

    auto pSysFsAccess = SysFsAccessInterface::create("/dev/dri/card0");
    ASSERT_NE(nullptr, pSysFsAccess);

    std::string bdf = pSysFsAccess->getDevicePciBdf();
    EXPECT_EQ("", bdf);
}

TEST_F(SysmanDeviceFixture, GivenValidSysFsAccessWhenCallingGetDevicePciBdfWithInvalidPathFormatThenEmptyStringIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsRealpath)> mockRealPath(&NEO::SysCalls::sysCallsRealpath, [](const char *path, char *buf) -> char * {
        constexpr size_t sizeofPath = sizeof("invalid_path_without_slash");
        strcpy_s(buf, sizeofPath, "invalid_path_without_slash");
        return buf;
    });

    auto pSysFsAccess = SysFsAccessInterface::create("/dev/dri/card0");
    ASSERT_NE(nullptr, pSysFsAccess);

    std::string bdf = pSysFsAccess->getDevicePciBdf();
    EXPECT_EQ("", bdf);
}

TEST_F(SysmanDeviceFixture, GivenSysfsPathWhenCallingCreateForSurvivabilityThenBdfIsExtractedFromPath) {
    auto pSysFsAccess = SysFsAccessInterface::createForSurvivability("/sys/bus/pci/devices/0000:03:00.0");
    ASSERT_NE(nullptr, pSysFsAccess);

    // The bdf is cached during creation, so no symlink resolution is needed here.
    EXPECT_EQ("0000:03:00.0", pSysFsAccess->getDevicePciBdf());
    EXPECT_EQ("/sys/bus/pci/devices/0000:03:00.0", pSysFsAccess->getDevicePciPath());
}

TEST_F(SysmanDeviceFixture, GivenSysfsPathWithoutSlashWhenCallingCreateForSurvivabilityThenWholePathIsUsedAsBdf) {
    auto pSysFsAccess = SysFsAccessInterface::createForSurvivability("0000:03:00.0");
    ASSERT_NE(nullptr, pSysFsAccess);
    EXPECT_EQ("0000:03:00.0", pSysFsAccess->getDevicePciBdf());
}

class PublicSysFsAccessInterface : public L0::Sysman::SysFsAccessInterface {
  public:
    PublicSysFsAccessInterface() = default;
    using L0::Sysman::SysFsAccessInterface::deviceNames;
};

TEST_F(SysmanDeviceFixture, GivenValidSysFsAccessWhenCallingReInitThenDeviceNamesAreReListedAndUpdated) {
    static const char *mockPrimaryDevName = "card2";

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpendir)> mockOpendir(&NEO::SysCalls::sysCallsOpendir, [](const char *name) -> DIR * {
        return reinterpret_cast<DIR *>(0xc001);
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClosedir)> mockClosedir(&NEO::SysCalls::sysCallsClosedir, [](DIR *dir) -> int {
        return 0;
    });
    // Return a non-primary entry ("renderD128") before the primary ("card2") so init() exercises
    // both the non-matching (continue) and matching (break) sides of the primaryDevName check.
    VariableBackup<decltype(NEO::SysCalls::sysCallsReaddir)> mockReaddir(&NEO::SysCalls::sysCallsReaddir, [](DIR *dir) -> struct dirent * {
        static const char *entries[] = {"renderD128", mockPrimaryDevName};
        static uint32_t index = 0;
        if (index >= 2) {
            index = 0;
            return nullptr;
        }
        static struct dirent entry = {};
        strcpy_s(entry.d_name, sizeof(entry.d_name), entries[index++]);
        return &entry; });

    auto pSysFsAccess = std::make_unique<PublicSysFsAccessInterface>();
    pSysFsAccess->reinit("/dev/dri/card2");

    ASSERT_EQ(2u, pSysFsAccess->deviceNames.size());
    EXPECT_EQ(std::string(mockPrimaryDevName), pSysFsAccess->deviceNames[1]);

    // Re-listing for a relocated device path must clear the previous entries (no accumulation).
    pSysFsAccess->reinit("/dev/dri/card3");
    EXPECT_EQ(2u, pSysFsAccess->deviceNames.size());
}

TEST_F(SysmanDeviceFixture, GivenValidPathWithSlashWhenCallingGetBaseNameThenFileNameIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    std::string path = "/path/to/some/file.txt";
    std::string baseName = tempFsAccess->getBaseName(path);
    EXPECT_EQ("file.txt", baseName);
}

TEST_F(SysmanDeviceFixture, GivenValidPathWithoutSlashWhenCallingGetBaseNameThenFullPathIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    std::string path = "file.txt";
    std::string baseName = tempFsAccess->getBaseName(path);
    EXPECT_EQ("file.txt", baseName);
}

TEST_F(SysmanDeviceFixture, GivenValidPathWithSlashWhenCallingGetDirNameThenDirectoryPathIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    std::string path = "/path/to/some/file.txt";
    std::string dirName = tempFsAccess->getDirName(path);
    EXPECT_EQ("/path/to/some", dirName);
}

TEST_F(SysmanDeviceFixture, GivenValidPathWithoutSlashWhenCallingGetDirNameThenEmptyStringIsReturned) {
    auto tempFsAccess = FsAccessInterface::create();
    std::string path = "file.txt";
    std::string dirName = tempFsAccess->getDirName(path);
    EXPECT_EQ("", dirName);
}

TEST(SysmanSysFsAccessInterfaceTest, GivenDeviceNodeOfThisDeviceUnderDevDriWhenCallingIsMyDeviceFileThenTrueIsReturned) {
    PublicSysFsAccessInterface sysFsAccess;
    sysFsAccess.deviceNames = {"card0", "renderD128"};
    EXPECT_TRUE(sysFsAccess.isMyDeviceFile("/dev/dri/card0"));
    EXPECT_TRUE(sysFsAccess.isMyDeviceFile("/dev/dri/renderD128"));
}

TEST(SysmanSysFsAccessInterfaceTest, GivenDeviceNodeOfAnotherDeviceUnderDevDriWhenCallingIsMyDeviceFileThenFalseIsReturned) {
    PublicSysFsAccessInterface sysFsAccess;
    sysFsAccess.deviceNames = {"card0", "renderD128"};
    EXPECT_FALSE(sysFsAccess.isMyDeviceFile("/dev/dri/card1"));
    EXPECT_FALSE(sysFsAccess.isMyDeviceFile("/dev/dri/renderD129"));
}

TEST(SysmanSysFsAccessInterfaceTest, GivenFileNamedAsThisDeviceNodeOutsideDevDriWhenCallingIsMyDeviceFileThenFalseIsReturned) {
    PublicSysFsAccessInterface sysFsAccess;
    sysFsAccess.deviceNames = {"card0", "renderD128"};
    EXPECT_FALSE(sysFsAccess.isMyDeviceFile("/tmp/card0"));
    EXPECT_FALSE(sysFsAccess.isMyDeviceFile("/sys/class/drm/card0"));
    EXPECT_FALSE(sysFsAccess.isMyDeviceFile("/dev/dri/by-path/renderD128"));
    EXPECT_FALSE(sysFsAccess.isMyDeviceFile("renderD128"));
}

TEST_F(SysmanDeviceFixture, GivenValidLinuxSysmanImpWhenCallingGetDevicePciBdfThenBdfStringIsReturned) {
    std::string bdf = pLinuxSysmanImp->getDevicePciBdf();
    EXPECT_FALSE(bdf.empty());
}

TEST_F(SysmanDeviceFixture, GivenPublicFsAccessClassWhenReadVectorStringFailsAfterPartialDataThenValIsCleared) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        return 1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::readFuncCalled)> readCalledBackup{&NEO::SysCalls::readFuncCalled, 0u};
    VariableBackup<decltype(NEO::SysCalls::sysCallsRead)> mockRead(&NEO::SysCalls::sysCallsRead, [](int fd, void *buf, size_t count) -> ssize_t {
        if (++NEO::SysCalls::readFuncCalled == 1) {
            constexpr std::string_view content = "line1\n";
            memcpy(buf, content.data(), std::min(count, content.size()));
            return static_cast<ssize_t>(std::min(count, content.size()));
        }
        errno = EIO;
        return -1;
    });

    auto tempFsAccess = FsAccessInterface::create();
    std::vector<std::string> lines = {"preexisting"};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, tempFsAccess->read("mockFile.txt", lines));
    EXPECT_TRUE(lines.empty());
}

TEST_F(SysmanDeviceFixture, GivenSysFsAccessInterfaceWhenCallingClearFdCacheThenCacheIsClearedAndFileDescriptorsAreClosed) {
    static uint32_t closeCallCount = 0;
    closeCallCount = 0;

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpendir)> mockOpendir(&NEO::SysCalls::sysCallsOpendir, [](const char *name) -> DIR * {
        return nullptr;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsOpen)> mockOpen(&NEO::SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        static int fdCounter = 1;
        return fdCounter++;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> mockClose(&NEO::SysCalls::sysCallsClose, [](int fileDescriptor) -> int {
        closeCallCount++;
        return 0;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        constexpr std::string_view value = "42";
        auto size = std::min(count, value.size());
        memcpy(buf, value.data(), size);
        return static_cast<ssize_t>(size);
    });

    auto pSysFsAccess = SysFsAccessInterface::create("");
    ASSERT_NE(nullptr, pSysFsAccess);

    int32_t val = 0;
    for (int i = 0; i < 5; i++) {
        std::string filename = "mockFile" + std::to_string(i) + ".txt";
        EXPECT_EQ(ZE_RESULT_SUCCESS, pSysFsAccess->read(filename, val));
    }

    pSysFsAccess->clearFdCache();
    EXPECT_EQ(5u, closeCallCount);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
