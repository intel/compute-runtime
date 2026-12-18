/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/compiler_interface/compiler_options.h"
#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/source/device_binary_format/ar/ar.h"
#include "shared/source/device_binary_format/ar/ar_encoder.h"
#include "shared/source/device_binary_format/elf/elf_encoder.h"
#include "shared/source/device_binary_format/elf/ocl_elf.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/kernel/kernel_properties.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/span_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/spirv_test_helper.h"
#include "shared/test/common/mocks/mock_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_compiler_interface.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_modules_zebin.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/kernel/kernel.h"
#include "level_zero/core/source/module/internal_core_program_ext.h"
#include "level_zero/core/source/module/module_build_log.h"
#include "level_zero/core/source/module/modules_package_binary.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_device.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"
#include "level_zero/ze_intel_gpu.h"

#include "platforms.h"

#include <span>
#include <string_view>

namespace L0 {
namespace ult {

class ModuleOnlineCompiled : public DeviceFixture, public testing::Test {
  public:
    void SetUp() override {
        DeviceFixture::setUp();
        debugManager.flags.FailBuildProgramWithStatefulAccess.set(0);

        auto zebinData = std::make_unique<ZebinTestData::ZebinWithL0TestCommonModule>(device->getHwInfo());
        const auto &src = zebinData->storage;

        ze_module_desc_t modDesc = {};
        modDesc.format = ZE_MODULE_FORMAT_NATIVE;
        modDesc.inputSize = static_cast<uint32_t>(src.size());
        modDesc.pInputModule = reinterpret_cast<const uint8_t *>(src.data());
        ze_result_t result = ZE_RESULT_SUCCESS;
        module.reset(whiteboxCast(Module::create(device, &modDesc, nullptr, ModuleType::user, &result)));
        ASSERT_NE(nullptr, module);
    }

    void TearDown() override {
        module.reset(nullptr);
        DeviceFixture::tearDown();
    }
    std::unique_ptr<WhiteBox<L0::Module>> module;
    DebugManagerStateRestore restore;
};

using ModuleTests = Test<DeviceFixture>;

TEST_F(ModuleTests, WhenCreatingBuildOptionsThenOptionsParsedCorrectly) {
    ModuleImp module(device, nullptr, ModuleType::user);

    std::string buildOptions;
    std::string internalBuildOptions;

    module.createBuildOptions("-ze-opt-disable -ze-opt-greater-than-4GB-buffer-required", buildOptions, internalBuildOptions);

    EXPECT_TRUE(NEO::CompilerOptions::contains(buildOptions, NEO::CompilerOptions::optDisable));
    EXPECT_TRUE(NEO::CompilerOptions::contains(internalBuildOptions, NEO::CompilerOptions::greaterThan4gbBuffersRequired));
}

TEST_F(ModuleTests, whenCreatingAutoGrfBuildOptionsThenOptionsParsedCorrectly) {
    ModuleImp module(device, nullptr, ModuleType::user);

    std::string buildOptions;
    std::string internalBuildOptions;

    module.createBuildOptions(BuildOptions::optAutoGrf.data(), buildOptions, internalBuildOptions);

    EXPECT_TRUE(NEO::CompilerOptions::contains(internalBuildOptions, NEO::CompilerOptions::autoGrf));
}

TEST_F(ModuleTests, givenMalformedRegisterFileSizeWhenVerifyingBuildOptionsThenFalseIsReturned) {
    ModuleImp module(device, nullptr, ModuleType::user);

    for (const char *buildFlags : {"-ze-exp-register-file-size=abc", "-ze-exp-register-file-size=", "-ze-exp-register-file-size=99999999999999999999",
                                   "-ze-exp-register-file-size=-1", "-ze-exp-register-file-size=256abc"}) {
        EXPECT_FALSE(module.verifyBuildOptions(buildFlags)) << buildFlags;
    }
}

TEST_F(ModuleTests, givenLibraryCompilationAliasWhenCreatingBuildOptionsThenItIsTranslatedToLibraryCompilationAndFunctionSymbolExportIsEnabled) {
    for (const char *buildFlags : {"-ze-library-compilation", "-ze-take-global-address -ze-library-compilation"}) {
        WhiteBox<::L0::Module> module(device, nullptr, ModuleType::user);
        std::string apiOptions;
        std::string internalOptions;

        module.createBuildOptions(buildFlags, apiOptions, internalOptions);

        EXPECT_TRUE(module.isFunctionSymbolExportEnabled) << buildFlags;
        EXPECT_TRUE(NEO::CompilerOptions::contains(apiOptions, BuildOptions::enableLibraryCompile)) << buildFlags;
        EXPECT_FALSE(NEO::CompilerOptions::contains(apiOptions, BuildOptions::enableLibraryCompileAlias)) << buildFlags;
        EXPECT_FALSE(NEO::CompilerOptions::contains(apiOptions, "-ze")) << buildFlags;
    }
}

struct ModuleFrontendApiOptionsTests : public Test<DeviceFixture> {
    void SetUp() override {
        Test<DeviceFixture>::SetUp();
        mockCompiler = new NEO::MockCompilerInterfaceCaptureBuildOptions();
        device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()]->compilerInterface.reset(mockCompiler);
    }

    void createModule(ze_module_format_t format, const char *buildFlags, const void *pNext) {
        ze_module_desc_t moduleDesc = {ZE_STRUCTURE_TYPE_MODULE_DESC};
        moduleDesc.pNext = pNext;
        moduleDesc.format = format;
        moduleDesc.pInputModule = reinterpret_cast<const uint8_t *>(source);
        moduleDesc.inputSize = strlen(source) + 1;
        moduleDesc.pBuildFlags = buildFlags;

        mockCompiler->buildOptions.clear();
        mockCompiler->frontendBuildOptions.reset();
        ModuleImp module(device, nullptr, ModuleType::user);
        module.initialize(&moduleDesc, device->getNEODevice());
    }

    NEO::MockCompilerInterfaceCaptureBuildOptions *mockCompiler = nullptr;
    const char *source = "kernel void k(global int *p) { p[0] = 1; }";
};

TEST_F(ModuleFrontendApiOptionsTests, givenOclcInputWithBackendOnlyOptionsWhenBuildingModuleThenFrontendOptionsExcludeThemAndApiOptionsAreUnchanged) {
    struct TestCase {
        std::string buildFlags;
        std::string expectedFrontendApiOptions;
        std::string expectedBackendOption;
    };
    std::vector<TestCase> testCases = {
        {"-ze-opt-level=2 -zet-profile-flags 5 -DA=1 -g", "-DA=1 -g", "-ze-opt-level=O2"},
        {"-ze-opt-level 2 -g", "-g", "-ze-opt-level 2"},
        {"-ze-opt-level=0", "", "-ze-opt-level=O0"},
        {"-zet-profile-flags 3 -ze-opt-level -g", "-g", "-zet-profile-flags 3"},
        {"-zet-profile-flags -1 -DB=2", "-DB=2", "-zet-profile-flags -1"},
        {"-ze-kernel-debug-enable -g", "-g", "-ze-kernel-debug-enable"},
    };
    const auto registerFileSizes = device->getProductHelper().getSupportedNumGrfs(device->getNEODevice()->getReleaseHelper());
    if (!registerFileSizes.empty()) {
        const std::string registerFileSize = std::to_string(registerFileSizes[0]);
        testCases.push_back({"-ze-exp-register-file-size=" + registerFileSize + " -g", "-g", "-ze-exp-register-file-size=" + registerFileSize});
        testCases.push_back({"-g -ze-exp-register-file-size " + registerFileSize, "-g", "-ze-exp-register-file-size " + registerFileSize});
    }

    for (const auto &testCase : testCases) {
        createModule(ZE_MODULE_FORMAT_OCLC, testCase.buildFlags.c_str(), nullptr);

        ASSERT_TRUE(mockCompiler->frontendBuildOptions.has_value()) << testCase.buildFlags;
        EXPECT_EQ(testCase.expectedFrontendApiOptions, mockCompiler->frontendBuildOptions.value()) << testCase.buildFlags;
        EXPECT_NE(std::string::npos, mockCompiler->buildOptions.find(testCase.expectedBackendOption)) << testCase.buildFlags;
    }
}

TEST_F(ModuleFrontendApiOptionsTests, givenSpirvInputWhenBuildingModuleThenNoFrontendOptionsArePassed) {
    createModule(ZE_MODULE_FORMAT_IL_SPIRV, "-ze-opt-level=2 -zet-profile-flags 5", nullptr);

    EXPECT_FALSE(mockCompiler->frontendBuildOptions.has_value());
    EXPECT_NE(std::string::npos, mockCompiler->buildOptions.find("-ze-opt-level=O2"));
    EXPECT_NE(std::string::npos, mockCompiler->buildOptions.find("-zet-profile-flags 5"));
}

TEST_F(ModuleFrontendApiOptionsTests, givenOclcInputWithHeadersAndBackendOnlyOptionsWhenCompilingModuleThenFrontendOptionsExcludeThem) {
    L0::ze_module_program_headers_exp_desc_t headersDesc{};
    createModule(ZE_MODULE_FORMAT_OCLC, "-ze-opt-level=1 -DA=1 -zet-profile-flags 2", &headersDesc);

    ASSERT_TRUE(mockCompiler->frontendBuildOptions.has_value());
    EXPECT_EQ("-DA=1", mockCompiler->frontendBuildOptions.value());
    EXPECT_NE(std::string::npos, mockCompiler->buildOptions.find("-ze-opt-level=O1"));
    EXPECT_NE(std::string::npos, mockCompiler->buildOptions.find("-zet-profile-flags 2"));
}

TEST(ModuleDestroyTest, givenIsaAllocationWhenIsModuleDestroyedThenRequireInstructionCacheFlushInCsrThatUsedTheAllocation) {
    EnvironmentWithCsrWrapper environment;
    environment.setCsrType<MockCommandStreamReceiver>();
    const uint32_t rootDeviceIndex = 0u;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    auto *neoMockDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo, rootDeviceIndex);

    auto mockCommandStreamReceiver = static_cast<MockCommandStreamReceiver *>(&neoMockDevice->getGpgpuCommandStreamReceiver());
    mockCommandStreamReceiver->makeResidentParentCall = true;

    MockDeviceImp mockDevice(neoMockDevice);

    auto module = new MockModule{&mockDevice, nullptr, ModuleType::user};
    module->translationUnit.reset(new MockModuleTranslationUnit{&mockDevice});

