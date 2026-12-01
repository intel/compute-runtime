/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/test/common/helpers/spirv_test_helper.h"
#include "shared/test/common/test_macros/test.h"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

TEST(HasSameMagic, WhenMagicIsMatchedThenReturnTrue) {
    EXPECT_TRUE(NEO::hasSameMagic("abcd", ArrayRef<const char>("abcdefg").toArrayRef<const uint8_t>()));
}

TEST(HasSameMagic, WhenBinaryIsNullptrThenReturnFalse) {
    EXPECT_FALSE(NEO::hasSameMagic("abcd", {}));
}

TEST(HasSameMagic, WhenBinaryIsShorterThanExpectedMagicThenReturnFalse) {
    EXPECT_FALSE(NEO::hasSameMagic("abcd", ArrayRef<const char>("ab").toArrayRef<const uint8_t>()));
}

TEST(HasSameMagic, WhenMagicIsNotMatchedThenReturnFalse) {
    EXPECT_FALSE(NEO::hasSameMagic("abcd", ArrayRef<const char>("abcefg").toArrayRef<const uint8_t>()));
}

static constexpr uint8_t llvmBinary[] = "BC\xc0\xde     ";

TEST(IsLlvmBitcode, WhenLlvmMagicWasFoundThenBinaryIsValidLLvm) {
    EXPECT_TRUE(NEO::isLlvmBitcode(llvmBinary));
}

TEST(IsLlvmBitcode, WhenBinaryIsNullptrThenBinaryIsNotValidLLvm) {
    EXPECT_FALSE(NEO::isLlvmBitcode(ArrayRef<const uint8_t>()));
}

TEST(IsLlvmBitcode, WhenBinaryIsShorterThanLllvMagicThenBinaryIsNotValidLLvm) {
    EXPECT_FALSE(NEO::isLlvmBitcode(ArrayRef<const uint8_t>(llvmBinary, 2)));
}

TEST(IsLlvmBitcode, WhenBinaryDoesNotContainLllvMagicThenBinaryIsNotValidLLvm) {
    const uint8_t notLlvmBinary[] = "ABCDEFGHIJKLMNO";
    EXPECT_FALSE(NEO::isLlvmBitcode(notLlvmBinary));
}

static constexpr uint32_t spirv[16] = {0x03022307};
static constexpr uint32_t spirvInvEndianes[16] = {0x07230203};

TEST(IsSpirVBitcode, WhenSpirvMagicWasFoundThenBinaryIsValidSpirv) {
    EXPECT_TRUE(NEO::isSpirVBitcode(ArrayRef<const uint8_t>(reinterpret_cast<const uint8_t *>(&spirv), sizeof(spirv))));
    EXPECT_TRUE(NEO::isSpirVBitcode(ArrayRef<const uint8_t>(reinterpret_cast<const uint8_t *>(&spirvInvEndianes), sizeof(spirvInvEndianes))));
}

TEST(IsSpirVBitcode, WhenBinaryIsNullptrThenBinaryIsNotValidSpirv) {
    EXPECT_FALSE(NEO::isSpirVBitcode(ArrayRef<const uint8_t>()));
}

TEST(IsSpirVBitcode, WhenBinaryIsShorterThanLllvMagicThenBinaryIsNotValidSpirv) {
    EXPECT_FALSE(NEO::isSpirVBitcode(ArrayRef<const uint8_t>(reinterpret_cast<const uint8_t *>(&spirvInvEndianes), 2)));
}

TEST(IsSpirVBitcode, WhenBinaryDoesNotContainLllvMagicThenBinaryIsNotValidSpirv) {
    const uint8_t notSpirvBinary[] = "ABCDEFGHIJKLMNO";
    EXPECT_FALSE(NEO::isSpirVBitcode(notSpirvBinary));
}

static ArrayRef<const uint8_t> asBinary(const std::vector<uint32_t> &words) {
    return ArrayRef<const uint8_t>::fromAny(words.data(), words.size());
}

static ArrayRef<const uint8_t> asBinary(const std::string &text) {
    return ArrayRef<const uint8_t>::fromAny(text.data(), text.size());
}

TEST(GetIgcaTargetFromSpirv, WhenModuleHasModuleLevelTargetArchitectureInstructionThenItsTargetIsReturned) {
    auto byteSwapped = NEO::createSpirvWithIgcaTarget(20, 0x4);
    for (auto &word : byteSwapped) {
        word = (word >> 24) | ((word >> 8) & 0xff00) | ((word << 8) & 0xff0000) | (word << 24);
    }
    const std::vector<std::pair<std::vector<uint32_t>, std::string>> testCases = {
        {NEO::createSpirvWithIgcaTarget(15, 0x3), "15ra"},
        {NEO::createSpirvWithIgcaTarget(20, 0x5), "20ca"},
        {NEO::createSpirvWithIgcaTarget(30, std::nullopt), "30"},
        {byteSwapped, "20c"},
        {NEO::createSpirvWithIgcaTarget(35, 0x3, NEO::IgcaInstructionPlacement::afterFunction), "35ra"}};
    for (const auto &[spirv, expectedTarget] : testCases) {
        EXPECT_EQ(expectedTarget, NEO::getIgcaTargetFromSpirv(asBinary(spirv)));
    }
}

