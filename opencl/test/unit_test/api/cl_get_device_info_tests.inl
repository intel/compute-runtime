/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/test/common/compiler_interface/spirv_extensions_yaml_igc_sample.h"
#include "shared/test/common/mocks/mock_compiler_interface.h"

#include "opencl/source/helpers/cl_gfx_core_helper.h"

#include "cl_api_tests.h"
#include "spirv/unified1/spirv.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace NEO;

using clGetDeviceInfoTests = ApiTests;

namespace ULT {

static_assert(CL_DEVICE_IL_VERSION == CL_DEVICE_IL_VERSION_KHR, "Param values are different");

TEST_F(clGetDeviceInfoTests, givenNeoDeviceWhenAskedForSliceCountThenNumberOfSlicesIsReturned) {
    cl_device_info paramName = 0;
    size_t paramSize = 0;
    void *paramValue = nullptr;
    size_t paramRetSize = 0;

    size_t numSlices = 0;
    paramName = CL_DEVICE_SLICE_COUNT_INTEL;

    retVal = clGetDeviceInfo(
        testedClDevice,
        paramName,
        0,
        nullptr,
        &paramRetSize);

    EXPECT_EQ(sizeof(size_t), paramRetSize);
    paramSize = paramRetSize;
    paramValue = &numSlices;

    retVal = clGetDeviceInfo(
        testedClDevice,
        paramName,
        paramSize,
        paramValue,
        &paramRetSize);

    EXPECT_EQ(defaultHwInfo->gtSystemInfo.SliceCount, numSlices);
}

TEST_F(clGetDeviceInfoTests, GivenGpuDeviceWhenGettingDeviceInfoThenDeviceTypeGpuIsReturned) {
    cl_device_info paramName = 0;
    size_t paramSize = 0;
    void *paramValue = nullptr;
    size_t paramRetSize = 0;

    cl_device_type deviceType = CL_DEVICE_TYPE_CPU; // set to wrong value
    paramName = CL_DEVICE_TYPE;
    paramSize = sizeof(cl_device_type);
    paramValue = &deviceType;

    retVal = clGetDeviceInfo(
        testedClDevice,
        paramName,
        paramSize,
        paramValue,
        &paramRetSize);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(static_cast<cl_device_type>(CL_DEVICE_TYPE_GPU), deviceType);
}

TEST_F(clGetDeviceInfoTests, GivenNullDeviceWhenGettingDeviceInfoThenInvalidDeviceErrorIsReturned) {
    size_t paramRetSize = 0;

    retVal = clGetDeviceInfo(
        nullptr,
        CL_DEVICE_TYPE,
        0,
        nullptr,
        &paramRetSize);

    EXPECT_EQ(CL_INVALID_DEVICE, retVal);
}

TEST_F(clGetDeviceInfoTests, givenOpenCLDeviceWhenAskedForSupportedSvmTypeThenCorrectValueIsReturned) {

    cl_device_svm_capabilities svmCaps;

    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SVM_CAPABILITIES,
        sizeof(cl_device_svm_capabilities),
        &svmCaps,
        nullptr);

    EXPECT_EQ(CL_SUCCESS, retVal);
    const HardwareInfo &hwInfo = pDevice->getHardwareInfo();

    cl_device_svm_capabilities expectedCaps = 0;
    if (hwInfo.capabilityTable.ftrSupportsCoherency != 0) {
        expectedCaps = CL_DEVICE_SVM_COARSE_GRAIN_BUFFER | CL_DEVICE_SVM_FINE_GRAIN_BUFFER | CL_DEVICE_SVM_ATOMICS;
    } else {
        expectedCaps = CL_DEVICE_SVM_COARSE_GRAIN_BUFFER;
    }
    EXPECT_EQ(svmCaps, expectedCaps);
}

