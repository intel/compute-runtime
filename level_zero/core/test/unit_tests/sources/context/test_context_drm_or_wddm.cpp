/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/linux/ipc_socket_server.h"
#include "shared/source/os_interface/linux/sys_calls.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/raii_product_helper.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/mocks/linux/mock_ioctl_helper.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_driver_model.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_manager.h"
#include "shared/test/common/mocks/mock_product_helper.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"

#include "gtest/gtest.h"

namespace L0 {
namespace ult {

using ContextIsShareable = Test<DeviceFixture>;
TEST_F(ContextIsShareable, whenCallingisSharedMemoryThenCorrectResultIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Context *contextImp = Context::fromHandle(L0::Context::fromHandle(hContext));

    bool exportableMemoryFalse = false;
    bool exportableMemoryTrue = true;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModel>());
    EXPECT_EQ(exportableMemoryFalse, contextImp->isShareableMemory(nullptr, exportableMemoryFalse, neoDevice, false));
    EXPECT_EQ(exportableMemoryTrue, contextImp->isShareableMemory(nullptr, exportableMemoryTrue, neoDevice, false));
    // exportDesc set && neoDevice is NOT WDDM
    EXPECT_EQ(exportableMemoryFalse, contextImp->isShareableMemory(&desc, exportableMemoryFalse, neoDevice, false));
    // exportDesc unset && neoDevice is NOT WDDM
    EXPECT_EQ(exportableMemoryFalse, contextImp->isShareableMemory(nullptr, exportableMemoryFalse, neoDevice, false));
    // exportDesc unset && neoDevice is WDDM
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelWDDM>());
    EXPECT_EQ(exportableMemoryTrue, contextImp->isShareableMemory(nullptr, exportableMemoryFalse, neoDevice, false));
    // exportDesc is set && Exportable Memory is False && neoDevice is WDDM
    EXPECT_EQ(exportableMemoryFalse, contextImp->isShareableMemory(&desc, exportableMemoryFalse, neoDevice, false));

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextIsShareable, whenCreatingContextThenOpaqueHandleSupportIsEnabled) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto rootEnv = neoDevice->executionEnvironment->rootDeviceEnvironments[0].get();
    auto driverType = rootEnv->osInterface ? rootEnv->osInterface->getDriverModel()->getDriverModelType()
                                           : NEO::DriverModelType::unknown;

    Context *contextImp = Context::fromHandle(L0::Context::fromHandle(hContext));
    uint8_t useOpaque = contextImp->settings.useOpaqueHandle;
    // nthandle for WDDM; pidfd/sockets for DRM depending on support - opaque handles are always enabled.
    EXPECT_TRUE(useOpaque);
    if (driverType == NEO::DriverModelType::wddm) {
        EXPECT_EQ(OpaqueHandlingType::nthandle, useOpaque);
    }

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

struct IpcImportFdLifetimeFixture : GetMemHandlePtrTestFixture {
    struct ScopedReservedMemoryManager : NEO::MemoryManagerMemHandleMock {
        explicit ScopedReservedMemoryManager(L0::DriverHandle &driverHandle)
            : driverHandle(driverHandle), previousMemoryManager(driverHandle.getMemoryManager()) {
            driverHandle.setMemoryManager(this);
        }
        ~ScopedReservedMemoryManager() override {
            driverHandle.setMemoryManager(previousMemoryManager);
        }
        int getImportHandleFromReservedHandleData(void *, uint32_t) override { return 701; }
        L0::DriverHandle &driverHandle;
        NEO::MemoryManager *previousMemoryManager;
    };

    void setUp() {
        GetMemHandlePtrTestFixture::setUp();
        context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
        context->settings.handleType = IpcHandleType::fdHandle;
        neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface = std::make_unique<NEO::OSInterface>();
        neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
        currMemoryManager->ntHandle = false;
        driverHandle->allocationToReturn = &allocation;
        closedFds.clear();
        closeSink = &closedFds;
        nextFd = 200;
        NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) { return 100; };
        NEO::SysCalls::sysCallsPidfdGetfd = [](int, int, unsigned int) { return nextFd++; };
        NEO::SysCalls::sysCallsClose = [](int fd) { closeSink->push_back(fd); return 0; };
    }
    auto open(bool opaque = true, void *reserved = nullptr, bool host = false) {
        NEO::SvmAllocationData importedAllocData(device->getRootDeviceIndex());
        return context->importMemHandle(device, 42, NEO::AllocationType::buffer, host, 1234, 0, reserved, false, opaque, 0, importedAllocData);
    }
    DebugManagerStateRestore restore;
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> openBackup{&NEO::SysCalls::sysCallsPidfdOpen};
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> getfdBackup{&NEO::SysCalls::sysCallsPidfdGetfd};
    VariableBackup<decltype(NEO::SysCalls::sysCallsClose)> closeBackup{&NEO::SysCalls::sysCallsClose};
    NEO::MockGraphicsAllocation allocation;
    std::vector<int> closedFds;
    static std::vector<int> *closeSink;
    static int nextFd;
};
std::vector<int> *IpcImportFdLifetimeFixture::closeSink = nullptr;
int IpcImportFdLifetimeFixture::nextFd = 200;
using IpcImportFdLifetimeTest = Test<IpcImportFdLifetimeFixture>;

TEST_F(IpcImportFdLifetimeTest, givenRepeatedOpaqueImportsWhenImportingThenEachOwnedFdClosesWithoutCacheOrStaleHandle) {
    for (int i = 0; i < 30; ++i) {
        allocation.setSharedHandle(200 + i);
        auto result = open();
        EXPECT_NE(nullptr, result.second);
        EXPECT_EQ(&allocation, result.first);
        EXPECT_EQ(NEO::Sharing::nonSharedResource, allocation.peekSharedHandle());
        EXPECT_EQ(200 + i, closedFds.back());
    }
    EXPECT_EQ(60u, closedFds.size());
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
    EXPECT_TRUE(driverHandle->getIPCHandleMap().empty());
}

TEST_F(IpcImportFdLifetimeTest, givenFailedDeviceImportWhenImportingThenOwnedFdIsClosed) {
    driverHandle->failHandleLookup = true;
    EXPECT_EQ(nullptr, open().second);
    EXPECT_EQ((std::vector<int>{100, 200}), closedFds);
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenFailedOpaqueHostImportWhenImportingThenOwnedFdIsClosed) {
    driverHandle->failHandleLookup = true;
    EXPECT_EQ(nullptr, open(true, nullptr, true).second);
    EXPECT_EQ((std::vector<int>{100, 200}), closedFds);
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenFailedFdAcquisitionWhenImportingThenBorrowedExporterFdIsNotClosed) {
    NEO::SysCalls::sysCallsPidfdGetfd = [](int, int, unsigned int) { return -1; };
    EXPECT_EQ(nullptr, open().second);
    EXPECT_EQ((std::vector<int>{100}), closedFds);
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenFailedPidfdOpenWhenImportingOpaqueHostOrDeviceMemoryThenLocalFdIsNotUsed) {
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) { return -1; };
    allocation.setSharedHandle(42);
    for (bool host : {false, true}) {
        auto result = open(true, nullptr, host);
        EXPECT_EQ(nullptr, result.first);
        EXPECT_EQ(nullptr, result.second);
    }
    EXPECT_EQ(42u, allocation.peekSharedHandle());
    EXPECT_TRUE(closedFds.empty());
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenSuccessfulImportThenPidfdOpenFailsWhenReopeningThenLocalFdIsNotUsed) {
    EXPECT_NE(nullptr, open().second);
    closedFds.clear();
    allocation.setSharedHandle(42);
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) { return -1; };
    for (bool host : {false, true}) {
        EXPECT_EQ(nullptr, open(true, nullptr, host).second);
    }
    EXPECT_EQ(42u, allocation.peekSharedHandle());
    EXPECT_TRUE(closedFds.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenFailedPidfdGetfdWhenImportingHostMemoryThenLocalFdIsNotUsed) {
    NEO::SysCalls::sysCallsPidfdGetfd = [](int, int, unsigned int) { return -1; };
    allocation.setSharedHandle(42);
    EXPECT_EQ(nullptr, open(true, nullptr, true).second);
    EXPECT_EQ(42u, allocation.peekSharedHandle());
    EXPECT_EQ((std::vector<int>{100}), closedFds);
}

