/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/test/common/compiler_interface/spirv_extensions_yaml_igc_sample.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/mocks/mock_compiler_interface.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/platform/leo_platform.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"

#include "spirv/unified1/spirv.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

using ClDeviceTests = Test<OclFixture>;

TEST_F(ClDeviceTests, givenPlatformWhenGetDevicesThenReturnsNonEmptyList) {
    EXPECT_FALSE(platform->getDevices().empty());
}

TEST_F(ClDeviceTests, givenRootDeviceWhenGetIsSubdeviceThenReturnsFalse) {
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    EXPECT_FALSE(devices[0]->getIsSubdevice());
}

TEST_F(ClDeviceTests, givenRootDeviceWhenGetL0HandleThenReturnsNonNull) {
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    EXPECT_NE(nullptr, devices[0]->getL0Handle());
}

TEST_F(ClDeviceTests, givenRootDeviceWhenGetHardwareInfoThenIsAccessible) {
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    const auto &hwInfo = devices[0]->getHardwareInfo();
    EXPECT_NE(0u, hwInfo.platform.eProductFamily);
}

TEST_F(ClDeviceTests, givenRootDeviceWhenGetSharedDeviceInfoThenHasNonZeroMaxWorkGroupSize) {
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    const auto &deviceInfo = devices[0]->getSharedDeviceInfo();
    EXPECT_GT(deviceInfo.maxWorkGroupSize, 0u);
}

TEST_F(ClDeviceTests, givenRootDeviceWhenGetPlatformHostTimerResolutionThenReturnsNonNegative) {
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    EXPECT_GE(devices[0]->getPlatformHostTimerResolution(), 0.0);
}

TEST_F(ClDeviceTests, givenSubgroupRotateSupportWhenQueryingDeviceInfoThenInteropDriverReportsOpenClAndSpirvSupport) {
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    auto *clDevice = devices[0].get();

    size_t deviceExtensionsSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS, 0, nullptr, &deviceExtensionsSize));
    std::vector<char> deviceExtensions(deviceExtensionsSize);
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS, deviceExtensionsSize, deviceExtensions.data(), nullptr));
    EXPECT_NE(std::string::npos, std::string(deviceExtensions.data()).find("cl_khr_subgroup_rotate"));

    size_t spirvExtensionsSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, 0, nullptr, &spirvExtensionsSize));
    std::vector<const char *> spirvExtensions(spirvExtensionsSize / sizeof(const char *));
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, spirvExtensionsSize, spirvExtensions.data(), nullptr));
    EXPECT_TRUE(std::any_of(spirvExtensions.begin(), spirvExtensions.end(), [](const char *extension) {
        return std::string("SPV_KHR_subgroup_rotate") == extension;
    }));

    size_t spirvCapabilitiesSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, 0, nullptr, &spirvCapabilitiesSize));
    std::vector<cl_uint> spirvCapabilities(spirvCapabilitiesSize / sizeof(cl_uint));
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, spirvCapabilitiesSize, spirvCapabilities.data(), nullptr));
    EXPECT_NE(spirvCapabilities.end(),
              std::find(spirvCapabilities.begin(), spirvCapabilities.end(),
                        static_cast<cl_uint>(spv::CapabilityGroupNonUniformRotateKHR)));
}