TEST(clGetDeviceGlobalMemSizeTests, givenDebugFlagForGlobalMemSizePercentWhenAskedForGlobalMemSizeThenAdjustedGlobalMemSizeIsReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ClDeviceGlobalMemSizeAvailablePercent.set(100u);
    uint64_t globalMemSize100percent = 0u;

    auto hwInfo = *defaultHwInfo;

    auto pDevice = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));

    auto retVal = clGetDeviceInfo(
        pDevice.get(),
        CL_DEVICE_GLOBAL_MEM_SIZE,
        sizeof(uint64_t),
        &globalMemSize100percent,
        nullptr);
    EXPECT_EQ(retVal, CL_SUCCESS);
    EXPECT_NE(globalMemSize100percent, 0u);

    debugManager.flags.ClDeviceGlobalMemSizeAvailablePercent.set(50u);
    uint64_t globalMemSize50percent = 0u;

    hwInfo = *defaultHwInfo;

    pDevice = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));

    retVal = clGetDeviceInfo(
        pDevice.get(),
        CL_DEVICE_GLOBAL_MEM_SIZE,
        sizeof(uint64_t),
        &globalMemSize50percent,
        nullptr);
    EXPECT_EQ(retVal, CL_SUCCESS);
    EXPECT_NE(globalMemSize50percent, 0u);

    EXPECT_EQ(globalMemSize100percent / 2u, globalMemSize50percent);
}

TEST(clGetDeviceFineGrainedTests, givenDebugFlagForFineGrainedOverrideWhenItIsUsedWithZeroThenNoFineGrainSupport) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceFineGrainedSVMSupport.set(0);
    cl_device_svm_capabilities svmCaps;

    auto hwInfo = *defaultHwInfo;

    auto pDevice = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));

    auto retVal = clGetDeviceInfo(
        pDevice.get(),
        CL_DEVICE_SVM_CAPABILITIES,
        sizeof(cl_device_svm_capabilities),
        &svmCaps,
        nullptr);

    EXPECT_EQ(CL_SUCCESS, retVal);

    cl_device_svm_capabilities expectedCaps = CL_DEVICE_SVM_COARSE_GRAIN_BUFFER;
    EXPECT_EQ(svmCaps, expectedCaps);
}

TEST(clGetDeviceFineGrainedTests, givenDebugFlagForFineGrainedOverrideWhenItIsUsedWithOneThenThereIsFineGrainSupport) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceFineGrainedSVMSupport.set(1);
    cl_device_svm_capabilities svmCaps;

    auto hwInfo = *defaultHwInfo;

    auto pDevice = std::make_unique<MockClDevice>(MockDevice::createWithNewExecutionEnvironment<MockDevice>(&hwInfo, 0));

    auto retVal = clGetDeviceInfo(
        pDevice.get(),
        CL_DEVICE_SVM_CAPABILITIES,
        sizeof(cl_device_svm_capabilities),
        &svmCaps,
        nullptr);

    EXPECT_EQ(CL_SUCCESS, retVal);

    cl_device_svm_capabilities expectedCaps = CL_DEVICE_SVM_COARSE_GRAIN_BUFFER | CL_DEVICE_SVM_FINE_GRAIN_BUFFER | CL_DEVICE_SVM_ATOMICS;
    EXPECT_EQ(svmCaps, expectedCaps);
}

TEST_F(clGetDeviceInfoTests, givenNeoDeviceWhenAskedForDriverVersionThenNeoIsReturned) {
    cl_device_info paramName = 0;
    size_t paramSize = 0;
    void *paramValue = nullptr;
    size_t paramRetSize = 0;

    cl_uint driverVersion = 0;
    paramName = CL_DEVICE_DRIVER_VERSION_INTEL;

    retVal = clGetDeviceInfo(
        testedClDevice,
        paramName,
        0,
        nullptr,
        &paramRetSize);

    EXPECT_EQ(sizeof(cl_uint), paramRetSize);
    paramSize = paramRetSize;
    paramValue = &driverVersion;

    retVal = clGetDeviceInfo(
        testedClDevice,
        paramName,
        paramSize,
        paramValue,
        &paramRetSize);

    EXPECT_EQ((cl_uint)CL_DEVICE_DRIVER_VERSION_INTEL_NEO1, driverVersion);
}