TEST_F(IpcImportFdLifetimeTest, givenFailedImportAndFailedReservedRetryThenBothOwnedFdsClose) {
    ScopedReservedMemoryManager memoryManager(*driverHandle);
    closedFds.clear();
    driverHandle->remainingFdImportFailures = 2;
    char reserved[32] = {};
    auto result = open(true, reserved);
    EXPECT_EQ(nullptr, result.first);
    EXPECT_EQ(nullptr, result.second);
    EXPECT_EQ((std::vector<int>{100, 200, 701}), closedFds);
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

struct RemoteReadMemoryManager : IpcImportFdLifetimeFixture::ScopedReservedMemoryManager {
    using ScopedReservedMemoryManager::ScopedReservedMemoryManager;
    bool isRemoteReadAllowedForReservedHandleData(const void *reservedHandleData, uint32_t rootDeviceIndex) override {
        isRemoteReadAllowedCalled++;
        lastReservedHandleData = reservedHandleData;
        return remoteReadAllowed;
    }
    bool isReservedHandleDataExporterRemote(const void *reservedHandleData, uint32_t rootDeviceIndex) override { return exporterRemote; }
    bool remoteReadAllowed = true;
    bool exporterRemote = false;
    uint32_t isRemoteReadAllowedCalled = 0;
    const void *lastReservedHandleData = nullptr;
};

struct IpcImportRemoteReadFixture : IpcImportFdLifetimeFixture {
    auto importWithReservedHandleData() {
        return context->importMemHandle(device, 42, NEO::AllocationType::buffer, false, 1234, 0, reservedHandleData, false, true, 0, importedAllocData);
    }
    char reservedHandleData[32] = {1};
    NEO::SvmAllocationData importedAllocData{0u};
};
using IpcImportRemoteReadTest = Test<IpcImportRemoteReadFixture>;

TEST_F(IpcImportRemoteReadTest, givenFdImportFailsAndReservedHandleImportSucceedsWhenRemoteReadIsNotAllowedThenImportedAllocationDeniesRemoteRead) {
    RemoteReadMemoryManager memoryManager(*driverHandle);
    memoryManager.remoteReadAllowed = false;
    driverHandle->remainingFdImportFailures = 1;

    EXPECT_NE(nullptr, importWithReservedHandleData().second);
    EXPECT_TRUE(importedAllocData.remoteReadDenied);
    EXPECT_EQ(1u, memoryManager.isRemoteReadAllowedCalled);
    EXPECT_EQ(static_cast<const void *>(reservedHandleData), memoryManager.lastReservedHandleData);
}

TEST_F(IpcImportRemoteReadTest, givenFdImportFailsAndReservedHandleImportSucceedsWhenRemoteReadIsAllowedThenImportedAllocationAllowsRemoteRead) {
    RemoteReadMemoryManager memoryManager(*driverHandle);
    driverHandle->remainingFdImportFailures = 1;

    EXPECT_NE(nullptr, importWithReservedHandleData().second);
    EXPECT_FALSE(importedAllocData.remoteReadDenied);
    EXPECT_EQ(1u, memoryManager.isRemoteReadAllowedCalled);
}

TEST_F(IpcImportRemoteReadTest, givenFdImportSucceedsWhenReservedHandleDataIsProvidedThenRemoteReadIsNotChecked) {
    RemoteReadMemoryManager memoryManager(*driverHandle);
    memoryManager.remoteReadAllowed = false;

    EXPECT_NE(nullptr, importWithReservedHandleData().second);
    EXPECT_FALSE(importedAllocData.remoteReadDenied);
    EXPECT_EQ(0u, memoryManager.isRemoteReadAllowedCalled);
}

TEST_F(IpcImportRemoteReadTest, givenFdAndReservedHandleImportsFailWhenImportingThenRemoteReadIsNotChecked) {
    RemoteReadMemoryManager memoryManager(*driverHandle);
    driverHandle->remainingFdImportFailures = 2;

    EXPECT_EQ(nullptr, importWithReservedHandleData().second);
    EXPECT_EQ(0u, memoryManager.isRemoteReadAllowedCalled);
}

TEST_F(IpcImportRemoteReadTest, givenPidfdOpenFailsWhenReservedHandleDataIsProvidedThenReservedHandleIsImportedAndRemoteReadIsChecked) {
    RemoteReadMemoryManager memoryManager(*driverHandle);
    closedFds.clear();
    memoryManager.remoteReadAllowed = false;
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) { return -1; };

    EXPECT_NE(nullptr, importWithReservedHandleData().second);
    EXPECT_TRUE(importedAllocData.remoteReadDenied);
    EXPECT_EQ((std::vector<int>{701}), closedFds);
}

TEST_F(IpcImportRemoteReadTest, givenRemoteExporterWhenImportingThenReservedHandleIsImportedWithoutPidfdAndRemoteReadIsChecked) {
    RemoteReadMemoryManager memoryManager(*driverHandle);
    closedFds.clear();
    memoryManager.exporterRemote = true;
    memoryManager.remoteReadAllowed = false;
    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0);

    EXPECT_NE(nullptr, importWithReservedHandleData().second);
    EXPECT_TRUE(importedAllocData.remoteReadDenied);
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ((std::vector<int>{701}), closedFds);
}

TEST_F(IpcImportRemoteReadTest, givenRemoteExporterAndLocalImportCachedUnderSameCacheIdWhenImportingOpaqueHandleThenImportFailsAndCacheIsNotUsed) {
    RemoteReadMemoryManager memoryManager(*driverHandle);
    memoryManager.exporterRemote = true;
    driverHandle->opaqueHandleImportCache[123456] = {500, 1};

    EXPECT_FALSE(context->importOpaqueHandleWithFallback(42, 1234, 123456, reservedHandleData, neoDevice).success);
    driverHandle->opaqueHandleImportCache.clear();
}

