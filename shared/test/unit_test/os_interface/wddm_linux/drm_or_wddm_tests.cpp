/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_lib.h"
#include "shared/source/helpers/options.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/external_memory_type.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/windows/gdi_interface.h"
#include "shared/source/os_interface/windows/hw_device_id.h"
#include "shared/source/os_interface/windows/os_environment_win.h"
#include "shared/source/os_interface/windows/pdh_interface.h"
#include "shared/source/os_interface/windows/shared_section.h"
#include "shared/source/os_interface/windows/sys_calls_wrapper.h"
#include "shared/source/os_interface/windows/wddm/um_km_data_translator.h"
#include "shared/source/os_interface/windows/wddm/wddm_interface.h"
#include "shared/source/os_interface/windows/wddm_allocation.h"
#include "shared/source/os_interface/windows/wddm_memory_operations_handler.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/linux/directory_linux.h"
#include "shared/test/common/mock_gdi/mock_gdi.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm_page_table_mngr.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_wddm.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/os_interface/windows/mock_wddm_memory_manager.h"
#include "shared/test/common/os_interface/windows/ult_adapter_luid.h"

#include "gtest/gtest.h"

#include <array>
#include <fcntl.h>
#include <memory>

using namespace NEO;

namespace NEO {
extern const char *wslComputeHelperLibNameToLoad;
extern bool returnEmptyFilesVector;
extern int setErrno;
} // namespace NEO

TEST(DrmOrWddmTest, GivenAccessDeniedWhenDiscoveringDevicesThenDevicePermissionErrorIsNotSet) {
    SysCalls::openFuncCalled = 0;
    VariableBackup<decltype(SysCalls::openFuncCalled)> openCounter(&SysCalls::openFuncCalled);
    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen(&SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        errno = EACCES;
        return -1;
    });
    VariableBackup<bool> emptyDir(&NEO::returnEmptyFilesVector, true);

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();

    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    auto devices = OSInterface::discoverDevices(*executionEnvironment);
    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    EXPECT_FALSE(devices.empty());
    EXPECT_NE(0u, SysCalls::openFuncCalled);
}

TEST(DrmOrWddmTest, GivenInufficientPermissionsWhenDiscoveringDevicesThenDevicePermissionErrorIsNotSet) {
    SysCalls::openFuncCalled = 0;
    VariableBackup<decltype(SysCalls::openFuncCalled)> openCounter(&SysCalls::openFuncCalled);
    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen(&SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        errno = EPERM;
        return -1;
    });
    VariableBackup<bool> emptyDir(&NEO::returnEmptyFilesVector, true);

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();

    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    auto devices = OSInterface::discoverDevices(*executionEnvironment);
    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    EXPECT_FALSE(devices.empty());
    EXPECT_NE(0u, SysCalls::openFuncCalled);
}

TEST(DrmOrWddmTest, GivenOtherErrorWhenDiscoveringDevicesThenDevicePermissionErrorIsNotSet) {
    SysCalls::openFuncCalled = 0;
    VariableBackup<decltype(SysCalls::openFuncCalled)> openCounter(&SysCalls::openFuncCalled);
    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen(&SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        errno = ENOENT;
        return -1;
    });
    VariableBackup<bool> emptyDir(&NEO::returnEmptyFilesVector, true);

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();

    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    auto devices = OSInterface::discoverDevices(*executionEnvironment);
    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    EXPECT_FALSE(devices.empty());
    EXPECT_NE(0u, SysCalls::openFuncCalled);
}

TEST(DrmOrWddmTest, GivenAccessDeniedWithNonEmptyFilesListWhenDiscoveringDevicesThenDevicePermissionErrorIsNotSet) {
    SysCalls::openFuncCalled = 0;
    VariableBackup<decltype(SysCalls::openFuncCalled)> openCounter(&SysCalls::openFuncCalled);
    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen(&SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        errno = EACCES;
        return -1;
    });

    NEO::directoryFilesMap.insert({"/dev/dri/by-path/pci-0000:00:01.0-render", {"unknown"}});
    NEO::directoryFilesMap.insert({"/dev/dri/by-path/pci-0000:00:02.0-render", {"unknown"}});
    NEO::directoryFilesMap.insert({"/dev/dri/by-path/pci-0000:00:03.0-render", {"unknown"}});

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();

    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    auto devices = OSInterface::discoverDevices(*executionEnvironment);
    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    EXPECT_FALSE(devices.empty());
    EXPECT_NE(0u, SysCalls::openFuncCalled);

    NEO::directoryFilesMap.clear();
}