    auto kernelInfo = new KernelInfo{};
    kernelInfo->heapInfo.pKernelHeap = reinterpret_cast<const void *>(0xdeadbeef0000);
    kernelInfo->heapInfo.kernelHeapSize = static_cast<uint32_t>(0x40);
    module->translationUnit->programInfo.kernelInfos.push_back(kernelInfo);

    module->initializeKernelImmutableData();
    auto &kernelImmData = module->getKernelImmutableDataVector();
    auto csr = mockDevice.getNEODevice()->getEngine(0).commandStreamReceiver;
    csr->makeResident(*kernelImmData[0]->getIsaParentAllocation());

    module->destroy();

    EXPECT_TRUE(mockCommandStreamReceiver->requiresInstructionCacheFlush);
}

TEST(ModuleDestroyTest, givenKernelImmutableDataWithNullIsaAllocationWhenIsModuleDestroyedThenRequiresInstructionCacheFlushIsNotSetInCsr) {
    EnvironmentWithCsrWrapper environment;
    environment.setCsrType<MockCommandStreamReceiver>();
    const uint32_t rootDeviceIndex = 0u;
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo.get();
    auto *neoMockDevice = NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo, rootDeviceIndex);

    auto mockCommandStreamReceiver = static_cast<MockCommandStreamReceiver *>(&neoMockDevice->getGpgpuCommandStreamReceiver());
    mockCommandStreamReceiver->makeResidentParentCall = true;

    MockDeviceImp mockDevice(neoMockDevice);

    auto module = new MockModule{&mockDevice, nullptr, ModuleType::user};
    module->translationUnit.reset(new MockModuleTranslationUnit{&mockDevice});

    auto kernelInfo = new KernelInfo{};
    kernelInfo->heapInfo.pKernelHeap = reinterpret_cast<const void *>(0xdeadbeef0000);
    kernelInfo->heapInfo.kernelHeapSize = static_cast<uint32_t>(0x40);
    module->translationUnit->programInfo.kernelInfos.push_back(kernelInfo);

    module->initializeKernelImmutableData();
    auto &kernelImmData = module->getKernelImmutableDataVector();
    for (auto &data : kernelImmData) {
        data->setIsaParentAllocation(nullptr);
    }

    module->destroy();

    EXPECT_FALSE(mockCommandStreamReceiver->requiresInstructionCacheFlush);
}

TEST(ModuleBuildLog, WhenCreatingModuleBuildLogThenNonNullPointerReturned) {
    auto moduleBuildLog = ModuleBuildLog::create();
    ASSERT_NE(nullptr, moduleBuildLog);

    delete moduleBuildLog;
}

TEST(ModuleBuildLog, WhenDestroyingModuleBuildLogThenSuccessIsReturned) {
    auto moduleBuildLog = ModuleBuildLog::create();
    ASSERT_NE(nullptr, moduleBuildLog);

    auto result = moduleBuildLog->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST(ModuleBuildLog, WhenGettingStringThenLogIsParsedCorrectly) {
    size_t buildLogSize = 0;
    char *buildLog = nullptr;
    const char *errorLog = "Error Log";
    const char *warnLog = "Warn Log";

    auto moduleBuildLog = ModuleBuildLog::create();
    ASSERT_NE(nullptr, moduleBuildLog);

    auto result = moduleBuildLog->getString(&buildLogSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, buildLogSize);

    alignas(16) uint8_t stackBuffer[32] = {};
    ASSERT_LE(buildLogSize, sizeof(stackBuffer));
    buildLog = reinterpret_cast<char *>(stackBuffer);
    result = moduleBuildLog->getString(&buildLogSize, buildLog);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, buildLogSize);

    moduleBuildLog->appendString(errorLog, strlen(errorLog));

    buildLogSize = 0;
    result = moduleBuildLog->getString(&buildLogSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ((strlen(errorLog) + 1), buildLogSize);

    ASSERT_LE(buildLogSize, sizeof(stackBuffer));
    result = moduleBuildLog->getString(&buildLogSize, buildLog);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ((strlen(errorLog) + 1), buildLogSize);
    EXPECT_STREQ("Error Log", buildLog);

    moduleBuildLog->appendString(warnLog, strlen(warnLog));

    buildLogSize = 0;
    result = moduleBuildLog->getString(&buildLogSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ((strlen(errorLog) + strlen("\n") + strlen(warnLog) + 1), buildLogSize);

    ASSERT_LE(buildLogSize, sizeof(stackBuffer));
    result = moduleBuildLog->getString(&buildLogSize, buildLog);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ((strlen(errorLog) + strlen("\n") + strlen(warnLog) + 1), buildLogSize);
    EXPECT_STREQ("Error Log\nWarn Log", buildLog);
    EXPECT_STREQ(buildLog, moduleBuildLog->getBuildLog());

    result = moduleBuildLog->destroy();
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(ModuleTests, WhenCreatingKernelThenSuccessIsReturned) {
    Mock<Module> module(device, nullptr);
    ze_kernel_desc_t desc = {};
    ze_kernel_handle_t kernel = {};

    auto result = zeKernelCreate(module.toHandle(), &desc, &kernel);
    EXPECT_EQ(1u, module.createKernelCalled);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
}

TEST_F(ModuleOnlineCompiled, WhenGettingNativeBinaryThenGenBinaryIsReturned) {
    size_t binarySize = 0;
    uint8_t *binary = nullptr;
    auto result = zeModuleGetNativeBinary(module->toHandle(), &binarySize, nullptr);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(0u, binarySize);

    auto storage = std::make_unique<uint8_t[]>(binarySize);
    binary = storage.get();
    result = zeModuleGetNativeBinary(module->toHandle(), &binarySize, binary);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, memcmp(++binary, "ELF", 3));
}

TEST_F(ModuleOnlineCompiled, WhenCreatingFromNativeBinaryThenGenBinaryIsReturned) {
    size_t binarySize = 0;
    uint8_t *binary = nullptr;
    auto result = module->getNativeBinary(&binarySize, nullptr);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(0u, binarySize);

    auto storage = std::make_unique<uint8_t[]>(binarySize);
    binary = storage.get();
    result = module->getNativeBinary(&binarySize, binary);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, memcmp(++binary, "ELF", 3));

    ze_module_desc_t modDesc = {};
    modDesc.format = ZE_MODULE_FORMAT_NATIVE;
    modDesc.inputSize = binarySize;
    modDesc.pInputModule = reinterpret_cast<const uint8_t *>(storage.get());
    ze_result_t initResult = ZE_RESULT_SUCCESS;
    L0::Module *moduleFromNativeBinary = Module::create(device, &modDesc, nullptr, ModuleType::user, &initResult);
    EXPECT_NE(nullptr, moduleFromNativeBinary);

    delete moduleFromNativeBinary;
}

TEST_F(ModuleOnlineCompiled, givenSetIrBinaryWhenGettingIrBinaryThenIrBinaryIsReturned) {
    auto mockIrBinary = std::make_unique<char[]>(8);
    memcpy_s(mockIrBinary.get(), 8, "IRBINARY", 8);
    module->translationUnit->irBinary.reset(mockIrBinary.release());
    module->translationUnit->irBinarySize = 8;

    size_t binarySize = 0;
    uint8_t *binary = nullptr;
    auto result = module->getIrBinary(&binarySize, nullptr);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_NE(0u, binarySize);

    auto storage = std::make_unique<uint8_t[]>(binarySize);
    binary = storage.get();
    result = module->getIrBinary(&binarySize, binary);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0, memcmp(binary, "IRBINARY", 8));
}

TEST_F(ModuleOnlineCompiled, GivenKernelThenThreadGroupParametersAreCorrect) {
    ze_kernel_desc_t kernelDesc = {};

    kernelDesc.pKernelName = "memcpy_bytes_attr";

    ze_result_t res = ZE_RESULT_SUCCESS;
    auto kernel = std::unique_ptr<Kernel>(whiteboxCast(Kernel::create(
        module.get(), &kernelDesc, &res)));
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    ASSERT_NE(nullptr, kernel);

    auto result = kernel->setGroupSize(5u, 3u, 13u);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(kernel->getThreadExecutionMask(), 7u);
    EXPECT_EQ(kernel->getNumThreadsPerThreadGroup(), 7u);
}

TEST_F(ModuleOnlineCompiled, GivenKernelThenCorrectPropertiesAreReturned) {
    ze_kernel_desc_t kernelDesc = {};
    kernelDesc.pKernelName = "memcpy_bytes_attr";

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto kernel = std::unique_ptr<Kernel>(whiteboxCast(Kernel::create(
        module.get(), &kernelDesc, &result)));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, kernel);

    uint32_t groupSizeX = 5u;
    uint32_t groupSizeY = 3u;
    uint32_t groupSizeZ = 13u;
    result = kernel->setGroupSize(groupSizeX, groupSizeY, groupSizeZ);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    ze_kernel_properties_t properties = {};

    size_t kernelNameSize = 0;
    result = kernel->getKernelName(&kernelNameSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    auto kernelName = std::make_unique<char[]>(sizeof(char) * kernelNameSize);
    result = kernel->getKernelName(&kernelNameSize, kernelName.get());
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    int compResult = memcmp(kernelDesc.pKernelName,
                            kernelName.get(), sizeof(*kernelDesc.pKernelName));
    EXPECT_EQ(0, compResult);

    result = kernel->getProperties(&properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);

    EXPECT_EQ(0U, properties.requiredGroupSizeX);
    EXPECT_EQ(0U, properties.requiredGroupSizeY);
    EXPECT_EQ(0U, properties.requiredGroupSizeZ);

    EXPECT_EQ(2u, properties.numKernelArgs);
}