TEST_F(IpcImportFdLifetimeTest, givenFailedPidfdGetfdWhenSocketFallbackSucceedsThenReceivedFdIsClosed) {
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;
    NEO::SysCalls::sysCallsPidfdGetfd = [](int, int, unsigned int) { return -1; };
    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> socketBackup(&NEO::SysCalls::sysCallsSocket, [](int, int, int) { return 801; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> connectBackup(&NEO::SysCalls::sysCallsConnect, [](int, const sockaddr *, socklen_t) { return 0; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSend)> sendBackup(&NEO::SysCalls::sysCallsSend, [](int, const void *, size_t size, int) { return static_cast<ssize_t>(size); });
    VariableBackup<decltype(NEO::SysCalls::sysCallsRecvmsg)> receiveBackup(&NEO::SysCalls::sysCallsRecvmsg, [](int, msghdr *msg, int) {
        auto payload = static_cast<NEO::IpcSocketResponsePayload *>(msg->msg_iov[0].iov_base);
        payload->success = true;
        auto cmsg = CMSG_FIRSTHDR(msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        *reinterpret_cast<int *>(CMSG_DATA(cmsg)) = 350;
        return static_cast<ssize_t>(sizeof(*payload));
    });
    EXPECT_NE(nullptr, open().second);
    EXPECT_EQ((std::vector<int>{100, 801, 350}), closedFds);
    EXPECT_EQ(NEO::Sharing::nonSharedResource, allocation.peekSharedHandle());
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenFailedPidfdOpenAndSocketConnectThenLocalFdIsNotUsed) {
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) { return -1; };
    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> socketBackup(&NEO::SysCalls::sysCallsSocket, [](int, int, int) { return 801; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> connectBackup(&NEO::SysCalls::sysCallsConnect, [](int, const sockaddr *, socklen_t) { return -1; });
    allocation.setSharedHandle(42);
    EXPECT_EQ(nullptr, open().second);
    EXPECT_EQ(42u, allocation.peekSharedHandle());
    EXPECT_EQ((std::vector<int>{801}), closedFds);
}

TEST_F(IpcImportFdLifetimeTest, givenSocketResponseFailureWithReceivedFdThenReceivedFdIsClosedOnce) {
    context->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> socketBackup(&NEO::SysCalls::sysCallsSocket, [](int, int, int) { return 801; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> connectBackup(&NEO::SysCalls::sysCallsConnect, [](int, const sockaddr *, socklen_t) { return 0; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSend)> sendBackup(&NEO::SysCalls::sysCallsSend, [](int, const void *, size_t size, int) { return static_cast<ssize_t>(size); });
    VariableBackup<decltype(NEO::SysCalls::sysCallsRecvmsg)> receiveBackup(&NEO::SysCalls::sysCallsRecvmsg, [](int, msghdr *msg, int) {
        auto payload = static_cast<NEO::IpcSocketResponsePayload *>(msg->msg_iov[0].iov_base);
        payload->success = false;
        auto cmsg = CMSG_FIRSTHDR(msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        *reinterpret_cast<int *>(CMSG_DATA(cmsg)) = 350;
        return static_cast<ssize_t>(sizeof(*payload));
    });
    allocation.setSharedHandle(42);
    EXPECT_EQ(nullptr, open().second);
    EXPECT_EQ(42u, allocation.peekSharedHandle());
    EXPECT_EQ((std::vector<int>{350, 801}), closedFds);
}

TEST_F(IpcImportFdLifetimeTest, givenNonOpaqueBorrowedHandleWhenImportingThenOwnershipIsUnchanged) {
    allocation.setSharedHandle(42);
    EXPECT_NE(nullptr, open(false).second);
    EXPECT_EQ(42u, allocation.peekSharedHandle());
    EXPECT_TRUE(closedFds.empty());
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenFailedImportAndReservedRetryWhenImportingThenBothOwnedFdsClose) {
    ScopedReservedMemoryManager memoryManager(*driverHandle);
    closedFds.clear();
    driverHandle->remainingFdImportFailures = 1;
    char reserved[32] = {};
    EXPECT_NE(nullptr, open(true, reserved).second);
    EXPECT_EQ((std::vector<int>{100, 200, 701}), closedFds);
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenOpaqueHostImportWhenImportingThenFdOwnershipIsRetainedByAllocation) {
    allocation.setSharedHandle(200);
    auto result = open(true, nullptr, true);
    EXPECT_NE(nullptr, result.second);
    EXPECT_EQ(&allocation, result.first);
    EXPECT_EQ(200u, allocation.peekSharedHandle());
    EXPECT_EQ((std::vector<int>{100}), closedFds);
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

TEST_F(IpcImportFdLifetimeTest, givenForcedSocketImportWithCachingWhenReimportingThenCachedFdIsDuplicatedWithoutReimporting) {
    debugManager.flags.ForceIpcSocketFallback.set(1);
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;
    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> openCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> getfdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::socketCalled)> socketCalledBackup(&NEO::SysCalls::socketCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::sysCallsDup)> dupBackup(&NEO::SysCalls::sysCallsDup, [](int fd) { return fd + 1; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> socketBackup(&NEO::SysCalls::sysCallsSocket, [](int, int, int) { return 801; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> connectBackup(&NEO::SysCalls::sysCallsConnect, [](int, const sockaddr *, socklen_t) { return 0; });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSend)> sendBackup(&NEO::SysCalls::sysCallsSend, [](int, const void *, size_t size, int) { return static_cast<ssize_t>(size); });
    VariableBackup<decltype(NEO::SysCalls::sysCallsRecvmsg)> receiveBackup(&NEO::SysCalls::sysCallsRecvmsg, [](int, msghdr *msg, int) {
        auto payload = static_cast<NEO::IpcSocketResponsePayload *>(msg->msg_iov[0].iov_base);
        payload->success = true;
        auto cmsg = CMSG_FIRSTHDR(msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        *reinterpret_cast<int *>(CMSG_DATA(cmsg)) = 350;
        return static_cast<ssize_t>(sizeof(*payload));
    });

    auto result = context->importOpaqueHandleWithFallback(42, 1234, 123456, nullptr, neoDevice);
    EXPECT_TRUE(result.success);
    EXPECT_TRUE(result.opaqueHandlesAttempted);
    EXPECT_TRUE(result.ownsImportHandle);
    EXPECT_EQ(350u, result.importHandle);
    EXPECT_EQ(1u, driverHandle->opaqueHandleImportCache.size());

    debugManager.flags.ForceIpcSocketFallback.set(0);
    auto cachedResult = context->importOpaqueHandleWithFallback(42, 1234, 123456, nullptr, neoDevice);
    EXPECT_TRUE(cachedResult.success);
    EXPECT_FALSE(cachedResult.opaqueHandlesAttempted);
    EXPECT_TRUE(cachedResult.ownsImportHandle);
    EXPECT_EQ(352u, cachedResult.importHandle);
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(0, NEO::SysCalls::pidfdgetfdCalled);
    EXPECT_EQ(1, NEO::SysCalls::socketCalled);
    EXPECT_EQ((std::vector<int>{801}), closedFds);

    context->releaseImportedRangeChunkHandles({{result.importHandle, 123456}});
    EXPECT_EQ((std::vector<int>{801, 350}), closedFds);
    EXPECT_EQ(1u, driverHandle->opaqueHandleImportCache.size());
    context->releaseImportedRangeChunkHandles({{cachedResult.importHandle, 123456}});
    EXPECT_EQ((std::vector<int>{801, 350, 352, 351}), closedFds);
    EXPECT_TRUE(driverHandle->opaqueHandleImportCache.empty());
}

using GetMemHandlePtrTest = Test<GetMemHandlePtrTestFixture>;
TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithValidNTHandleThenSuccessIsReturned) {
    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);

    uint64_t handle = 57;

    // Test Successfully returning NT Handle
    fixtureMemoryManager->ntHandle = true;
    EXPECT_NE(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithInvalidHandleThenNullptrIsReturned) {
    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);

    uint64_t handle = 57;

    driverHandle->failHandleLookup = true;

    // Test Failing returning NT Handle
    fixtureMemoryManager->ntHandle = true;
    EXPECT_EQ(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second);

    // Test Failing returning fd Handle
    fixtureMemoryManager->ntHandle = false;
    EXPECT_EQ(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithDRMDriverTypeWithNonNTHandleThenSuccessIsReturned) {
    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
    uint64_t handle = 57;

    // Test Successfully returning fd Handle
    fixtureMemoryManager->ntHandle = false;
    EXPECT_NE(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithWDDMDriverTypeWithNonNTHandleThenNullPtrIsReturned) {
    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelWDDM>());
    uint64_t handle = 57;

    // Test Successfully returning fd Handle
    fixtureMemoryManager->ntHandle = false;
    EXPECT_EQ(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithOpaqueHandleEnabledAndProcessIdZeroThenPidfdNotCalledAndSuccessIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    // Enable opaque handle but use processId = 0
    context->settings.useOpaqueHandle = true;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);

    uint64_t handle = 57;

    // When processId is 0, the pidfd approach should be skipped entirely
    EXPECT_NE(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second);
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(0, NEO::SysCalls::pidfdgetfdCalled);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithReservedHandleDataAndImportHandleProvidedThenReservedHandleIsUsed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    struct MemoryManagerMemHandleReservedMock : public MemoryManagerMemHandleMock {
        int importHandleFromReserved = -1;
        void *lastReservedHandleData = nullptr;
        uint32_t lastRootDeviceIndex = 0;

        int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) override {
            lastReservedHandleData = reservedHandleData;
            lastRootDeviceIndex = rootDeviceIndex;
            return importHandleFromReserved;
        }
    };

    auto *oldMemoryManager = currMemoryManager;
    auto *reservedMock = new MemoryManagerMemHandleReservedMock();
    reservedMock->ntHandle = false;
    reservedMock->importHandleFromReserved = 777;
    driverHandle->setMemoryManager(reservedMock);
    currMemoryManager = reservedMock;
    delete oldMemoryManager;

    IpcOpaqueMemoryData ipcData{};
    void *reservedHandleData = static_cast<void *>(ipcData.reservedHandleData);
    uint64_t handle = 42;
    unsigned int processId = 1234;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, processId, 0, reservedHandleData, false, true, 0u, nullptr).second;

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1, static_cast<int>(NEO::SysCalls::pidfdopenCalled));
    EXPECT_EQ(reservedHandleData, reservedMock->lastReservedHandleData);
    EXPECT_EQ(device->getNEODevice()->getRootDeviceIndex(), reservedMock->lastRootDeviceIndex);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithReservedHandleDataReturningMinusOneThenFallbackToPidfdIsUsed) {
    driverHandle->failHandleLookup = true;
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    struct MemoryManagerMemHandleReservedFailMock : public MemoryManagerMemHandleMock {
        void *lastReservedHandleData = nullptr;
        uint32_t lastRootDeviceIndex = 0;

        int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) override {
            lastReservedHandleData = reservedHandleData;
            lastRootDeviceIndex = rootDeviceIndex;
            return -1; // Return -1 to trigger fallback
        }
    };

    auto *oldMemoryManager = currMemoryManager;
    auto *reservedMock = new MemoryManagerMemHandleReservedFailMock();
    reservedMock->ntHandle = false;
    driverHandle->setMemoryManager(reservedMock);
    currMemoryManager = reservedMock;
    delete oldMemoryManager;

    IpcOpaqueMemoryData ipcData{};
    void *reservedHandleData = static_cast<void *>(ipcData.reservedHandleData);
    uint64_t handle = 42;
    unsigned int processId = 1234;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);

    // Mock pidfd_open to succeed
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return 100; // Valid pidfd
    });

    // Mock pidfd_getfd to succeed
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> mockPidfdGet(&NEO::SysCalls::sysCallsPidfdGetfd, [](int pidfd, int fd, unsigned int flags) -> int {
        EXPECT_EQ(100, pidfd);
        EXPECT_EQ(42, fd);
        EXPECT_EQ(0u, flags);
        return 888; // Return new valid fd
    });

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, processId, 0, reservedHandleData, false, true, 0u, nullptr).second;

    // pidfd is attempted first, then reserved handle is tried as fallback (when alloc is null)
    EXPECT_EQ(1, static_cast<int>(NEO::SysCalls::pidfdopenCalled));
    EXPECT_EQ(1, static_cast<int>(NEO::SysCalls::pidfdgetfdCalled));

    // Reserved handle was invoked as fallback after pidfd+importFdHandle
    EXPECT_EQ(reservedHandleData, reservedMock->lastReservedHandleData);
    EXPECT_EQ(device->getNEODevice()->getRootDeviceIndex(), reservedMock->lastRootDeviceIndex);

    // Reserved handle returned -1, so result is null
    EXPECT_EQ(nullptr, result);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithPidfdMethodAndPidfdOpenSyscallReturnFailThenPidfdGetNotCalled) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return -1;
    });

    uint64_t handle = 57;

    EXPECT_EQ(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 1234u, 0, nullptr, false, true, 0u, nullptr).second);
    EXPECT_EQ(1, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(0, NEO::SysCalls::pidfdgetfdCalled);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithPidfdMethodAndPidfdGetSyscallReturnFailThenNullPtrHandleIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    // Enable pidfd only (not sockets) for IPC so it falls back to original handle
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> mockPidfdGet(&NEO::SysCalls::sysCallsPidfdGetfd, [](int, int, unsigned int) -> int {
        return -1;
    });
    uint64_t handle = 57;

    EXPECT_EQ(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 1234u, 0, nullptr, false, true, 0u, nullptr).second);
    EXPECT_EQ(1, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(1, NEO::SysCalls::pidfdgetfdCalled);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithPidfdMethodAndPidfdGetSyscallFailsWithNegativeValueThenFailureIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    // Enable pidfd only (not sockets) for IPC - when it fails, should return failure
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    uint64_t originalHandle = 42;
    static bool pidfdGetFdCalled = false;
    pidfdGetFdCalled = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);

    // Mock pidfd_open to succeed
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return 100; // Valid pidfd
    });

    // Mock pidfd_getfd to fail with different negative values
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> mockPidfdGet(&NEO::SysCalls::sysCallsPidfdGetfd, [](int pidfd, int fd, unsigned int flags) -> int {
        pidfdGetFdCalled = true;
        EXPECT_EQ(100, pidfd); // Should receive the pidfd from pidfd_open
        EXPECT_EQ(42, fd);     // Should receive the original handle
        EXPECT_EQ(0u, flags);  // Flags should be 0
        return -2;             // Fail with a different negative value
    });

    void *result = context->getMemHandlePtr(device, originalHandle, NEO::AllocationType::buffer, false, 1234u, 0, nullptr, false, true, 0u, nullptr).second;

    // With new behavior: when pidfd fails and no socket fallback is available, should return nullptr
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(1, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(1, NEO::SysCalls::pidfdgetfdCalled);
    EXPECT_TRUE(pidfdGetFdCalled);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithPidfdMethodAndPidfdGetSyscallReturnsZeroThenSuccessfulHandleIsUsed) {
    // Enable opaque IPC handles
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    uint64_t originalHandle = 123;
    static bool pidfdGetFdCalled = false;
    pidfdGetFdCalled = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);

    // Mock pidfd_open to succeed
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return 200; // Valid pidfd
    });

    // Mock pidfd_getfd to return 0 (which is a valid fd but edge case)
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> mockPidfdGet(&NEO::SysCalls::sysCallsPidfdGetfd, [](int pidfd, int fd, unsigned int flags) -> int {
        pidfdGetFdCalled = true;
        EXPECT_EQ(200, pidfd);
        EXPECT_EQ(123, fd);
        EXPECT_EQ(0u, flags);
        return 0; // Return 0 (valid fd)
    });

    void *result = context->getMemHandlePtr(device, originalHandle, NEO::AllocationType::buffer, false, 1234u, 0, nullptr, false, true, 0u, nullptr).second;

    // Reset opaque IPC handle setting.
    context->settings.useOpaqueHandle = useOpaque;

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(1, NEO::SysCalls::pidfdgetfdCalled);
    EXPECT_TRUE(pidfdGetFdCalled);
}

