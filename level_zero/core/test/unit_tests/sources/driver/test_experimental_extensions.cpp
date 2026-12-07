/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/core/ze_memory_api_entrypoints.h"
#include "level_zero/api/extensions/public/ze_exp_ext.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/driver/experimental_extensions.h"
#include "level_zero/core/source/image/image.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/ddi/ze_ddi_tables.h"
#include "level_zero/driver_experimental/zex_memory.h"
#include "level_zero/ze_intel_gpu.h"
#include "level_zero/ze_stypes.h"

#include "test_traits_common.h"

#include <algorithm>
#include <string>

namespace L0 {
namespace ult {

struct ExperimentalExtensionsTest : public Test<DeviceFixture> {
    void disableExperimentalExtensions() {
        NEO::debugManager.flags.DisableExperimentalExtensions.set(1);
        NEO::debugManager.flags.PrintBlockedExperimentalExtensions.set(true);
    }

    std::vector<std::string> getReportedExtensionNames() {
        uint32_t count = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, nullptr));
        std::vector<ze_driver_extension_properties_t> properties(count);
        EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionProperties(&count, properties.data()));
        std::vector<std::string> names;
        for (const auto &extension : properties) {
            names.emplace_back(extension.name);
        }
        return names;
    }

    DebugManagerStateRestore restorer;
};

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenGettingExtensionPropertiesThenOnlyStandardExtensionsAreReported) {
    auto standardExtensions = driverHandle->getStandardExtensions();
    auto experimentalExtensions = driverHandle->getExperimentalExtensions();
    EXPECT_EQ(standardExtensions.size() + experimentalExtensions.size(), getReportedExtensionNames().size());

    disableExperimentalExtensions();
    auto reported = getReportedExtensionNames();

    EXPECT_EQ(standardExtensions.size(), reported.size());
    for (const auto &extension : standardExtensions) {
        EXPECT_NE(reported.end(), std::find(reported.begin(), reported.end(), extension.first)) << extension.first;
    }
    for (const auto &extension : experimentalExtensions) {
        EXPECT_EQ(reported.end(), std::find(reported.begin(), reported.end(), extension.first)) << extension.first;
    }
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenDriverIsInitializedThenEveryHiddenExtensionIsPrinted) {
    disableExperimentalExtensions();
    NEO::DeviceVector devices;
    devices.push_back(std::unique_ptr<NEO::Device>(NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(NEO::defaultHwInfo.get())));

    StreamCapture capture;
    capture.captureStderr();
    ze_result_t result = ZE_RESULT_SUCCESS;
    std::unique_ptr<DriverHandle> newDriverHandle(DriverHandle::create(std::move(devices), &result));
    auto output = capture.getCapturedStderr();

    ASSERT_NE(nullptr, newDriverHandle);
    for (const auto &extension : newDriverHandle->getExperimentalExtensions()) {
        EXPECT_NE(std::string::npos, output.find("Experimental extension blocked: " + extension.first + "\n")) << extension.first;
    }
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenGettingExtensionFunctionAddressThenOnlyStandardFunctionsAreReturned) {
    disableExperimentalExtensions();

    void *function = nullptr;
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, driverHandle->getExtensionFunctionAddress("zexKernelGetBaseAddress", &function));
    EXPECT_EQ(nullptr, function);
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, driverHandle->getExtensionFunctionAddress("zeMemGetPitchFor2dImage", &function));
    EXPECT_EQ(nullptr, function);
    EXPECT_EQ("Experimental function blocked: zexKernelGetBaseAddress\nExperimental function blocked: zeMemGetPitchFor2dImage\n", capture.getCapturedStderr());

    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionFunctionAddress("zeCommandListAppendHostFunction", &function));
    EXPECT_NE(nullptr, function);
    EXPECT_EQ(ZE_RESULT_SUCCESS, driverHandle->getExtensionFunctionAddress("zeCommandListVisitExt", &function));
    EXPECT_EQ(reinterpret_cast<void *>(globalDriverDispatch.coreCommandList.pfnVisitExt), function);
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenCallingExpApiThroughDispatchTableThenUnsupportedFeatureIsReturnedWhileDirectCallIsNotBlocked) {
    ze_memory_atomic_attr_exp_flags_t attributes = 0;
    auto directResult = L0::zeMemGetAtomicAccessAttributeExp(context->toHandle(), device->toHandle(), nullptr, 0, &attributes);
    EXPECT_NE(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, directResult);
    EXPECT_EQ(directResult, globalDriverDispatch.coreMemExp.pfnGetAtomicAccessAttributeExp(context->toHandle(), device->toHandle(), nullptr, 0, &attributes));

    disableExperimentalExtensions();
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, globalDriverDispatch.coreMemExp.pfnGetAtomicAccessAttributeExp(context->toHandle(), device->toHandle(), nullptr, 0, &attributes));
    EXPECT_EQ("Experimental API blocked: zeMemGetAtomicAccessAttributeExp\n", capture.getCapturedStderr());

    EXPECT_EQ(directResult, L0::zeMemGetAtomicAccessAttributeExp(context->toHandle(), device->toHandle(), nullptr, 0, &attributes));
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenExperimentalInputStructureIsInPNextChainThenDispatchedCallFailsWhileDirectCallSucceeds) {
    ze_relaxed_allocation_limits_exp_desc_t relaxedLimits = {ZE_STRUCTURE_TYPE_RELAXED_ALLOCATION_LIMITS_EXP_DESC};
    relaxedLimits.flags = ZE_RELAXED_ALLOCATION_LIMITS_EXP_FLAG_MAX_SIZE;
    ze_memory_compression_hints_ext_desc_t compressionHints = {ZE_STRUCTURE_TYPE_MEMORY_COMPRESSION_HINTS_EXT_DESC};
    compressionHints.flags = ZE_MEMORY_COMPRESSION_HINTS_EXT_FLAG_UNCOMPRESSED;
    compressionHints.pNext = &relaxedLimits;
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    hostDesc.pNext = &compressionHints;

    disableExperimentalExtensions();
    void *allocation = nullptr;
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, globalDriverDispatch.coreMem.pfnAllocHost(context->toHandle(), &hostDesc, 4096, 0, &allocation));
    EXPECT_EQ("Experimental structure blocked in zeMemAllocHost: ZE_STRUCTURE_TYPE_RELAXED_ALLOCATION_LIMITS_EXP_DESC (0x00020001)\n", capture.getCapturedStderr());
    EXPECT_EQ(nullptr, allocation);

    compressionHints.pNext = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreMem.pfnAllocHost(context->toHandle(), &hostDesc, 4096, 0, &allocation));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));

    compressionHints.pNext = &relaxedLimits;
    EXPECT_EQ(ZE_RESULT_SUCCESS, L0::zeMemAllocHost(context->toHandle(), &hostDesc, 4096, 0, &allocation));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenHostAllocationUsesExperimentalFlagThenDispatchedCallFails) {
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    hostDesc.flags = ZEX_HOST_MEM_ALLOC_FLAG_USE_HOST_PTR;
    ze_device_mem_alloc_desc_t deviceDesc = {ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};

    disableExperimentalExtensions();
    void *allocation = nullptr;
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, globalDriverDispatch.coreMem.pfnAllocShared(context->toHandle(), &deviceDesc, &hostDesc, 4096, 0, device->toHandle(), &allocation));
    EXPECT_EQ("Experimental flag blocked in zeMemAllocShared: ZEX_HOST_MEM_ALLOC_FLAG_USE_HOST_PTR\n", capture.getCapturedStderr());
    EXPECT_EQ(nullptr, allocation);
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenModuleCreateIsBlockedThenBuildLogIsStillReturned) {
    ze_module_program_exp_desc_t programDesc = {ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC};
    ze_module_desc_t moduleDesc = {ZE_STRUCTURE_TYPE_MODULE_DESC};
    moduleDesc.pNext = &programDesc;

    disableExperimentalExtensions();
    ze_module_handle_t module = nullptr;
    ze_module_build_log_handle_t buildLog = nullptr;
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, globalDriverDispatch.coreModule.pfnCreate(context->toHandle(), device->toHandle(), &moduleDesc, &module, &buildLog));
    EXPECT_EQ("Experimental structure blocked in zeModuleCreate: ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC (0x00020002)\n", capture.getCapturedStderr());
    EXPECT_EQ(nullptr, module);
    ASSERT_NE(nullptr, buildLog);

    size_t size = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreModuleBuildLog.pfnGetString(buildLog, &size, nullptr));
    std::string log(size, '\0');
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreModuleBuildLog.pfnGetString(buildLog, &size, log.data()));
    EXPECT_NE(std::string::npos, log.find("DisableExperimentalExtensions"));
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreModuleBuildLog.pfnDestroy(buildLog));
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenExperimentalOutputStructuresAreInPNextChainThenTheyAreLeftUnfilledAndChainIsRestored) {
    ze_rtas_device_exp_properties_t tailExperimental = {ZE_STRUCTURE_TYPE_RTAS_DEVICE_EXP_PROPERTIES};
    ze_device_ip_version_ext_t standard = {ZE_STRUCTURE_TYPE_DEVICE_IP_VERSION_EXT};
    standard.pNext = &tailExperimental;
    ze_rtas_device_exp_properties_t secondExperimental = {ZE_STRUCTURE_TYPE_RTAS_DEVICE_EXP_PROPERTIES};
    secondExperimental.pNext = &standard;
    ze_rtas_device_exp_properties_t firstExperimental = {ZE_STRUCTURE_TYPE_RTAS_DEVICE_EXP_PROPERTIES};
    firstExperimental.pNext = &secondExperimental;
    ze_device_properties_t deviceProperties = {ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    deviceProperties.pNext = &firstExperimental;

    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreDevice.pfnGetProperties(device->toHandle(), &deviceProperties));
    EXPECT_NE(0u, firstExperimental.rtasBufferAlignment);
    EXPECT_NE(0u, tailExperimental.rtasBufferAlignment);

    firstExperimental.rtasBufferAlignment = 0;
    secondExperimental.rtasBufferAlignment = 0;
    tailExperimental.rtasBufferAlignment = 0;
    standard.ipVersion = 0;

    disableExperimentalExtensions();
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreDevice.pfnGetProperties(device->toHandle(), &deviceProperties));
    auto output = capture.getCapturedStderr();

    EXPECT_EQ(0u, firstExperimental.rtasBufferAlignment);
    EXPECT_EQ(0u, secondExperimental.rtasBufferAlignment);
    EXPECT_EQ(0u, tailExperimental.rtasBufferAlignment);
    EXPECT_NE(0u, standard.ipVersion);

    EXPECT_EQ(&firstExperimental, deviceProperties.pNext);
    EXPECT_EQ(&secondExperimental, firstExperimental.pNext);
    EXPECT_EQ(&standard, secondExperimental.pNext);
    EXPECT_EQ(&tailExperimental, standard.pNext);
    EXPECT_EQ(nullptr, tailExperimental.pNext);

    std::string hidden = "Experimental structure hidden in zeDeviceGetProperties: ZE_STRUCTURE_TYPE_RTAS_DEVICE_EXP_PROPERTIES (0x00020012)\n";
    EXPECT_EQ(hidden + hidden + hidden, output);
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWithoutStructuresWhenCallingApisThenExpApiIsBlockedAndPNextStructuresAreHandled) {
    NEO::debugManager.flags.DisableExperimentalExtensions.set(2);
    NEO::debugManager.flags.PrintBlockedExperimentalExtensions.set(true);

    ze_memory_atomic_attr_exp_flags_t attributes = 0;
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, globalDriverDispatch.coreMemExp.pfnGetAtomicAccessAttributeExp(context->toHandle(), device->toHandle(), nullptr, 0, &attributes));

    ze_relaxed_allocation_limits_exp_desc_t relaxedLimits = {ZE_STRUCTURE_TYPE_RELAXED_ALLOCATION_LIMITS_EXP_DESC};
    relaxedLimits.flags = ZE_RELAXED_ALLOCATION_LIMITS_EXP_FLAG_MAX_SIZE;
    ze_host_mem_alloc_desc_t hostDesc = {ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC};
    hostDesc.pNext = &relaxedLimits;
    void *allocation = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreMem.pfnAllocHost(context->toHandle(), &hostDesc, 4096, 0, &allocation));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(allocation));

    ze_rtas_device_exp_properties_t rtasProperties = {ZE_STRUCTURE_TYPE_RTAS_DEVICE_EXP_PROPERTIES};
    ze_device_properties_t deviceProperties = {ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    deviceProperties.pNext = &rtasProperties;
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreDevice.pfnGetProperties(device->toHandle(), &deviceProperties));
    EXPECT_NE(0u, rtasProperties.rtasBufferAlignment);

    EXPECT_EQ("Experimental API blocked: zeMemGetAtomicAccessAttributeExp\n", capture.getCapturedStderr());
}

