/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/mocks/linux/mock_drm_memory_manager.h"
#include "shared/test/common/mocks/linux/mock_ioctl_helper_with_capture.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/cache/cache_reservation.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"

#include "clos_matchers.h"
#include "gtest/gtest.h"

namespace L0 {
namespace ult {

using DrmDeviceTests = Test<DeviceFixture>;

static DrmMock *setUpDrmWithCacheInfo(NEO::RootDeviceEnvironment &rootDeviceEnvironment) {
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    auto drm{std::make_unique<DrmMock>(rootDeviceEnvironment)};
    drm->setupCacheInfo(*rootDeviceEnvironment.getHardwareInfo());
    auto drmPtr{drm.get()};
    rootDeviceEnvironment.osInterface->setDriverModel(std::move(drm));
    return drmPtr;
}

TEST_F(DrmDeviceTests, whenMemoryAccessPropertiesQueriedThenConcurrentDeviceSharedMemSupportDependsOnMemoryManagerHelper) {
    constexpr auto rootDeviceIndex{0U};

    auto &rootDeviceEnvironment{*execEnv->rootDeviceEnvironments[rootDeviceIndex]};
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<DrmMock>(rootDeviceEnvironment));
    auto drm{rootDeviceEnvironment.osInterface->getDriverModel()->as<DrmMock>()};

    auto *origMemoryManager{device->getDriverHandle()->getMemoryManager()};
    auto proxyMemoryManager{std::make_unique<TestedDrmMemoryManager>(*execEnv)};
    device->getDriverHandle()->setMemoryManager(proxyMemoryManager.get());

    auto &productHelper = device->getProductHelper();
    ze_device_memory_access_properties_t properties;
    for (auto pfSupported : std::array{false, true}) {
        drm->pageFaultSupported = pfSupported;
        bool isKmdMigrationAvailable{proxyMemoryManager->isKmdMigrationAvailable(rootDeviceIndex)};

        proxyMemoryManager->isKmdMigrationAvailableCalled = 0U;
        auto result = device->getMemoryAccessProperties(&properties);
        EXPECT_EQ(ZE_RESULT_SUCCESS, result);
        EXPECT_EQ(proxyMemoryManager->isKmdMigrationAvailableCalled, 1U);

        auto expectedSharedSingleDeviceAllocCapabilities = static_cast<ze_memory_access_cap_flags_t>(productHelper.getSingleDeviceSharedMemCapabilities(isKmdMigrationAvailable));
        EXPECT_EQ(expectedSharedSingleDeviceAllocCapabilities, properties.sharedSingleDeviceAllocCapabilities);
    }

    device->getDriverHandle()->setMemoryManager(origMemoryManager);
}

TEST_F(DrmDeviceTests, givenNoOsInterfaceWhenCreatingCacheReservationThenNullptrIsReturned) {
    constexpr auto rootDeviceIndex{0U};

    execEnv->rootDeviceEnvironments[rootDeviceIndex]->osInterface.reset();

    EXPECT_EQ(nullptr, CacheReservation::create(*device));
}

TEST_F(DrmDeviceTests, givenDriverModelIsNotDrmWhenCreatingCacheReservationThenNullptrIsReturned) {
    constexpr auto rootDeviceIndex{0U};

    auto drm{setUpDrmWithCacheInfo(*execEnv->rootDeviceEnvironments[rootDeviceIndex])};
    drm->getDriverModelTypeCallBase = false;
    drm->getDriverModelTypeResult = DriverModelType::unknown;

    EXPECT_EQ(nullptr, CacheReservation::create(*device));
}

TEST_F(DrmDeviceTests, givenDrmWithoutCacheInfoWhenCreatingCacheReservationThenNullptrIsReturned) {
    constexpr auto rootDeviceIndex{0U};

    auto &rootDeviceEnvironment{*execEnv->rootDeviceEnvironments[rootDeviceIndex]};
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<DrmMock>(rootDeviceEnvironment));

    EXPECT_EQ(nullptr, CacheReservation::create(*device));
}

TEST(L0DrmDeviceTest, givenDrmWithCacheInfoWhenDeviceIsCreatedThenCacheReservationIsCreated) {
    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    auto driverHandle = std::make_unique<DriverHandle>();
    auto neoDevice = std::unique_ptr<NEO::Device>(NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(NEO::defaultHwInfo.get(), 0));

    setUpDrmWithCacheInfo(neoDevice->getRootDeviceEnvironmentRef());

    auto device = std::unique_ptr<L0::Device>(Device::create(driverHandle.get(), neoDevice.release(), false, &returnValue));
    EXPECT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_NE(nullptr, device);
    EXPECT_NE(nullptr, device->cacheReservation);
}

TEST_F(DrmDeviceTests, givenCacheLevelUnsupportedViaCacheReservationApiWhenUsingTheApiThenUnsupportedFeatureErrorIsReturned) {
    constexpr auto rootDeviceIndex{0U};

    setUpDrmWithCacheInfo(*execEnv->rootDeviceEnvironments[rootDeviceIndex]);
    device->cacheReservation = CacheReservation::create(*device);
    ASSERT_NE(nullptr, device->cacheReservation);

    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->reserveCache(1, 0));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->reserveCache(2, 0));
}

HWTEST2_F(DrmDeviceTests, givenIoctlHelperWithoutCacheReservationSupportWhenUsingCacheReservationApiThenUnsupportedFeatureErrorIsReturned, IsClosSupported) {
    constexpr auto rootDeviceIndex{0U};

    auto &rootDeviceEnvironment{*execEnv->rootDeviceEnvironments[rootDeviceIndex]};
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    auto drm{std::make_unique<DrmMockWithCaptureHelper>(rootDeviceEnvironment)};
    drm->getMockIoctlHelper()->closSupported = false;
    drm->setupCacheInfo(neoDevice->getHardwareInfo());
    rootDeviceEnvironment.osInterface->setDriverModel(std::move(drm));
    device->cacheReservation = CacheReservation::create(*device);
    ASSERT_NE(nullptr, device->cacheReservation);

    int dummyAllocation = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->reserveCache(3, 1024));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->setCacheAdvice(&dummyAllocation, sizeof(dummyAllocation), ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_RESERVED));
}

} // namespace ult
} // namespace L0