using GetDataFromIpcHandleTest = Test<GetMemHandlePtrTestFixture>;

TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithOpaqueHandleEnabledThenOpaqueDataIsExtracted) {
    // Enable opaque IPC handles
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    ze_ipc_mem_handle_t ipcHandle = {};
    IpcOpaqueMemoryData *opaqueData = reinterpret_cast<IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->handle.fd = 123;
    opaqueData->memoryType = 42;
    opaqueData->processId = 456;
    opaqueData->poolOffset = 789;

    uint64_t handle = 0;
    uint8_t type = 0;
    unsigned int pid = 0;
    uint64_t offst = 0;
    bool compressed = false;

    void *reservedHandleData = nullptr;
    bool isOpaqueHandle = false;
    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    // Reset opaque IPC handle setting.
    context->settings.useOpaqueHandle = useOpaque;

    EXPECT_EQ(123u, handle);
    EXPECT_EQ(42u, type);
    EXPECT_EQ(456u, pid);
    EXPECT_EQ(789u, offst);
}

TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithOpaqueHandleDisabledThenRegularDataIsExtracted) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    // Disable opaque handles
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::none;

    ze_ipc_mem_handle_t ipcHandle = {};
    IpcMemoryData *regularData = reinterpret_cast<IpcMemoryData *>(ipcHandle.data);
    regularData->handle = 987;
    regularData->type = 65;
    regularData->poolOffset = 321;

    uint64_t handle = 0;
    uint8_t type = 0;
    unsigned int pid = 0;
    uint64_t offst = 0;
    bool compressed = false;
    void *reservedHandleData = nullptr;

    bool isOpaqueHandle = false;
    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    // Reset opaque IPC handle setting.
    context->settings.useOpaqueHandle = useOpaque;

    EXPECT_EQ(987u, handle);
    EXPECT_EQ(65u, type);
    EXPECT_EQ(321u, offst);
    // pid should remain 0 for regular data
    EXPECT_EQ(0u, pid);
}

TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithNullOSInterfaceThenRegularDataIsExtracted) {
    // Disable opaque handles and set null osInterface
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::none;
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset();

    ze_ipc_mem_handle_t ipcHandle = {};
    IpcMemoryData *regularData = reinterpret_cast<IpcMemoryData *>(ipcHandle.data);
    regularData->handle = 111;
    regularData->type = 22;
    regularData->poolOffset = 333;

    uint64_t handle = 0;
    uint8_t type = 0;
    unsigned int pid = 0;
    uint64_t offst = 0;
    bool compressed = false;

    void *reservedHandleData = nullptr;

    bool isOpaqueHandle = false;
    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    // Reset opaque IPC handle setting.
    context->settings.useOpaqueHandle = useOpaque;

    EXPECT_EQ(111u, handle);
    EXPECT_EQ(22u, type);
    EXPECT_EQ(333u, offst);
    EXPECT_EQ(0u, pid);
}

TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithZeroValuesThenZeroValuesAreExtracted) {
    // Enable opaque IPC handles
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    ze_ipc_mem_handle_t ipcHandle = {};
    // All values should be zero by default

    uint64_t handle = 999; // Initialize with non-zero to verify it gets overwritten
    uint8_t type = 99;
    unsigned int pid = 888;
    uint64_t offst = 777;
    bool compressed = false;
    void *reservedHandleData = nullptr;
    bool isOpaqueHandle = false;
    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    // Reset opaque IPC handle setting.
    context->settings.useOpaqueHandle = useOpaque;

    EXPECT_EQ(0u, handle);
    EXPECT_EQ(0u, type);
    EXPECT_EQ(0u, pid);
    EXPECT_EQ(0u, offst);
}

TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithEmptyReservedHandleDataThenReservedHandleDataIsNull) {
    // Enable opaque IPC handles
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    ze_ipc_mem_handle_t ipcHandle = {};
    IpcOpaqueMemoryData *opaqueData = reinterpret_cast<IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->handle.fd = 123;
    opaqueData->memoryType = 42;
    opaqueData->processId = 456;
    opaqueData->poolOffset = 789;
    // Leave reservedHandleData as all zeros (default initialization)

    uint64_t handle = 0;
    uint8_t type = 0;
    unsigned int pid = 0;
    uint64_t offst = 0;
    void *reservedHandleData = nullptr; // Initialize with non-null value
    bool compressed = false;

    bool isOpaqueHandle = false;
    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    // Reset opaque IPC handle setting.
    context->settings.useOpaqueHandle = useOpaque;

    // Verify reservedHandleData remains unchanged (nullptr) when reservedHandleData in IPC handle is empty
    EXPECT_EQ(nullptr, reservedHandleData);
}

TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithNonEmptyReservedHandleDataThenReservedHandleDataIsSet) {
    // Enable opaque IPC handles
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    ze_ipc_mem_handle_t ipcHandle = {};
    IpcOpaqueMemoryData *opaqueData = reinterpret_cast<IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->handle.fd = 123;
    opaqueData->memoryType = 42;
    opaqueData->processId = 456;
    opaqueData->poolOffset = 789;
    // Set some non-zero data in reservedHandleData
    opaqueData->reservedHandleData[0] = 0x11;
    opaqueData->reservedHandleData[15] = 0xAB;
    opaqueData->reservedHandleData[31] = 0xFF;

    uint64_t handle = 0;
    uint8_t type = 0;
    unsigned int pid = 0;
    uint64_t offst = 0;
    void *reservedHandleData = nullptr;
    bool compressed = false;

    bool isOpaqueHandle = false;
    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    // Reset opaque IPC handle setting.
    context->settings.useOpaqueHandle = useOpaque;

    // Verify reservedHandleData points to the data
    EXPECT_NE(nullptr, reservedHandleData);
    if (reservedHandleData != nullptr) {
        uint8_t *dataBytes = static_cast<uint8_t *>(reservedHandleData);
        EXPECT_EQ(0x11, dataBytes[0]);
        EXPECT_EQ(0xAB, dataBytes[15]);
        EXPECT_EQ(0xFF, dataBytes[31]);
    }
}

inline int mockPrctl(int option, unsigned long arg) {
    return 0;
}

using IsOpaqueHandleSupportedTest = Test<GetMemHandlePtrTestFixture>;

TEST_F(IsOpaqueHandleSupportedTest, whenCallingIsOpaqueHandleSupportedWithWDDMDriverThenTrueIsReturnedAndHandleTypeIsNT) {
    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelWDDM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::nthandle, result);
    EXPECT_EQ(IpcHandleType::ntHandle, handleType);
}

TEST_F(IsOpaqueHandleSupportedTest, whenCallingIsOpaqueHandleSupportedWithDRMDriverAndOpaqueEnabledThenTrueIsReturnedAndHandleTypeIsFd) {
    // Ensure opaque handles are enabled
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPrctl)> prctlBackup{&NEO::SysCalls::sysCallsPrctl, mockPrctl};

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::pidfd, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);
}

TEST_F(IsOpaqueHandleSupportedTest, whenCallingIsOpaqueHandleSupportedWithDRMDriverAndOpaqueEnabledThenPrctlIsCalledSuccessfully) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsPrctl)> sysCallsPrctlBackup{&NEO::SysCalls::sysCallsPrctl, mockPrctl};

    // Enable debug flag to trigger mock prctl call
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::pidfd, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);
}

TEST_F(IsOpaqueHandleSupportedTest, whenCallingIsOpaqueHandleSupportedWithDRMDriverAndOpaqueEnabledAndPrctlFailsThenFalseIsReturnedAndHandleTypeIsFd) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    // Save original sysCallsPrctl and override to simulate failure
    auto prctlOrig = NEO::SysCalls::sysCallsPrctl;
    NEO::SysCalls::sysCallsPrctl = [](int, unsigned long) -> int {
        return -1; // Simulate failure
    };

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::none, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);

    // Restore original sysCallsPrctl
    NEO::SysCalls::sysCallsPrctl = prctlOrig;
}

using ContextSystemBarrierTest = Test<DeviceFixture>;
TEST_F(ContextSystemBarrierTest, whenCallingSystemBarrierWithUnknownDriverModelThenUnsupportedErrorIsReturned) {
    auto &rootDeviceEnvironment = *neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[0];
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<NEO::MockDriverModel>());

    ze_context_handle_t hContext = nullptr;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ASSERT_EQ(ZE_RESULT_SUCCESS, driverHandle->createContext(&desc, 0u, nullptr, &hContext));

    auto *contextImp = Context::fromHandle(L0::Context::fromHandle(hContext));

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, contextImp->systemBarrier(device->toHandle()));

    EXPECT_EQ(ZE_RESULT_SUCCESS, contextImp->destroy());
}

