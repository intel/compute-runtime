/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/offline_compiler/source/decoder/source_annotation.h"
#include "shared/source/device_binary_format/elf/dwarf.h"
#include "shared/source/device_binary_format/elf/elf_decoder.h"
#include "shared/source/device_binary_format/elf/elf_encoder.h"
#include "shared/source/device_binary_format/zebin/zebin_elf.h"
#include "shared/test/common/test_macros/test.h"

#include "opencl/test/unit_test/offline_compiler/mock/mock_argument_helper.h"

#include <filesystem>
#include <tuple>

using NEO::Dwarf::LineTableRow;
using NEO::Zebin::Manipulator::annotateDisassembly;
using NEO::Zebin::Manipulator::getDebugSections;
using NEO::Zebin::Manipulator::SourceReader;

struct SourceAnnotationFixture {
    SourceAnnotationFixture() : argHelper(filesMap) {
        argHelper.messagePrinter.setSuppressMessages(true);
    }
    void setUp() {}
    void tearDown() {}

    MockOclocArgHelper::FilesMap filesMap;
    MockOclocArgHelper argHelper;
    std::string sourceDir;
};

using SourceAnnotationTests = Test<SourceAnnotationFixture>;

TEST_F(SourceAnnotationTests, GivenLineTableAndSourcesWhenAnnotatingDisassemblyThenSourceLinesPrecedeFirstInstructionOfEachLine) {
    filesMap["k.cl"] = "__kernel void k() {\r\n\tint x = 1;\r\n    \r\n}\r\n";
    filesMap["h.h"] = "int helper();\n";
    const std::vector<LineTableRow> rows = {
        {0x10, "k.cl", 2, false},
        {0x20, "h.h", 1, false},
        {0x30, "k.cl", 2, false},
        {0x40, "k.cl", 3, false},
        {0x48, "k.cl", 0, false},
        {0x50, "k.cl", 99, false},
        {0x60, "", 0, true}};
    const std::string disassembly = "L0:\n"
                                    "/* [0000]  */ instr0\n"
                                    "/* [0010]  */ instr1\n"
                                    "/* [0018]  */ instr2\n"
                                    "/* [0020]  */ instr3\n"
                                    "L48:\n"
                                    "/* [0030]  */ instr4\n"
                                    "/* [0040]  */ instr5\n"
                                    "/* [0048]  */ instr6\n"
                                    "/* [0050]  */ instr7\n"
                                    "/* [00x60] */ not an offset\n"
                                    "/* [0060]  */instr8";

    SourceReader sourceReader(&argHelper, sourceDir);
    const std::string expected = "L0:\n"
                                 "instr0\n"
                                 "\n"
                                 "// File: k.cl\n"
                                 "// Line 2:  int x = 1;\n"
                                 "instr1\n"
                                 "instr2\n"
                                 "\n"
                                 "// File: h.h\n"
                                 "// Line 1:  int helper();\n"
                                 "instr3\n"
                                 "L48:\n"
                                 "\n"
                                 "// File: k.cl\n"
                                 "// Line 2:  int x = 1;\n"
                                 "instr4\n"
                                 "\n"
                                 "// Line 3:\n"
                                 "instr5\n"
                                 "instr6\n"
                                 "\n"
                                 "// Line 99:\n"
                                 "instr7\n"
                                 "/* [00x60] */ not an offset\n"
                                 "instr8";
    EXPECT_EQ(expected, annotateDisassembly(disassembly, rows, sourceReader));
    EXPECT_TRUE(argHelper.getLog().empty()) << argHelper.getLog();
}

TEST_F(SourceAnnotationTests, GivenMissingSourceFileWhenAnnotatingTwoKernelsThenLineNumbersArePrintedWithoutTextAndWarningIsPrintedOnce) {
    const std::vector<LineTableRow> rows = {{0x0, "missing.cl", 7, false}};
    const std::string disassembly = "/* [0000]  */ instr0\n";

    SourceReader sourceReader(&argHelper, sourceDir);
    const std::string expected = "// File: missing.cl\n"
                                 "// Line 7:\n"
                                 "instr0\n";
    EXPECT_EQ(expected, annotateDisassembly(disassembly, rows, sourceReader));
    EXPECT_EQ(expected, annotateDisassembly(disassembly, rows, sourceReader));
    EXPECT_EQ("Warning: could not read source file missing.cl\n", argHelper.getLog());
}