TEST_F(ClDeviceTests, givenKernelClockSupportWhenQueryingDeviceInfoThenInteropDriverReportsAllClockScopesAndSpirvSupport) {
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    auto *clDevice = devices[0].get();

    size_t deviceExtensionsSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS, 0, nullptr, &deviceExtensionsSize));
    std::vector<char> deviceExtensions(deviceExtensionsSize);
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS, deviceExtensionsSize, deviceExtensions.data(), nullptr));
    EXPECT_NE(std::string::npos, std::string(deviceExtensions.data()).find("cl_khr_kernel_clock"));

    cl_device_kernel_clock_capabilities_khr kernelClockCapabilities = 0;
    size_t kernelClockCapabilitiesSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_KERNEL_CLOCK_CAPABILITIES_KHR, sizeof(kernelClockCapabilities), &kernelClockCapabilities, &kernelClockCapabilitiesSize));
    EXPECT_EQ(sizeof(kernelClockCapabilities), kernelClockCapabilitiesSize);
    EXPECT_EQ(static_cast<cl_device_kernel_clock_capabilities_khr>(CL_DEVICE_KERNEL_CLOCK_SCOPE_DEVICE_KHR | CL_DEVICE_KERNEL_CLOCK_SCOPE_WORK_GROUP_KHR | CL_DEVICE_KERNEL_CLOCK_SCOPE_SUB_GROUP_KHR),
              kernelClockCapabilities);

    size_t spirvExtensionsSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, 0, nullptr, &spirvExtensionsSize));
    std::vector<const char *> spirvExtensions(spirvExtensionsSize / sizeof(const char *));
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, spirvExtensionsSize, spirvExtensions.data(), nullptr));
    EXPECT_TRUE(std::any_of(spirvExtensions.begin(), spirvExtensions.end(), [](const char *extension) {
        return std::string("SPV_KHR_shader_clock") == extension;
    }));

    size_t spirvCapabilitiesSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, 0, nullptr, &spirvCapabilitiesSize));
    std::vector<cl_uint> spirvCapabilities(spirvCapabilitiesSize / sizeof(cl_uint));
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, spirvCapabilitiesSize, spirvCapabilities.data(), nullptr));
    EXPECT_NE(spirvCapabilities.end(),
              std::find(spirvCapabilities.begin(), spirvCapabilities.end(),
                        static_cast<cl_uint>(spv::CapabilityShaderClockKHR)));
}

TEST_F(ClDeviceTests, GivenIgcProvidesSpirvYamlWhenQueryingSpirvInfoThenInteropDriverReportsIgcData) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSpirvQueriesFromIgc.set(1);
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    auto *clDevice = devices[0].get();
    auto &neoDevice = clDevice->getDevice();

    auto *mockCompilerInterface = new MockCompilerInterface();
    mockCompilerInterface->spirvExtensionsYAMLOverride = std::string(spirvExtensionsYamlIgcSample);
    neoDevice.getExecutionEnvironment()->rootDeviceEnvironments[neoDevice.getRootDeviceIndex()]->compilerInterface.reset(mockCompilerInterface);

    size_t extSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, 0, nullptr, &extSize));
    EXPECT_EQ(1u, mockCompilerInterface->getSpirvExtensionsYAMLCalled);
    EXPECT_GE(extSize / sizeof(const char *), spirvExtensionsYamlIgcSampleExtensionCount);

    std::vector<const char *> extensions(extSize / sizeof(const char *));
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, extSize, extensions.data(), nullptr));
    EXPECT_TRUE(std::any_of(extensions.begin(), extensions.end(), [](const char *e) { return std::string("SPV_KHR_shader_clock") == e; }));

    size_t capsSize = 0;
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, 0, nullptr, &capsSize));
    std::vector<cl_uint> capabilities(capsSize / sizeof(cl_uint));
    EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, capsSize, capabilities.data(), nullptr));
    auto hasCapability = [&capabilities](cl_uint cap) {
        return std::find(capabilities.begin(), capabilities.end(), cap) != capabilities.end();
    };
    // The mandatory base capabilities are always reported (not tied to any SPIR-V extension,
    // so IGC does not report them), merged with the IGC set: Addresses=4, Linkage=5, Kernel=6,
    // Vector16=7, Float16Buffer=8, Int64=11, Int16=22, Int8=39.
    for (cl_uint baseCap : {4u, 5u, 6u, 7u, 8u, 11u, 22u, 39u}) {
        EXPECT_TRUE(hasCapability(baseCap)) << "missing required base capability " << baseCap;
    }
    EXPECT_GE(capabilities.size(), spirvExtensionsYamlIgcSampleCapabilityCount);
}

struct ClDeviceSpirvInteropTests : ClDeviceTests, ::testing::WithParamInterface<bool> {};