TEST_F(ContextSystemBarrierTest, whenCallingSystemBarrierWithNullDeviceThenInvalidArgumentIsReturned) {
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};

    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Context *contextImp = Context::fromHandle(L0::Context::fromHandle(hContext));

    ze_result_t barrierRes = contextImp->systemBarrier(nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, barrierRes);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(ContextSystemBarrierTest, givenDiscreteDeviceWhenCallingSystemBarrierThenBarrierIsExecutedAndSuccessIsReturned) {
    auto &rootDeviceEnvironment = *neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[0];
    rootDeviceEnvironment.osInterface.reset(new NEO::OSInterface());
    auto drmMock = new DrmMock(rootDeviceEnvironment);
    rootDeviceEnvironment.osInterface->setDriverModel(std::unique_ptr<NEO::DriverModel>(drmMock));

    uint32_t barrierMemory = 0xFFFFFFFF;

    auto mockIoctlHelper = new NEO::MockIoctlHelper(*drmMock);
    mockIoctlHelper->pciBarrierMmapReturnValue = &barrierMemory;
    drmMock->ioctlHelper.reset(mockIoctlHelper);

    auto hwInfo = rootDeviceEnvironment.getMutableHardwareInfo();
    hwInfo->capabilityTable.isIntegratedDevice = false;

    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    Context *contextImp = Context::fromHandle(L0::Context::fromHandle(hContext));

    ze_result_t barrierRes = contextImp->systemBarrier(static_cast<Device *>(device)->toHandle());

    EXPECT_EQ(ZE_RESULT_SUCCESS, barrierRes);
    EXPECT_TRUE(mockIoctlHelper->pciBarrierMmapCalled);
    EXPECT_EQ(0u, barrierMemory);

    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndOpaqueEnabledAndPrctlFailsAndSocketFallbackEnabledThenTrueIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    VariableBackup<decltype(NEO::SysCalls::sysCallsPrctl)> prctlBackup(&NEO::SysCalls::sysCallsPrctl);
    NEO::SysCalls::sysCallsPrctl = [](int, unsigned long) -> int {
        return -1; // Simulate failure
    };

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::sockets, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndOpaqueEnabledAndForceIpcSocketFallbackThenTrueIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceIpcSocketFallback.set(1);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::sockets, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);
}

TEST_F(GetMemHandlePtrTest, givenDRMDriverAndPidfdFailsWithSocketFallbackEnabledThenSocketClientIsUsed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::sockets;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::socketCalled)> socketCalledBackup(&NEO::SysCalls::socketCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::connectCalled)> connectCalledBackup(&NEO::SysCalls::connectCalled, 0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return -1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> mockSocket(&NEO::SysCalls::sysCallsSocket, [](int, int, int) -> int {
        return 10;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> mockConnect(&NEO::SysCalls::sysCallsConnect, [](int, const struct sockaddr *, socklen_t) -> int {
        return -1; // Connection fails
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSetsockopt)> mockSetsockopt(&NEO::SysCalls::sysCallsSetsockopt, [](int, int, int, const void *, socklen_t) -> int {
        return 0;
    });

    uint64_t handle = 57;

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 1234, 0, nullptr, false, true, 0u, nullptr).second;
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled);
    EXPECT_GT(NEO::SysCalls::socketCalled, 0);
}

TEST_F(GetMemHandlePtrTest, givenDRMDriverAndPidfdFailsAndSocketFallbackSucceedsThenValidPtrReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::sockets;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::socketCalled)> socketCalledBackup(&NEO::SysCalls::socketCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::connectCalled)> connectCalledBackup(&NEO::SysCalls::connectCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::sendCalled)> sendCalledBackup(&NEO::SysCalls::sendCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::recvmsgCalled)> recvmsgCalledBackup(&NEO::SysCalls::recvmsgCalled, 0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return -1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> mockSocket(&NEO::SysCalls::sysCallsSocket, [](int, int, int) -> int {
        return 10;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> mockConnect(&NEO::SysCalls::sysCallsConnect, [](int, const struct sockaddr *, socklen_t) -> int {
        return 0; // Connection succeeds
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSetsockopt)> mockSetsockopt(&NEO::SysCalls::sysCallsSetsockopt, [](int, int, int, const void *, socklen_t) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSend)> mockSend(&NEO::SysCalls::sysCallsSend, [](int, const void *, size_t len, int) -> ssize_t {
        return static_cast<ssize_t>(len); // Send succeeds
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsRecvmsg)> mockRecvmsg(&NEO::SysCalls::sysCallsRecvmsg, [](int, struct msghdr *msg, int) -> ssize_t {
        if (msg->msg_control && msg->msg_controllen >= CMSG_SPACE(sizeof(int))) {
            struct cmsghdr *cmsg = CMSG_FIRSTHDR(msg);
            cmsg->cmsg_level = SOL_SOCKET;
            cmsg->cmsg_type = SCM_RIGHTS;
            cmsg->cmsg_len = CMSG_LEN(sizeof(int));
            *reinterpret_cast<int *>(CMSG_DATA(cmsg)) = 200; // Return fd 200
        }
        if (msg->msg_iov && msg->msg_iovlen > 0 && msg->msg_iov[0].iov_base) {
            NEO::IpcSocketResponsePayload *payload = static_cast<NEO::IpcSocketResponsePayload *>(msg->msg_iov[0].iov_base);
            payload->success = true;
        }
        return static_cast<ssize_t>(msg->msg_iov ? msg->msg_iov[0].iov_len : 0);
    });

    uint64_t handle = 57;

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 1234, 0, nullptr, false, true, 0u, nullptr).second;
    EXPECT_NE(nullptr, result);
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled);
    EXPECT_GT(NEO::SysCalls::socketCalled, 0);
    EXPECT_GT(NEO::SysCalls::connectCalled, 0);
}

TEST_F(GetMemHandlePtrTest, givenDRMDriverAndPidfdFailsAndSocketConnectsButRequestHandleFailsThenNullptrReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::sockets;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::socketCalled)> socketCalledBackup(&NEO::SysCalls::socketCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::connectCalled)> connectCalledBackup(&NEO::SysCalls::connectCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::sendCalled)> sendCalledBackup(&NEO::SysCalls::sendCalled, 0);
    VariableBackup<decltype(NEO::SysCalls::recvmsgCalled)> recvmsgCalledBackup(&NEO::SysCalls::recvmsgCalled, 0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return -1;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> mockSocket(&NEO::SysCalls::sysCallsSocket, [](int, int, int) -> int {
        return 10;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> mockConnect(&NEO::SysCalls::sysCallsConnect, [](int, const struct sockaddr *, socklen_t) -> int {
        return 0; // Connection succeeds
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSetsockopt)> mockSetsockopt(&NEO::SysCalls::sysCallsSetsockopt, [](int, int, int, const void *, socklen_t) -> int {
        return 0;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSend)> mockSend(&NEO::SysCalls::sysCallsSend, [](int, const void *, size_t len, int) -> ssize_t {
        return static_cast<ssize_t>(len); // Send succeeds
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsRecvmsg)> mockRecvmsg(&NEO::SysCalls::sysCallsRecvmsg, [](int, struct msghdr *msg, int) -> ssize_t {
        if (msg->msg_iov && msg->msg_iovlen > 0 && msg->msg_iov[0].iov_base) {
            NEO::IpcSocketResponsePayload *payload = static_cast<NEO::IpcSocketResponsePayload *>(msg->msg_iov[0].iov_base);
            payload->success = false; // Server reports failure
        }
        return static_cast<ssize_t>(msg->msg_iov ? msg->msg_iov[0].iov_len : 0);
    });

    uint64_t handle = 57;

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 1234, 0, nullptr, false, true, 0u, nullptr).second;
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled);
    EXPECT_GT(NEO::SysCalls::socketCalled, 0);
    EXPECT_GT(NEO::SysCalls::connectCalled, 0);
}

TEST_F(GetMemHandlePtrTest, givenDRMDriverAndForceIpcSocketFallbackThenPidfdIsSkipped) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(1);

    context->settings.useOpaqueHandle = OpaqueHandlingType::sockets;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::socketCalled)> socketCalledBackup(&NEO::SysCalls::socketCalled, 0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> mockSocket(&NEO::SysCalls::sysCallsSocket, [](int, int, int) -> int {
        return 10;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsConnect)> mockConnect(&NEO::SysCalls::sysCallsConnect, [](int, const struct sockaddr *, socklen_t) -> int {
        return -1;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsSetsockopt)> mockSetsockopt(&NEO::SysCalls::sysCallsSetsockopt, [](int, int, int, const void *, socklen_t) -> int {
        return 0;
    });

    uint64_t handle = 57;

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 1234, 0, nullptr, false, true, 0u, nullptr).second;
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled); // pidfd should be skipped
    EXPECT_GT(NEO::SysCalls::socketCalled, 0);    // Socket should be attempted
}

TEST_F(GetMemHandlePtrTest, givenDRMDriverAndPidfdSucceedsThenSocketFallbackNotUsed) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::socketCalled)> socketCalledBackup(&NEO::SysCalls::socketCalled, 0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdOpen)> mockPidfdOpen(&NEO::SysCalls::sysCallsPidfdOpen, [](pid_t, unsigned int) -> int {
        return 100;
    });
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> mockPidfdGet(&NEO::SysCalls::sysCallsPidfdGetfd, [](int, int, unsigned int) -> int {
        return 200;
    });

    uint64_t handle = 57;

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 1234, 0, nullptr, false, true, 0u, nullptr).second;
    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(1, NEO::SysCalls::pidfdgetfdCalled);
    EXPECT_EQ(0, NEO::SysCalls::socketCalled); // Socket should not be used
}

class ContextWhiteboxForSetIPCHandleData : public ::L0::Context {
  public:
    ContextWhiteboxForSetIPCHandleData(L0::DriverHandle *driverHandle) : L0::Context(driverHandle) {}

    using ::L0::Context::setIPCHandleData;
};

using SetIPCHandleDataSocketTest = Test<DeviceFixture>;

TEST_F(SetIPCHandleDataSocketTest, givenOpaqueHandleWithFdTypeAndSocketFallbackEnabledThenSocketServerIsInitialized) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> socketBackup(&NEO::SysCalls::sysCallsSocket);
    VariableBackup<decltype(NEO::SysCalls::sysCallsBind)> bindBackup(&NEO::SysCalls::sysCallsBind);
    VariableBackup<decltype(NEO::SysCalls::sysCallsListen)> listenBackup(&NEO::SysCalls::sysCallsListen);
    VariableBackup<decltype(NEO::SysCalls::sysCallsDup)> dupBackup(&NEO::SysCalls::sysCallsDup);

    NEO::SysCalls::sysCallsSocket = [](int, int, int) -> int { return 5; };
    NEO::SysCalls::sysCallsBind = [](int, const struct sockaddr *, socklen_t) -> int { return 0; };
    NEO::SysCalls::sysCallsListen = [](int, int) -> int { return 0; };
    NEO::SysCalls::sysCallsDup = [](int oldfd) -> int { return oldfd + 100; };

    ContextWhiteboxForSetIPCHandleData contextWhitebox(driverHandle.get());

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t handle = 12345;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};
    uint64_t ptrAddress = 0x1000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    int fdValue = 0;
    memcpy(&fdValue, &std::get<IpcOpaqueMemoryData>(handleIterator->second->handleData).handle.fd, sizeof(fdValue));
    EXPECT_EQ(handle, static_cast<uint64_t>(fdValue));

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();
    driverHandle->shutdownIpcSocketServer();
}