TEST_F(SourceAnnotationTests, GivenSourceDirWhenFileIsMissingAtRecordedPathThenItIsReadFromSourceDirByFileName) {
    sourceDir = "src";
    filesMap[(std::filesystem::path{"src"} / "k.cl").string()] = "int x = 1;";
    const std::string recordedPath = (std::filesystem::path{"/other/machine"} / "k.cl").string();

    SourceReader sourceReader(&argHelper, sourceDir);
    EXPECT_EQ("int x = 1;", sourceReader.getLine(recordedPath, 1));
    EXPECT_EQ("int x = 1;", sourceReader.getLine("C:\\work\\k.cl", 1));
    EXPECT_TRUE(argHelper.getLog().empty()) << argHelper.getLog();
}

TEST_F(SourceAnnotationTests, GivenLinesWithoutValidInstructionOffsetWhenAnnotatingDisassemblyThenTheyAreCopiedUnchanged) {
    const std::vector<LineTableRow> rows = {{0x0, "k.cl", 1, false}};
    const std::string disassembly = "/* [0000\n"
                                    "/* [0000] no comment end\n"
                                    "/* [*/ 0000]\n"
                                    "/* [zz] */ instr\n";

    SourceReader sourceReader(&argHelper, sourceDir);
    EXPECT_EQ(disassembly, annotateDisassembly(disassembly, rows, sourceReader));
    EXPECT_TRUE(argHelper.getLog().empty()) << argHelper.getLog();
}

TEST_F(SourceAnnotationTests, GivenLineZeroOrSourceFileThatCannotBeLoadedWhenGettingLineThenNoTextIsReturned) {
    filesMap["k.cl"] = "int x = 1;";

    SourceReader sourceReader(&argHelper, sourceDir);
    EXPECT_FALSE(sourceReader.getLine("k.cl", 0).has_value());
    EXPECT_TRUE(argHelper.getLog().empty()) << argHelper.getLog();

    argHelper.shouldLoadDataFromFileReturnZeroSize = true;
    filesMap["unreadable.cl"] = "int y = 2;";
    EXPECT_FALSE(sourceReader.getLine("unreadable.cl", 1).has_value());
    EXPECT_EQ("Warning: could not read source file unreadable.cl\n", argHelper.getLog());
}

