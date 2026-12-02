/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/offline_compiler/source/offline_compiler.h"
#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/mocks/mock_compiler_cache.h"
#include "shared/test/common/mocks/mock_compilers.h"

#include "opencl/test/unit_test/offline_compiler/environment.h"
#include "opencl/test/unit_test/offline_compiler/mock/mock_argument_helper.h"
#include "opencl/test/unit_test/offline_compiler/mock/mock_ocloc_igc_facade.h"
#include "opencl/test/unit_test/offline_compiler/mock/mock_offline_compiler.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

extern Environment *gEnvironment;

namespace NEO {

TEST(OclocPisa, GivenPisaInputArgumentWhenParsingCommandLineThenSetsInputAndIntermediateCodeTypeToPisa) {
    const std::vector<std::string> argv = {
        "ocloc",
        "compile",
        "-file",
        "copybuffer.pisa",
        "-pisa_input",
        "-device",
        gEnvironment->devicePrefix.c_str()};

    MockOfflineCompiler mockOfflineCompiler{};

    const auto result = mockOfflineCompiler.parseCommandLine(argv.size(), argv);
    EXPECT_EQ(OCLOC_SUCCESS, result);

    EXPECT_EQ(NEO::pisaCodeType, mockOfflineCompiler.inputCodeType);
    EXPECT_EQ(NEO::pisaCodeType, mockOfflineCompiler.intermediateRepresentation);
}

TEST(OclocPisa, GivenEmptyPisaInputWhenBuildingThenInvalidFileIsReturned) {
    constexpr uint8_t emptyPisaStorage = 0;
    Source emptyPisa{&emptyPisaStorage, 0, "empty.pisa"};
    const std::vector<std::string> argv = {
        "ocloc",
        "compile",
        "-file",
        emptyPisa.name,
        "-pisa_input",
        "-device",
        gEnvironment->devicePrefix.c_str()};

    MockOfflineCompiler mockOfflineCompiler{};
    mockOfflineCompiler.uniqueHelper->inputs.push_back(emptyPisa);

    ASSERT_EQ(OCLOC_SUCCESS, mockOfflineCompiler.initialize(argv.size(), argv));

    StreamCapture capture;
    capture.captureStdout();

    const auto buildResult = mockOfflineCompiler.build();

    std::string output = capture.getCapturedStdout();
    EXPECT_STREQ("Error: Input file empty.pisa is empty.\n", output.c_str());

    EXPECT_EQ(OCLOC_INVALID_FILE, buildResult);
}

TEST(OclocPisa, GivenHeaderOnlyPisaInputWhenBuildingThenSuccessIsReturned) {
    constexpr std::string_view headerOnlyPisa = ".version 1.0;\n.target 60c;\n";
    Source pisaInput{reinterpret_cast<const uint8_t *>(headerOnlyPisa.data()), headerOnlyPisa.size(), "header_only.pisa"};
    const std::vector<std::string> argv = {
        "ocloc",
        "compile",
        "-file",
        pisaInput.name,
        "-pisa_input",
        "-device",
        gEnvironment->devicePrefix.c_str()};

    MockOfflineCompiler mockOfflineCompiler{};
    mockOfflineCompiler.uniqueHelper->inputs.push_back(pisaInput);

    ASSERT_EQ(OCLOC_SUCCESS, mockOfflineCompiler.initialize(argv.size(), argv));

    MockCompilerDebugVars igcDebugVars{gEnvironment->igcDebugVars};
    igcDebugVars.forceSuccessWithEmptyOutput = true;
    setIgcDebugVars(igcDebugVars);

    StreamCapture capture;
    capture.captureStdout();

    const auto buildResult = mockOfflineCompiler.build();

    std::string output = capture.getCapturedStdout();
    EXPECT_STREQ("Compilation from IR - skipping loading of FCL\n", output.c_str());

    setIgcDebugVars(gEnvironment->igcDebugVars);

    EXPECT_EQ(OCLOC_SUCCESS, buildResult);
    EXPECT_EQ(headerOnlyPisa.size(), mockOfflineCompiler.irBinarySize);
    EXPECT_EQ(headerOnlyPisa, std::string_view(mockOfflineCompiler.irBinary, mockOfflineCompiler.irBinarySize));
}

TEST(OclocPisa, GivenPisaInputAndSpecConstFileWhenBuildingThenSpecializationConstantsArePassedToIgc) {
    constexpr std::string_view headerOnlyPisa = ".version 1.0;\n.target 60c;\n";
    Source pisaInput{reinterpret_cast<const uint8_t *>(headerOnlyPisa.data()), headerOnlyPisa.size(), "header_only.pisa"};
    const std::vector<std::string> argv = {
        "ocloc",
        "compile",
        "-file",
        pisaInput.name,
        "-pisa_input",
        "-device",
        gEnvironment->devicePrefix.c_str(),
        "-spec_const",
        "constants.txt"};

    MockOfflineCompiler mockOfflineCompiler{};
    mockOfflineCompiler.uniqueHelper->inputs.push_back(pisaInput);
    mockOfflineCompiler.uniqueHelper->filesMap["constants.txt"] = "0: 42\n1: 100";

    StreamCapture capture;
    capture.captureStdout();

    ASSERT_EQ(OCLOC_SUCCESS, mockOfflineCompiler.initialize(argv.size(), argv));

    std::vector<uint32_t> receivedIds;
    std::vector<uint64_t> receivedValues;
    MockCompilerDebugVars igcDebugVars{gEnvironment->igcDebugVars};
    igcDebugVars.forceSuccessWithEmptyOutput = true;
    igcDebugVars.receivedSpecConstantIdsOutput = &receivedIds;
    igcDebugVars.receivedSpecConstantValuesOutput = &receivedValues;
    setIgcDebugVars(igcDebugVars);

    const auto buildResult = mockOfflineCompiler.build();

    capture.getCapturedStdout();
    setIgcDebugVars(gEnvironment->igcDebugVars);

    EXPECT_EQ(OCLOC_SUCCESS, buildResult);
    ASSERT_EQ(2u, receivedIds.size());
    ASSERT_EQ(2u, receivedValues.size());
    EXPECT_EQ(0u, receivedIds[0]);
    EXPECT_EQ(1u, receivedIds[1]);
    EXPECT_EQ(42u, receivedValues[0]);
    EXPECT_EQ(100u, receivedValues[1]);
}

TEST(OclocPisa, GivenEmptyNonPisaInputWhenBuildingThenInvalidFileIsReturned) {
    constexpr uint8_t emptyInputStorage = 0;
    Source emptyInput{&emptyInputStorage, 0, "empty.cl"};
    const std::vector<std::string> argv = {
        "ocloc",
        "compile",
        "-file",
        emptyInput.name,
        "-device",
        gEnvironment->devicePrefix.c_str()};

    MockOfflineCompiler mockOfflineCompiler{};
    mockOfflineCompiler.uniqueHelper->inputs.push_back(emptyInput);

    ASSERT_EQ(OCLOC_SUCCESS, mockOfflineCompiler.initialize(argv.size(), argv));

    StreamCapture capture;
    capture.captureStdout();

    const auto buildResult = mockOfflineCompiler.build();

    std::string output = capture.getCapturedStdout();
    EXPECT_STREQ("Error: Input file empty.cl is empty.\n", output.c_str());

    EXPECT_EQ(OCLOC_INVALID_FILE, buildResult);
}

TEST(OclocPisa, GivenEmitPisaArgumentWhenInitializingThenSetsIntermediateRepresentationAndOnlyIr) {
    const std::vector<std::string> argv = {
        "ocloc",
        "compile",
        "-file",
        "copybuffer.cl",
        "-emit_pisa",
        "-device",
        gEnvironment->devicePrefix.c_str()};

    MockOfflineCompiler mockOfflineCompiler{};

    const auto result = mockOfflineCompiler.initialize(argv.size(), argv);
    EXPECT_EQ(OCLOC_SUCCESS, result);
    EXPECT_EQ(NEO::pisaCodeType, mockOfflineCompiler.intermediateRepresentation);
    EXPECT_TRUE(mockOfflineCompiler.onlyIr);
}

TEST(OclocPisa, GivenPisaInputAndEmitPisaArgumentWhenInitializingThenErrorIsReturned) {
    const std::vector<std::string> argv = {
        "ocloc",
        "compile",
        "-file",
        "copybuffer.pisa",
        "-pisa_input",
        "-emit_pisa",
        "-device",
        gEnvironment->devicePrefix.c_str()};

    MockOfflineCompiler mockOfflineCompiler{};

    StreamCapture capture;
    capture.captureStdout();
    const auto result = mockOfflineCompiler.initialize(argv.size(), argv);
    const auto output = capture.getCapturedStdout();

    EXPECT_EQ(OCLOC_INVALID_COMMAND_LINE, result);
    EXPECT_STREQ("Error: -emit_pisa cannot be used with -pisa_input.\n", output.c_str());
}

TEST(OclocPisa, GivenIrInputAndEmitPisaArgumentWhenBuildingThenIgcTranslatesIrToPisa) {
    struct IrInput {
        std::vector<std::string> args;
        IGC::CodeType::CodeType_t codeType;
    };
    const std::vector<IrInput> irInputs = {
        {{"-spirv_input"}, IGC::CodeType::spirV},
        {{"-llvm_input"}, IGC::CodeType::llvmBc},
        {{"-llvm_input", "-llvm_text"}, IGC::CodeType::llvmLl}};
    const std::array<uint8_t, 4> spirvMagic = {0x03, 0x02, 0x23, 0x07};

    for (const auto &irInput : irInputs) {
        Source source{spirvMagic.data(), spirvMagic.size(), "some_file.ir"};
        std::vector<std::string> argv = {
            "ocloc",
            "compile",
            "-file",
            source.name,
            "-emit_pisa",
            "-device",
            gEnvironment->devicePrefix.c_str()};
        argv.insert(argv.end(), irInput.args.begin(), irInput.args.end());

        MockOfflineCompiler mockOfflineCompiler{};
        mockOfflineCompiler.uniqueHelper->inputs.push_back(source);

        StreamCapture capture;
        capture.captureStdout();

        ASSERT_EQ(OCLOC_SUCCESS, mockOfflineCompiler.initialize(argv.size(), argv));
        auto mockIgcOclDeviceCtx = new NEO::MockIgcOclDeviceCtx();
        mockOfflineCompiler.mockIgcFacade->igcDeviceCtx = CIF::RAII::Pack<NEO::IgcOclDeviceCtxTag>(mockIgcOclDeviceCtx);

        const auto buildResult = mockOfflineCompiler.build();
        capture.getCapturedStdout();

        EXPECT_EQ(OCLOC_SUCCESS, buildResult);
        ASSERT_EQ(1U, mockIgcOclDeviceCtx->requestedTranslationCtxs.size());
        const NEO::MockIgcOclDeviceCtx::TranslationOpT expectedTranslation = {irInput.codeType, NEO::pisaCodeType};
        EXPECT_EQ(expectedTranslation, mockIgcOclDeviceCtx->requestedTranslationCtxs[0]);
    }
}

TEST(OclocPisa, GivenEmitPisaAndIrInputTypeSplitBetweenCommandLineAndOclocOptionsFileWhenInitializingThenPisaIsRequestedAsIgcOutput) {
    struct OptionsFileInput {
        std::vector<std::string> args;
        std::string oclocOptions;
        IGC::CodeType::CodeType_t codeType;
    };
    const std::vector<OptionsFileInput> optionsFileInputs = {
        {{"-emit_pisa"}, "-spirv_input", IGC::CodeType::spirV},
        {{"-emit_pisa", "-llvm_text"}, "-llvm_input", IGC::CodeType::llvmLl},
        {{"-spirv_input"}, "-emit_pisa", IGC::CodeType::spirV},
        {{"-pisa_input", "-emit_pisa"}, "-spirv_input", IGC::CodeType::spirV}};

    for (const auto &optionsFileInput : optionsFileInputs) {
        std::vector<std::string> argv = {
            "ocloc",
            "compile",
            "-file",
            "some_file.ir",
            "-device",
            gEnvironment->devicePrefix.c_str()};
        argv.insert(argv.end(), optionsFileInput.args.begin(), optionsFileInput.args.end());

        MockOfflineCompiler mockOfflineCompiler{};
        mockOfflineCompiler.uniqueHelper->filesMap["some_file_ocloc_options.txt"] = optionsFileInput.oclocOptions;

        StreamCapture capture;
        capture.captureStdout();
        const auto result = mockOfflineCompiler.initialize(argv.size(), argv);
        capture.getCapturedStdout();

        EXPECT_EQ(OCLOC_SUCCESS, result);
        EXPECT_EQ(optionsFileInput.codeType, mockOfflineCompiler.inputCodeType);
        EXPECT_EQ(NEO::pisaCodeType, mockOfflineCompiler.outBinFormat);
        EXPECT_FALSE(mockOfflineCompiler.onlyIr);
    }
}

TEST(OclocPisa, GivenAllowCachingWhenBuildingSpirvInputWithAndWithoutEmitPisaThenDifferentGenBinaryHashesAreUsed) {
    const std::array<uint8_t, 4> spirvMagic = {0x03, 0x02, 0x23, 0x07};
    const std::string spirvSource(reinterpret_cast<const char *>(spirvMagic.data()), spirvMagic.size());
    const std::vector<std::vector<std::string>> extraArgs = {
        {},
        {"-options", "-emit_pisa"},
        {"-emit_pisa"}};

    std::vector<std::string> genBinaryHashes;
    for (const auto &args : extraArgs) {
        std::vector<std::string> argv = {
            "ocloc",
            "compile",
            "-file",
            "some_file.spv",
            "-spirv_input",
            "-allow_caching",
            "-device",
            gEnvironment->devicePrefix.c_str()};
        argv.insert(argv.end(), args.begin(), args.end());

        MockOfflineCompiler mockOfflineCompiler{};

        StreamCapture capture;
        capture.captureStdout();
        ASSERT_EQ(OCLOC_SUCCESS, mockOfflineCompiler.initialize(argv.size(), argv));

        auto cacheMock = new CompilerCacheMock();
        mockOfflineCompiler.cache.reset(cacheMock);
        mockOfflineCompiler.sourceCode = spirvSource;
        const auto buildResult = mockOfflineCompiler.buildSourceCode();
        capture.getCapturedStdout();

        EXPECT_EQ(OCLOC_SUCCESS, buildResult);
        ASSERT_FALSE(cacheMock->cacheBinaryKernelFileHashes.empty());
        genBinaryHashes.push_back(cacheMock->cacheBinaryKernelFileHashes[0]);
    }

    EXPECT_NE(genBinaryHashes[2], genBinaryHashes[0]);
    EXPECT_NE(genBinaryHashes[2], genBinaryHashes[1]);
}

} // namespace NEO