TEST_P(ClDeviceSpirvInteropTests, givenSharedDeviceWhenQueryingSpirvInfoThroughBothApisThenSharedSetsAgreeRegardlessOfQueryOrder) {
    auto *clDevice = platform->getDevices()[0].get();
    auto compiler = std::make_unique<MockCompilerInterface>();
    auto *compilerPtr = compiler.get();
    compiler->spirvExtensionsYAMLOverride = spirvExtensionsYamlIgcSample;
    clDevice->getDevice().getRootDeviceEnvironmentRef().compilerInterface = std::move(compiler);
    std::vector<cl_uint> clCapabilities;
    std::vector<const char *> clExtensions;
    std::vector<uint32_t> zeCapabilities;
    std::vector<char> zeExtensions;

    auto queryOpenCl = [&]() {
        size_t size = 0;
        ASSERT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, 0, nullptr, &size));
        clCapabilities.resize(size / sizeof(cl_uint));
        ASSERT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, size, clCapabilities.data(), nullptr));
        ASSERT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, 0, nullptr, &size));
        clExtensions.resize(size / sizeof(const char *));
        ASSERT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, size, clExtensions.data(), nullptr));
    };
    auto queryLevelZero = [&]() {
        size_t size = 0;
        ASSERT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetCompilerInfo(clDevice->getL0Handle(), ZE_DEVICE_COMPILER_INFO_SPIRV_CAPABILITIES, nullptr, &size, nullptr));
        zeCapabilities.resize(size / sizeof(uint32_t));
        ASSERT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetCompilerInfo(clDevice->getL0Handle(), ZE_DEVICE_COMPILER_INFO_SPIRV_CAPABILITIES, nullptr, &size, zeCapabilities.data()));
        ASSERT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetCompilerInfo(clDevice->getL0Handle(), ZE_DEVICE_COMPILER_INFO_SPIRV_EXTENSIONS, nullptr, &size, nullptr));
        zeExtensions.resize(size);
        ASSERT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetCompilerInfo(clDevice->getL0Handle(), ZE_DEVICE_COMPILER_INFO_SPIRV_EXTENSIONS, nullptr, &size, zeExtensions.data()));
    };
    if (GetParam()) {
        queryLevelZero();
        queryOpenCl();
    } else {
        queryOpenCl();
        queryLevelZero();
    }
    ASSERT_FALSE(zeCapabilities.empty());
    ASSERT_FALSE(zeExtensions.empty());
    for (auto capability : zeCapabilities) {
        EXPECT_EQ(1, std::count(clCapabilities.begin(), clCapabilities.end(), capability));
    }
    for (size_t offset = 0; offset < zeExtensions.size(); offset += ZE_MAX_EXTENSION_NAME) {
        const std::string extension = zeExtensions.data() + offset;
        EXPECT_EQ(1, std::count_if(clExtensions.begin(), clExtensions.end(), [&](const char *name) { return extension == name; }));
    }
    EXPECT_EQ(1u, compilerPtr->getSpirvExtensionsYAMLCalled);
}

INSTANTIATE_TEST_SUITE_P(QueryOrder, ClDeviceSpirvInteropTests, ::testing::Bool());