TEST_F(clGetDeviceInfoTests, GivenClDeviceExtensionsParamWhenGettingDeviceInfoThenAllExtensionsAreListed) {
    size_t paramRetSize = 0;

    cl_int retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_EXTENSIONS,
        0,
        nullptr,
        &paramRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(0u, paramRetSize);

    auto paramValue = std::make_unique<char[]>(paramRetSize);

    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_EXTENSIONS,
        paramRetSize,
        paramValue.get(),
        nullptr);

    EXPECT_EQ(CL_SUCCESS, retVal);

    std::string extensionString(paramValue.get());
    static const char *const supportedExtensions[] = {
        "cl_khr_byte_addressable_store ",
        "cl_khr_device_uuid ",
        "cl_khr_fp16 ",
        "cl_khr_global_int32_base_atomics ",
        "cl_khr_global_int32_extended_atomics ",
        "cl_khr_icd ",
        "cl_khr_local_int32_base_atomics ",
        "cl_khr_local_int32_extended_atomics ",
        "cl_intel_command_queue_families",
        "cl_intel_subgroups ",
        "cl_intel_required_subgroup_size ",
        "cl_intel_subgroups_short ",
        "cl_intel_accelerator ",
        "cl_intel_driver_diagnostics ",
        "cl_khr_priority_hints ",
        "cl_khr_throttle_hints ",
        "cl_khr_create_command_queue ",
        "cl_intel_subgroups_char ",
        "cl_intel_subgroups_long ",
        "cl_khr_il_program ",
        "cl_khr_subgroup_extended_types ",
        "cl_khr_subgroup_non_uniform_vote ",
        "cl_khr_subgroup_ballot ",
        "cl_khr_subgroup_non_uniform_arithmetic ",
        "cl_khr_subgroup_shuffle ",
        "cl_khr_subgroup_shuffle_relative ",
        "cl_khr_subgroup_clustered_reduce ",
        "cl_khr_subgroup_rotate ",
        "cl_khr_kernel_clock ",
        "cl_intel_device_attribute_query ",
        "cl_khr_suggested_local_work_size ",
        "cl_intel_split_work_group_barrier "};

    for (auto extension : supportedExtensions) {
        auto foundOffset = extensionString.find(extension);
        EXPECT_TRUE(foundOffset != std::string::npos);
    }
}

TEST_F(clGetDeviceInfoTests, GivenClDeviceIlVersionParamWhenGettingDeviceInfoThenSpirv10To15IsReturned) {
    size_t paramRetSize = 0;

    cl_int retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_IL_VERSION,
        0,
        nullptr,
        &paramRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);
    ASSERT_NE(0u, paramRetSize);

    auto paramValue = std::make_unique<char[]>(paramRetSize);

    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_IL_VERSION,
        paramRetSize,
        paramValue.get(),
        nullptr);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_STREQ("SPIR-V_1.5 SPIR-V_1.4 SPIR-V_1.3 SPIR-V_1.2 SPIR-V_1.1 SPIR-V_1.0 ", paramValue.get());
}

TEST_F(clGetDeviceInfoTests, SpirvQueryForSpirvExtensionsReturnsSpirvExtensions) {
    size_t paramRetSize = 0;

    cl_int retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_EXTENSIONS_KHR,
        0,
        nullptr,
        &paramRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);

    std::vector<const char *> spirvExtensions(paramRetSize / sizeof(const char *));
    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_EXTENSIONS_KHR,
        paramRetSize,
        spirvExtensions.data(),
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    for (auto extension : spirvExtensions) {
        EXPECT_EQ(0, std::strncmp(extension, "SPV_", 4));
    }

    const auto subgroupRotateIt = std::find_if(spirvExtensions.begin(), spirvExtensions.end(), [](const char *extension) {
        return std::strcmp(extension, "SPV_KHR_subgroup_rotate") == 0;
    });
    EXPECT_NE(spirvExtensions.end(), subgroupRotateIt);

    const auto shaderClockIt = std::find_if(spirvExtensions.begin(), spirvExtensions.end(), [](const char *extension) {
        return std::strcmp(extension, "SPV_KHR_shader_clock") == 0;
    });
    EXPECT_NE(spirvExtensions.end(), shaderClockIt);
}

TEST_F(clGetDeviceInfoTests, SpirvQueryForSpirvExtendedInstructionSetsReturnsSpirvExtendedInstructionSets) {
    size_t paramRetSize = 0;

    cl_int retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_EXTENDED_INSTRUCTION_SETS_KHR,
        0,
        nullptr,
        &paramRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);

    std::vector<const char *> spirvExtendedInstructionSets(paramRetSize / sizeof(const char *));
    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_EXTENDED_INSTRUCTION_SETS_KHR,
        paramRetSize,
        spirvExtendedInstructionSets.data(),
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    bool found = paramRetSize == 0;
    for (auto extinst : spirvExtendedInstructionSets) {
        if (std::strcmp(extinst, "OpenCL.std") == 0) {
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found);
}