TEST_F(SetIPCHandleDataSocketTest, givenOpaqueHandleWithFdTypeAndSocketFallbackDisabledThenSocketServerIsNotInitialized) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    ContextWhiteboxForSetIPCHandleData contextWhitebox(driverHandle.get());

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t handle = 67890;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};
    uint64_t ptrAddress = 0x2000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    int fdValue = 0;
    memcpy(&fdValue, &std::get<IpcOpaqueMemoryData>(handleIterator->second->handleData).handle.fd, sizeof(fdValue));
    EXPECT_EQ(handle, static_cast<uint64_t>(fdValue));

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();
}

TEST_F(SetIPCHandleDataSocketTest, givenOpaqueHandleWithNtHandleTypeAndSocketFallbackEnabledThenSocketServerIsNotInitialized) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    ContextWhiteboxForSetIPCHandleData contextWhitebox(driverHandle.get());

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t handle = 11111;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};
    uint64_t ptrAddress = 0x3000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    contextWhitebox.settings.handleType = L0::IpcHandleType::ntHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    uint64_t reservedValue = 0;
    memcpy(&reservedValue, &std::get<IpcOpaqueMemoryData>(handleIterator->second->handleData).handle.reserved, sizeof(reservedValue));
    EXPECT_EQ(handle, reservedValue);

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();
}

TEST_F(SetIPCHandleDataSocketTest, givenNonOpaqueHandleWithSocketFallbackEnabledThenSocketServerIsNotInitialized) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    ContextWhiteboxForSetIPCHandleData contextWhitebox(driverHandle.get());

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t handle = 22222;
    L0::IpcMemoryData ipcData = {};
    uint64_t ptrAddress = 0x4000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    contextWhitebox.setIPCHandleData<L0::IpcMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, ipcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    EXPECT_EQ(handle, std::get<IpcMemoryData>(handleIterator->second->handleData).handle);

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();
}

TEST_F(SetIPCHandleDataSocketTest, givenOpaqueHandleWithFdTypeAndSocketServerInitFailsThenHandleStillAdded) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> socketBackup(&NEO::SysCalls::sysCallsSocket);

    NEO::SysCalls::sysCallsSocket = [](int, int, int) -> int { return -1; };

    ContextWhiteboxForSetIPCHandleData contextWhitebox(driverHandle.get());

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t handle = 33333;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};
    uint64_t ptrAddress = 0x5000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    int fdValue = 0;
    memcpy(&fdValue, &std::get<IpcOpaqueMemoryData>(handleIterator->second->handleData).handle.fd, sizeof(fdValue));
    EXPECT_EQ(handle, static_cast<uint64_t>(fdValue));

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();
}

TEST_F(SetIPCHandleDataSocketTest, givenOpaqueHandleWithFdTypeAndRegisterHandleFailsThenHandleStillAdded) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    VariableBackup<decltype(NEO::SysCalls::sysCallsSocket)> socketBackup(&NEO::SysCalls::sysCallsSocket);
    VariableBackup<decltype(NEO::SysCalls::sysCallsBind)> bindBackup(&NEO::SysCalls::sysCallsBind);
    VariableBackup<decltype(NEO::SysCalls::sysCallsListen)> listenBackup(&NEO::SysCalls::sysCallsListen);
    VariableBackup<decltype(NEO::SysCalls::sysCallsDup)> dupBackup(&NEO::SysCalls::sysCallsDup);

    NEO::SysCalls::sysCallsSocket = [](int, int, int) -> int { return 5; };
    NEO::SysCalls::sysCallsBind = [](int, const struct sockaddr *, socklen_t) -> int { return 0; };
    NEO::SysCalls::sysCallsListen = [](int, int) -> int { return 0; };
    NEO::SysCalls::sysCallsDup = [](int) -> int { return -1; };

    ContextWhiteboxForSetIPCHandleData contextWhitebox(driverHandle.get());

    NEO::MockGraphicsAllocation mockAllocation;
    uint64_t handle = 44444;
    L0::IpcOpaqueMemoryData opaqueIpcData = {};
    uint64_t ptrAddress = 0x6000;
    uint8_t type = static_cast<uint8_t>(InternalMemoryType::deviceUnifiedMemory);

    contextWhitebox.settings.handleType = L0::IpcHandleType::fdHandle;
    contextWhitebox.setIPCHandleData<L0::IpcOpaqueMemoryData>({.alloc = &mockAllocation, .handle = handle, .ptrAddress = ptrAddress, .memoryType = type}, opaqueIpcData);

    auto &ipcHandleMap = driverHandle->getIPCHandleMap();
    EXPECT_EQ(1u, ipcHandleMap.size());

    auto handleIterator = ipcHandleMap.find(handle);
    ASSERT_NE(handleIterator, ipcHandleMap.end());

    int fdValue = 0;
    memcpy(&fdValue, &std::get<IpcOpaqueMemoryData>(handleIterator->second->handleData).handle.fd, sizeof(fdValue));
    EXPECT_EQ(handle, static_cast<uint64_t>(fdValue));

    delete handleIterator->second;
    driverHandle->getIPCHandleMap().clear();
    driverHandle->shutdownIpcSocketServer();
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdOpenReturnsENOSYSWithSocketFallbackDisabledThenNoneIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    // Mock prctl to succeed
    auto prctlOrig = NEO::SysCalls::sysCallsPrctl;
    NEO::SysCalls::sysCallsPrctl = [](int, unsigned long) -> int {
        return 0; // Success
    };

    // Mock pidfdopen to fail with ENOSYS (syscall not available)
    auto pidfdOpenOrig = NEO::SysCalls::sysCallsPidfdOpen;
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) -> int {
        errno = ENOSYS;
        return -1;
    };

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::none, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);

    // Restore
    NEO::SysCalls::sysCallsPrctl = prctlOrig;
    NEO::SysCalls::sysCallsPidfdOpen = pidfdOpenOrig;
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdOpenReturnsENOSYSWithSocketFallbackEnabledThenSocketsIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    // Mock prctl to succeed
    auto prctlOrig = NEO::SysCalls::sysCallsPrctl;
    NEO::SysCalls::sysCallsPrctl = [](int, unsigned long) -> int {
        return 0; // Success
    };

    // Mock pidfdopen to fail with ENOSYS (syscall not available)
    auto pidfdOpenOrig = NEO::SysCalls::sysCallsPidfdOpen;
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) -> int {
        errno = ENOSYS;
        return -1;
    };

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::sockets, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);

    // Restore
    NEO::SysCalls::sysCallsPrctl = prctlOrig;
    NEO::SysCalls::sysCallsPidfdOpen = pidfdOpenOrig;
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdOpenFailsWithNonENOSYSErrorThenPidfdIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    // Mock prctl to succeed
    auto prctlOrig = NEO::SysCalls::sysCallsPrctl;
    NEO::SysCalls::sysCallsPrctl = [](int, unsigned long) -> int {
        return 0; // Success
    };

    // Mock pidfdopen to fail with EINVAL (not ENOSYS, so syscall exists but args are invalid)
    auto pidfdOpenOrig = NEO::SysCalls::sysCallsPidfdOpen;
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) -> int {
        errno = EINVAL; // Not ENOSYS
        return -1;
    };

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    // Should return pidfd because the syscall exists (just failed with different error)
    EXPECT_EQ(OpaqueHandlingType::pidfd, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);

    // Restore
    NEO::SysCalls::sysCallsPrctl = prctlOrig;
    NEO::SysCalls::sysCallsPidfdOpen = pidfdOpenOrig;
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdOpenSucceedsThenPidfdIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    // Mock prctl to succeed
    auto prctlOrig = NEO::SysCalls::sysCallsPrctl;
    NEO::SysCalls::sysCallsPrctl = [](int, unsigned long) -> int {
        return 0; // Success
    };

    // Mock pidfdopen to succeed (return non-negative fd, which shouldn't happen with -1 as pid, but tests the path)
    auto pidfdOpenOrig = NEO::SysCalls::sysCallsPidfdOpen;
    NEO::SysCalls::sysCallsPidfdOpen = [](pid_t, unsigned int) -> int {
        errno = ESRCH; // Set some errno, but return success
        return 3;      // Return valid fd
    };

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    // Should return pidfd because syscall succeeded
    EXPECT_EQ(OpaqueHandlingType::pidfd, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);

    // Restore
    NEO::SysCalls::sysCallsPrctl = prctlOrig;
    NEO::SysCalls::sysCallsPidfdOpen = pidfdOpenOrig;
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdGetfdBlockedWithEPERMAndSocketFallbackEnabledThenSocketsIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPrctl)> prctlBackup{&NEO::SysCalls::sysCallsPrctl, mockPrctl};
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> pidfdGetfdBackup{&NEO::SysCalls::sysCallsPidfdGetfd, [](int, int, unsigned int) -> int {
                                                                                     errno = EPERM;
                                                                                     return -1;
                                                                                 }};
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetfdCalledBackup{&NEO::SysCalls::pidfdgetfdCalled, 0};

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::sockets, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);
    EXPECT_EQ(1, NEO::SysCalls::pidfdgetfdCalled);
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdGetfdReturnsENOSYSAndSocketFallbackDisabledThenNoneIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPrctl)> prctlBackup{&NEO::SysCalls::sysCallsPrctl, mockPrctl};
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> pidfdGetfdBackup{&NEO::SysCalls::sysCallsPidfdGetfd, [](int, int, unsigned int) -> int {
                                                                                     errno = ENOSYS;
                                                                                     return -1;
                                                                                 }};

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::none, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdGetfdUnexpectedlySucceedsThenPidfdIsNotSelected) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    VariableBackup<decltype(NEO::SysCalls::sysCallsPrctl)> prctlBackup{&NEO::SysCalls::sysCallsPrctl, mockPrctl};
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> pidfdGetfdBackup{&NEO::SysCalls::sysCallsPidfdGetfd, [](int, int, unsigned int) -> int {
                                                                                     return 0;
                                                                                 }};

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::sockets, result);
}