TEST(SourceAnnotationDebugSectionsTests, GivenZebinWithDebugSectionsAndRelocationsWhenGettingDebugSectionsThenSectionsAndResolvedRelocationsAreReturned) {
    using namespace NEO::Elf;
    namespace SectionNames = NEO::Dwarf::SectionNames;
    const uint8_t kernel[0x10] = {};
    const uint8_t debugInfo[0x10] = {1};
    const uint8_t debugAbbrev[0x10] = {2};
    const uint8_t debugLine[0x40] = {3};
    const uint8_t debugStr[0x10] = {4};
    const uint8_t debugLineStr[0x10] = {5};
    const uint8_t debugFrame[0x10] = {6};
    ElfEncoder<EI_CLASS_64> encoder;
    encoder.appendSection(SHT_PROGBITS, NEO::Zebin::Elf::SectionNames::textPrefix.str() + "add", {kernel, sizeof(kernel)});
    encoder.appendSection(SHT_PROGBITS, NEO::Zebin::Elf::SectionNames::textPrefix.str() + "mul", {kernel, sizeof(kernel)});
    encoder.appendSection(SHT_PROGBITS, NEO::ConstStringRef(SectionNames::debugInfo), {debugInfo, sizeof(debugInfo)});
    encoder.appendSection(SHT_PROGBITS, NEO::ConstStringRef(SectionNames::debugAbbrev), {debugAbbrev, sizeof(debugAbbrev)});
    encoder.appendSection(SHT_PROGBITS, NEO::ConstStringRef(SectionNames::debugLine), {debugLine, sizeof(debugLine)});
    encoder.appendSection(SHT_PROGBITS, NEO::ConstStringRef(SectionNames::debugStr), {debugStr, sizeof(debugStr)});
    encoder.appendSection(SHT_PROGBITS, NEO::ConstStringRef(SectionNames::debugLineStr), {debugLineStr, sizeof(debugLineStr)});
    encoder.appendSection(SHT_PROGBITS, ".debug_frame", {debugFrame, sizeof(debugFrame)});
    constexpr uint32_t mulTextSectionIndex = 2;
    constexpr uint32_t debugInfoSectionIndex = 3;
    constexpr uint32_t debugLineSectionIndex = 5;
    constexpr uint32_t debugFrameSectionIndex = 8;

    constexpr uint32_t addSymbolIndex = 1;
    constexpr uint32_t mulSymbolIndex = 2;
    constexpr uint32_t debugSectionSymbolIndex = 3;
    auto appendRelocations = [&](uint32_t targetSectionIndex, const std::string &targetSectionName, const std::vector<std::tuple<uint64_t, uint32_t, int64_t>> &relocations) {
        std::vector<ElfRela<EI_CLASS_64>> entries;
        for (const auto &[offset, symbolIndex, addend] : relocations) {
            ElfRela<EI_CLASS_64> relocation = {};
            relocation.offset = offset;
            relocation.addend = addend;
            relocation.setRelocationType(NEO::Zebin::Elf::RelocTypeZebin::R_ZE_SYM_ADDR);
            relocation.setSymbolTableIndex(symbolIndex);
            entries.push_back(relocation);
        }
        auto &section = encoder.appendSection(SHT_RELA, SpecialSectionNames::relaPrefix.str() + targetSectionName,
                                              {reinterpret_cast<const uint8_t *>(entries.data()), entries.size() * sizeof(entries[0])});
        section.info = targetSectionIndex;
    };
    appendRelocations(debugInfoSectionIndex, std::string(SectionNames::debugInfo), {{0x6, debugSectionSymbolIndex, 1}});
    appendRelocations(debugLineSectionIndex, std::string(SectionNames::debugLine), {{0x10, addSymbolIndex, 0}, {0x20, mulSymbolIndex, 4}, {0x30, debugSectionSymbolIndex, 7}});
    appendRelocations(debugFrameSectionIndex, ".debug_frame", {{0x8, mulSymbolIndex, 0}});

    ElfSymbolEntry<EI_CLASS_64> symbols[4] = {};
    symbols[addSymbolIndex].name = encoder.appendSectionName(NEO::Zebin::Elf::SectionNames::textPrefix.str() + "add");
    symbols[addSymbolIndex].shndx = debugInfoSectionIndex;
    symbols[mulSymbolIndex].name = encoder.appendSectionName("mul");
    symbols[mulSymbolIndex].shndx = mulTextSectionIndex;
    symbols[mulSymbolIndex].value = 4;
    symbols[debugSectionSymbolIndex].name = encoder.appendSectionName(std::string(SectionNames::debugAbbrev));
    symbols[debugSectionSymbolIndex].shndx = debugInfoSectionIndex;
    symbols[debugSectionSymbolIndex].value = 0x20;
    encoder.appendSection(SHT_SYMTAB, NEO::Zebin::Elf::SectionNames::symtab, {reinterpret_cast<const uint8_t *>(symbols), sizeof(symbols)});
    auto zebin = encoder.encode();

    std::string errors, warnings;
    auto elf = decodeElf<EI_CLASS_64>(zebin, errors, warnings);
    ASSERT_TRUE(errors.empty()) << errors;
    auto sections = getDebugSections(elf);

    auto expectSection = [&](uint32_t sectionIndex, std::span<const uint8_t> section) {
        EXPECT_EQ(elf.sectionHeaders[sectionIndex].data.data(), section.data());
        EXPECT_EQ(elf.sectionHeaders[sectionIndex].data.size(), section.size());
    };
    expectSection(debugInfoSectionIndex, sections.debugInfo);
    expectSection(4, sections.debugAbbrev);
    expectSection(debugLineSectionIndex, sections.debugLine);
    expectSection(6, sections.debugStr);
    expectSection(7, sections.debugLineStr);

    EXPECT_EQ((std::unordered_map<uint64_t, uint64_t>{{0x6, 0x21}}), sections.debugInfoRelocations);
    EXPECT_EQ((std::unordered_map<uint64_t, uint64_t>{{0x30, 0x27}}), sections.debugLineRelocations);
    ASSERT_EQ(2U, sections.debugLineAddresses.size());
    EXPECT_EQ(".text.add", sections.debugLineAddresses[0x10].sectionName);
    EXPECT_EQ(0U, sections.debugLineAddresses[0x10].address);
    EXPECT_EQ(".text.mul", sections.debugLineAddresses[0x20].sectionName);
    EXPECT_EQ(8U, sections.debugLineAddresses[0x20].address);
}