TEST_F(clGetDeviceInfoTests, SpirvQueryForSpirvCapabilitiesReturnsSpirvCapabilities) {
    size_t paramRetSize = 0;

    cl_int retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_CAPABILITIES_KHR,
        0,
        nullptr,
        &paramRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);

    std::vector<cl_uint> spirvCapabilities(paramRetSize / sizeof(cl_uint));
    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_CAPABILITIES_KHR,
        paramRetSize,
        spirvCapabilities.data(),
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);

    constexpr cl_uint spirvCapabilityKernel = 6;

    bool found = paramRetSize == 0;
    for (auto cap : spirvCapabilities) {
        if (cap == spirvCapabilityKernel) {
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found);

    const auto subgroupRotateIt = std::find(spirvCapabilities.begin(), spirvCapabilities.end(),
                                            static_cast<cl_uint>(spv::CapabilityGroupNonUniformRotateKHR));
    EXPECT_NE(spirvCapabilities.end(), subgroupRotateIt);

    const auto shaderClockIt = std::find(spirvCapabilities.begin(), spirvCapabilities.end(),
                                         static_cast<cl_uint>(spv::CapabilityShaderClockKHR));
    EXPECT_NE(spirvCapabilities.end(), shaderClockIt);
}

TEST_F(clGetDeviceInfoTests, GivenMockedIgcYamlWhenQueryingSpirvInfoThroughApiThenIgcSourcedExtensionsAndCapabilitiesAreReturned) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSpirvQueriesFromIgc.set(1);
    auto *mockCompilerInterface = new MockCompilerInterface();
    mockCompilerInterface->spirvExtensionsYAMLOverride = std::string(spirvExtensionsYamlIgcSample);
    executionEnvironment->rootDeviceEnvironments[testedRootDeviceIndex]->compilerInterface.reset(mockCompilerInterface);

    // Extensions through the real clGetDeviceInfo entry point (two-call convention).
    size_t extRetSize = 0;
    cl_int retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_EXTENSIONS_KHR,
        0,
        nullptr,
        &extRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(1u, mockCompilerInterface->getSpirvExtensionsYAMLCalled);

    std::vector<const char *> spirvExtensions(extRetSize / sizeof(const char *));
    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_EXTENSIONS_KHR,
        extRetSize,
        spirvExtensions.data(),
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_TRUE(std::any_of(spirvExtensions.begin(), spirvExtensions.end(),
                            [](const char *extension) { return std::strcmp(extension, "SPV_KHR_shader_clock") == 0; }));

    // Capabilities through the real entry point: numeric SPIR-V IDs sourced from IGC YAML.
    size_t capRetSize = 0;
    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_CAPABILITIES_KHR,
        0,
        nullptr,
        &capRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);

    std::vector<cl_uint> spirvCapabilities(capRetSize / sizeof(cl_uint));
    retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_SPIRV_CAPABILITIES_KHR,
        capRetSize,
        spirvCapabilities.data(),
        nullptr);
    EXPECT_EQ(CL_SUCCESS, retVal);
    auto hasCapability = [&spirvCapabilities](cl_uint cap) {
        return std::any_of(spirvCapabilities.begin(), spirvCapabilities.end(), [cap](cl_uint c) { return c == cap; });
    };
    // IGC-sourced capability from the mocked YAML.
    constexpr cl_uint spirvCapabilityShaderClockKHR = 5055;
    EXPECT_TRUE(hasCapability(spirvCapabilityShaderClockKHR));
    // Mandatory base capabilities are always present, even on the IGC path (Addresses=4,
    // Linkage=5, Kernel=6, Vector16=7, Float16Buffer=8, Int64=11, Int16=22, Int8=39).
    for (cl_uint baseCap : {4u, 5u, 6u, 7u, 8u, 11u, 22u, 39u}) {
        EXPECT_TRUE(hasCapability(baseCap)) << "missing required base capability " << baseCap;
    }
}