TEST_F(ModuleOnlineCompiled, GivenKernelThenCorrectAttributesAreReturned) {
    ze_kernel_desc_t kernelDesc = {};
    kernelDesc.pKernelName = "memcpy_bytes_attr";

    ze_result_t result = ZE_RESULT_SUCCESS;
    auto kernel = std::unique_ptr<Kernel>(whiteboxCast(Kernel::create(
        module.get(), &kernelDesc, &result)));
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    ASSERT_NE(nullptr, kernel);

    ze_kernel_indirect_access_flags_t indirectFlags;
    result = kernel->getIndirectAccess(&indirectFlags);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(0u, indirectFlags);

    const char attributeString[] = "work_group_size_hint(1,1,1)";
    uint32_t strSize = 0;

    result = kernel->getSourceAttributes(&strSize, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(strlen(attributeString) + 1, strSize);

    alignas(16) uint8_t stackBuffer[32] = {};
    ASSERT_LE(sizeof(char) * strSize, sizeof(stackBuffer));
    char *attributes = reinterpret_cast<char *>(stackBuffer);
    result = kernel->getSourceAttributes(&strSize, &attributes);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_STREQ(attributeString, attributes);
}

TEST_F(ModuleTests, givenLargeGrfFlagSetWhenCreatingModuleThenOverrideInternalFlags) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceLargeGrfCompilationMode.set(true);

    auto pMockCompilerInterface = new MockCompilerInterface;
    auto &rootDeviceEnvironment = this->neoDevice->executionEnvironment->rootDeviceEnvironments[this->neoDevice->getRootDeviceIndex()];
    rootDeviceEnvironment->compilerInterface.reset(pMockCompilerInterface);

    auto zebinData = std::make_unique<ZebinTestData::ZebinWithL0TestCommonModule>(device->getHwInfo());
    const auto &src = zebinData->storage;

    ze_module_desc_t moduleDesc = {};
    moduleDesc.format = ZE_MODULE_FORMAT_IL_SPIRV;
    moduleDesc.pInputModule = src.data();
    moduleDesc.inputSize = src.size();

    auto mockTranslationUnit = new MockModuleTranslationUnit(device);
    mockTranslationUnit->processUnpackedBinaryCallBase = false;
    Module module(device, nullptr, ModuleType::user);

    module.translationUnit.reset(mockTranslationUnit);

    ze_result_t result = ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    result = module.initialize(&moduleDesc, neoDevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockTranslationUnit->processUnpackedBinaryCalled, 1u);

    EXPECT_NE(pMockCompilerInterface->inputInternalOptions.find("-cl-intel-256-GRF-per-thread"), std::string::npos);
    EXPECT_EQ(pMockCompilerInterface->inputInternalOptions.find("-cl-intel-128-GRF-per-thread"), std::string::npos);
}

TEST_F(ModuleTests, givenAutoGrfFlagSetWhenCreatingModuleThenOverrideInternalFlags) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceAutoGrfCompilationMode.set(1);

    auto pMockCompilerInterface = new MockCompilerInterface;
    auto &rootDeviceEnvironment = this->neoDevice->executionEnvironment->rootDeviceEnvironments[this->neoDevice->getRootDeviceIndex()];
    rootDeviceEnvironment->compilerInterface.reset(pMockCompilerInterface);

    auto zebinData = std::make_unique<ZebinTestData::ZebinWithL0TestCommonModule>(device->getHwInfo());
    const auto &src = zebinData->storage;

    ze_module_desc_t moduleDesc = {};
    moduleDesc.format = ZE_MODULE_FORMAT_IL_SPIRV;
    moduleDesc.pInputModule = src.data();
    moduleDesc.inputSize = src.size();

    auto mockTranslationUnit = new MockModuleTranslationUnit(device);
    mockTranslationUnit->processUnpackedBinaryCallBase = false;
    Module module(device, nullptr, ModuleType::user);

    module.translationUnit.reset(mockTranslationUnit);

    ze_result_t result = ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    result = module.initialize(&moduleDesc, neoDevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockTranslationUnit->processUnpackedBinaryCalled, 1u);

    EXPECT_NE(pMockCompilerInterface->receivedApiOptions.find("-cl-intel-enable-auto-large-GRF-mode"), std::string::npos);
    EXPECT_EQ(pMockCompilerInterface->receivedApiOptions.find("-cl-intel-256-GRF-per-thread"), std::string::npos);
}

TEST_F(ModuleTests, givenDefaultGrfFlagSetWhenCreatingModuleThenOverrideInternalFlags) {
    DebugManagerStateRestore restorer;
    debugManager.flags.ForceDefaultGrfCompilationMode.set(true);

    auto pMockCompilerInterface = new MockCompilerInterface;
    auto &rootDeviceEnvironment = this->neoDevice->executionEnvironment->rootDeviceEnvironments[this->neoDevice->getRootDeviceIndex()];
    rootDeviceEnvironment->compilerInterface.reset(pMockCompilerInterface);

    auto zebinData = std::make_unique<ZebinTestData::ZebinWithL0TestCommonModule>(device->getHwInfo());
    const auto &src = zebinData->storage;

    ze_module_desc_t moduleDesc = {};
    moduleDesc.format = ZE_MODULE_FORMAT_IL_SPIRV;
    moduleDesc.pInputModule = src.data();
    moduleDesc.inputSize = src.size();

    auto mockTranslationUnit = new MockModuleTranslationUnit(device);
    mockTranslationUnit->processUnpackedBinaryCallBase = false;
    Module module(device, nullptr, ModuleType::user);

    module.translationUnit.reset(mockTranslationUnit);

    ze_result_t result = ZE_RESULT_ERROR_MODULE_BUILD_FAILURE;
    result = module.initialize(&moduleDesc, neoDevice);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockTranslationUnit->processUnpackedBinaryCalled, 1u);

    EXPECT_EQ(pMockCompilerInterface->inputInternalOptions.find("-cl-intel-256-GRF-per-thread"), std::string::npos);
    EXPECT_NE(pMockCompilerInterface->inputInternalOptions.find("-cl-intel-128-GRF-per-thread"), std::string::npos);
}

TEST_F(ModuleTests, givenFP64EmulationDisabledWhenCreatingModuleThenEnableFP64GenEmuOptionIsNotPresent) {
    DebugManagerStateRestore restorer;
    ASSERT_FALSE(NEO::debugManager.flags.NEO_FP64_EMULATION.get());

    auto cip = new NEO::MockCompilerInterfaceCaptureBuildOptions();
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()]->compilerInterface.reset(cip);

    uint8_t binary[10];
    ze_module_desc_t moduleDesc = {};
    moduleDesc.format = ZE_MODULE_FORMAT_IL_SPIRV;
    moduleDesc.pInputModule = binary;
    moduleDesc.inputSize = 10;

    ModuleBuildLog *moduleBuildLog = nullptr;

    auto module = std::unique_ptr<L0::ModuleImp>(new L0::ModuleImp(device, moduleBuildLog, ModuleType::builtin));
    ASSERT_NE(nullptr, module.get());
    module->initialize(&moduleDesc, device->getNEODevice());

    EXPECT_FALSE(CompilerOptions::contains(cip->buildInternalOptions, BuildOptions::enableFP64GenEmu));
};

TEST_F(ModuleTests, givenFP64EmulationEnabledWhenCreatingModuleThenEnableFP64GenEmuOptionIsPresent) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.NEO_FP64_EMULATION.set(true);

    auto cip = new NEO::MockCompilerInterfaceCaptureBuildOptions();
    device->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[device->getRootDeviceIndex()]->compilerInterface.reset(cip);

    uint8_t binary[10];
    ze_module_desc_t moduleDesc = {};
    moduleDesc.format = ZE_MODULE_FORMAT_IL_SPIRV;
    moduleDesc.pInputModule = binary;
    moduleDesc.inputSize = 10;

    ModuleBuildLog *moduleBuildLog = nullptr;

    auto module = std::unique_ptr<L0::ModuleImp>(new L0::ModuleImp(device, moduleBuildLog, ModuleType::builtin));
    ASSERT_NE(nullptr, module.get());
    module->initialize(&moduleDesc, device->getNEODevice());

    EXPECT_TRUE(CompilerOptions::contains(cip->buildInternalOptions, BuildOptions::enableFP64GenEmu));
};

struct MockModuleTranslationUnitTrackProcessUnpacked : public L0::ModuleTranslationUnit {
    using L0::ModuleTranslationUnit::ModuleTranslationUnit;

    ze_result_t processUnpackedBinary() override {
        ++processUnpackedBinaryCalled;
        return ZE_RESULT_SUCCESS;
    }
    uint32_t processUnpackedBinaryCalled = 0u;
};

struct MockModuleTranslationUnitCaptureCompileArgs : public L0::ModuleTranslationUnit {
    using L0::ModuleTranslationUnit::ModuleTranslationUnit;

    ze_result_t compileGenBinary(NEO::TranslationInput &inputArgs,
                                 CompilationMode compilationMode) override {
        capturedOutType = inputArgs.outType;
        capturedStaticLink = (compilationMode == CompilationMode::staticLink);
        capturedCreateLibrary = (compilationMode == CompilationMode::createLibrary);
        ++compileGenBinaryCalled;
        return ZE_RESULT_SUCCESS;
    }

    IGC::CodeType::CodeType_t capturedOutType = IGC::CodeType::undefined;
    bool capturedStaticLink = false;
    bool capturedCreateLibrary = false;
    uint32_t compileGenBinaryCalled = 0u;
};

TEST_F(ModuleTests, givenCompileGenBinaryCalledWithCreateLibraryTrueThenCreateLibraryCalledAndProcessUnpackedBinaryNotCalled) {
    auto mockCompilerInterface = new MockCompilerInterface();
    auto &rootDeviceEnv = *neoDevice->getExecutionEnvironment()
                               ->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnv.compilerInterface.reset(mockCompilerInterface);

    MockModuleTranslationUnitTrackProcessUnpacked tu(device);

    NEO::TranslationInput inputArgs{IGC::CodeType::elf, IGC::CodeType::llvmBc};

    ze_result_t result = tu.compileGenBinary(inputArgs, ModuleTranslationUnit::CompilationMode::createLibrary);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, mockCompilerInterface->createLibraryCallCount);
    EXPECT_EQ(0u, static_cast<uint32_t>(
                      mockCompilerInterface->receivedApiOptions.empty() ? 0 : 1));
    EXPECT_EQ(0u, tu.processUnpackedBinaryCalled);
};

TEST_F(ModuleTests, givenStaticLinkSpirVAndLlvmBcWithCreateLibraryOptionThenOutTypeIsLlvmBc) {
    auto mockCompilerInterface = new MockCompilerInterface();
    auto &rootDeviceEnv = *neoDevice->getExecutionEnvironment()
                               ->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnv.compilerInterface.reset(mockCompilerInterface);

    MockModuleTranslationUnitCaptureCompileArgs tu(device);

    const uint8_t dummySpirv[] = {0x03, 0x02, 0x23, 0x07, 0x00, 0x00, 0x00, 0x00};
    std::vector<const char *> inputSpirVs = {reinterpret_cast<const char *>(dummySpirv)};
    std::vector<uint32_t> inputModuleSizes = {static_cast<uint32_t>(sizeof(dummySpirv))};
    std::vector<const ze_module_constants_t *> specConstants = {};
    std::vector<const char *> inputLlvmBcs = {};
    std::vector<uint32_t> inputLlvmBcSizes = {};

    const char *buildOptions = NEO::CompilerOptions::createLibrary.data();

    ze_result_t result = tu.staticLinkSpirVAndLlvmBc(
        inputSpirVs, inputModuleSizes,
        buildOptions, /*internalBuildOptions=*/nullptr,
        specConstants,
        inputLlvmBcs, inputLlvmBcSizes);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, tu.compileGenBinaryCalled);
    EXPECT_EQ(IGC::CodeType::llvmBc, tu.capturedOutType);
    EXPECT_TRUE(tu.capturedCreateLibrary);
};