TEST(DrmOrWddmTest, GivenInufficientPermissionsWithNonEmptyFilesListWhenDiscoveringDevicesThenDevicePermissionErrorIsNotSet) {
    SysCalls::openFuncCalled = 0;
    VariableBackup<decltype(SysCalls::openFuncCalled)> openCounter(&SysCalls::openFuncCalled);
    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen(&SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        errno = EPERM;
        return -1;
    });

    NEO::directoryFilesMap.insert({"/dev/dri/by-path/pci-0000:00:01.0-render", {"unknown"}});
    NEO::directoryFilesMap.insert({"/dev/dri/by-path/pci-0000:00:02.0-render", {"unknown"}});
    NEO::directoryFilesMap.insert({"/dev/dri/by-path/pci-0000:00:03.0-render", {"unknown"}});

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();

    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    auto devices = OSInterface::discoverDevices(*executionEnvironment);
    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    EXPECT_FALSE(devices.empty());
    EXPECT_NE(0u, SysCalls::openFuncCalled);

    NEO::directoryFilesMap.clear();
}

TEST(DrmOrWddmTest, GivenAccessDeniedForDirectoryWhenDiscoveringDevicesThenDevicePermissionErrorIsNotSet) {
    SysCalls::openFuncCalled = 0;
    VariableBackup<decltype(SysCalls::openFuncCalled)> openCounter(&SysCalls::openFuncCalled);
    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen(&SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        errno = ENOENT;
        return -1;
    });
    VariableBackup<bool> emptyDir(&NEO::returnEmptyFilesVector, true);
    VariableBackup<int> errnoNumber(&NEO::setErrno, EACCES);

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();

    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    auto devices = OSInterface::discoverDevices(*executionEnvironment);
    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    EXPECT_FALSE(devices.empty());
    EXPECT_NE(0u, SysCalls::openFuncCalled);
}

TEST(DrmOrWddmTest, GivenInufficientPermissionsForDirectoryWhenDiscoveringDevicesThenDevicePermissionErrorIsNotSet) {
    SysCalls::openFuncCalled = 0;
    VariableBackup<decltype(SysCalls::openFuncCalled)> openCounter(&SysCalls::openFuncCalled);
    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen(&SysCalls::sysCallsOpen, [](const char *pathname, int flags) -> int {
        errno = ENOENT;
        return -1;
    });
    VariableBackup<bool> emptyDir(&NEO::returnEmptyFilesVector, true);
    VariableBackup<int> errnoNumber(&NEO::setErrno, EPERM);

    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();

    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    auto devices = OSInterface::discoverDevices(*executionEnvironment);
    EXPECT_FALSE(executionEnvironment->isDevicePermissionError());
    EXPECT_FALSE(devices.empty());
    EXPECT_NE(0u, SysCalls::openFuncCalled);
}

class DrmOrWddmGdiDeviceDiscoveryTest : public ::testing::Test {
  public:
    static int openDrmDeviceFails(const char *pathname, int flags) {
        errno = ENOENT;
        return -1;
    }

    static OsLibrary *loadWslComputeHelperMissingInOtherDriverStore(const OsLibraryCreateProperties &properties) {
        const std::string &libraryName = properties.libraryName;
        if (!libraryName.ends_with(mockWslComputeHelperLibName)) {
            return originalLoadFunc(properties);
        }
        if (libraryName.starts_with(std::string(mockOtherAdapterDriverStorePath.begin(), mockOtherAdapterDriverStorePath.end()))) {
            return nullptr;
        }
        return originalLoadFunc(OsLibraryCreateProperties(""));
    }

    static constexpr const char *mockWslComputeHelperLibName = "mock_wsl_compute_helper";
    static inline decltype(OsLibrary::loadFunc) originalLoadFunc = OsLibrary::loadFunc;

    VariableBackup<decltype(SysCalls::sysCallsOpen)> mockOpen{&SysCalls::sysCallsOpen, openDrmDeviceFails};
    VariableBackup<bool> emptyDir{&NEO::returnEmptyFilesVector, true};
    VariableBackup<uint32_t> enumAdapters3CallCountBackup{&enumAdapters3CallCount, 0u};
    VariableBackup<uint32_t> failEnumAdapters3OnCallBackup{&failEnumAdapters3OnCall, 0u};
    VariableBackup<uint32_t> enumAdapters3CountBackup{&mockEnumAdapters3Count, 1u};
    VariableBackup<LUID> otherDriverStoreAdapterLuidBackup{&mockOtherDriverStoreAdapterLuid, LUID{}};
    VariableBackup<const char *> wslComputeHelperLibNameBackup{&NEO::wslComputeHelperLibNameToLoad, static_cast<const char *>(mockWslComputeHelperLibName)};
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, loadWslComputeHelperMissingInOtherDriverStore};
    std::unique_ptr<MockExecutionEnvironment> executionEnvironment = std::make_unique<MockExecutionEnvironment>();
};