TEST_F(ClDeviceTests, GivenDeviceDependentSpirvCapabilitiesThenIgcPathReportsThemLikeLegacyPath) {
    DebugManagerStateRestore restorer;
    auto readSpirvInfo = [](bool useIgc) {
        debugManager.flags.EnableSpirvQueriesFromIgc.set(useIgc ? 1 : 0);
        OclFixture fixture;
        fixture.setUp();
        auto *clDevice = fixture.platform->getDevices()[0].get();
        if (useIgc) {
            auto &neoDevice = clDevice->getDevice();
            auto *mockCompilerInterface = new MockCompilerInterface();
            mockCompilerInterface->spirvExtensionsYAMLOverride = std::string(spirvExtensionsYamlIgcSample);
            neoDevice.getExecutionEnvironment()->rootDeviceEnvironments[neoDevice.getRootDeviceIndex()]->compilerInterface.reset(mockCompilerInterface);
        }

        size_t capsSize = 0;
        clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, 0, nullptr, &capsSize);
        std::vector<cl_uint> capabilities(capsSize / sizeof(cl_uint));
        clDevice->getDeviceInfo(CL_DEVICE_SPIRV_CAPABILITIES_KHR, capsSize, capabilities.data(), nullptr);

        size_t extSize = 0;
        clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, 0, nullptr, &extSize);
        std::vector<const char *> extensions(extSize / sizeof(const char *));
        clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, extSize, extensions.data(), nullptr);

        std::unordered_set<std::string> extensionSet;
        for (const auto *e : extensions) {
            extensionSet.emplace(e);
        }
        fixture.tearDown();
        return std::pair<std::unordered_set<cl_uint>, std::unordered_set<std::string>>{
            std::unordered_set<cl_uint>(capabilities.begin(), capabilities.end()), std::move(extensionSet)};
    };

    const auto [legacyCapabilities, legacyExtensions] = readSpirvInfo(false);
    const auto [igcCapabilities, igcExtensions] = readSpirvInfo(true);

    for (auto deviceDependentCap : {spv::CapabilityAtomicFloat32AddEXT, spv::CapabilityAtomicFloat32MinMaxEXT,
                                    spv::CapabilityAtomicFloat16AddEXT, spv::CapabilityAtomicFloat16MinMaxEXT,
                                    spv::CapabilityAtomicFloat64AddEXT, spv::CapabilityAtomicFloat64MinMaxEXT,
                                    spv::CapabilityDotProductInput4x8Bit,
                                    // Capabilities derived from the supported OpenCL extensions, IGC may not report
                                    // the associated SPIR-V extension, so they must be applied unconditionally
                                    spv::CapabilityExpectAssumeKHR, spv::CapabilityBitInstructions,
                                    spv::CapabilityDotProduct, spv::CapabilityDotProductInput4x8BitPacked,
                                    spv::CapabilityShaderClockKHR, spv::CapabilityGroupNonUniformRotateKHR,
                                    spv::CapabilityGroupUniformArithmeticKHR, spv::CapabilityBFloat16ConversionINTEL,
                                    spv::CapabilitySubgroupAvcMotionEstimationINTEL, spv::CapabilitySubgroupAvcMotionEstimationChromaINTEL,
                                    spv::CapabilitySubgroupAvcMotionEstimationIntraINTEL, spv::CapabilitySubgroupImageMediaBlockIOINTEL,
                                    spv::CapabilitySubgroupBufferBlockIOINTEL, spv::CapabilitySubgroupImageBlockIOINTEL,
                                    spv::CapabilitySubgroupShuffleINTEL, spv::CapabilitySplitBarrierINTEL,
                                    spv::CapabilitySubgroupBufferPrefetchINTEL}) {
        const auto cap = static_cast<cl_uint>(deviceDependentCap);
        if (legacyCapabilities.contains(cap)) {
            EXPECT_EQ(1u, igcCapabilities.count(cap)) << "device-dependent capability " << cap << " missing from the IGC path";
        }
    }

    for (const auto *deviceDependentExtension : {"SPV_EXT_shader_atomic_float_add", "SPV_EXT_shader_atomic_float16_add",
                                                 "SPV_EXT_shader_atomic_float_min_max",
                                                 "SPV_KHR_expect_assume", "SPV_KHR_bit_instructions",
                                                 "SPV_KHR_integer_dot_product", "SPV_KHR_shader_clock",
                                                 "SPV_KHR_linkonce_odr", "SPV_KHR_no_integer_wrap_decoration",
                                                 "SPV_KHR_subgroup_rotate", "SPV_KHR_uniform_group_instructions",
                                                 "SPV_INTEL_bfloat16_conversion", "SPV_INTEL_device_side_avc_motion_estimation",
                                                 "SPV_INTEL_media_block_io", "SPV_INTEL_subgroups",
                                                 "SPV_INTEL_split_barrier", "SPV_INTEL_subgroup_buffer_prefetch"}) {
        if (legacyExtensions.contains(deviceDependentExtension)) {
            EXPECT_EQ(1u, igcExtensions.count(deviceDependentExtension)) << "device-dependent extension " << deviceDependentExtension << " missing from the IGC path";
        }
    }
}

TEST_F(ClDeviceTests, GivenExtensionReportedByBothStaticDerivationAndIgcWhenQueryingSpirvExtensionsThenItIsNotDuplicated) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableSpirvQueriesFromIgc.set(1);
    auto &devices = platform->getDevices();
    ASSERT_FALSE(devices.empty());
    auto *clDevice = devices[0].get();
    auto &neoDevice = clDevice->getDevice();

    auto *mockCompilerInterface = new MockCompilerInterface();
    mockCompilerInterface->spirvExtensionsYAMLOverride = std::string(spirvExtensionsYamlIgcSample);
    neoDevice.getExecutionEnvironment()->rootDeviceEnvironments[neoDevice.getRootDeviceIndex()]->compilerInterface.reset(mockCompilerInterface);

    size_t extSize = 0;
    ASSERT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, 0, nullptr, &extSize));
    std::vector<const char *> extensions(extSize / sizeof(const char *));
    ASSERT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_SPIRV_EXTENSIONS_KHR, extSize, extensions.data(), nullptr));

    auto occurrences = [&extensions](const char *name) {
        return std::count_if(extensions.begin(), extensions.end(), [name](const char *e) { return std::string(name) == e; });
    };

    EXPECT_EQ(1, occurrences("SPV_INTEL_subgroups"));
    EXPECT_GE(1, occurrences("SPV_KHR_shader_clock"));
    EXPECT_GE(1, occurrences("SPV_KHR_bit_instructions"));
}