TEST_F(ModuleTests, givenStaticLinkSpirVAndLlvmBcWithoutCreateLibraryOptionThenOutTypeIsOclGenBin) {
    auto mockCompilerInterface = new MockCompilerInterface();
    auto &rootDeviceEnv = *neoDevice->getExecutionEnvironment()
                               ->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnv.compilerInterface.reset(mockCompilerInterface);

    MockModuleTranslationUnitCaptureCompileArgs tu(device);

    const uint8_t dummySpirv[] = {0x03, 0x02, 0x23, 0x07, 0x00, 0x00, 0x00, 0x00};
    std::vector<const char *> inputSpirVs = {reinterpret_cast<const char *>(dummySpirv)};
    std::vector<uint32_t> inputModuleSizes = {static_cast<uint32_t>(sizeof(dummySpirv))};
    std::vector<const ze_module_constants_t *> specConstants = {};
    std::vector<const char *> inputLlvmBcs = {};
    std::vector<uint32_t> inputLlvmBcSizes = {};

    ze_result_t result = tu.staticLinkSpirVAndLlvmBc(
        inputSpirVs, inputModuleSizes,
        /*buildOptions=*/nullptr, /*internalBuildOptions=*/nullptr,
        specConstants,
        inputLlvmBcs, inputLlvmBcSizes);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, tu.compileGenBinaryCalled);
    EXPECT_EQ(IGC::CodeType::oclGenBin, tu.capturedOutType);
    EXPECT_TRUE(tu.capturedStaticLink);
};

TEST_F(ModuleTests, givenBuildFromSourceWithHeadersWithoutCreateLibraryOptionThenOutTypeIsUndefined) {
    auto mockCompilerInterface = new MockCompilerInterface();
    auto &rootDeviceEnv = *neoDevice->getExecutionEnvironment()
                               ->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnv.compilerInterface.reset(mockCompilerInterface);

    MockModuleTranslationUnitCaptureCompileArgs tu(device);
    tu.capturedOutType = IGC::CodeType::invalid;

    const char source[] = "constant float foo = 9.6F;\n";
    ze_result_t result = tu.buildFromSourceWithHeaders(ZE_MODULE_FORMAT_OCLC, source, sizeof(source),
                                                       nullptr, nullptr,
                                                       {}, {}, {});

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, tu.compileGenBinaryCalled);
    EXPECT_EQ(IGC::CodeType::undefined, tu.capturedOutType);
    EXPECT_FALSE(tu.capturedCreateLibrary);
};

TEST_F(ModuleTests, givenBuildFromSourceWithHeadersWithCreateLibraryOptionThenOutTypeIsLlvmBc) {
    auto mockCompilerInterface = new MockCompilerInterface();
    auto &rootDeviceEnv = *neoDevice->getExecutionEnvironment()
                               ->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()];
    rootDeviceEnv.compilerInterface.reset(mockCompilerInterface);

    MockModuleTranslationUnitCaptureCompileArgs tu(device);

    const char source[] = "constant float foo = 9.6F;\n";
    ze_result_t result = tu.buildFromSourceWithHeaders(ZE_MODULE_FORMAT_OCLC, source, sizeof(source),
                                                       NEO::CompilerOptions::createLibrary.data(), nullptr,
                                                       {}, {}, {});

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(1u, tu.compileGenBinaryCalled);
    EXPECT_EQ(IGC::CodeType::llvmBc, tu.capturedOutType);
    EXPECT_TRUE(tu.capturedCreateLibrary);
};

TEST_F(ModuleTests, givenIsLlvmBcWhenFlagIsNotSetThenReturnsFalse) {
    WhiteBox<L0::Module> module(device, nullptr, ModuleType::user);
    EXPECT_FALSE(module.isLlvmBc());
};

TEST_F(ModuleTests, givenIsLlvmBcWhenFlagIsSetThenReturnsTrue) {
    WhiteBox<L0::Module> module(device, nullptr, ModuleType::user);
    module.isLlvmBitcode = true;
    EXPECT_TRUE(module.isLlvmBc());
};

constexpr std::string_view pisaSample = R"PISA(
  .kernel @k(.param[8] .addrspace(global) %arg0, .param[8] .addrspace(global) %arg1)
  {
    .reg .64b %r0, %r1, %r2, %r3, %r4;
    .reg .64b %r5, %r6;
    .reg .32b %r7;
    ld.param.64b %r0, [%arg0];
    ld.param.64b %r1, [%arg1];
    zext.64b.32b   %r2, %localid.x;
    umad.full.32b   %r3, %localsize.x, %groupid.x, %r2;
    ld.const.64b   %r4, [%implargbuffer + 48];
    iadd.64b   %r5, %r3, %r4;
    shl.64b   %r6, %r5, 2;
    ld.global.32b   %r7, [%r1 + %r6];
    st.global.32b   [%r0 + %r6], %r7;
    return;
  }
)PISA";

using PisaInputTest = Test<DeviceFixture>;

TEST_F(PisaInputTest, GivenPisaInputWithUnknownFormatWhenCreatingModuleThenInvalidEnumeratorErrorIsReturned) {
    MockModule mod{this->device, nullptr, L0::ModuleType::user};
    ze_module_desc_t desc = {.stype = ZE_STRUCTURE_TYPE_MODULE_DESC};
    desc.pInputModule = reinterpret_cast<const uint8_t *>(pisaSample.data());
    desc.inputSize = pisaSample.size();
    desc.format = ZE_MODULE_FORMAT_FORCE_UINT32;
    auto res = mod.initialize(&desc, this->device->getNEODevice());
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, res);
}

TEST_F(PisaInputTest, GivenPisaInputWhenCreatingModuleThenProperIntermediateCodeTypeIsUsed) {
    struct MockTU : ModuleTranslationUnit {
        using ModuleTranslationUnit::ModuleTranslationUnit;

        ze_result_t buildFromIntermediate(IGC::CodeType::CodeType_t intermediateType, const char *input, uint32_t inputSize, const char *buildOptions, const char *internalBuildOptions,
                                          const ze_module_constants_t *pConstants) override {
            intermediateTypeUsed = intermediateType;
            return ZE_RESULT_SUCCESS;
        }

        IGC::CodeType::CodeType_t intermediateTypeUsed = IGC::CodeType::invalid;
    } *mockTranslationUnit = nullptr;

    MockModule mod{this->device, nullptr, L0::ModuleType::user};
    {
        auto mtu = std::make_unique<MockTU>(this->device);
        mockTranslationUnit = mtu.get();
        mod.translationUnit = std::move(mtu);
    }
    ze_module_desc_t desc = {.stype = ZE_STRUCTURE_TYPE_MODULE_DESC};
    desc.pInputModule = reinterpret_cast<const uint8_t *>(pisaSample.data());
    desc.inputSize = pisaSample.size();
    desc.format = ZE_MODULE_FORMAT_PISA;
    auto res = mod.initialize(&desc, this->device->getNEODevice());
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(NEO::pisaCodeType, mockTranslationUnit->intermediateTypeUsed);
}

TEST_F(PisaInputTest, GivenPisaInputWithSpecializationConstantsWhenCreatingModuleThenConstantsAreForwardedToTheBuild) {
    struct MockTU : ModuleTranslationUnit {
        using ModuleTranslationUnit::ModuleTranslationUnit;

        ze_result_t buildFromIntermediate(IGC::CodeType::CodeType_t intermediateType, const char *input, uint32_t inputSize, const char *buildOptions, const char *internalBuildOptions,
                                          const ze_module_constants_t *pConstants) override {
            constantsReceived = pConstants;
            return ZE_RESULT_SUCCESS;
        }

        const ze_module_constants_t *constantsReceived = nullptr;
    } *mockTranslationUnit = nullptr;

    MockModule mod{this->device, nullptr, L0::ModuleType::user};
    {
        auto mtu = std::make_unique<MockTU>(this->device);
        mockTranslationUnit = mtu.get();
        mod.translationUnit = std::move(mtu);
    }

    uint32_t constantId = 0u;
    uint64_t constantValue = 42u;
    const void *constantValuePtr = &constantValue;
    ze_module_constants_t specConstants = {};
    specConstants.numConstants = 1u;
    specConstants.pConstantIds = &constantId;
    specConstants.pConstantValues = &constantValuePtr;

    ze_module_desc_t desc = {.stype = ZE_STRUCTURE_TYPE_MODULE_DESC};
    desc.pInputModule = reinterpret_cast<const uint8_t *>(pisaSample.data());
    desc.inputSize = pisaSample.size();
    desc.format = ZE_MODULE_FORMAT_PISA;
    desc.pConstants = &specConstants;

    auto res = mod.initialize(&desc, this->device->getNEODevice());
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);
    EXPECT_EQ(&specConstants, mockTranslationUnit->constantsReceived);
}

TEST_F(PisaInputTest, GivenPisaInputWithSpecializationConstantsWhenBuildingThenConstantsAreDiscoveredUsingPisaCodeType) {
    auto neoDevice = this->device->getNEODevice();
    auto mockCompiler = new MockCompilerInterfaceWithSpecConstants<uint32_t, uint64_t>(1u);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->compilerInterface.reset(mockCompiler);

    MockModuleTranslationUnit translationUnit{this->device};
    translationUnit.processUnpackedBinaryCallBase = false;

    uint32_t constantId = mockCompiler->moduleSpecConstantsIds[0];
    uint64_t constantValue = 42u;
    const void *constantValuePtr = &constantValue;
    ze_module_constants_t specConstants = {};
    specConstants.numConstants = 1u;
    specConstants.pConstantIds = &constantId;
    specConstants.pConstantValues = &constantValuePtr;

    translationUnit.buildFromIntermediate(NEO::pisaCodeType, pisaSample.data(), static_cast<uint32_t>(pisaSample.size()), "", "", &specConstants);
    EXPECT_EQ(NEO::pisaCodeType, mockCompiler->receivedSpecConstantsCodeType);
    EXPECT_EQ(constantValue, translationUnit.specConstantsValues[constantId]);
}

