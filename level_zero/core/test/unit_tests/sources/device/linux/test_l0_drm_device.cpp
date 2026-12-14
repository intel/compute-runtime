/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/execution_environment.h"
#include "shared/test/common/libult/linux/drm_mock.h"
#include "shared/test/common/mocks/linux/mock_drm_memory_manager.h"
#include "shared/test/common/mocks/linux/mock_ioctl_helper_with_capture.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"

#include "clos_matchers.h"
#include "gtest/gtest.h"

namespace L0 {
namespace ult {

using DrmDeviceTests = Test<DeviceFixture>;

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

TEST_F(DrmDeviceTests, givenDriverModelIsNotDrmWhenUsingTheApiThenUnsupportedFeatureErrorIsReturned) {
    constexpr auto rootDeviceIndex{0U};

    auto &rootDeviceEnvironment{*execEnv->rootDeviceEnvironments[rootDeviceIndex]};
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    auto drm{std::make_unique<DrmMock>(rootDeviceEnvironment)};
    drm->getDriverModelTypeCallBase = false;
    drm->getDriverModelTypeResult = DriverModelType::unknown;
    rootDeviceEnvironment.osInterface->setDriverModel(std::move(drm));

    EXPECT_NE(nullptr, neoDevice->getRootDeviceEnvironment().osInterface.get());
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->reserveCache(3, 0));
}

TEST_F(DrmDeviceTests, givenCacheLevelUnsupportedViaCacheReservationApiWhenUsingTheApiThenUnsupportedFeatureErrorIsReturned) {
    constexpr auto rootDeviceIndex{0U};

    auto &rootDeviceEnvironment{*execEnv->rootDeviceEnvironments[rootDeviceIndex]};
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<DrmMock>(rootDeviceEnvironment));

    EXPECT_NE(nullptr, neoDevice->getRootDeviceEnvironment().osInterface.get());
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->reserveCache(1, 0));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->reserveCache(2, 0));
}

HWTEST2_F(DrmDeviceTests, givenClosSupportedProductAndIoctlHelperWithoutCacheReservationSupportWhenUsingCacheReservationApiThenUnsupportedFeatureErrorIsReturned, IsClosSupported) {
    constexpr auto rootDeviceIndex{0U};

    auto &rootDeviceEnvironment{*execEnv->rootDeviceEnvironments[rootDeviceIndex]};
    rootDeviceEnvironment.osInterface = std::make_unique<NEO::OSInterface>();
    auto drm{std::make_unique<DrmMockWithCaptureHelper>(rootDeviceEnvironment)};
    drm->getMockIoctlHelper()->closSupported = false;
    drm->setupCacheInfo(neoDevice->getHardwareInfo());
    rootDeviceEnvironment.osInterface->setDriverModel(std::move(drm));

    int dummyAllocation = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->reserveCache(3, 1024));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, device->setCacheAdvice(&dummyAllocation, sizeof(dummyAllocation), ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_RESERVED));
}

} // namespace ult
} // namespace L0