using matcherAtMostGen12lp = IsAtMostGfxCore<IGFX_GEN12LP_CORE>;
HWTEST2_F(clGetDeviceInfoTests, givenClDeviceSupportedThreadArbitrationPolicyIntelWhenCallClGetDeviceInfoThenProperArrayIsReturned, matcherAtMostGen12lp) {
    cl_device_info paramName = 0;
    cl_uint paramValue[3];
    size_t paramSize = sizeof(paramValue);
    size_t paramRetSize = 0;

    paramName = CL_DEVICE_SUPPORTED_THREAD_ARBITRATION_POLICY_INTEL;
    cl_uint expectedRetValue[] = {CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_OLDEST_FIRST_INTEL, CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_ROUND_ROBIN_INTEL, CL_KERNEL_EXEC_INFO_THREAD_ARBITRATION_POLICY_AFTER_DEPENDENCY_ROUND_ROBIN_INTEL};

    retVal = clGetDeviceInfo(
        testedClDevice,
        paramName,
        paramSize,
        paramValue,
        &paramRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(expectedRetValue), paramRetSize);
    EXPECT_TRUE(memcmp(expectedRetValue, paramValue, sizeof(expectedRetValue)) == 0);
}

HWTEST_F(clGetDeviceInfoTests, givenClDeviceSupportedThreadArbitrationPolicyIntelWhenThreadArbitrationPolicyChangeNotSupportedAndCallClGetDeviceInfoThenParamRetSizeIsZero) {
    auto &clGfxCoreHelper = this->pDevice->getRootDeviceEnvironment().getHelper<ClGfxCoreHelper>();
    if (clGfxCoreHelper.isSupportedKernelThreadArbitrationPolicy()) {
        GTEST_SKIP();
    }
    cl_device_info paramName = 0;
    cl_uint paramValue[3];
    size_t paramSize = sizeof(paramValue);
    size_t paramRetSize = 0;

    paramName = CL_DEVICE_SUPPORTED_THREAD_ARBITRATION_POLICY_INTEL;

    retVal = clGetDeviceInfo(
        testedClDevice,
        paramName,
        paramSize,
        paramValue,
        &paramRetSize);

    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(0u, paramRetSize);
}

static cl_device_info deviceInfoStrParams[] = {
    CL_DEVICE_BUILT_IN_KERNELS,
    CL_DEVICE_LATEST_CONFORMANCE_VERSION_PASSED,
    CL_DEVICE_NAME,
    CL_DEVICE_OPENCL_C_VERSION,
    CL_DEVICE_PROFILE,
    CL_DEVICE_VENDOR,
    CL_DEVICE_VERSION,
    CL_DRIVER_VERSION};

TEST_F(clGetDeviceInfoTests, GivenStringTypeParamWhenGettingDeviceInfoThenSuccessIsReturned) {
    for (auto param : deviceInfoStrParams) {
        size_t paramRetSize = 0;

        cl_int retVal = clGetDeviceInfo(
            testedClDevice,
            param,
            0,
            nullptr,
            &paramRetSize);
        EXPECT_EQ(CL_SUCCESS, retVal);
        ASSERT_NE(0u, paramRetSize);

        auto paramValue = std::make_unique<char[]>(paramRetSize);

        retVal = clGetDeviceInfo(
            testedClDevice,
            param,
            paramRetSize,
            paramValue.get(),
            nullptr);

        EXPECT_EQ(CL_SUCCESS, retVal);
    }
}

static cl_device_info devicePreferredVector[] = {
    CL_DEVICE_PREFERRED_VECTOR_WIDTH_CHAR,
    CL_DEVICE_PREFERRED_VECTOR_WIDTH_SHORT,
    CL_DEVICE_PREFERRED_VECTOR_WIDTH_INT,
    CL_DEVICE_PREFERRED_VECTOR_WIDTH_LONG,
    CL_DEVICE_PREFERRED_VECTOR_WIDTH_FLOAT};

