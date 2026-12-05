/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"
#include "shared/source/os_interface/linux/ipc_socket_server.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/mocks/linux/mock_drm_memory_manager.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"

#include <atomic>
#include <barrier>
#include <thread>

namespace L0 {
namespace ult {

class MockIpcSocketServer : public NEO::IpcSocketServer {
  public:
    bool initializeReturnValue = true;
    bool registerHandleReturnValue = true;
    bool unregisterHandleReturnValue = true;
    std::string mockSocketPath = "test_socket_path";
    bool running = false;

    bool initialize() override {
        running = initializeReturnValue;
        return initializeReturnValue;
    }

    void shutdown() override {
        running = false;
    }

    bool isRunning() const override {
        return running;
    }

    std::string getSocketPath() const override {
        return mockSocketPath;
    }

    bool registerHandle(uint64_t handleId, int fd) override {
        return registerHandleReturnValue;
    }

    bool unregisterHandle(uint64_t handleId) override {
        return unregisterHandleReturnValue;
    }
};

using DriverHandleIpcSocketMtTest = Test<DeviceFixture>;

TEST_F(DriverHandleIpcSocketMtTest, givenConcurrentRegisterAndUnregisterIpcHandleWhenCalledFromMultipleThreadsThenNoRace) {
    auto *mockServer = new MockIpcSocketServer();
    mockServer->running = true;
    driverHandle->ipcSocketServer.reset(mockServer);

    constexpr int iterations = 500;
    std::atomic<bool> go{false};

    auto registerer = std::thread([&] {
        while (!go.load(std::memory_order_acquire)) {
        }
        for (int i = 0; i < iterations; ++i) {
            driverHandle->registerIpcHandleWithServer(static_cast<uint64_t>(i + 1), i + 1);
        }
    });

    auto unregisterer = std::thread([&] {
        while (!go.load(std::memory_order_acquire)) {
        }
        for (int i = 0; i < iterations; ++i) {
            driverHandle->unregisterIpcHandleWithServer(static_cast<uint64_t>(i + 1));
        }
    });

    go.store(true, std::memory_order_release);
    registerer.join();
    unregisterer.join();

    driverHandle->shutdownIpcSocketServer();
}

using EventPoolIpcFdMtTest = Test<DeviceFixture>;

TEST_F(EventPoolIpcFdMtTest, givenNewFdAcquisitionFailsWhenExportingFromTwoThreadsThenBothExportsReuseCachedFd) {
    setupFabricDriverModels(*driverHandle);
    auto &rootDeviceEnvironment = *execEnv->rootDeviceEnvironments[rootDeviceIndex];
    auto &drm = *rootDeviceEnvironment.osInterface->getDriverModel()->as<DrmMockResources>();
    NonCopyableVariableBackup<std::unique_ptr<NEO::MemoryOperationsHandler>> handlerBackup(
        &rootDeviceEnvironment.memoryOperationsInterface, NEO::DrmMemoryOperationsHandler::create(drm, rootDeviceIndex, false));
    NEO::TestedDrmMemoryManager memoryManager(false, false, false, *execEnv);
    VariableBackup<NEO::MemoryManager *> managerBackup(&driverHandle->memoryManager, &memoryManager);
    constexpr int exportedFd = 100;
    drm.outputFd = exportedFd;

    ze_event_pool_desc_t desc = {ZE_STRUCTURE_TYPE_EVENT_POOL_DESC, nullptr, ZE_EVENT_POOL_FLAG_IPC | ZE_EVENT_POOL_FLAG_KERNEL_TIMESTAMP, 1};
    auto deviceHandle = device->toHandle();
    ze_result_t result{};
    std::unique_ptr<L0::EventPool> pool(L0::EventPool::create(driverHandle.get(), context, 1, &deviceHandle, &desc, result));
    ASSERT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, pool);
    memoryManager.failOnObtainFdFromHandle = true;

    ze_ipc_event_pool_handle_t first{}, second{};
    ze_result_t firstResult{};
    std::barrier start(2);
    std::thread worker([&] {
        start.arrive_and_wait();
        firstResult = pool->getIpcHandle(&first);
    });
    start.arrive_and_wait();
    auto secondResult = pool->getIpcHandle(&second);
    worker.join();

    ASSERT_EQ(ZE_RESULT_SUCCESS, firstResult);
    ASSERT_EQ(ZE_RESULT_SUCCESS, secondResult);
    EXPECT_EQ(1, drm.ioctlCount.handleToPrimeFd.load());
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->putIpcEventPoolHandle(first));
    EXPECT_EQ(0, NEO::closeCalledCount.load());
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->putIpcEventPoolHandle(second));
    EXPECT_EQ(1, NEO::closeCalledCount.load());
    EXPECT_EQ(exportedFd, NEO::closeInputFd.load());
    pool.reset();
    EXPECT_EQ(1, NEO::closeCalledCount.load());
}

} // namespace ult
} // namespace L0
