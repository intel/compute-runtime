/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_driver_model.h"
#include "shared/test/common/mocks/mock_wddm.h"

#include "opencl/source/sharings/d3d/cl_d3d_api.h"
#include "opencl/test/unit_test/mocks/mock_cl_device.h"
#include "opencl/test/unit_test/mocks/mock_platform.h"

#include "CL/cl_ext.h"
#include "CL/cl_gl.h"
#include "gtest/gtest.h"

using namespace ::testing;

namespace NEO {

TEST(DeviceOsTest, GivenDefaultClDeviceWhenCheckingForOsSpecificExtensionsThenCorrectExtensionsAreSet) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    DebugManagerStateRestore stateRestore;
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto pDevice = MockDevice::createWithNewExecutionEnvironment<Device>(defaultHwInfo.get());
    DeviceFactory::prepareDeviceEnvironments(*pDevice->getExecutionEnvironment());
    auto pClDevice = new ClDevice{*pDevice, platform()};
    std::string extensionString(pClDevice->getDeviceInfo().deviceExtensions);
    const auto &hwInfo = pDevice->getHardwareInfo();

    EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_intel_va_api_media_sharing ")));

    if (hwInfo.capabilityTable.supportsImages) {
        EXPECT_TRUE(hasSubstr(extensionString, std::string("cl_intel_dx9_media_sharing ")));
        EXPECT_TRUE(hasSubstr(extensionString, std::string("cl_khr_dx9_media_sharing ")));
        EXPECT_TRUE(hasSubstr(extensionString, std::string("cl_khr_d3d10_sharing ")));
        EXPECT_TRUE(hasSubstr(extensionString, std::string("cl_khr_d3d11_sharing ")));
        EXPECT_TRUE(hasSubstr(extensionString, std::string("cl_intel_d3d11_nv12_media_sharing ")));
    } else {
        EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_intel_dx9_media_sharing ")));
        EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_khr_dx9_media_sharing ")));
        EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_khr_d3d10_sharing ")));
        EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_khr_d3d11_sharing ")));
        EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_intel_d3d11_nv12_media_sharing ")));
    }

    EXPECT_TRUE(hasSubstr(extensionString, std::string("cl_intel_simultaneous_sharing ")));

    delete pClDevice;
}

TEST(DeviceOsTest, GivenDefaultClDeviceWhenCheckingForOsSpecificExtensionsThenDeviceInfoReportsSupportOfExternalMemorySharing) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto hwInfo = defaultHwInfo.get();
    auto pDevice = MockDevice::createWithNewExecutionEnvironment<Device>(hwInfo);
    DeviceFactory::prepareDeviceEnvironments(*pDevice->getExecutionEnvironment());
    auto pClDevice = new ClDevice{*pDevice, platform()};

    EXPECT_EQ(pClDevice->getDeviceInfo().externalMemorySharing, static_cast<cl_uint>(CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR));

    delete pClDevice;
}

TEST(DeviceOsTest, GivenWddmDriverModelWhenQueryingExportHandleTypesThenOpaqueWin32HandleIsTheOnlyTypeReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClIntelExternalMemoryExportExtension.set(true);
    auto device = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    auto &rootDeviceEnvironment = device->getDevice().getRootDeviceEnvironmentRef();
    rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<MockDriverModel>(DriverModelType::wddm));
    device->deviceInfo.externalMemoryExportHandleTypes.clear();
    device->deviceExtensions.clear();
    device->initializeOsSpecificCaps();

    cl_external_memory_handle_type_khr handleTypes[2] = {};
    size_t paramValueSizeRet = 0;
    EXPECT_EQ(CL_SUCCESS, device->getDeviceInfo(CL_DEVICE_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPES_INTEL, sizeof(handleTypes), handleTypes, &paramValueSizeRet));
    EXPECT_EQ(sizeof(cl_external_memory_handle_type_khr), paramValueSizeRet);
    EXPECT_EQ(static_cast<cl_external_memory_handle_type_khr>(CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR), handleTypes[0]);
    EXPECT_TRUE(hasSubstr(device->deviceExtensions, std::string("cl_intel_external_memory_export cl_intel_external_memory_export_win32 ")));
}