HWTEST2_F(ExperimentalExtensionsTest, givenExperimentalExtensionsDisabledWhenQueryingImageAllocationDeviceThenItIsLeftUnfilled, ImageSupport) {
    ze_image_desc_t imageDesc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    imageDesc.type = ZE_IMAGE_TYPE_2D;
    imageDesc.format = {ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_TYPE_UINT,
                        ZE_IMAGE_FORMAT_SWIZZLE_R, ZE_IMAGE_FORMAT_SWIZZLE_G,
                        ZE_IMAGE_FORMAT_SWIZZLE_B, ZE_IMAGE_FORMAT_SWIZZLE_A};
    imageDesc.width = 4;
    imageDesc.height = 4;
    imageDesc.depth = 1;
    L0::Image *image = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, Image::create(device, &imageDesc, &image));

    ze_intel_image_allocation_device_exp_properties_t deviceProperties = {ZE_INTEL_STRUCTURE_TYPE_IMAGE_ALLOCATION_DEVICE_EXP_PROPERTIES};
    ze_image_allocation_ext_properties_t allocProperties = {ZE_STRUCTURE_TYPE_IMAGE_ALLOCATION_EXT_PROPERTIES, &deviceProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreImage.pfnGetAllocPropertiesExt(context->toHandle(), image->toHandle(), &allocProperties));
    EXPECT_EQ(device->toHandle(), deviceProperties.hDevice);

    deviceProperties.hDevice = nullptr;
    disableExperimentalExtensions();
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_EQ(ZE_RESULT_SUCCESS, globalDriverDispatch.coreImage.pfnGetAllocPropertiesExt(context->toHandle(), image->toHandle(), &allocProperties));
    EXPECT_EQ("Experimental structure hidden in zeImageGetAllocPropertiesExt: ZE_INTEL_STRUCTURE_TYPE_IMAGE_ALLOCATION_DEVICE_EXP_PROPERTIES (0x00030047)\n", capture.getCapturedStderr());
    EXPECT_EQ(nullptr, deviceProperties.hDevice);
    EXPECT_EQ(&deviceProperties, allocProperties.pNext);

    image->destroy();
}

TEST_F(ExperimentalExtensionsTest, givenExperimentalStructureTypeSharedByTwoStructuresWhenItIsBlockedThenBothNamesArePrinted) {
    zet_base_desc_t hwBufferSize = {static_cast<zet_structure_type_t>(ZET_INTEL_STRUCTURE_TYPE_METRIC_HW_BUFFER_SIZE_EXP_DESC)};
    zet_metric_streamer_desc_t streamerDesc = {ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC};
    streamerDesc.pNext = &hwBufferSize;

    disableExperimentalExtensions();
    StreamCapture capture;
    capture.captureStderr();
    EXPECT_TRUE(ExperimentalExtensions::hasExperimentalInput("zetMetricStreamerOpen", &streamerDesc));
    EXPECT_EQ("Experimental structure blocked in zetMetricStreamerOpen: ZET_STRUCTURE_TYPE_EXPORT_DMA_EXP_PROPERTIES / ZET_INTEL_STRUCTURE_TYPE_METRIC_HW_BUFFER_SIZE_EXP_DESC (0x00010007)\n", capture.getCapturedStderr());
}

} // namespace ult
} // namespace L0