TEST_F(DrmOrWddmGdiDeviceDiscoveryTest, givenGdiWithEnumAdapters3WhenDiscoveringDevicesThenAdapterEnumeratedWithEnumAdapters3IsReturned) {
    auto devices = OSInterface::discoverDevices(*executionEnvironment);

    EXPECT_EQ(2u, enumAdapters3CallCount);
    ASSERT_EQ(1u, devices.size());
    auto adapterLuid = devices[0]->as<HwDeviceIdWddm>()->getAdapterLuid();
    auto expectedLuid = UltAdapterLuid::create(UltAdapterLuid::kmtFactoryId, 0u);
    EXPECT_EQ(expectedLuid.LowPart, adapterLuid.LowPart);
    EXPECT_EQ(expectedLuid.HighPart, adapterLuid.HighPart);
}

TEST_F(DrmOrWddmGdiDeviceDiscoveryTest, givenFailingEnumAdapters3WhenDiscoveringDevicesThenNoDevicesAreReturned) {
    failEnumAdapters3OnCall = 1u;

    auto devices = OSInterface::discoverDevices(*executionEnvironment);

    EXPECT_EQ(1u, enumAdapters3CallCount);
    EXPECT_TRUE(devices.empty());
}

TEST_F(DrmOrWddmGdiDeviceDiscoveryTest, givenTwoAdaptersAndOneWithoutWslComputeHelperInDriverStoreWhenDiscoveringDevicesThenOnlyAdapterWithWslComputeHelperIsReturned) {
    mockEnumAdapters3Count = 2u;
    mockOtherDriverStoreAdapterLuid = UltAdapterLuid::create(UltAdapterLuid::kmtFactoryId, 0u);

    auto devices = OSInterface::discoverDevices(*executionEnvironment);

    ASSERT_EQ(1u, devices.size());
    auto adapterLuid = devices[0]->as<HwDeviceIdWddm>()->getAdapterLuid();
    auto expectedLuid = UltAdapterLuid::create(UltAdapterLuid::kmtFactoryId, 1u);
    EXPECT_EQ(expectedLuid.LowPart, adapterLuid.LowPart);
    EXPECT_EQ(expectedLuid.HighPart, adapterLuid.HighPart);
}

TEST(DrmOrWddmTest, givenWddmWhenSetGmmInputArgsThenFileDescriptorIsSetToAdapterBdfData) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    auto wddm = std::make_unique<WddmMock>(*executionEnvironment->rootDeviceEnvironments[0]);

    uint32_t expectedBdf = 1234u;
    wddm->adapterBDF.data = expectedBdf;

    GMM_INIT_IN_ARGS gmmInArgs = {};
    wddm->setGmmInputArgs(&gmmInArgs);

    EXPECT_EQ(expectedBdf, gmmInArgs.FileDescriptor);
}

TEST(DrmOrWddmTest, givenHardwareCsrTypesWhenInitializingPageTableManagerThenAubHandleMatchesCsrType) {
    DebugManagerStateRestore restorer;
    MockExecutionEnvironment executionEnvironment;
    WddmMock wddm(*executionEnvironment.rootDeviceEnvironments[0]);

    int csrHandle = 0;

    struct TestCase {
        CommandStreamReceiverType csrType;
        void *expectedAubCsrHandle;
    };
    const TestCase testCases[] = {
        {CommandStreamReceiverType::hardware, nullptr},
        {CommandStreamReceiverType::hardwareWithAub, &csrHandle},
    };

    for (const auto &testCase : testCases) {
        const auto csrType = static_cast<int32_t>(testCase.csrType);
        debugManager.flags.SetCommandStreamReceiver.set(csrType);

        std::unique_ptr<GmmPageTableMngr> manager;
        wddm.initializePageTableManager(manager, &csrHandle);
        ASSERT_NE(nullptr, manager.get());
        EXPECT_EQ(testCase.expectedAubCsrHandle, static_cast<MockGmmPageTableMngr *>(manager.get())->passedAubCsrHandle) << "CSR type " << csrType;
    }
}

TEST(DrmOrWddmTest, givenWslWhenCreateNativeFenceThenFail) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    auto wddm = std::make_unique<WddmMock>(*executionEnvironment->rootDeviceEnvironments[0]);

    WddmSyncFence syncFence;
    syncFence.setFenceValue(0u);
    EXPECT_EQ(syncFence.getFence()->currentFenceValue, 0u);

    wddm->wddmInterface = std::make_unique<WddmInterface23>(*wddm);

    EXPECT_FALSE(wddm->getWddmInterface()->createNativeFence(*syncFence.getFence(), false));
    EXPECT_EQ(syncFence.getCpuAddress(), nullptr);
    EXPECT_EQ(syncFence.getGpuAddress(), 0u);
    EXPECT_EQ(syncFence.getFence()->currentFenceValue, 0u);
}