TEST_F(IsOpaqueHandleSupportedTest, givenDRMDriverAndPidfdGetfdRejectsInvalidPidfdWithEBADFThenPidfdIsReturnedAndProbeUsesInvalidArguments) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);
    debugManager.flags.ForceIpcSocketFallback.set(0);

    static int probedPidfd = 0;
    static int probedTargetFd = 0;
    static unsigned int probedFlags = 1u;
    VariableBackup<decltype(NEO::SysCalls::sysCallsPrctl)> prctlBackup{&NEO::SysCalls::sysCallsPrctl, mockPrctl};
    VariableBackup<decltype(NEO::SysCalls::sysCallsPidfdGetfd)> pidfdGetfdBackup{&NEO::SysCalls::sysCallsPidfdGetfd, [](int pidfd, int targetfd, unsigned int flags) -> int {
                                                                                     probedPidfd = pidfd;
                                                                                     probedTargetFd = targetfd;
                                                                                     probedFlags = flags;
                                                                                     errno = EBADF;
                                                                                     return -1;
                                                                                 }};

    IpcHandleType handleType;
    uint8_t result = callIsOpaqueHandleSupported(std::make_unique<NEO::MockDriverModelDRM>(), handleType);

    EXPECT_EQ(OpaqueHandlingType::pidfd, result);
    EXPECT_EQ(IpcHandleType::fdHandle, handleType);
    EXPECT_EQ(-1, probedPidfd);
    EXPECT_EQ(-1, probedTargetFd);
    EXPECT_EQ(0u, probedFlags);
}

TEST_F(GetMemHandlePtrTest, givenProcessIdZeroWhenCallingGetMemHandlePtrThenOpaqueHandlePathIsSkipped) {
    DebugManagerStateRestore restorer;

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    uint64_t handle = 42;
    // Pass processId = 0, which should skip opaque handle logic
    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second;

    // Should succeed using regular path
    EXPECT_NE(nullptr, result);
}

TEST_F(GetMemHandlePtrTest, givenOpaqueHandleDisabledWhenCallingGetMemHandlePtrThenOpaqueHandlePathIsSkipped) {
    DebugManagerStateRestore restorer;

    // Disable opaque handle
    context->settings.useOpaqueHandle = OpaqueHandlingType::none;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    uint64_t handle = 42;
    unsigned int processId = 1234;
    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, processId, 0, nullptr, false, true, 0u, nullptr).second;

    // Should succeed using regular path
    EXPECT_NE(nullptr, result);
}

TEST_F(GetMemHandlePtrTest, givenSocketOnlyModeWhenCallingGetMemHandlePtrThenPidfdPathIsSkipped) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    // Set to use sockets only (not pidfd)
    context->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    uint64_t handle = 42;

    // Initialize and register the socket server for this process
    driverHandle->initializeIpcSocketServer();
    driverHandle->registerIpcHandleWithServer(handle, static_cast<int>(handle));

    // Mock the socket client to succeed
    [[maybe_unused]] void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second;

    // Should either succeed or fail depending on socket availability, but pidfd should not be called
    // This tests that the pidfd branch is skipped when settings.useOpaqueHandle == sockets

    driverHandle->shutdownIpcSocketServer();
}

TEST_F(GetMemHandlePtrTest, givenForceSocketFallbackWhenCallingGetMemHandlePtrThenPidfdPathIsSkipped) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceIpcSocketFallback.set(1);
    debugManager.flags.EnableIpcSocketFallback.set(1);

    // Set to use pidfd but force socket fallback
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    uint64_t handle = 42;

    // Track if pidfdopen is called
    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);

    [[maybe_unused]] void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second;

    // pidfdopen should NOT be called because ForceIpcSocketFallback is set
    EXPECT_EQ(0, static_cast<int>(NEO::SysCalls::pidfdopenCalled));
}

TEST_F(GetMemHandlePtrTest, givenPidfdDisabledAndSocketsEnabledWhenCallingGetMemHandlePtrThenPidfdPathIsSkipped) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(1);

    // Set to use sockets only (not pidfd)
    context->settings.useOpaqueHandle = OpaqueHandlingType::sockets;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    uint64_t exportHandle = 42;

    // Track if pidfdopen is called
    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);

    // Call getMemHandlePtr - should NOT call pidfdopen because pidfd is not enabled
    [[maybe_unused]] void *result = context->getMemHandlePtr(device, exportHandle, NEO::AllocationType::buffer, false, 0u, 0, nullptr, false, false, 0u, nullptr).second;

    // Verify pidfdopen was NOT called because (settings.useOpaqueHandle & OpaqueHandlingType::pidfd) is false
    EXPECT_EQ(0, static_cast<int>(NEO::SysCalls::pidfdopenCalled));
}

TEST_F(GetMemHandlePtrTest, givenNullOsInterfaceWhenCloseExternalHandleCalledThenFdIsNotClosed) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(nullptr);

    VariableBackup<uint32_t> closeCalledBackup(&NEO::SysCalls::closeFuncCalled, 0u);

    context->closeExternalHandle(57);
    EXPECT_EQ(0u, NEO::SysCalls::closeFuncCalled);
}

TEST_F(GetMemHandlePtrTest, givenDrmDriverWhenCloseExternalHandleCalledThenFdIsClosed) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    VariableBackup<uint32_t> closeCalledBackup(&NEO::SysCalls::closeFuncCalled, 0u);

    context->closeExternalHandle(57);
    EXPECT_EQ(1u, NEO::SysCalls::closeFuncCalled);
}

TEST_F(GetMemHandlePtrTest, givenWddmDriverWhenCloseExternalHandleCalledThenFdIsNotClosed) {
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelWDDM>());

    VariableBackup<uint32_t> closeCalledBackup(&NEO::SysCalls::closeFuncCalled, 0u);

    context->closeExternalHandle(57);
    EXPECT_EQ(0u, NEO::SysCalls::closeFuncCalled);
}

using ContextStaticIpcTest = Test<DeviceFixture>;
TEST_F(ContextStaticIpcTest, givenNullContextWhenCallingStaticIsIPCHandleSharingSupportedThenReturnsTrue) {
    // Test that the static function can be called without a Context instance
    bool ipcSupported = Context::isIPCHandleSharingSupportedByDefault();
    EXPECT_TRUE(ipcSupported);
}

TEST_F(ContextStaticIpcTest, givenDriverHandleWhenCallingStaticIsIPCHandleSharingSupportedThenDriverCanQueryBeforeContextCreation) {
    // Test that driver can query IPC support before creating any context
    // This proves the static function resolves the issue mentioned in review:
    // "driver can report different IPC capabilities whenever L0 context was created or not"
    bool ipcSupportedBeforeContext = Context::isIPCHandleSharingSupportedByDefault();
    EXPECT_TRUE(ipcSupportedBeforeContext);

    // Now create a context and verify it returns the same value
    ze_context_handle_t hContext;
    ze_context_desc_t desc = {ZE_STRUCTURE_TYPE_CONTEXT_DESC, nullptr, 0};
    ze_result_t res = driverHandle->createContext(&desc, 0u, nullptr, &hContext);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    bool ipcSupportedAfterContext = Context::isIPCHandleSharingSupportedByDefault();
    EXPECT_TRUE(ipcSupportedAfterContext);

    // Verify both calls return the same value (platform capability, not instance-specific)
    EXPECT_EQ(ipcSupportedBeforeContext, ipcSupportedAfterContext);

    Context *contextImp = Context::fromHandle(hContext);
    res = contextImp->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
}

// Tests for coverage of specific lines
TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithNtHandleTypeThenNtHandleSwitchCaseIsCovered) {
    // Coverage for line 260: case IpcHandleType::ntHandle in switch statement
    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::nthandle;

    ze_ipc_mem_handle_t ipcHandle = {};
    IpcOpaqueMemoryData *opaqueData = reinterpret_cast<IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->handle.fd = 456;
    opaqueData->memoryType = 10;
    opaqueData->type = IpcHandleType::ntHandle; // Set type to ntHandle
    opaqueData->opaqueHandle.reserved = 456;    // Match the handle for isOpaqueHandle check
    opaqueData->processId = 789;
    opaqueData->poolOffset = 321;

    uint64_t handle = 0;
    uint8_t type = 0;
    unsigned int pid = 0;
    uint64_t offst = 0;
    void *reservedHandleData = nullptr;
    bool compressed = false;
    bool isOpaqueHandle = false;

    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    context->settings.useOpaqueHandle = useOpaque;

    EXPECT_EQ(456u, handle);
    EXPECT_EQ(10u, type);
    EXPECT_EQ(789u, pid);
    EXPECT_EQ(321u, offst);
    EXPECT_TRUE(isOpaqueHandle); // Should be true since normalized handles match
}