TEST(GetIgcaTargetFromSpirv, WhenModuleUsesOtherExtendedInstructionSetThenItsInstructionsAreSkipped) {
    constexpr NEO::ConstStringRef openClStd = "OpenCL.std";
    std::vector<uint32_t> nameWords(openClStd.size() / sizeof(uint32_t) + 1, 0);
    memcpy(nameWords.data(), openClStd.data(), openClStd.size());
    constexpr uint32_t openClSetId = 20, voidType = 3, resultId = 21, operandId = 4;
    std::vector<uint32_t> openClInstructions = {static_cast<uint32_t>((2 + nameWords.size()) << spv::WordCountShift) | spv::OpExtInstImport, openClSetId};
    openClInstructions.insert(openClInstructions.end(), nameWords.begin(), nameWords.end());
    openClInstructions.insert(openClInstructions.end(), {(6 << spv::WordCountShift) | spv::OpExtInst, voidType, resultId, openClSetId, 1, operandId});

    constexpr size_t headerSizeInWords = 5;
    auto spirv = NEO::createSpirvWithIgcaTarget(15, 0x3);
    const auto afterIgcaImport = headerSizeInWords + (spirv[headerSizeInWords] >> spv::WordCountShift);
    spirv.insert(spirv.begin() + afterIgcaImport, openClInstructions.begin(), openClInstructions.end());
    EXPECT_EQ("15ra", NEO::getIgcaTargetFromSpirv(asBinary(spirv)));
}

TEST(GetIgcaTargetFromSpirv, WhenModuleHasNoValidModuleLevelTargetArchitectureInstructionThenEmptyTargetIsReturned) {
    auto missingSpecifiersConstant = NEO::createSpirvWithIgcaTarget(20, 0x4, NEO::IgcaInstructionPlacement::afterFunction);
    missingSpecifiersConstant.back() = 99;
    auto missingArchitectureConstant = NEO::createSpirvWithIgcaTarget(20, std::nullopt, NEO::IgcaInstructionPlacement::afterFunction);
    missingArchitectureConstant.back() = 99;
    auto missingArchitectureOperand = NEO::createSpirvWithIgcaTarget(20, 0x4, NEO::IgcaInstructionPlacement::afterFunction);
    missingArchitectureOperand.resize(missingArchitectureOperand.size() - 2);
    missingArchitectureOperand[missingArchitectureOperand.size() - 7] -= 2 << spv::WordCountShift;
    auto byteSwappedWithoutMagic = NEO::createSpirvWithIgcaTarget(20, 0x4);
    for (auto &word : byteSwappedWithoutMagic) {
        word = (word >> 24) | ((word >> 8) & 0xff00) | ((word << 8) & 0xff0000) | (word << 24);
    }
    byteSwappedWithoutMagic[0] = 0;
    const std::vector<std::vector<uint32_t>> testCases = {
        NEO::createSpirvWithIgcaTarget(35, 0x3, NEO::IgcaInstructionPlacement::insideFunction),
        NEO::createSpirvWithIgcaTarget(15, 0x1),
        NEO::createSpirvWithIgcaTarget(15, 0xa),
        byteSwappedWithoutMagic,
        missingSpecifiersConstant,
        missingArchitectureConstant,
        missingArchitectureOperand,
        {0x07230203, 0x00010000, 0, 1, 0, (2 << 16) | 17, 4},
        {0x07230203}};
    for (const auto &spirv : testCases) {
        EXPECT_TRUE(NEO::getIgcaTargetFromSpirv(asBinary(spirv)).empty());
    }
}

TEST(GetIgcaTargetFromPisa, WhenPisaHeaderHasValidTargetDirectiveThenItsTargetIsReturned) {
    const std::vector<std::pair<std::string, std::string>> testCases = {
        {".version 1.0;\n.target 60c;\n", "60c"},
        {"# comment\n/* block\ncomment */ .version 1.0; .target 60;\n", "60"},
        {".version 1.0;\n.target \t60 ;\n.kernel @kernel()\n{\n}\n", "60"},
        {".version 1.0;\r\n.target 60c;\r\n", "60c"},
        {".version /* v */ 1.0;\n.target /* target */ 60ca// target\n;\n", "60ca"},
        {".version 1.0;\n.target 60c#target\n;\n", "60c"},
        {".version 1.0;\n.target 60c/* target */;\n", "60c"}};
    for (const auto &[pisa, expectedTarget] : testCases) {
        EXPECT_EQ(expectedTarget, NEO::getIgcaTargetFromPisa(asBinary(pisa))) << pisa;
    }
}

TEST(GetIgcaTargetFromPisa, WhenPisaHeaderHasNoValidTargetDirectiveThenEmptyTargetIsReturned) {
    const std::vector<std::string> testCases = {
        "",
        "/* unterminated comment .version 1.0;",
        " \t\n// comment\n.version 1.0;\n",
        ".kernel @kernel()\n{\n}\n",
        "!opencl.ocl.version = !{!0}\n!0 = !{i32 3, i32 0}\n",
        ".target 60c;\n.version 1.0;\n",
        ".version 1.0\n.target 60c;\n",
        ".version 1.0",
        ".version 1.0;\n.targets 60c;\n",
        ".version 1.0;\n.target ;\n",
        ".version 1.0;\n.target 60c",
        ".version 1.0;\n.target 1/0;\n",
        ".version 1.0;\n.target c60;\n",
        ".version 1.0;\n.target 60cr;\n",
        ".version 1.0;\n.target 60cab;\n",
        ".version 1.0;\n.target 60a;\n",
        ".version 1.0;\n.target 60aa;\n",
        ".version 1.0;\n.target 60C;\n"};
    for (const auto &pisa : testCases) {
        EXPECT_TRUE(NEO::getIgcaTargetFromPisa(asBinary(pisa)).empty()) << pisa;
    }
}