TEST(DrmOrWddmTest, givenWslWhenCreatingPdhInterfaceThenItIsReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->prepareRootDeviceEnvironments(1u);
    auto pdhInterface = PdhInterface::create(*executionEnvironment);

    EXPECT_NE(nullptr, pdhInterface);
}

TEST(DrmOrWddmTest, givenWslWhenOpeningNTHandleFromNameThenNullptrIsReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    auto wddm = std::make_unique<WddmMock>(*executionEnvironment->rootDeviceEnvironments[0]);

    const char16_t name[] = u"myMemory";
    EXPECT_EQ(nullptr, wddm->openNTHandleFromName(name, false));
    EXPECT_EQ(1u, wddm->openNTHandleFromNameCalled);
}

namespace {
struct ShareObjectsCapture {
    static NTSTATUS APIENTRY shareObjects(UINT cObjects, const D3DKMT_HANDLE *hObjects,
                                          POBJECT_ATTRIBUTES pObjectAttributes, DWORD dwDesiredAccess,
                                          HANDLE *phSharedNtHandle) {
        callCount++;
        lastObjectCount = cObjects;
        lastResourceHandle = hObjects ? *hObjects : 0u;
        lastObjectAttributes = pObjectAttributes;
        lastDesiredAccess = dwDesiredAccess;
        *phSharedNtHandle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x1234u));
        return STATUS_SUCCESS;
    }

    static void reset() {
        callCount = 0u;
        lastObjectCount = 0u;
        lastResourceHandle = 0u;
        lastObjectAttributes = nullptr;
        lastDesiredAccess = 0u;
    }

    inline static uint32_t callCount = 0u;
    inline static UINT lastObjectCount = 0u;
    inline static D3DKMT_HANDLE lastResourceHandle = 0u;
    inline static POBJECT_ATTRIBUTES lastObjectAttributes = nullptr;
    inline static DWORD lastDesiredAccess = 0u;
};

NTSTATUS APIENTRY closeAdapterForShareObjectsMock(CONST D3DKMT_CLOSEADAPTER *arg) {
    return STATUS_SUCCESS;
}
} // namespace

TEST(DrmOrWddmTest, givenWslWhenCreatingNTHandleThenResourceIsSharedWithReadAndWriteAccess) {
    MockExecutionEnvironment executionEnvironment;

    auto osEnvironment = std::make_unique<OsEnvironmentWin>();
    osEnvironment->gdi->closeAdapter = closeAdapterForShareObjectsMock;
    osEnvironment->gdi->shareObjects = ShareObjectsCapture::shareObjects;

    auto hwDeviceId = std::make_unique<HwDeviceIdWddm>(NULL_HANDLE, LUID{}, 1u, osEnvironment.get(), std::make_unique<UmKmDataTranslator>());
    auto wddm = std::make_unique<WddmMock>(std::move(hwDeviceId), *executionEnvironment.rootDeviceEnvironments[0]);

    ShareObjectsCapture::reset();

    D3DKMT_HANDLE resourceHandle = 0x40u;
    HANDLE ntHandle = nullptr;

    EXPECT_EQ(STATUS_SUCCESS, wddm->createNTHandle(&resourceHandle, &ntHandle));

    EXPECT_EQ(1u, ShareObjectsCapture::callCount);
    EXPECT_EQ(1u, ShareObjectsCapture::lastObjectCount);
    EXPECT_EQ(resourceHandle, ShareObjectsCapture::lastResourceHandle);
    EXPECT_EQ(nullptr, ShareObjectsCapture::lastObjectAttributes);
    EXPECT_EQ(0x000F0001u, ShareObjectsCapture::lastDesiredAccess);
    EXPECT_NE(static_cast<DWORD>(SHARED_ALLOCATION_WRITE), ShareObjectsCapture::lastDesiredAccess);
}

namespace {
struct ShareObjectsReturningFd {
    static NTSTATUS APIENTRY shareObjects(UINT cObjects, const D3DKMT_HANDLE *hObjects,
                                          POBJECT_ATTRIBUTES pObjectAttributes, DWORD dwDesiredAccess,
                                          HANDLE *phSharedNtHandle) {
        *phSharedNtHandle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(fdToReturn));
        return statusToReturn;
    }

    inline static int fdToReturn = 0;
    inline static NTSTATUS statusToReturn = STATUS_SUCCESS;
};

struct FcntlCapture {
    static int fcntl(int fd, int cmd, int arg) {
        callCount++;
        lastFd = fd;
        lastCmd = cmd;
        lastArg = arg;
        return fdToReturn;
    }

    inline static uint32_t callCount = 0u;
    inline static int lastFd = -1;
    inline static int lastCmd = -1;
    inline static int lastArg = -1;
    inline static int fdToReturn = -1;
};
} // namespace