TEST_F(PisaInputTest, GivenPisaInputWithNonNullEmptySpecializationConstantsWhenBuildingThenSpecConstantsInfoIsNotQueried) {
    auto neoDevice = this->device->getNEODevice();
    auto mockCompiler = new MockCompilerInterfaceWithSpecConstants<uint32_t, uint64_t>(0u);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->compilerInterface.reset(mockCompiler);

    MockModuleTranslationUnit translationUnit{this->device};
    translationUnit.processUnpackedBinaryCallBase = false;

    ze_module_constants_t specConstants = {};
    ASSERT_EQ(0u, specConstants.numConstants);

    translationUnit.buildFromIntermediate(NEO::pisaCodeType, pisaSample.data(), static_cast<uint32_t>(pisaSample.size()), "", "", &specConstants);
    EXPECT_EQ(0u, mockCompiler->getSpecConstantsInfoCalled);
    EXPECT_TRUE(translationUnit.specConstantsValues.empty());
}

struct ModuleIgcaTargetTest : Test<DeviceFixture> {
    struct TranslationUnitWithoutCompilation : MockModuleTranslationUnit {
        using MockModuleTranslationUnit::MockModuleTranslationUnit;

        ze_result_t compileGenBinary(NEO::TranslationInput &inputArgs, CompilationMode compilationMode) override {
            ++compileGenBinaryCalled;
            return ZE_RESULT_SUCCESS;
        }

        uint32_t compileGenBinaryCalled = 0u;
    };

    void SetUp() override {
        debugManager.flags.EnableIgcaTargetProperties.set(1);
        Test<DeviceFixture>::SetUp();
        auto hwInfo = this->device->getHwInfo();
        this->device->getCompilerProductHelper().adjustHwInfoForIgc(hwInfo);
        this->machine = static_cast<uint16_t>(hwInfo.platform.eProductFamily);
        NEO::HardwareIpVersion ipVersionWithoutIgcaTarget(AOT::TGL);
        ipVersionWithoutIgcaTarget.architecture = 0x3ff;
        debugManager.flags.OverrideHwIpVersion.set(static_cast<int32_t>(ipVersionWithoutIgcaTarget.value));
    }

    std::unique_ptr<MockModule> createModule() {
        auto module = std::make_unique<MockModule>(this->device, nullptr, L0::ModuleType::user);
        auto translationUnit = std::make_unique<TranslationUnitWithoutCompilation>(this->device);
        translationUnit->processUnpackedBinaryCallBase = false;
        module->translationUnit = std::move(translationUnit);
        return module;
    }

    static TranslationUnitWithoutCompilation &getTranslationUnit(MockModule &module) {
        return static_cast<TranslationUnitWithoutCompilation &>(*module.translationUnit);
    }

    ze_result_t initializeModule(MockModule &module, ze_module_format_t format, std::span<const uint8_t> input) {
        ze_module_desc_t desc = {.stype = ZE_STRUCTURE_TYPE_MODULE_DESC, .format = format, .inputSize = input.size(), .pInputModule = input.data()};
        return module.initialize(&desc, this->device->getNEODevice());
    }

    void expectIncompatibleIgcaTargetReported(MockModule &module, const std::string &igcaTargetName) {
        const auto expectedMessage = "IGCA target " + igcaTargetName + " of the module is not supported by the device\n";
        EXPECT_NE(std::string::npos, module.translationUnit->buildLog.find(expectedMessage));
        const char *errorDescription = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, this->device->getDriverHandle()->getErrorDescription(&errorDescription));
        EXPECT_STREQ(expectedMessage.c_str(), errorDescription);
    }

    static std::span<const uint8_t> toBytes(const std::vector<uint32_t> &spirv) {
        return reinterpretSpan<const uint8_t>(spirv);
    }

    static std::span<const uint8_t> toBytes(std::string_view pisa) {
        return reinterpretSpan<const uint8_t>(pisa);
    }

    IgcaTarget getIgcaTarget(MockModule &module) {
        ze_module_igca_target_ext_properties_t igcaTargetProperties = {ZE_STRUCTURE_TYPE_MODULE_IGCA_TARGET_EXT_PROPERTIES};
        igcaTargetProperties.target = std::numeric_limits<uint32_t>::max();
        igcaTargetProperties.featureSets = std::numeric_limits<uint32_t>::max();
        ze_module_properties_t moduleProperties = {ZE_STRUCTURE_TYPE_MODULE_PROPERTIES, &igcaTargetProperties};
        EXPECT_EQ(ZE_RESULT_SUCCESS, module.getProperties(&moduleProperties));
        return {igcaTargetProperties.target, igcaTargetProperties.featureSets};
    }

    DebugManagerStateRestore restorer;
    uint16_t machine = 0;
};

TEST_F(ModuleIgcaTargetTest, GivenSpirvOrPisaWithIgcaTargetWhenCreatingModuleThenModulePropertiesReturnItsIgcaTarget) {
    const auto spirv = NEO::createSpirvWithIgcaTarget(15, 0x3);
    constexpr std::string_view pisa = ".version 1.0;\n.target 60c;\n";
    const struct {
        ze_module_format_t format;
        std::span<const uint8_t> input;
        IgcaTarget expectedIgcaTarget;
    } testCases[] = {
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv), {15, IgcaFeatureSet::render | IgcaFeatureSet::exact}},
        {ZE_MODULE_FORMAT_PISA, toBytes(pisa), {60, IgcaFeatureSet::compute}},
        {ZE_MODULE_FORMAT_PISA, toBytes(pisaSample), {}},
    };

    for (const auto &testCase : testCases) {
        auto module = createModule();
        ze_module_desc_t desc = {.stype = ZE_STRUCTURE_TYPE_MODULE_DESC};
        desc.format = testCase.format;
        desc.pInputModule = testCase.input.data();
        desc.inputSize = testCase.input.size();
        ASSERT_EQ(ZE_RESULT_SUCCESS, module->initialize(&desc, this->device->getNEODevice()));
        EXPECT_EQ(testCase.expectedIgcaTarget, getIgcaTarget(*module));
    }
}

TEST_F(ModuleIgcaTargetTest, GivenDeviceBinaryWhenCreatingModuleThenModulePropertiesReturnIgcaTargetOfItsOwnSpirvOrZeInfoOrNone) {
    const auto spirv = NEO::createSpirvWithIgcaTarget(20, 0x5);
    const auto zeInfoWithIgcaTarget = std::string{"---\nversion : '"} + versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion) + "'\nigca_target : 40r" + ZebinTestData::ValidEmptyProgram<>::defaultZeInfo;
    ZebinTestData::ValidEmptyProgram<> zebinWithoutIr;
    zebinWithoutIr.elfHeader->machine = this->machine;
    ZebinTestData::ValidEmptyProgram<> zebinWithZeInfoIgcaTarget(zeInfoWithIgcaTarget);
    zebinWithZeInfoIgcaTarget.elfHeader->machine = this->machine;
    ZebinTestData::ValidEmptyProgram<> zebinWithSpirv(zeInfoWithIgcaTarget);
    zebinWithSpirv.elfHeader->machine = this->machine;
    zebinWithSpirv.appendSection(NEO::Zebin::Elf::SHT_ZEBIN_SPIRV, NEO::Zebin::Elf::SectionNames::spv, reinterpretSpan<const uint8_t>(spirv));

    const struct {
        const std::vector<uint8_t> &zebin;
        IgcaTarget expectedIgcaTarget;
    } testCases[] = {
        {zebinWithSpirv.storage, {20, IgcaFeatureSet::compute | IgcaFeatureSet::exact}},
        {zebinWithZeInfoIgcaTarget.storage, {40, IgcaFeatureSet::render}},
        {zebinWithoutIr.storage, {}},
    };

    for (const auto &testCase : testCases) {
        auto module = createModule();
        ASSERT_EQ(ZE_RESULT_SUCCESS, module->translationUnit->createFromNativeBinary(reinterpret_cast<const char *>(testCase.zebin.data()), testCase.zebin.size(), ""));
        EXPECT_EQ(testCase.expectedIgcaTarget, getIgcaTarget(*module));
    }
}

TEST_F(ModuleIgcaTargetTest, GivenFatBinaryWithDeviceBinaryWithoutIrAndGenericIrWhenCreatingModuleThenIgcaTargetOfGenericIrIsReturnedOnlyAfterRebuildingFromIt) {
    const auto spirv = NEO::createSpirvWithIgcaTarget(15, 0x3);
    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> genericIrEncoder;
    genericIrEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;
    genericIrEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, reinterpretSpan<const uint8_t>(spirv));

    ZebinTestData::ValidEmptyProgram<> zebinWithoutIr(std::string{"---\nversion : '"} + versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion) + "'\nigca_target : 10r" + ZebinTestData::ValidEmptyProgram<>::defaultZeInfo);
    zebinWithoutIr.elfHeader->machine = this->machine;
    NEO::Ar::ArEncoder arEncoder{true};
    ASSERT_TRUE(arEncoder.appendFileEntry(std::string("64.") + NEO::hardwarePrefix[this->device->getHwInfo().platform.eProductFamily], zebinWithoutIr.storage));
    ASSERT_TRUE(arEncoder.appendFileEntry(NEO::Ar::SpecialFileNames::genericIr, genericIrEncoder.encode()));
    const auto fatBinary = arEncoder.encode();

    const struct {
        bool rebuild;
        IgcaTarget expectedIgcaTarget;
    } testCases[] = {
        {false, {10, IgcaFeatureSet::render}},
        {true, {15, IgcaFeatureSet::render | IgcaFeatureSet::exact}},
    };

    for (const auto &testCase : testCases) {
        debugManager.flags.RebuildPrecompiledKernels.set(testCase.rebuild);
        auto module = createModule();
        ASSERT_EQ(ZE_RESULT_SUCCESS, module->translationUnit->createFromNativeBinary(reinterpret_cast<const char *>(fatBinary.data()), fatBinary.size(), ""));
        EXPECT_EQ(testCase.expectedIgcaTarget, getIgcaTarget(*module));
    }
}