// The extension string is built when the device is constructed, so the flag is set before SetUp.
template <int32_t enableClIntelPeerAccess>
struct LeoPeerAccessFixtureBase : public Test<OclFixture> {
    void SetUp() override {
        debugManager.flags.EnableClIntelPeerAccess.set(enableClIntelPeerAccess);
        Test<OclFixture>::SetUp();
    }

    bool deviceExtensionsContainPeerAccess() {
        auto clDevice = platform->getDevices()[0].get();
        size_t size = 0;
        EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS, 0, nullptr, &size));
        std::vector<char> extensions(size);
        EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS, size, extensions.data(), nullptr));
        return std::string(extensions.data()).find(CL_INTEL_PEER_ACCESS_EXTENSION_NAME) != std::string::npos;
    }

    bool deviceExtensionsWithVersionContainPeerAccess() {
        auto clDevice = platform->getDevices()[0].get();
        size_t size = 0;
        EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS_WITH_VERSION, 0, nullptr, &size));
        std::vector<cl_name_version> extensions(size / sizeof(cl_name_version));
        EXPECT_EQ(CL_SUCCESS, clDevice->getDeviceInfo(CL_DEVICE_EXTENSIONS_WITH_VERSION, size, extensions.data(), nullptr));
        return containsPeerAccess(extensions);
    }

    bool platformExtensionsContainPeerAccess() {
        size_t size = 0;
        EXPECT_EQ(CL_SUCCESS, platform->getInfo(CL_PLATFORM_EXTENSIONS, 0, nullptr, &size));
        std::vector<char> extensions(size);
        EXPECT_EQ(CL_SUCCESS, platform->getInfo(CL_PLATFORM_EXTENSIONS, size, extensions.data(), nullptr));
        return std::string(extensions.data()).find(CL_INTEL_PEER_ACCESS_EXTENSION_NAME) != std::string::npos;
    }

    bool platformExtensionsWithVersionContainPeerAccess() {
        size_t size = 0;
        EXPECT_EQ(CL_SUCCESS, platform->getInfo(CL_PLATFORM_EXTENSIONS_WITH_VERSION, 0, nullptr, &size));
        std::vector<cl_name_version> extensions(size / sizeof(cl_name_version));
        EXPECT_EQ(CL_SUCCESS, platform->getInfo(CL_PLATFORM_EXTENSIONS_WITH_VERSION, size, extensions.data(), nullptr));
        return containsPeerAccess(extensions);
    }

    static bool containsPeerAccess(const std::vector<cl_name_version> &extensions) {
        return std::any_of(extensions.begin(), extensions.end(), [](const cl_name_version &extension) {
            return strcmp(extension.name, CL_INTEL_PEER_ACCESS_EXTENSION_NAME) == 0;
        });
    }

    DebugManagerStateRestore restorer;
};

using LeoPeerAccessDefaultTest = LeoPeerAccessFixtureBase<-1>;
using LeoPeerAccessEnabledTest = LeoPeerAccessFixtureBase<1>;

TEST_F(LeoPeerAccessDefaultTest, givenDefaultFlagWhenQueryingExtensionsThenPeerAccessIsNotAdvertised) {
    EXPECT_FALSE(deviceExtensionsContainPeerAccess());
    EXPECT_FALSE(deviceExtensionsWithVersionContainPeerAccess());
    EXPECT_FALSE(platformExtensionsContainPeerAccess());
    EXPECT_FALSE(platformExtensionsWithVersionContainPeerAccess());
}

TEST_F(LeoPeerAccessEnabledTest, givenFlagEnabledWhenQueryingExtensionsThenPeerAccessIsAdvertised) {
    EXPECT_TRUE(deviceExtensionsContainPeerAccess());
    EXPECT_TRUE(deviceExtensionsWithVersionContainPeerAccess());
    EXPECT_TRUE(platformExtensionsContainPeerAccess());
    EXPECT_TRUE(platformExtensionsWithVersionContainPeerAccess());
}

struct LeoFp64CapsTest : public ::testing::Test, public OclFixture {
    void SetUp() override {
        hwInfo = *defaultHwInfo;
        hwInfo.capabilityTable.ftrSupportsFP64 = false;
        hwInfo.capabilityTable.ftrSupportsFP64Emulation = false;
        hwInfo.capabilityTable.ftrSupports64BitMath = false;
    }