class DrmOrWddmCreateNTHandleTest : public ::testing::Test {
  public:
    void SetUp() override {
        osEnvironment = std::make_unique<OsEnvironmentWin>();
        osEnvironment->gdi->closeAdapter = closeAdapterForShareObjectsMock;
        osEnvironment->gdi->shareObjects = ShareObjectsReturningFd::shareObjects;

        auto hwDeviceId = std::make_unique<HwDeviceIdWddm>(NULL_HANDLE, LUID{}, 1u, osEnvironment.get(), std::make_unique<UmKmDataTranslator>());
        wddm = std::make_unique<WddmMock>(std::move(hwDeviceId), *executionEnvironment.rootDeviceEnvironments[0]);

        FcntlCapture::fdToReturn = movedFileDescriptor;
    }

    static constexpr int movedFileDescriptor = 0x77;
    VariableBackup<int> shareObjectsFdBackup{&ShareObjectsReturningFd::fdToReturn, 0};
    VariableBackup<NTSTATUS> shareObjectsStatusBackup{&ShareObjectsReturningFd::statusToReturn, STATUS_SUCCESS};
    VariableBackup<uint32_t> fcntlCallCountBackup{&FcntlCapture::callCount, 0u};
    VariableBackup<int> fcntlFdToReturnBackup{&FcntlCapture::fdToReturn};
    VariableBackup<decltype(SysCalls::sysCallsFcntl)> sysCallsFcntlBackup{&SysCalls::sysCallsFcntl, FcntlCapture::fcntl};
    VariableBackup<uint32_t> closeFuncCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<int> closeFuncArgPassedBackup{&SysCalls::closeFuncArgPassed, -1};
    MockExecutionEnvironment executionEnvironment;
    std::unique_ptr<OsEnvironmentWin> osEnvironment;
    std::unique_ptr<WddmMock> wddm;
    D3DKMT_HANDLE resourceHandle = 0x40u;
    HANDLE ntHandle = nullptr;
};