TEST_F(ModuleIgcaTargetTest, GivenSeveralInputsWhenStaticLinkingModuleThenModulePropertiesReturnIgcaTargetOnlyIfAllInputsHaveTheSameOne) {
    const auto spirv15ra = NEO::createSpirvWithIgcaTarget(15, 0x3);
    const auto spirv20ca = NEO::createSpirvWithIgcaTarget(20, 0x5);
    const auto spirvWithoutIgcaTarget = NEO::createSpirvWithIgcaTarget(15, 0x3, NEO::IgcaInstructionPlacement::insideFunction);
    const char llvmBc[] = "BC\xc0\xde";
    const struct {
        std::vector<const std::vector<uint32_t> *> spirvs;
        bool withLlvmBc;
        IgcaTarget expectedIgcaTarget;
    } testCases[] = {
        {{&spirv15ra, &spirv15ra}, false, {15, IgcaFeatureSet::render | IgcaFeatureSet::exact}},
        {{&spirv15ra, &spirv20ca}, false, {}},
        {{&spirv15ra, &spirvWithoutIgcaTarget}, false, {}},
        {{&spirv15ra}, true, {}},
    };

    for (const auto &testCase : testCases) {
        std::vector<const char *> inputSpirvs;
        std::vector<uint32_t> inputSpirvSizes;
        for (const auto spirv : testCase.spirvs) {
            inputSpirvs.push_back(reinterpret_cast<const char *>(spirv->data()));
            inputSpirvSizes.push_back(static_cast<uint32_t>(spirv->size() * sizeof(uint32_t)));
        }
        std::vector<const char *> inputLlvmBcs;
        std::vector<uint32_t> inputLlvmBcSizes;
        if (testCase.withLlvmBc) {
            inputLlvmBcs.push_back(llvmBc);
            inputLlvmBcSizes.push_back(sizeof(llvmBc));
        }

        auto module = createModule();
        ASSERT_EQ(ZE_RESULT_SUCCESS, module->translationUnit->staticLinkSpirVAndLlvmBc(inputSpirvs, inputSpirvSizes, "", "", {}, inputLlvmBcs, inputLlvmBcSizes));
        EXPECT_EQ(testCase.expectedIgcaTarget, getIgcaTarget(*module));
    }
}

TEST_F(ModuleIgcaTargetTest, GivenIgcaTargetPropertiesDisabledWhenCreatingModuleAndQueryingIgcaTargetThenTargetIsNotReadAndUnsupportedFeatureIsReturned) {
    const auto spirv = NEO::createSpirvWithIgcaTarget(15, 0x3);
    ZebinTestData::ValidEmptyProgram<> zebinWithZeInfoIgcaTarget(std::string{"---\nversion : '"} + versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion) + "'\nigca_target : 40r" + ZebinTestData::ValidEmptyProgram<>::defaultZeInfo);
    zebinWithZeInfoIgcaTarget.elfHeader->machine = this->machine;
    for (const auto enableIgcaTargetProperties : {-1, 0}) {
        debugManager.flags.EnableIgcaTargetProperties.set(enableIgcaTargetProperties);
        auto nativeModule = createModule();
        ASSERT_EQ(ZE_RESULT_SUCCESS, nativeModule->translationUnit->createFromNativeBinary(reinterpret_cast<const char *>(zebinWithZeInfoIgcaTarget.storage.data()), zebinWithZeInfoIgcaTarget.storage.size(), ""));
        EXPECT_EQ(IgcaTarget{}, nativeModule->translationUnit->igcaTarget);

        auto module = createModule();
        ze_module_desc_t desc = {.stype = ZE_STRUCTURE_TYPE_MODULE_DESC};
        desc.format = ZE_MODULE_FORMAT_IL_SPIRV;
        desc.pInputModule = reinterpret_cast<const uint8_t *>(spirv.data());
        desc.inputSize = spirv.size() * sizeof(uint32_t);
        ASSERT_EQ(ZE_RESULT_SUCCESS, module->initialize(&desc, this->device->getNEODevice()));
        EXPECT_EQ(IgcaTarget{}, module->translationUnit->igcaTarget);

        ze_module_igca_target_ext_properties_t igcaTargetProperties = {ZE_STRUCTURE_TYPE_MODULE_IGCA_TARGET_EXT_PROPERTIES};
        ze_module_properties_t moduleProperties = {ZE_STRUCTURE_TYPE_MODULE_PROPERTIES, &igcaTargetProperties};
        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, module->getProperties(&moduleProperties));

        moduleProperties.pNext = nullptr;
        EXPECT_EQ(ZE_RESULT_SUCCESS, module->getProperties(&moduleProperties));
    }
}

TEST_F(ModuleIgcaTargetTest, GivenSpirvOrPisaWhenCreatingModuleOnDeviceWithIgcaTargetThenOnlyModuleWithCompatibleIgcaTargetIsBuilt) {
    auto neoDevice = this->device->getNEODevice();
    auto mockCompiler = new MockCompilerInterfaceWithSpecConstants<uint32_t, uint64_t>(1u);
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[neoDevice->getRootDeviceIndex()]->compilerInterface.reset(mockCompiler);
    uint32_t constantId = mockCompiler->moduleSpecConstantsIds[0];
    uint64_t constantValue = 42u;
    const void *constantValuePtr = &constantValue;
    ze_module_constants_t specConstants = {1u, &constantId, &constantValuePtr};

    debugManager.flags.OverrideHwIpVersion.set(static_cast<int32_t>(AOT::BMG_G21_A0));
    const auto spirv10 = NEO::createSpirvWithIgcaTarget(10, std::nullopt);
    const auto spirv40r = NEO::createSpirvWithIgcaTarget(40, 0x2);
    const auto spirv40ra = NEO::createSpirvWithIgcaTarget(40, 0x3);
    const auto spirvWithoutIgcaTarget = NEO::createSpirvWithIgcaTarget(50, 0x2, NEO::IgcaInstructionPlacement::insideFunction);
    const auto spirv50r = NEO::createSpirvWithIgcaTarget(50, 0x2);
    const auto spirv20c = NEO::createSpirvWithIgcaTarget(20, 0x4);
    const auto spirv15ra = NEO::createSpirvWithIgcaTarget(15, 0x3);
    const struct {
        ze_module_format_t format;
        std::span<const uint8_t> input;
        std::string incompatibleIgcaTarget;
    } testCases[] = {
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv10), ""},
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv40r), ""},
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv40ra), ""},
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirvWithoutIgcaTarget), ""},
        {ZE_MODULE_FORMAT_PISA, toBytes(".version 1.0;\n.target 40r;\n"), ""},
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv50r), "50r"},
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv20c), "20c"},
        {ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv15ra), "15ra"},
        {ZE_MODULE_FORMAT_PISA, toBytes(".version 1.0;\n.target 50r;\n"), "50r"},
    };

    for (const auto &testCase : testCases) {
        auto module = createModule();
        mockCompiler->getSpecConstantsInfoCalled = 0u;
        ze_module_desc_t desc = {.stype = ZE_STRUCTURE_TYPE_MODULE_DESC, .format = testCase.format, .inputSize = testCase.input.size(), .pInputModule = testCase.input.data(), .pConstants = &specConstants};
        const bool isCompatible = testCase.incompatibleIgcaTarget.empty();
        EXPECT_EQ(isCompatible ? ZE_RESULT_SUCCESS : ZE_RESULT_ERROR_MODULE_BUILD_FAILURE, module->initialize(&desc, neoDevice));
        EXPECT_EQ(isCompatible ? 1u : 0u, getTranslationUnit(*module).compileGenBinaryCalled);
        EXPECT_EQ(isCompatible ? 1u : 0u, mockCompiler->getSpecConstantsInfoCalled);
        if (false == isCompatible) {
            expectIncompatibleIgcaTargetReported(*module, testCase.incompatibleIgcaTarget);
        }
    }
}

TEST_F(ModuleIgcaTargetTest, GivenSeveralSpirvInputsWhenStaticLinkingOnDeviceWithIgcaTargetThenModuleIsLinkedOnlyIfAllInputsHaveCompatibleIgcaTarget) {
    debugManager.flags.OverrideHwIpVersion.set(static_cast<int32_t>(AOT::BMG_G21_A0));
    const auto spirv40r = NEO::createSpirvWithIgcaTarget(40, 0x2);
    const auto spirv50r = NEO::createSpirvWithIgcaTarget(50, 0x2);
    const auto spirvWithoutIgcaTarget = NEO::createSpirvWithIgcaTarget(50, 0x2, NEO::IgcaInstructionPlacement::insideFunction);
    const struct {
        std::vector<const std::vector<uint32_t> *> spirvs;
        bool isCompatible;
    } testCases[] = {
        {{&spirv40r, &spirvWithoutIgcaTarget}, true},
        {{&spirv40r, &spirv50r}, false},
    };

    for (const auto &testCase : testCases) {
        std::vector<const char *> inputSpirvs;
        std::vector<uint32_t> inputSpirvSizes;
        for (const auto spirv : testCase.spirvs) {
            inputSpirvs.push_back(reinterpret_cast<const char *>(spirv->data()));
            inputSpirvSizes.push_back(static_cast<uint32_t>(spirv->size() * sizeof(uint32_t)));
        }
        auto module = createModule();
        EXPECT_EQ(testCase.isCompatible ? ZE_RESULT_SUCCESS : ZE_RESULT_ERROR_MODULE_BUILD_FAILURE, module->translationUnit->staticLinkSpirV(inputSpirvs, inputSpirvSizes, "", "", {}));
        EXPECT_EQ(testCase.isCompatible ? 1u : 0u, getTranslationUnit(*module).compileGenBinaryCalled);
        if (false == testCase.isCompatible) {
            expectIncompatibleIgcaTargetReported(*module, "50r");
        }
    }
}

TEST_F(ModuleIgcaTargetTest, GivenNativeBinaryWithIrOnlyWhenCreatingModuleOnDeviceWithIgcaTargetThenItIsRebuiltOnlyFromIrWithCompatibleIgcaTarget) {
    debugManager.flags.OverrideHwIpVersion.set(static_cast<int32_t>(AOT::BMG_G21_A0));
    for (const auto isCompatible : {true, false}) {
        const auto spirv = NEO::createSpirvWithIgcaTarget(isCompatible ? 40 : 50, 0x2);
        NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
        elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, toBytes(spirv));
        const auto elf = elfEncoder.encode();

        auto module = createModule();
        EXPECT_EQ(isCompatible ? ZE_RESULT_SUCCESS : ZE_RESULT_ERROR_MODULE_BUILD_FAILURE, module->translationUnit->createFromNativeBinary(reinterpret_cast<const char *>(elf.data()), elf.size(), ""));
        EXPECT_EQ(isCompatible ? 1u : 0u, getTranslationUnit(*module).compileGenBinaryCalled);
        if (false == isCompatible) {
            expectIncompatibleIgcaTargetReported(*module, "50r");
        }
    }
}