    void TearDown() override {
        if (platform) {
            OclFixture::tearDown();
        }
    }

    const ClDeviceInfo &createDeviceInfo() {
        DeviceFixture::setUpImpl(&hwInfo);
        platform = new Platform(driverHandle->toHandle());
        return platform->getDevices()[0]->getDeviceInfo();
    }

    DebugManagerStateRestore restorer;
    HardwareInfo hwInfo{};
};

TEST_F(LeoFp64CapsTest, givenNativeFp64And64BitMathWhenCreatingDeviceThenDoubleAndCorrectlyRoundedSingleAreReported) {
    hwInfo.capabilityTable.ftrSupportsFP64 = true;
    hwInfo.capabilityTable.ftrSupports64BitMath = true;
    const auto &deviceInfo = createDeviceInfo();
    EXPECT_NE(0u, deviceInfo.doubleFpConfig);
    EXPECT_EQ(0u, deviceInfo.doubleFpConfig & CL_FP_SOFT_FLOAT);
    EXPECT_NE(0u, deviceInfo.singleFpConfig & CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT);
    EXPECT_EQ(1u, deviceInfo.nativeVectorWidthDouble);
    EXPECT_EQ(1u, deviceInfo.preferredVectorWidthDouble);
}

TEST_F(LeoFp64CapsTest, givenFp64EmulationEnabledWhenCreatingDeviceThenSoftFloatDoubleIsReported) {
    debugManager.flags.NEO_FP64_EMULATION.set(true);
    hwInfo.capabilityTable.ftrSupportsFP64Emulation = true;
    const auto &deviceInfo = createDeviceInfo();
    EXPECT_NE(0u, deviceInfo.doubleFpConfig & CL_FP_SOFT_FLOAT);
    EXPECT_EQ(1u, deviceInfo.nativeVectorWidthDouble);
    EXPECT_EQ(1u, deviceInfo.preferredVectorWidthDouble);
}

TEST_F(LeoFp64CapsTest, givenFp64EmulationSupportedButNotEnabledWhenCreatingDeviceThenDoubleIsNotReported) {
    hwInfo.capabilityTable.ftrSupportsFP64Emulation = true;
    const auto &deviceInfo = createDeviceInfo();
    EXPECT_EQ(0u, deviceInfo.doubleFpConfig);
    EXPECT_EQ(0u, deviceInfo.nativeVectorWidthDouble);
    EXPECT_EQ(0u, deviceInfo.preferredVectorWidthDouble);
}

TEST_F(LeoFp64CapsTest, givenNoFp64But64BitMathWhenCreatingDeviceThenOnlyCorrectlyRoundedSingleIsReported) {
    hwInfo.capabilityTable.ftrSupports64BitMath = true;
    const auto &deviceInfo = createDeviceInfo();
    EXPECT_EQ(0u, deviceInfo.doubleFpConfig);
    EXPECT_NE(0u, deviceInfo.singleFpConfig & CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT);
}

TEST_F(LeoFp64CapsTest, givenFp64ForcedByDebugFlagWhenCreatingDeviceWithoutFp64ThenDoubleAndCorrectlyRoundedSingleAreReported) {
    debugManager.flags.OverrideDefaultFP64Settings.set(1);
    const auto &deviceInfo = createDeviceInfo();
    EXPECT_NE(0u, deviceInfo.doubleFpConfig);
    EXPECT_EQ(0u, deviceInfo.doubleFpConfig & CL_FP_SOFT_FLOAT);
    EXPECT_NE(0u, deviceInfo.singleFpConfig & CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT);
    EXPECT_EQ(1u, deviceInfo.nativeVectorWidthDouble);
}

TEST_F(LeoFp64CapsTest, givenFp64DisabledByDebugFlagWhenCreatingDeviceWithFp64ThenNeitherDoubleNorCorrectlyRoundedSingleIsReported) {
    debugManager.flags.OverrideDefaultFP64Settings.set(0);
    hwInfo.capabilityTable.ftrSupportsFP64 = true;
    hwInfo.capabilityTable.ftrSupports64BitMath = true;
    const auto &deviceInfo = createDeviceInfo();
    EXPECT_EQ(0u, deviceInfo.doubleFpConfig);
    EXPECT_EQ(0u, deviceInfo.singleFpConfig & CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT);
    EXPECT_EQ(0u, deviceInfo.nativeVectorWidthDouble);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