TEST_F(DrmOrWddmCreateNTHandleTest, givenWslWhenShareObjectsReturnsNonZeroFdThenFdIsReturnedWithoutBeingMoved) {
    ShareObjectsReturningFd::fdToReturn = 0x55;

    EXPECT_EQ(STATUS_SUCCESS, wddm->createNTHandle(&resourceHandle, &ntHandle));

    EXPECT_EQ(0x55u, castToUint64(ntHandle));
    EXPECT_EQ(0u, FcntlCapture::callCount);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST_F(DrmOrWddmCreateNTHandleTest, givenWslWhenShareObjectsReturnsFdZeroThenFdIsMovedToNonZeroDescriptorAndFdZeroIsClosed) {
    EXPECT_EQ(STATUS_SUCCESS, wddm->createNTHandle(&resourceHandle, &ntHandle));

    EXPECT_EQ(1u, FcntlCapture::callCount);
    EXPECT_EQ(0, FcntlCapture::lastFd);
    EXPECT_EQ(F_DUPFD_CLOEXEC, FcntlCapture::lastCmd);
    EXPECT_EQ(1, FcntlCapture::lastArg);
    EXPECT_EQ(static_cast<uint64_t>(movedFileDescriptor), castToUint64(ntHandle));
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(0, SysCalls::closeFuncArgPassed);
}

TEST_F(DrmOrWddmCreateNTHandleTest, givenWslWhenMovingFdZeroFailsThenErrorIsReturnedAndFdZeroIsClosed) {
    FcntlCapture::fdToReturn = -1;

    EXPECT_EQ(STATUS_UNSUCCESSFUL, wddm->createNTHandle(&resourceHandle, &ntHandle));

    EXPECT_EQ(1u, FcntlCapture::callCount);
    EXPECT_EQ(nullptr, ntHandle);
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(0, SysCalls::closeFuncArgPassed);
}

TEST_F(DrmOrWddmCreateNTHandleTest, givenWslWhenShareObjectsFailsThenErrorIsReturnedAndNoFdIsMovedOrClosed) {
    ShareObjectsReturningFd::statusToReturn = STATUS_UNSUCCESSFUL;

    EXPECT_EQ(STATUS_UNSUCCESSFUL, wddm->createNTHandle(&resourceHandle, &ntHandle));

    EXPECT_EQ(0u, FcntlCapture::callCount);
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST(DrmOrWddmTest, givenWslWhenClosingNullHandleThenSuccessIsReturnedAndNoFileDescriptorIsClosed) {
    VariableBackup<uint32_t> closeFuncCalledBackup(&SysCalls::closeFuncCalled, 0u);

    EXPECT_EQ(TRUE, SysCalls::closeHandle(nullptr));
    EXPECT_EQ(0u, SysCalls::closeFuncCalled);
}

TEST(DrmOrWddmTest, givenWslWhenClosingHandleThenFileDescriptorIsClosedAndResultsAreCorrect) {
    VariableBackup<uint32_t> closeFuncCalledBackup(&SysCalls::closeFuncCalled, 0u);
    VariableBackup<int> closeFuncArgPassedBackup(&SysCalls::closeFuncArgPassed, 0);
    VariableBackup<int> closeFuncRetValBackup(&SysCalls::closeFuncRetVal, 0);

    constexpr int fileDescriptor = 0x55;
    auto handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(fileDescriptor));

    EXPECT_EQ(TRUE, SysCalls::closeHandle(handle));
    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(fileDescriptor, SysCalls::closeFuncArgPassed);

    SysCalls::closeFuncRetVal = -1;
    EXPECT_EQ(FALSE, SysCalls::closeHandle(handle));
    EXPECT_EQ(2u, SysCalls::closeFuncCalled);
}

class DrmOrWddmMemoryManagerTest : public ::testing::Test {
  public:
    void SetUp() override {
        auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
        rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
        wddm = new WddmMock(rootDeviceEnvironment);
        rootDeviceEnvironment.osInterface->setDriverModel(std::unique_ptr<DriverModel>(wddm));
        rootDeviceEnvironment.memoryOperationsInterface = std::make_unique<WddmMemoryOperationsHandler>(wddm);
        wddm->init();
        memoryManager = std::make_unique<MockWddmMemoryManager>(executionEnvironment);
    }

    AllocationData createPhysicalHostAllocationData() const {
        AllocationData allocationData;
        allocationData.allFlags = 0;
        allocationData.size = MemoryConstants::pageSize64k;
        allocationData.flags.allocateMemory = true;
        allocationData.flags.useSystemMemory = true;
        allocationData.flags.isUSMHostAllocation = true;
        return allocationData;
    }

    WddmAllocation *createShareableAllocationWithNtHandle() {
        auto allocation = new WddmAllocation(0u, 1u, AllocationType::buffer, nullptr, 0u, MemoryConstants::pageSize,
                                             nullptr, MemoryPool::system4KBPages, 1u, 1u);
        allocation->getHandleToModify(0u) = ALLOCATION_HANDLE;
        *allocation->getSharedHandleToModify() = ntHandleFileDescriptor;
        return allocation;
    }

    static constexpr int ntHandleFileDescriptor = 0x55;
    VariableBackup<uint32_t> closeFuncCalledBackup{&SysCalls::closeFuncCalled, 0u};
    VariableBackup<int> closeFuncArgPassedBackup{&SysCalls::closeFuncArgPassed, 0};
    MockExecutionEnvironment executionEnvironment;
    WddmMock *wddm = nullptr;
    std::unique_ptr<MockWddmMemoryManager> memoryManager;
};

TEST_F(DrmOrWddmMemoryManagerTest, givenWslShareableAllocationWithNtHandleWhenFreeingAllocationThenNtHandleFileDescriptorIsClosed) {
    auto allocation = createShareableAllocationWithNtHandle();

    memoryManager->freeGraphicsMemory(allocation);

    EXPECT_EQ(1u, SysCalls::closeFuncCalled);
    EXPECT_EQ(ntHandleFileDescriptor, SysCalls::closeFuncArgPassed);
}

TEST(DrmOrWddmTest, givenWslWhenUsingSectionSysCallsThenTheyFail) {
    const HANDLE sectionHandle = reinterpret_cast<HANDLE>(0x4321);
    EXPECT_EQ(nullptr, SysCalls::openFileMapping(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, L"myMemory"));
    EXPECT_EQ(nullptr, SysCalls::mapViewOfFile(sectionHandle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
    EXPECT_FALSE(SysCalls::unmapViewOfFile(reinterpret_cast<LPCVOID>(0x1000)));
}

TEST(DrmOrWddmTest, givenWslWhenCheckingIfHandleIsSectionThenFalseIsReturned) {
    EXPECT_FALSE(SharedSection::isSection(reinterpret_cast<HANDLE>(0x4321)));
}

TEST(DrmOrWddmTest, givenWslWhenInitializingSharedSectionThenFalseIsReturned) {
    std::array<uint8_t, MemoryConstants::pageSize> view = {};
    SharedSection section(view.data());
    EXPECT_FALSE(section.initialize());
}

TEST_F(DrmOrWddmMemoryManagerTest, givenWslWhenCreatingAllocationFromSharedNameWhichIsNotSharedResourceThenSectionIsNotFoundAndInvalidNameIsReturned) {
    wddm->openNTHandleFromNameCallBase = false;
    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::bufferHostMemory, mockDeviceBitfield);
    auto status = MemoryManager::AllocationStatus::Success;

    EXPECT_EQ(nullptr, memoryManager->createGraphicsAllocationFromSharedName(L"myMemory", ExternalMemoryType::opaqueWin32, MemoryManager::OsHandleData{0u}, properties, true, status));
    EXPECT_EQ(MemoryManager::AllocationStatus::InvalidName, status);
    EXPECT_EQ(0u, memoryManager->createGraphicsAllocationFromSectionHandleCalled);
}

TEST_F(DrmOrWddmMemoryManagerTest, givenWslWhenCreatingAllocationFromSectionHandleThenSectionIsNotMappedAndNullptrIsReturned) {
    AllocationProperties properties(0, MemoryConstants::pageSize, AllocationType::bufferHostMemory, mockDeviceBitfield);

    EXPECT_EQ(nullptr, memoryManager->createGraphicsAllocationFromSectionHandle(reinterpret_cast<HANDLE>(0x4321), properties));
}

TEST_F(DrmOrWddmMemoryManagerTest, givenWslWhenAllocatingPhysicalHostMemoryThenLockedKmdAllocationWithoutSectionIsReturned) {
    auto status = MemoryManager::AllocationStatus::Error;
    auto allocation = makeUniqueGraphicsAllocation(memoryManager.get(), memoryManager->allocatePhysicalHostMemory(createPhysicalHostAllocationData(), status));
    ASSERT_NE(nullptr, allocation);

    EXPECT_EQ(MemoryManager::AllocationStatus::Success, status);
    EXPECT_EQ(1u, wddm->lockResult.called);
    EXPECT_NE(nullptr, allocation->getUnderlyingBuffer());
    EXPECT_EQ(nullptr, static_cast<WddmAllocation *>(allocation.get())->getSectionHandle());
    EXPECT_EQ(nullptr, static_cast<WddmAllocation *>(allocation.get())->getSectionView());
}

TEST_F(DrmOrWddmMemoryManagerTest, givenWslAndLockResourceFailureWhenAllocatingPhysicalHostMemoryThenHandlesAreDestroyedAndNullptrIsReturned) {
    wddm->callBaseDestroyAllocations = false;
    auto status = MemoryManager::AllocationStatus::Success;

    EXPECT_EQ(nullptr, memoryManager->allocatePhysicalHostMemory(createPhysicalHostAllocationData(), status));
    EXPECT_EQ(MemoryManager::AllocationStatus::Error, status);
    EXPECT_EQ(1u, wddm->destroyAllocationResult.called);
}

TEST_F(DrmOrWddmMemoryManagerTest, givenWslWhenMappingPhysicalHostMemoryToCpuAddressThenNoCpuViewIsMapped) {
    WddmAllocation physicalAllocation(0u, 1u, AllocationType::bufferHostMemory, nullptr, 0u, MemoryConstants::pageSize64k, nullptr, MemoryPool::system64KBPages, 0u, 1u);
    WddmAllocation mappedAllocation(0u, 1u, AllocationType::bufferHostMemory, nullptr, 0u, MemoryConstants::pageSize64k, nullptr, MemoryPool::system64KBPages, 0u, 1u);

    EXPECT_TRUE(memoryManager->mapPhysicalHostMemoryToCpuAddress(physicalAllocation, mappedAllocation, 0u));
    EXPECT_FALSE(mappedAllocation.isPlaceholderViewMapped());

    memoryManager->unmapPhysicalHostMemoryFromCpuAddress(mappedAllocation);
    EXPECT_FALSE(mappedAllocation.isPlaceholderViewMapped());
}

namespace {
struct QueryStatisticsMock {
    struct Segment {
        uint64_t bytesResident;
        bool aperture;
        NTSTATUS status;
    };

    static NTSTATUS APIENTRY queryStatistics(CONST D3DKMT_QUERYSTATISTICS *arg) {
        auto statistics = const_cast<D3DKMT_QUERYSTATISTICS *>(arg);
        if (statistics->Type == D3DKMT_QUERYSTATISTICS_ADAPTER) {
            adapterQueryCalled++;
            lastAdapterLuid = statistics->AdapterLuid;
            statistics->QueryResult.AdapterInformation.NbSegments = static_cast<ULONG>(segments.size());
            return adapterStatus;
        }
        if (statistics->Type != D3DKMT_QUERYSTATISTICS_SEGMENT || statistics->QuerySegment.SegmentId >= segments.size()) {
            return STATUS_INVALID_PARAMETER;
        }
        segmentQueryCalled++;
        const auto &segment = segments[statistics->QuerySegment.SegmentId];
        statistics->QueryResult.SegmentInformation.BytesResident = segment.bytesResident;
        statistics->QueryResult.SegmentInformation.BytesCommitted = 2 * segment.bytesResident;
        statistics->QueryResult.SegmentInformation.Aperture = segment.aperture ? 1u : 0u;
        return segment.status;
    }

    static void reset() {
        adapterQueryCalled = 0u;
        segmentQueryCalled = 0u;
        lastAdapterLuid = {};
        adapterStatus = STATUS_SUCCESS;
        segments = {{
            {3 * MemoryConstants::gigaByte, false, STATUS_SUCCESS},
            {MemoryConstants::gigaByte, true, STATUS_SUCCESS},
            {5 * MemoryConstants::megaByte, false, STATUS_SUCCESS},
            {7 * MemoryConstants::megaByte, true, STATUS_SUCCESS},
        }};
    }

    inline static uint32_t adapterQueryCalled = 0u;
    inline static uint32_t segmentQueryCalled = 0u;
    inline static LUID lastAdapterLuid = {};
    inline static NTSTATUS adapterStatus = STATUS_SUCCESS;
    inline static std::array<Segment, 4> segments = {};
};
} // namespace

class DrmOrWddmPdhInterfaceTest : public DrmOrWddmMemoryManagerTest {
  public:
    void SetUp() override {
        DrmOrWddmMemoryManagerTest::SetUp();
        QueryStatisticsMock::reset();
        wddm->getGdi()->queryStatistics = QueryStatisticsMock::queryStatistics;
    }
};

TEST_F(DrmOrWddmPdhInterfaceTest, givenWslWhenGettingCurrentUsedLocalMemorySizeThenResidentBytesOfNonApertureSegmentsAreReturned) {
    ASSERT_NE(nullptr, memoryManager->pdhInterface);

    EXPECT_EQ(3 * MemoryConstants::gigaByte + 5 * MemoryConstants::megaByte, memoryManager->getCurrentUsedLocalMemorySize(0u, 1u));
    EXPECT_EQ(1u, QueryStatisticsMock::adapterQueryCalled);
    EXPECT_EQ(4u, QueryStatisticsMock::segmentQueryCalled);
    EXPECT_EQ(wddm->getAdapterLuid().HighPart, QueryStatisticsMock::lastAdapterLuid.HighPart);
    EXPECT_EQ(wddm->getAdapterLuid().LowPart, QueryStatisticsMock::lastAdapterLuid.LowPart);
}

TEST_F(DrmOrWddmPdhInterfaceTest, givenWslWhenGettingCurrentUsedSystemSharedMemorySizeThenResidentBytesOfApertureSegmentsAreReturned) {
    EXPECT_EQ(MemoryConstants::gigaByte + 7 * MemoryConstants::megaByte, memoryManager->getCurrentUsedSystemSharedMemorySize(0u));
    EXPECT_EQ(1u, QueryStatisticsMock::adapterQueryCalled);
    EXPECT_EQ(4u, QueryStatisticsMock::segmentQueryCalled);
}

TEST_F(DrmOrWddmPdhInterfaceTest, givenWslAndFailingSegmentQueryWhenGettingCurrentMemoryUsageThenFailedSegmentIsSkipped) {
    QueryStatisticsMock::segments[0].status = STATUS_UNSUCCESSFUL;
    QueryStatisticsMock::segments[1].status = STATUS_UNSUCCESSFUL;

    EXPECT_EQ(5 * MemoryConstants::megaByte, memoryManager->pdhInterface->getCurrentMemoryUsage(0u, true));
    EXPECT_EQ(7 * MemoryConstants::megaByte, memoryManager->pdhInterface->getCurrentMemoryUsage(0u, false));
}

TEST_F(DrmOrWddmPdhInterfaceTest, givenWslAndFailingAdapterQueryWhenGettingCurrentMemoryUsageThenZeroIsReturned) {
    QueryStatisticsMock::adapterStatus = STATUS_UNSUCCESSFUL;

    EXPECT_EQ(0u, memoryManager->pdhInterface->getCurrentMemoryUsage(0u, true));
    EXPECT_EQ(0u, memoryManager->pdhInterface->getCurrentMemoryUsage(0u, false));
    EXPECT_EQ(2u, QueryStatisticsMock::adapterQueryCalled);
    EXPECT_EQ(0u, QueryStatisticsMock::segmentQueryCalled);
}

TEST_F(DrmOrWddmMemoryManagerTest, givenWslAndQueryStatisticsNotAvailableWhenGettingCurrentMemoryUsageThenZeroIsReturned) {
    ASSERT_FALSE(wddm->getGdi()->queryStatistics);

    EXPECT_EQ(0u, memoryManager->getCurrentUsedLocalMemorySize(0u, 1u));
    EXPECT_EQ(0u, memoryManager->getCurrentUsedSystemSharedMemorySize(0u));
}