TEST_F(ModuleIgcaTargetTest, GivenIgcaTargetPropertiesDisabledWhenCreatingModuleWithIncompatibleIgcaTargetThenModuleIsBuilt) {
    debugManager.flags.OverrideHwIpVersion.set(static_cast<int32_t>(AOT::BMG_G21_A0));
    const auto spirv = NEO::createSpirvWithIgcaTarget(50, 0x2);
    for (const auto enableIgcaTargetProperties : {-1, 0}) {
        debugManager.flags.EnableIgcaTargetProperties.set(enableIgcaTargetProperties);
        auto module = createModule();
        EXPECT_EQ(ZE_RESULT_SUCCESS, initializeModule(*module, ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv)));
        EXPECT_EQ(1u, getTranslationUnit(*module).compileGenBinaryCalled);
    }
}

TEST_F(ModuleIgcaTargetTest, GivenDeviceWithoutIgcaTargetWhenCreatingModuleWithIgcaTargetThenModuleIsBuilt) {
    const auto spirv = NEO::createSpirvWithIgcaTarget(50, 0x2);
    auto module = createModule();
    EXPECT_EQ(ZE_RESULT_SUCCESS, initializeModule(*module, ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv)));
    EXPECT_EQ(1u, getTranslationUnit(*module).compileGenBinaryCalled);
}

struct ModuleCheckCompatibilityTest : ModuleIgcaTargetTest {
    void SetUp() override {
        ModuleIgcaTargetTest::SetUp();
        debugManager.flags.OverrideHwIpVersion.set(static_cast<int32_t>(AOT::PVC_XT_C0));
        this->zebinForDevice.elfHeader->machine = this->machine;
        this->zebinForOtherDevice.elfHeader->machine = static_cast<uint16_t>(IGFX_UNKNOWN);
    }

    static ze_module_desc_t createModuleDesc(ze_module_format_t format, std::span<const uint8_t> input) {
        ze_module_desc_t desc = {ZE_STRUCTURE_TYPE_MODULE_DESC};
        desc.format = format;
        desc.pInputModule = input.data();
        desc.inputSize = input.size();
        return desc;
    }

    ze_result_t checkCompatibility(const ze_module_desc_t &desc) {
        compatibilityProperties = {ZE_STRUCTURE_TYPE_MODULE_COMPATIBILITY_PROPERTIES};
        compatibilityProperties.result = ZE_MODULE_COMPATIBILITY_RESULT_FORCE_UINT32;
        return ::zeModuleCheckCompatibility(context->toHandle(), device->toHandle(), &desc, &compatibilityProperties);
    }

    ze_module_compatibility_properties_t compatibilityProperties = {};
    const std::vector<uint32_t> spirv20ca = NEO::createSpirvWithIgcaTarget(20, 0x5);
    const std::vector<uint32_t> spirv15c = NEO::createSpirvWithIgcaTarget(15, 0x4);
    const std::vector<uint32_t> spirv15ra = NEO::createSpirvWithIgcaTarget(15, 0x3);
    const std::vector<uint32_t> spirv60c = NEO::createSpirvWithIgcaTarget(60, 0x4);
    const std::vector<uint32_t> spirvWithoutIgcaTarget = NEO::createSpirvWithIgcaTarget(15, 0x3, NEO::IgcaInstructionPlacement::insideFunction);
    const uint8_t notAModule[16] = {2, 3, 5, 7};
    ZebinTestData::ValidEmptyProgram<> zebinForDevice;
    ZebinTestData::ValidEmptyProgram<> zebinForOtherDevice;
};

TEST_F(ModuleCheckCompatibilityTest, GivenCompatibilityPropertiesWithExtensionChainedWhenCheckingCompatibilityThenUnsupportedFeatureIsReturned) {
    auto desc = createModuleDesc(ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv20ca));
    ze_base_properties_t extension = {ZE_STRUCTURE_TYPE_MODULE_PROPERTIES};
    compatibilityProperties = {ZE_STRUCTURE_TYPE_MODULE_COMPATIBILITY_PROPERTIES, &extension};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, ::zeModuleCheckCompatibility(context->toHandle(), device->toHandle(), &desc, &compatibilityProperties));
}

TEST_F(ModuleCheckCompatibilityTest, GivenZeroInputSizeWhenCheckingCompatibilityThenInvalidSizeIsReturned) {
    auto desc = createModuleDesc(ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv20ca));
    desc.inputSize = 0u;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, checkCompatibility(desc));
}

TEST_F(ModuleCheckCompatibilityTest, GivenSpecializationConstantsOrUnsupportedDescExtensionWhenCheckingCompatibilityThenInvalidArgumentIsReturned) {
    auto desc = createModuleDesc(ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv20ca));
    ze_module_constants_t specConstants = {};
    desc.pConstants = &specConstants;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, checkCompatibility(desc));

    desc.pConstants = nullptr;
    ze_base_desc_t unsupportedExtension = {ZE_STRUCTURE_TYPE_MODULE_PROPERTIES};
    desc.pNext = &unsupportedExtension;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, checkCompatibility(desc));
}

TEST_F(ModuleCheckCompatibilityTest, GivenUnknownModuleFormatWhenCheckingCompatibilityThenInvalidEnumerationIsReturned) {
    auto desc = createModuleDesc(static_cast<ze_module_format_t>(0x7f), toBytes(spirv20ca));
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ENUMERATION, checkCompatibility(desc));
}

