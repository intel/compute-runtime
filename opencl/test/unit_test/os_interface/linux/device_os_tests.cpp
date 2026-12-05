/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device/device.h"
#include "shared/source/helpers/driver_model_type.h"
#include "shared/source/os_interface/device_factory.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/gtest_helpers.h"
#include "shared/test/common/helpers/ult_hw_config.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_driver_model.h"

#include "opencl/source/api/cl_types.h"
#include "opencl/source/api/dispatch.h"
#include "opencl/source/context/context.h"
#include "opencl/test/unit_test/mocks/mock_buffer.h"
#include "opencl/test/unit_test/mocks/mock_cl_device.h"
#include "opencl/test/unit_test/mocks/mock_context.h"
#include "opencl/test/unit_test/mocks/mock_platform.h"

#include "CL/cl.h"
#include "gtest/gtest.h"

using namespace ::testing;

namespace NEO {

TEST(DeviceOsTest, GivenDefaultClDeviceWhenCheckingForOsSpecificExtensionsThenCorrectExtensionsAreSet) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    DebugManagerStateRestore stateRestore;
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto hwInfo = defaultHwInfo.get();
    auto pDevice = MockDevice::createWithNewExecutionEnvironment<Device>(hwInfo);
    DeviceFactory::prepareDeviceEnvironments(*pDevice->getExecutionEnvironment());
    auto pClDevice = new ClDevice{*pDevice, platform()};
    std::string extensionString(pClDevice->getDeviceInfo().deviceExtensions);

    EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_intel_dx9_media_sharing ")));
    EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_khr_dx9_media_sharing ")));
    EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_khr_d3d10_sharing ")));
    EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_khr_d3d11_sharing ")));
    EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_intel_d3d11_nv12_media_sharing ")));
    EXPECT_FALSE(hasSubstr(extensionString, std::string("cl_intel_simultaneous_sharing ")));

    delete pClDevice;
}

TEST(DeviceOsTest, GivenDefaultClDeviceWhenCheckingForOsSpecificExtensionsThenDeviceInfoReportsSupportOfExternalMemorySharing) {
    VariableBackup<UltHwConfig> backup(&ultHwConfig);
    ultHwConfig.useMockedPrepareDeviceEnvironmentsFunc = false;

    auto hwInfo = defaultHwInfo.get();
    auto pDevice = MockDevice::createWithNewExecutionEnvironment<Device>(hwInfo);
    DeviceFactory::prepareDeviceEnvironments(*pDevice->getExecutionEnvironment());
    auto pClDevice = new ClDevice{*pDevice, platform()};

    EXPECT_EQ(pClDevice->getDeviceInfo().externalMemorySharing, static_cast<cl_uint>(CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR));

    delete pClDevice;
}

TEST(DeviceOsTest, GivenDrmDriverModelWhenQueryingExportHandleTypesThenDmaBufIsTheOnlyTypeReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClIntelExternalMemoryExportExtension.set(true);
    auto device = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    auto &rootDeviceEnvironment = device->getDevice().getRootDeviceEnvironmentRef();
    rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<MockDriverModel>(DriverModelType::drm));
    device->deviceInfo.externalMemoryExportHandleTypes.clear();
    device->deviceExtensions.clear();
    device->initializeOsSpecificCaps();

    cl_external_memory_handle_type_khr handleTypes[2] = {};
    size_t paramValueSizeRet = 0;
    EXPECT_EQ(CL_SUCCESS, device->getDeviceInfo(CL_DEVICE_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPES_INTEL, sizeof(handleTypes), handleTypes, &paramValueSizeRet));
    EXPECT_EQ(sizeof(cl_external_memory_handle_type_khr), paramValueSizeRet);
    EXPECT_EQ(static_cast<cl_external_memory_handle_type_khr>(CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR), handleTypes[0]);
    EXPECT_TRUE(hasSubstr(device->deviceExtensions, std::string("cl_intel_external_memory_export cl_intel_external_memory_export_dma_buf ")));
}

TEST(DeviceOsTest, GivenDrmDriverModelWhenDeviceIsCreatedThenReportedExtensionsContainExportExtension) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClIntelExternalMemoryExportExtension.set(true);
    auto device = MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get());
    auto &rootDeviceEnvironment = device->getRootDeviceEnvironmentRef();
    rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<MockDriverModel>(DriverModelType::drm));
    auto clDevice = std::make_unique<MockClDevice>(device);

    const auto &deviceExtensions = clDevice->getDeviceInfo().deviceExtensions;
    EXPECT_EQ(clDevice->deviceExtensions.c_str(), deviceExtensions);
    EXPECT_TRUE(hasSubstr(std::string(deviceExtensions), std::string("cl_intel_external_memory_export cl_intel_external_memory_export_dma_buf ")));
}