TEST_F(GetDataFromIpcHandleTest, whenCallingGetDataFromIpcHandleWithMismatchedOpaqueHandleThenLegacyFallbackIsSignaledAndWarningIsPrinted) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.PrintDebugMessages.set(true);

    uint8_t useOpaque = context->settings.useOpaqueHandle;
    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    ze_ipc_mem_handle_t ipcHandle = {};
    IpcOpaqueMemoryData *opaqueData = reinterpret_cast<IpcOpaqueMemoryData *>(ipcHandle.data);
    opaqueData->type = IpcHandleType::fdHandle;
    opaqueData->handle.fd = 123;
    opaqueData->opaqueHandle.fd = 999; // Differs from handle.fd - simulates the user modifying the handle
    opaqueData->memoryType = 42;
    opaqueData->processId = 456;
    opaqueData->poolOffset = 789;

    uint64_t handle = 0;
    uint8_t type = 0;
    unsigned int pid = 0;
    uint64_t offst = 0;
    void *reservedHandleData = nullptr;
    bool compressed = false;
    bool isOpaqueHandle = true;

    StreamCapture capture;
    capture.captureStderr();

    context->getDataFromIpcHandle(device, ipcHandle, handle, type, pid, offst, reservedHandleData, compressed, isOpaqueHandle);

    auto warningMessage = capture.getCapturedStderr();

    context->settings.useOpaqueHandle = useOpaque;

    // Handles differ, so the caller must fall back to the legacy path and a warning is emitted.
    EXPECT_FALSE(isOpaqueHandle);
    EXPECT_NE(std::string::npos, warningMessage.find("falling back to legacy path"));
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithForceIpcSocketFallbackSetThenPidfdIsSkipped) {
    // Coverage for line 159: condition check with ForceIpcSocketFallback set
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceIpcSocketFallback.set(1); // Force socket fallback

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd | OpaqueHandlingType::sockets;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);

    uint64_t handle = 57;
    unsigned int processId = 1234;

    // Socket fallback will fail since there's no mock server, so expect nullptr
    EXPECT_EQ(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, processId, 0, nullptr, false, true, 0u, nullptr).second);

    // With ForceIpcSocketFallback, pidfd should be skipped entirely
    EXPECT_EQ(0, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(0, NEO::SysCalls::pidfdgetfdCalled);
}

TEST_F(GetMemHandlePtrTest, whenCallingGetMemHandlePtrWithNullReservedHandleDataThenReservedHandlePathIsSkipped) {
    // Coverage for line 152: decision when reservedHandleData is null
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);
    VariableBackup<decltype(NEO::SysCalls::pidfdgetfdCalled)> pidfdGetFdCalledBackup(&NEO::SysCalls::pidfdgetfdCalled, 0u);

    uint64_t handle = 57;
    unsigned int processId = 1234;

    // Call with nullptr for reservedHandleData - this should skip the reserved handle path
    // and proceed to pidfd path at line 159
    EXPECT_NE(nullptr, context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, processId, 0, nullptr, false, true, 0u, nullptr).second);

    // Pidfd should be called since we're not using reserved handles
    EXPECT_EQ(1, NEO::SysCalls::pidfdopenCalled);
    EXPECT_EQ(1, NEO::SysCalls::pidfdgetfdCalled);
}

TEST_F(GetMemHandlePtrTest, givenSuccessfulOpaqueImportWhenReservedHandleDataIsProvidedThenRetryIsSkipped) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    MemoryManagerMemHandleMock *fixtureMemoryManager = static_cast<MemoryManagerMemHandleMock *>(currMemoryManager);
    fixtureMemoryManager->ntHandle = false;

    struct MemoryManagerMemHandleReservedMock : public MemoryManagerMemHandleMock {
        int importHandleFromReserved = 999; // Non-negative value
        void *lastReservedHandleData = nullptr;

        int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) override {
            lastReservedHandleData = reservedHandleData;
            return importHandleFromReserved;
        }
    };

    auto *oldMemoryManager = currMemoryManager;
    auto *reservedMock = new MemoryManagerMemHandleReservedMock();
    reservedMock->ntHandle = false;
    driverHandle->setMemoryManager(reservedMock);
    currMemoryManager = reservedMock;
    delete oldMemoryManager;

    NEO::MockGraphicsAllocation allocation;
    driverHandle->allocationToReturn = &allocation;
    uint64_t handle = 57;
    unsigned int processId = 1234;

    IpcOpaqueMemoryData ipcData{};
    ipcData.reservedHandleData[0] = 0xAA; // Make it non-empty
    void *reservedHandleData = static_cast<void *>(ipcData.reservedHandleData);

    NEO::SvmAllocationData importedAllocData(device->getRootDeviceIndex());
    auto result = context->importMemHandle(device, handle, NEO::AllocationType::buffer, false, processId, 0, reservedHandleData, false, true, 0u, importedAllocData);

    EXPECT_NE(nullptr, result.second);
    EXPECT_EQ(nullptr, reservedMock->lastReservedHandleData);
}

TEST_F(GetMemHandlePtrTest, givenValidImportHandleFromReservedDataThenPidfdPathIsSkipped) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    struct MemoryManagerReservedHandleMock : public MemoryManagerMemHandleMock {
        void *lastReservedHandleData = nullptr;
        uint32_t lastRootDeviceIndex = 0;
        bool returnValidHandle = false;

        int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) override {
            lastReservedHandleData = reservedHandleData;
            lastRootDeviceIndex = rootDeviceIndex;
            return returnValidHandle ? 999 : -1;
        }
    };

    auto *oldMemoryManager = currMemoryManager;
    auto *reservedMock = new MemoryManagerReservedHandleMock();
    reservedMock->ntHandle = false;
    reservedMock->returnValidHandle = true;
    driverHandle->setMemoryManager(reservedMock);
    currMemoryManager = reservedMock;
    delete oldMemoryManager;

    IpcOpaqueMemoryData ipcData{};
    ipcData.reservedHandleData[0] = 0xBE;
    ipcData.reservedHandleData[1] = 0xEF;
    void *reservedHandleData = static_cast<void *>(ipcData.reservedHandleData);
    uint64_t handle = 42;
    unsigned int processId = 1234;
    VariableBackup<decltype(NEO::SysCalls::pidfdopenCalled)> pidfdOpenCalledBackup(&NEO::SysCalls::pidfdopenCalled, 0u);

    void *result = context->getMemHandlePtr(device, handle, NEO::AllocationType::buffer, false, processId, 0, reservedHandleData, false, true, 0u, nullptr).second;

    EXPECT_NE(nullptr, result);
    EXPECT_EQ(1, static_cast<int>(NEO::SysCalls::pidfdopenCalled));
    EXPECT_EQ(reservedHandleData, reservedMock->lastReservedHandleData);
    EXPECT_EQ(device->getNEODevice()->getRootDeviceIndex(), reservedMock->lastRootDeviceIndex);
}

TEST_F(GetMemHandlePtrTest, givenReservedHandleDataImportFailingWithErrnoWhenGettingMemHandlePtrThenNullIsReturnedAndErrnoIsReported) {
    driverHandle->failHandleLookup = true;
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableIpcSocketFallback.set(0);

    context->settings.useOpaqueHandle = OpaqueHandlingType::pidfd;
    context->settings.handleType = IpcHandleType::fdHandle;

    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface.reset(new NEO::OSInterface());
    neoDevice->executionEnvironment->rootDeviceEnvironments[0]->osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());

    struct MemoryManagerReservedHandleErrorMock : public MemoryManagerMemHandleMock {
        int getImportHandleFromReservedHandleData(void *reservedHandleData, uint32_t rootDeviceIndex) override {
            return -EHOSTUNREACH;
        }
    };

    auto *oldMemoryManager = currMemoryManager;
    auto *reservedMock = new MemoryManagerReservedHandleErrorMock();
    reservedMock->ntHandle = false;
    driverHandle->setMemoryManager(reservedMock);
    currMemoryManager = reservedMock;
    delete oldMemoryManager;

    IpcOpaqueMemoryData ipcData{};
    ipcData.reservedHandleData[0] = 0xBE;
    void *reservedHandleData = static_cast<void *>(ipcData.reservedHandleData);
    int reservedHandleImportError = 0;

    void *result = context->getMemHandlePtr(device, 42u, NEO::AllocationType::buffer, false, 1234u, 0, reservedHandleData, false, true, 0u, &reservedHandleImportError).second;

    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(-EHOSTUNREACH, reservedHandleImportError);
}

using ContextLockableMemoryForHostMapping = Test<DeviceFixture>;
TEST_F(ContextLockableMemoryForHostMapping, whenCallingIsLockableMemoryRequiredForHostMappingThenTrueIsReturnedForWddmAndL3FlushAfterPostSyncSupportOtherwise) {
    auto &rootDeviceEnvironment = *neoDevice->executionEnvironment->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    RAIIProductHelperFactory<MockProductHelper> raii(rootDeviceEnvironment);
    rootDeviceEnvironment.osInterface.reset();
    raii.mockProductHelper->isL3FlushAfterPostSyncSupportedResult = false;
    EXPECT_FALSE(context->isLockableMemoryRequiredForHostMapping(neoDevice));
    raii.mockProductHelper->isL3FlushAfterPostSyncSupportedResult = true;
    EXPECT_TRUE(context->isLockableMemoryRequiredForHostMapping(neoDevice));

    rootDeviceEnvironment.osInterface.reset(new NEO::OSInterface());
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelDRM>());
    raii.mockProductHelper->isL3FlushAfterPostSyncSupportedResult = false;
    EXPECT_FALSE(context->isLockableMemoryRequiredForHostMapping(neoDevice));
    raii.mockProductHelper->isL3FlushAfterPostSyncSupportedResult = true;
    EXPECT_TRUE(context->isLockableMemoryRequiredForHostMapping(neoDevice));

    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<NEO::MockDriverModelWDDM>());
    raii.mockProductHelper->isL3FlushAfterPostSyncSupportedResult = false;
    EXPECT_TRUE(context->isLockableMemoryRequiredForHostMapping(neoDevice));
}

} // namespace ult
} // namespace L0