TEST_F(ModuleCheckCompatibilityTest, GivenInputOfUnrecognizedFormatWhenCheckingCompatibilityThenInvalidNativeBinaryIsReturned) {
    for (const auto format : {ZE_MODULE_FORMAT_IL_SPIRV, ZE_MODULE_FORMAT_NATIVE}) {
        auto desc = createModuleDesc(format, std::span<const uint8_t>(notAModule));
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NATIVE_BINARY, checkCompatibility(desc));
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenIntermediateInputsWhenCheckingCompatibilityThenResultDependsOnTheirIgcaTarget) {
    const uint8_t llvmBc[] = {'B', 'C', 0xc0, 0xde};
    const struct {
        std::span<const uint8_t> input;
        ze_module_format_t format;
        ze_module_compatibility_result_t expectedResult;
    } testCases[] = {
        {toBytes(spirv20ca), ZE_MODULE_FORMAT_IL_SPIRV, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {toBytes(spirv15c), ZE_MODULE_FORMAT_IL_SPIRV, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {toBytes(spirvWithoutIgcaTarget), ZE_MODULE_FORMAT_IL_SPIRV, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {toBytes(spirv15ra), ZE_MODULE_FORMAT_IL_SPIRV, ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE},
        {toBytes(spirv60c), ZE_MODULE_FORMAT_IL_SPIRV, ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE},
        {std::span<const uint8_t>(llvmBc), ZE_MODULE_FORMAT_IL_SPIRV, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {toBytes(".version 1.0;\n.target 15c;\n"), ZE_MODULE_FORMAT_PISA, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {toBytes(".version 1.0;\n.target 60c;\n"), ZE_MODULE_FORMAT_PISA, ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE},
        {toBytes(pisaSample), ZE_MODULE_FORMAT_PISA, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {toBytes("kernel void k() {}"), ZE_MODULE_FORMAT_OCLC, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
    };

    for (const auto &testCase : testCases) {
        EXPECT_EQ(ZE_RESULT_SUCCESS, checkCompatibility(createModuleDesc(testCase.format, testCase.input)));
        EXPECT_EQ(testCase.expectedResult, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenIgcaTargetPropertiesDisabledWhenCheckingCompatibilityOfIntermediateInputsThenIgcaTargetIsNotChecked) {
    debugManager.flags.EnableIgcaTargetProperties.set(0);
    const struct {
        std::span<const uint8_t> input;
        ze_module_format_t format;
    } testCases[] = {
        {toBytes(spirv15ra), ZE_MODULE_FORMAT_IL_SPIRV},
        {toBytes(spirv60c), ZE_MODULE_FORMAT_IL_SPIRV},
        {toBytes(".version 1.0;\n.target 60c;\n"), ZE_MODULE_FORMAT_PISA},
    };

    for (const auto &testCase : testCases) {
        EXPECT_EQ(ZE_RESULT_SUCCESS, checkCompatibility(createModuleDesc(testCase.format, testCase.input)));
        EXPECT_EQ(ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenDeviceWithoutIgcaTargetWhenCheckingCompatibilityThenModuleIsCompatibleRegardlessOfItsIgcaTarget) {
    NEO::HardwareIpVersion unknownIpVersion(AOT::TGL);
    unknownIpVersion.architecture = 0x3ff;
    debugManager.flags.OverrideHwIpVersion.set(static_cast<int32_t>(unknownIpVersion.value));

    for (const auto &spirv : {spirvWithoutIgcaTarget, spirv15c, spirv60c}) {
        EXPECT_EQ(ZE_RESULT_SUCCESS, checkCompatibility(createModuleDesc(ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv))));
        EXPECT_EQ(ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenNativeBinaryWhenCheckingCompatibilityThenItIsCompatibleOnlyWithDeviceBinaryForTheDeviceOrCompatibleIntermediateRepresentation) {
    auto createElfWithSpirv = [](const std::vector<uint32_t> &spirv) {
        NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
        elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, toBytes(spirv));
        return elfEncoder.encode();
    };
    const auto elfWithCompatibleSpirv = createElfWithSpirv(spirv20ca);
    const auto elfWithIncompatibleSpirv = createElfWithSpirv(spirv15ra);

    const struct {
        const std::vector<uint8_t> &binary;
        ze_module_compatibility_result_t expectedResult;
    } testCases[] = {
        {zebinForDevice.storage, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {zebinForOtherDevice.storage, ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE},
        {elfWithCompatibleSpirv, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {elfWithIncompatibleSpirv, ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE},
    };

    for (const auto &testCase : testCases) {
        EXPECT_EQ(ZE_RESULT_SUCCESS, checkCompatibility(createModuleDesc(ZE_MODULE_FORMAT_NATIVE, std::span<const uint8_t>(testCase.binary))));
        EXPECT_EQ(testCase.expectedResult, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenModuleProgramDescWhenCheckingCompatibilityThenModuleIsCompatibleOnlyIfAllInputsAreCompatible) {
    const struct {
        std::vector<std::span<const uint8_t>> inputs;
        ze_result_t expectedReturnValue;
        ze_module_compatibility_result_t expectedResult;
    } testCases[] = {
        {{toBytes(spirv20ca), toBytes(spirvWithoutIgcaTarget)}, ZE_RESULT_SUCCESS, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {{toBytes(spirv20ca), toBytes(spirv15ra)}, ZE_RESULT_SUCCESS, ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE},
        {{toBytes(spirv15ra), std::span<const uint8_t>(notAModule)}, ZE_RESULT_ERROR_INVALID_NATIVE_BINARY, ZE_MODULE_COMPATIBILITY_RESULT_FORCE_UINT32},
    };

    for (const auto &testCase : testCases) {
        std::vector<const uint8_t *> inputModules;
        std::vector<size_t> inputSizes;
        for (const auto &input : testCase.inputs) {
            inputModules.push_back(input.data());
            inputSizes.push_back(input.size());
        }
        ze_module_program_exp_desc_t moduleProgramDesc = {ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC};
        moduleProgramDesc.count = static_cast<uint32_t>(inputModules.size());
        moduleProgramDesc.pInputModules = inputModules.data();
        moduleProgramDesc.inputSizes = inputSizes.data();
        auto desc = createModuleDesc(ZE_MODULE_FORMAT_IL_SPIRV, toBytes(spirv20ca));
        desc.pNext = &moduleProgramDesc;

        EXPECT_EQ(testCase.expectedReturnValue, checkCompatibility(desc));
        EXPECT_EQ(testCase.expectedResult, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenNativeBinaryWithUnrecognizedIntermediateRepresentationWhenCheckingCompatibilityThenInvalidNativeBinaryIsReturned) {
    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
    elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;
    elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, std::span<const uint8_t>(notAModule));
    const auto elfWithUnrecognizedSpirv = elfEncoder.encode();

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NATIVE_BINARY, checkCompatibility(createModuleDesc(ZE_MODULE_FORMAT_NATIVE, std::span<const uint8_t>(elfWithUnrecognizedSpirv))));
}

TEST_F(ModuleCheckCompatibilityTest, GivenModuleProgramDescWithSpecializationConstantsWhenCheckingCompatibilityThenSpecializationConstantsAreIgnored) {
    const ze_module_constants_t specConstants = {};
    const ze_module_constants_t *specConstantsPerInput[] = {&specConstants};
    const struct {
        std::span<const uint8_t> input;
        ze_module_format_t format;
    } testCases[] = {
        {std::span<const uint8_t>(zebinForDevice.storage), ZE_MODULE_FORMAT_NATIVE},
        {toBytes(spirv20ca), ZE_MODULE_FORMAT_IL_SPIRV},
    };

    for (const auto &testCase : testCases) {
        const uint8_t *inputModules[] = {testCase.input.data()};
        const size_t inputSizes[] = {testCase.input.size()};
        ze_module_program_exp_desc_t moduleProgramDesc = {ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC};
        moduleProgramDesc.count = 1u;
        moduleProgramDesc.pInputModules = inputModules;
        moduleProgramDesc.inputSizes = inputSizes;
        moduleProgramDesc.pConstants = specConstantsPerInput;
        auto desc = createModuleDesc(testCase.format, testCase.input);
        desc.pNext = &moduleProgramDesc;

        EXPECT_EQ(ZE_RESULT_SUCCESS, checkCompatibility(desc));
        EXPECT_EQ(ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenLlvmBitcodeProgramDescWhenCheckingCompatibilityOfSpirvProgramThenItsInputsMustBeLlvmBitcode) {
    const uint8_t llvmBc[] = {'B', 'C', 0xc0, 0xde};
    const struct {
        std::span<const uint8_t> programInput;
        std::span<const uint8_t> llvmBcInput;
        ze_module_format_t format;
        ze_result_t expectedReturnValue;
    } testCases[] = {
        {toBytes(spirv20ca), std::span<const uint8_t>(llvmBc), ZE_MODULE_FORMAT_IL_SPIRV, ZE_RESULT_SUCCESS},
        {toBytes(spirv20ca), std::span<const uint8_t>(notAModule), ZE_MODULE_FORMAT_IL_SPIRV, ZE_RESULT_ERROR_INVALID_NATIVE_BINARY},
        {std::span<const uint8_t>(zebinForDevice.storage), std::span<const uint8_t>(notAModule), ZE_MODULE_FORMAT_NATIVE, ZE_RESULT_SUCCESS},
    };

    for (const auto &testCase : testCases) {
        const uint8_t *llvmBcInputModules[] = {testCase.llvmBcInput.data()};
        const size_t llvmBcInputSizes[] = {testCase.llvmBcInput.size()};
        ze_module_program_llvmbc_exp_desc_t llvmBcProgramDesc = {};
        llvmBcProgramDesc.count = 1u;
        llvmBcProgramDesc.pInputModules = llvmBcInputModules;
        llvmBcProgramDesc.inputSizes = llvmBcInputSizes;

        const uint8_t *inputModules[] = {testCase.programInput.data()};
        const size_t inputSizes[] = {testCase.programInput.size()};
        ze_module_program_exp_desc_t moduleProgramDesc = {ZE_STRUCTURE_TYPE_MODULE_PROGRAM_EXP_DESC, &llvmBcProgramDesc};
        moduleProgramDesc.count = 1u;
        moduleProgramDesc.pInputModules = inputModules;
        moduleProgramDesc.inputSizes = inputSizes;
        auto desc = createModuleDesc(testCase.format, testCase.programInput);
        desc.pNext = &moduleProgramDesc;

        EXPECT_EQ(testCase.expectedReturnValue, checkCompatibility(desc));
        EXPECT_EQ((ZE_RESULT_SUCCESS == testCase.expectedReturnValue) ? ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE : ZE_MODULE_COMPATIBILITY_RESULT_FORCE_UINT32, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenNativeModulesPackageWhenCheckingCompatibilityThenModuleIsCompatibleOnlyIfAllUnitsAreCompatible) {
    const struct {
        std::vector<std::span<const uint8_t>> units;
        ze_result_t expectedReturnValue;
        ze_module_compatibility_result_t expectedResult;
    } testCases[] = {
        {{std::span(zebinForDevice.storage), std::span(zebinForDevice.storage)}, ZE_RESULT_SUCCESS, ZE_MODULE_COMPATIBILITY_RESULT_COMPATIBLE},
        {{std::span(zebinForDevice.storage), std::span(zebinForOtherDevice.storage)}, ZE_RESULT_SUCCESS, ZE_MODULE_COMPATIBILITY_RESULT_INCOMPATIBLE},
        {{std::span(zebinForOtherDevice.storage), std::span(notAModule)}, ZE_RESULT_ERROR_INVALID_NATIVE_BINARY, ZE_MODULE_COMPATIBILITY_RESULT_FORCE_UINT32},
    };

    for (const auto &testCase : testCases) {
        L0::ModulesPackageBinary modulesPackage;
        for (const auto &unit : testCase.units) {
            modulesPackage.units.push_back(L0::ModulesPackageBinary::Unit(unit));
        }
        const auto packageBinary = modulesPackage.encode();

        EXPECT_EQ(testCase.expectedReturnValue, checkCompatibility(createModuleDesc(ZE_MODULE_FORMAT_NATIVE, std::span<const uint8_t>(packageBinary))));
        EXPECT_EQ(testCase.expectedResult, compatibilityProperties.result);
    }
}

TEST_F(ModuleCheckCompatibilityTest, GivenNativeModulesPackageWithMalformedManifestWhenCheckingCompatibilityThenInvalidNativeBinaryIsReturned) {
    NEO::Ar::ArEncoder arEncoder;
    ASSERT_TRUE(arEncoder.appendFileEntry(ConstStringRef(L0::ModulesPackageManifest::packageManifestFileName), std::span<const uint8_t>(notAModule)));
    const auto packageBinary = arEncoder.encode();

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_NATIVE_BINARY, checkCompatibility(createModuleDesc(ZE_MODULE_FORMAT_NATIVE, std::span<const uint8_t>(packageBinary))));
}

HWTEST2_F(ModuleTests, givenKernelExtendedPropertiesStructureWhenKernelPropertiesCalledThenPropertiesAreCorrectlySet, IsAtMostXe3Core) {
    ze_device_module_properties_t kernelProperties = {};
    ze_float_atomic_ext_properties_t kernelExtendedProperties = {};
    kernelExtendedProperties.stype = ZE_STRUCTURE_TYPE_FLOAT_ATOMIC_EXT_PROPERTIES;
    kernelProperties.pNext = &kernelExtendedProperties;
    ze_result_t res = device->getKernelProperties(&kernelProperties);
    EXPECT_EQ(res, ZE_RESULT_SUCCESS);

    const auto &fp16Properties = kernelExtendedProperties.fp16Flags;
    EXPECT_TRUE(fp16Properties & FpAtomicExtFlags::globalLoadStore);
    EXPECT_TRUE(fp16Properties & FpAtomicExtFlags::localLoadStore);
    EXPECT_TRUE(fp16Properties & FpAtomicExtFlags::globalMinMax);
    EXPECT_TRUE(fp16Properties & FpAtomicExtFlags::localMinMax);

    EXPECT_FALSE(fp16Properties & FpAtomicExtFlags::globalAdd);
    EXPECT_FALSE(fp16Properties & FpAtomicExtFlags::localAdd);

    const auto &fp32Properties = kernelExtendedProperties.fp32Flags;
    EXPECT_TRUE(fp32Properties & FpAtomicExtFlags::globalLoadStore);
    EXPECT_TRUE(fp32Properties & FpAtomicExtFlags::localLoadStore);
    EXPECT_TRUE(fp32Properties & FpAtomicExtFlags::globalMinMax);
    EXPECT_TRUE(fp32Properties & FpAtomicExtFlags::localMinMax);
    EXPECT_TRUE(fp32Properties & FpAtomicExtFlags::globalAdd);
    EXPECT_TRUE(fp32Properties & FpAtomicExtFlags::localAdd);

    const auto &fp64Properties = kernelExtendedProperties.fp64Flags;
    EXPECT_TRUE(fp64Properties & FpAtomicExtFlags::globalLoadStore);
    EXPECT_TRUE(fp64Properties & FpAtomicExtFlags::localLoadStore);
    EXPECT_TRUE(fp64Properties & FpAtomicExtFlags::globalMinMax);
    EXPECT_TRUE(fp64Properties & FpAtomicExtFlags::localMinMax);
    EXPECT_TRUE(fp64Properties & FpAtomicExtFlags::globalAdd);
    EXPECT_TRUE(fp64Properties & FpAtomicExtFlags::localAdd);
}

} // namespace ult
} // namespace L0