TEST_F(clGetDeviceInfoTests, GivenParamTypeVectorWhenGettingDeviceInfoThenSizeIsGreaterThanZeroAndValueIsGreaterThanZero) {
    for (auto param : devicePreferredVector) {
        cl_uint paramValue = 0;
        size_t paramRetSize = 0;

        auto retVal = clGetDeviceInfo(
            testedClDevice,
            param,
            0,
            nullptr,
            &paramRetSize);
        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_EQ(sizeof(cl_uint), paramRetSize);

        retVal = clGetDeviceInfo(
            testedClDevice,
            param,
            paramRetSize,
            &paramValue,
            nullptr);

        EXPECT_EQ(CL_SUCCESS, retVal);
        EXPECT_GT(paramValue, 0u);
    }
}

TEST_F(clGetDeviceInfoTests, givenClDeviceWhenGetInfoForIntegerDotCapsThenCorrectValuesAreSet) {
    size_t paramRetSize = 0;
    cl_device_integer_dot_product_capabilities_khr integerDotCapabilities{};

    clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_INTEGER_DOT_PRODUCT_CAPABILITIES_KHR,
        sizeof(integerDotCapabilities),
        &integerDotCapabilities,
        &paramRetSize);
    EXPECT_TRUE(((integerDotCapabilities & CL_DEVICE_INTEGER_DOT_PRODUCT_INPUT_4x8BIT_KHR) && (integerDotCapabilities & CL_DEVICE_INTEGER_DOT_PRODUCT_INPUT_4x8BIT_PACKED_KHR)));
}

TEST_F(clGetDeviceInfoTests, givenClDeviceWhenGetInfoForIntegerDot8BitPropertiesThenCorrectValuesAreSet) {
    size_t paramRetSize = 0;
    cl_device_integer_dot_product_acceleration_properties_khr integerDotAccelerationProperties8Bit{};

    clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_INTEGER_DOT_PRODUCT_ACCELERATION_PROPERTIES_8BIT_KHR,
        sizeof(integerDotAccelerationProperties8Bit),
        &integerDotAccelerationProperties8Bit,
        &paramRetSize);
    EXPECT_TRUE(integerDotAccelerationProperties8Bit.accumulating_saturating_mixed_signedness_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8Bit.accumulating_saturating_signed_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8Bit.accumulating_saturating_unsigned_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8Bit.mixed_signedness_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8Bit.signed_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8Bit.unsigned_accelerated);
}

TEST_F(clGetDeviceInfoTests, givenClDeviceWhenGetInfoForIntegerDot8BitPackedPropertiesThenCorrectValuesAreSet) {
    size_t paramRetSize = 0;
    cl_device_integer_dot_product_acceleration_properties_khr integerDotAccelerationProperties8BitPacked{};

    clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_INTEGER_DOT_PRODUCT_ACCELERATION_PROPERTIES_4x8BIT_PACKED_KHR,
        sizeof(integerDotAccelerationProperties8BitPacked),
        &integerDotAccelerationProperties8BitPacked,
        &paramRetSize);
    EXPECT_TRUE(integerDotAccelerationProperties8BitPacked.accumulating_saturating_mixed_signedness_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8BitPacked.accumulating_saturating_signed_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8BitPacked.accumulating_saturating_unsigned_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8BitPacked.mixed_signedness_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8BitPacked.signed_accelerated);
    EXPECT_TRUE(integerDotAccelerationProperties8BitPacked.unsigned_accelerated);
}

TEST_F(clGetDeviceInfoTests, givenClDeviceWhenGetInfoForKernelClockCapabilitiesThenAllScopesAreReported) {
    size_t paramRetSize = 0;
    cl_device_kernel_clock_capabilities_khr kernelClockCapabilities{};

    cl_int retVal = clGetDeviceInfo(
        testedClDevice,
        CL_DEVICE_KERNEL_CLOCK_CAPABILITIES_KHR,
        sizeof(kernelClockCapabilities),
        &kernelClockCapabilities,
        &paramRetSize);
    EXPECT_EQ(CL_SUCCESS, retVal);
    EXPECT_EQ(sizeof(cl_device_kernel_clock_capabilities_khr), paramRetSize);
    EXPECT_EQ(static_cast<cl_device_kernel_clock_capabilities_khr>(CL_DEVICE_KERNEL_CLOCK_SCOPE_DEVICE_KHR | CL_DEVICE_KERNEL_CLOCK_SCOPE_WORK_GROUP_KHR | CL_DEVICE_KERNEL_CLOCK_SCOPE_SUB_GROUP_KHR),
              kernelClockCapabilities);
}
} // namespace ULT