TEST(DeviceOsTest, GivenExportExtensionNotEnabledWhenQueryingExportHandleTypesThenNoTypeIsReturned) {
    DebugManagerStateRestore restorer;
    auto device = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    auto &rootDeviceEnvironment = device->getDevice().getRootDeviceEnvironmentRef();
    rootDeviceEnvironment.osInterface = std::make_unique<OSInterface>();
    rootDeviceEnvironment.osInterface->setDriverModel(std::make_unique<MockDriverModel>(DriverModelType::drm));
    device->deviceInfo.externalMemoryExportHandleTypes.clear();
    device->deviceExtensions.clear();
    device->initializeOsSpecificCaps();

    size_t paramValueSizeRet = 1;
    EXPECT_EQ(CL_SUCCESS, device->getDeviceInfo(CL_DEVICE_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPES_INTEL, 0, nullptr, &paramValueSizeRet));
    EXPECT_EQ(0u, paramValueSizeRet);
    EXPECT_FALSE(hasSubstr(device->deviceExtensions, std::string("cl_intel_external_memory_export")));
    EXPECT_EQ(static_cast<cl_uint>(CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR), device->deviceInfo.externalMemorySharing);
}

TEST(DeviceOsTest, GivenWddmDriverModelWhenQueryingExportHandleTypesThenNoTypeIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClIntelExternalMemoryExportExtension.set(true);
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
    EXPECT_EQ(static_cast<cl_uint>(CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR), device->deviceInfo.externalMemorySharing);
}

TEST(DeviceOsTest, GivenNoDriverModelWhenQueryingExportHandleTypesThenNoTypeIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClIntelExternalMemoryExportExtension.set(true);
    auto device = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));
    ASSERT_EQ(nullptr, device->getRootDeviceEnvironment().osInterface.get());

    size_t paramValueSizeRet = 1;
    EXPECT_EQ(CL_SUCCESS, device->getDeviceInfo(CL_DEVICE_EXTERNAL_MEMORY_EXPORT_HANDLE_TYPES_INTEL, 0, nullptr, &paramValueSizeRet));
    EXPECT_EQ(0u, paramValueSizeRet);
    EXPECT_FALSE(hasSubstr(std::string(device->getDeviceInfo().deviceExtensions), std::string("cl_intel_external_memory_export")));
    EXPECT_EQ(static_cast<cl_uint>(CL_EXTERNAL_MEMORY_HANDLE_DMA_BUF_KHR), device->deviceInfo.externalMemorySharing);
}

TEST(DeviceOsTest, WhenDeviceIsCreatedThenSimultaneousInteropsIsSupported) {
    auto pDevice = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(defaultHwInfo.get()));

    std::vector<unsigned int> expected = {0};

    EXPECT_TRUE(pDevice->simultaneousInterops == expected);
}

TEST(ApiOsTest, GivenUnsupportedApiTokensWhenGettingInfoThenInvalidValueErrorIsReturned) {
    MockContext context;
    MockBuffer buffer;

    cl_bool boolVal;
    size_t size;
    auto retVal = context.getInfo(CL_CONTEXT_D3D10_PREFER_SHARED_RESOURCES_KHR, sizeof(cl_bool), &boolVal, &size);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    void *paramVal = nullptr;
    buffer.context = &context;
    retVal = buffer.getMemObjectInfo(CL_MEM_D3D10_RESOURCE_KHR, sizeof(void *), paramVal, &size);
    EXPECT_EQ(CL_INVALID_VALUE, retVal);

    buffer.context = nullptr;
}

TEST(ApiOsTest, GivenUnsupportedApiWhenGettingDispatchThenNullIsReturned) {
    MockContext context;

    EXPECT_EQ(nullptr, context.dispatch.crtDispatch->clGetDeviceIDsFromDX9INTEL);
    EXPECT_EQ(nullptr, context.dispatch.crtDispatch->clCreateFromDX9MediaSurfaceINTEL);
    EXPECT_EQ(nullptr, context.dispatch.crtDispatch->clEnqueueAcquireDX9ObjectsINTEL);
    EXPECT_EQ(nullptr, context.dispatch.crtDispatch->clEnqueueReleaseDX9ObjectsINTEL);

    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clGetDeviceIDsFromDX9MediaAdapterKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clCreateFromDX9MediaSurfaceKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clEnqueueAcquireDX9MediaSurfacesKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clEnqueueReleaseDX9MediaSurfacesKHR);

    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clGetDeviceIDsFromD3D10KHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clCreateFromD3D10BufferKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clCreateFromD3D10Texture2DKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clCreateFromD3D10Texture3DKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clEnqueueAcquireD3D10ObjectsKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clEnqueueReleaseD3D10ObjectsKHR);

    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clGetDeviceIDsFromD3D11KHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clCreateFromD3D11BufferKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clCreateFromD3D11Texture2DKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clCreateFromD3D11Texture3DKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clEnqueueAcquireD3D11ObjectsKHR);
    EXPECT_EQ(nullptr, context.dispatch.icdDispatch->clEnqueueReleaseD3D11ObjectsKHR);
}
} // namespace NEO