TEST(DeviceOsTest, GivenWddmDriverModelWhenDeviceIsCreatedThenReportedExtensionsContainExportExtension) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClIntelExternalMemoryExportExtension.set(true);
    auto device = MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get());
    auto &rootDeviceEnvironment = device->getRootDeviceEnvironmentRef();
    rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::unique_ptr<DriverModel>(new WddmMock(rootDeviceEnvironment)));
    auto clDevice = std::make_unique<MockClDevice>(device);

    const auto &deviceExtensions = clDevice->getDeviceInfo().deviceExtensions;
    EXPECT_EQ(clDevice->deviceExtensions.c_str(), deviceExtensions);
    EXPECT_TRUE(hasSubstr(std::string(deviceExtensions), std::string("cl_intel_external_memory_export cl_intel_external_memory_export_win32 ")));
}

TEST(DeviceOsTest, GivenExportExtensionNotEnabledWhenQueryingExportHandleTypesThenNoTypeIsReturned) {
    DebugManagerStateRestore restorer;
    auto device = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    auto &rootDeviceEnvironment = device->getDevice().getRootDeviceEnvironmentRef();
    rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<MockDriverModel>(DriverModelType::wddm));
    device->deviceInfo.externalMemoryExportHandleTypes.clear();
    device->deviceExtensions.clear();
    device->initializeOsSpecificCaps();

    size_t paramValueSizeRet = 1;
    EXPECT_EQ(CL_SUCCESS, device->getDeviceInfo(CL_DEVICE_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPES_INTEL, 0, nullptr, &paramValueSizeRet));
    EXPECT_EQ(0u, paramValueSizeRet);
    EXPECT_FALSE(hasSubstr(device->deviceExtensions, std::string("cl_intel_external_memory_export")));
    EXPECT_EQ(static_cast<cl_uint>(CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR), device->deviceInfo.externalMemorySharing);
}

TEST(DeviceOsTest, GivenUnknownDriverModelWhenQueryingExportHandleTypesThenNoTypeIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClIntelExternalMemoryExportExtension.set(true);
    auto device = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    auto &rootDeviceEnvironment = device->getDevice().getRootDeviceEnvironmentRef();
    rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<MockDriverModel>(DriverModelType::unknown));
    device->deviceInfo.externalMemoryExportHandleTypes.clear();
    device->deviceExtensions.clear();
    device->initializeOsSpecificCaps();

    size_t paramValueSizeRet = 1;
    EXPECT_EQ(CL_SUCCESS, device->getDeviceInfo(CL_DEVICE_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPES_INTEL, 0, nullptr, &paramValueSizeRet));
    EXPECT_EQ(0u, paramValueSizeRet);
    EXPECT_FALSE(hasSubstr(device->deviceExtensions, std::string("cl_intel_external_memory_export")));
    EXPECT_EQ(static_cast<cl_uint>(CL_EXTERNAL_MEMORY_HANDLE_OPAQUE_WIN32_KHR), device->deviceInfo.externalMemorySharing);
}

TEST(DeviceOsTest, WhenCreatingDeviceThenSimultaneousInteropsIsSupported) {
    auto pDevice = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    std::vector<unsigned int> expected = {CL_GL_CONTEXT_KHR,
                                          CL_WGL_HDC_KHR,
                                          CL_CONTEXT_ADAPTER_D3D9_KHR,
                                          CL_CONTEXT_D3D9_DEVICE_INTEL,
                                          CL_CONTEXT_ADAPTER_D3D9EX_KHR,
                                          CL_CONTEXT_D3D9EX_DEVICE_INTEL,
                                          CL_CONTEXT_ADAPTER_DXVA_KHR,
                                          CL_CONTEXT_DXVA_DEVICE_INTEL,
                                          CL_CONTEXT_D3D10_DEVICE_KHR,
                                          CL_CONTEXT_D3D11_DEVICE_KHR,
                                          0};

    EXPECT_TRUE(pDevice->simultaneousInterops == expected);
}
} // namespace NEO
