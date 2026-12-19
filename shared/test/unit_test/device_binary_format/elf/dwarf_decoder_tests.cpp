/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device_binary_format/elf/dwarf.h"
#include "shared/source/device_binary_format/elf/dwarf_decoder.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/unit_test/device_binary_format/elf/dwarf_test_data.h"

#include <filesystem>
#include <limits>
#include <tuple>

using namespace DwarfTestData;
using namespace NEO::Dwarf;

namespace {

const std::string debugInfoWarning = "Warning: unsupported or malformed .debug_info - source file paths may be incomplete.\n";
constexpr uint8_t attributeOther = 0x3a;
const std::string debugLineWarning = "Warning: unsupported or malformed .debug_line - source annotation may be incomplete.\n";

LineTableRow row(uint64_t address, const std::filesystem::path &filePath, uint32_t line) {
    return {address, filePath.string(), line, false};
}

LineTableRow endOfSequence(uint64_t address) {
    return {address, "", 0, true};
}

void expectRows(const std::vector<LineTableRow> &expected, const std::vector<LineTableRow> &actual) {
    auto toTuple = [](const LineTableRow &row) { return std::make_tuple(row.address, row.filePath, row.line, row.endSequence); };
    ASSERT_EQ(expected.size(), actual.size());
    for (size_t i = 0; i < expected.size(); i++) {
        EXPECT_EQ(toTuple(expected[i]), toTuple(actual[i])) << "row " << i;
    }
}

struct TwoKernelsDebugInfo {
    TwoKernelsDebugInfo() {
        abbrev.uleb(1).uleb(tagCompileUnit).u8(0);
        abbrev.uleb(attributeName).uleb(formString).uleb(attributeStmtList).uleb(formSecOffset).uleb(attributeCompDir).uleb(formString).uleb(0).uleb(0);
        abbrev.uleb(0);
        const auto secondAbbrevTableOffset = abbrev.size();
        abbrev.uleb(1).uleb(tagCompileUnit).u8(0);
        abbrev.uleb(attributeStmtList).uleb(formSecOffset).uleb(attributeCompDir).uleb(formStrp).uleb(0).uleb(0);
        abbrev.uleb(0);

        debugStr.string("unused");
        const auto mulCompDirOffset = debugStr.size();
        debugStr.string(".");

        LineProgram addProgram;
        addProgram.includeDirectories = {"/work/add/tmp/../inc"};
        addProgram.files = {{"k.cl", 0}, {"helper.h", 1}};
        addProgram.setAddress(0).special(0, 1);
        addProgram.program.u8(5).uleb(7);
        addProgram.program.u8(2).uleb(0x20).u8(3).sleb(3).u8(1);
        addProgram.program.u8(4).uleb(2).u8(8).u8(9).u16(0xf).u8(3).sleb(-3);
        addProgram.program.u8(0).uleb(2).u8(4).uleb(5);
        addProgram.program.u8(1);
        addProgram.program.u8(2).uleb(0x10);
        addProgram.endSequence();

        LineProgram mulProgram;
        mulProgram.version = 5;
        mulProgram.includeDirectories = {"."};
        mulProgram.lineStrings.string("unused");
        mulProgram.files = {{"m.cl", 0}};
        mulProgram.program.u8(4).uleb(0);
        mulProgram.setAddress(0).special(0, 0).special(8, 2);
        mulProgram.program.u8(2).uleb(0x10);
        mulProgram.endSequence();

        debugLine.append(addProgram.encode());
        const auto mulProgramOffset = debugLine.size();
        debugLine.append(mulProgram.encode());
        debugLineStr = mulProgram.lineStrings;

        ByteWriter addDie;
        addDie.uleb(1).string("k.cl").u32(0).string("/work/add");
        ByteWriter mulDie;
        mulDie.uleb(1).u32(0).u32(0);
        debugInfo.append(encodeCompileUnit(4, 0, addDie));
        const auto mulUnitOffset = debugInfo.size();
        debugInfo.append(encodeCompileUnit(4, 0, mulDie));

        sections.debugLine = debugLine.bytes;
        sections.debugInfo = debugInfo.bytes;
        sections.debugAbbrev = abbrev.bytes;
        sections.debugStr = debugStr.bytes;
        sections.debugLineStr = debugLineStr.bytes;
        sections.debugInfoRelocations[mulUnitOffset + compileUnitAbbrevOffsetFieldOffset] = secondAbbrevTableOffset;
        sections.debugInfoRelocations[mulUnitOffset + compileUnitHeaderSize + 1] = mulProgramOffset;
        sections.debugInfoRelocations[mulUnitOffset + compileUnitHeaderSize + 5] = mulCompDirOffset;
        sections.debugLineAddresses[addProgram.encodedSetAddressOperandOffsets[0]] = {".text.add", 0};
        sections.debugLineAddresses[mulProgramOffset + mulProgram.encodedSetAddressOperandOffsets[0]] = {".text.mul", 8};
        for (const auto &[offset, addend] : mulProgram.encodedLineStringRelocations) {
            sections.debugLineRelocations[mulProgramOffset + offset] = static_cast<uint64_t>(addend);
        }
    }

    ByteWriter abbrev;
    ByteWriter debugStr;
    ByteWriter debugLineStr;
    ByteWriter debugLine;
    ByteWriter debugInfo;
    DebugSections sections;
};

LineProgram createSingleRowProgram() {
    LineProgram program;
    program.files = {{"k.cl", 0}};
    program.setAddress(0).special(0, 0);
    program.program.u8(2).uleb(0x10);
    program.endSequence();
    return program;
}

} // namespace

TEST(DwarfDecoderTests, GivenRelocatedDebugInfoAndLineProgramsForTwoSectionsWhenDecodingLineTablesThenRowsAreAssignedToSectionsWithFullPaths) {
    TwoKernelsDebugInfo debugInfo;
    std::string warnings;
    auto tables = decodeLineTables(debugInfo.sections, "", warnings);
    EXPECT_TRUE(warnings.empty()) << warnings;
    ASSERT_EQ(2U, tables.size());

    const std::filesystem::path addDirectory{"/work/add"};
    expectRows({row(0x0, addDirectory / "k.cl", 2),
                row(0x20, addDirectory / "k.cl", 5),
                row(0x40, std::filesystem::path{"/work/add/tmp/../inc"} / "helper.h", 2),
                endOfSequence(0x50)},
               tables[".text.add"]);
    expectRows({row(0x8, "m.cl", 1),
                row(0x10, "m.cl", 3),
                endOfSequence(0x20)},
               tables[".text.mul"]);
}

TEST(DwarfDecoderTests, GivenSourceDirWhenDecodingLineTablesThenSourceDirReplacesCompilationDirectory) {
    TwoKernelsDebugInfo debugInfo;
    std::string warnings;
    auto tables = decodeLineTables(debugInfo.sections, "src", warnings);
    EXPECT_TRUE(warnings.empty()) << warnings;

    const std::filesystem::path sourceDir{"src"};
    ASSERT_EQ(4U, tables[".text.add"].size());
    EXPECT_EQ((sourceDir / "k.cl").string(), tables[".text.add"][0].filePath);
    EXPECT_EQ((sourceDir / "inc" / "helper.h").string(), tables[".text.add"][2].filePath);
    ASSERT_EQ(3U, tables[".text.mul"].size());
    EXPECT_EQ((sourceDir / "m.cl").string(), tables[".text.mul"][0].filePath);
}

TEST(DwarfDecoderTests, GivenNoDebugLineWhenDecodingLineTablesThenNoRowsAndNoWarningsAreReturned) {
    const uint8_t debugInfo[12] = {0x10, 0x11, 0x12, 0x13};
    DebugSections sections;
    sections.debugInfo = debugInfo;

    std::string warnings;
    auto tables = decodeLineTables(sections, "", warnings);
    EXPECT_TRUE(tables.empty());
    EXPECT_TRUE(warnings.empty()) << warnings;
}

TEST(DwarfDecoderTests, GivenSequencesMeetingAtTheSameAddressAndUnusualOperandsWhenDecodingLineTablesThenEndOfSequenceIsSortedFirstAndInvalidRowsAreSkipped) {
    LineProgram program;
    program.version = 3;
    program.files = {{"a.cl", 0}};
    program.setAddress(0).special(0, 1);
    for (const uint8_t opcode : {2, 3}) {
        program.program.u8(opcode);
        for (int i = 0; i < 10; i++) {
            program.program.u8(0x80);
        }
        program.program.u8(1);
    }
    program.program.u8(4).uleb(0).u8(1);
    program.program.u8(4).uleb(1).u8(3).sleb(-5).u8(1);
    program.program.u8(3).sleb(5).u8(3).sleb(std::numeric_limits<int64_t>::max() - 2).u8(1);
    program.special(0, 1);
    program.program.u8(3).sleb(std::numeric_limits<int64_t>::max()).u8(1);
    program.program.u8(2).uleb(0x10);
    program.endSequence();
    program.setAddress(0).special(0, 0);
    program.endSequence();
    program.setAddress(0).special(0, 0);
    program.program.u8(2).uleb(8);
    program.program.u8(0).uleb(9).u8(3).string("b.cl").uleb(7).uleb(0).uleb(0);
    program.program.u8(4).uleb(2).u8(1);
    program.program.u8(0).uleb(5).u8(3).string("").uleb(0).uleb(0).uleb(0);
    program.program.u8(4).uleb(3).u8(1);
    program.program.u8(2).uleb(8);
    program.endSequence();

    DebugSections sections;
    auto debugLine = program.encode();
    sections.debugLine = debugLine;
    sections.debugLineAddresses[program.encodedSetAddressOperandOffsets[0]] = {".text.k", 0x20};
    sections.debugLineAddresses[program.encodedSetAddressOperandOffsets[2]] = {".text.k", 0x10};

    std::string warnings;
    auto tables = decodeLineTables(sections, "", warnings);
    EXPECT_TRUE(warnings.empty()) << warnings;
    ASSERT_EQ(1U, tables.size());
    expectRows({row(0x10, "a.cl", 1),
                row(0x18, "b.cl", 1),
                endOfSequence(0x20),
                row(0x20, "a.cl", 2),
                endOfSequence(0x30)},
               tables[".text.k"]);
}

TEST(DwarfDecoderTests, GivenDwarf5LineProgramWhenDecodingLineTablesThenPathsComeFromEntryFormatsAndFileIndicesStartAtZero) {
    for (const uint8_t filePathForm : {formLineStrp, formStrp}) {
        for (const uint8_t fileDirectoryIndexForm : {formData1, formData2, formUdata}) {
            LineProgram program;
            program.version = 5;
            program.filePathForm = filePathForm;
            program.fileDirectoryIndexForm = fileDirectoryIndexForm;
            program.includeDirectories = {"/comp", "inc", "/sys", "../up"};
            program.files = {{"k.cl", 0}, {"h.h", 1}, {"s.h", 2}, {"u.h", 3}};
            program.program.u8(4).uleb(0);
            program.setAddress(0).special(0, 1);
            program.program.u8(4).uleb(1);
            program.special(0x10, 0);
            program.program.u8(0).uleb(6).u8(3).string("x").uleb(0).uleb(0).uleb(0);
            program.program.u8(4).uleb(4).u8(1);
            program.program.u8(4).uleb(2);
            program.special(8, 0);
            program.program.u8(4).uleb(3);
            program.special(4, 0);
            program.program.u8(2).uleb(4);
            program.endSequence();
            auto debugLine = program.encode();
            auto debugInfo = encodeCompileUnit(5, 0, ByteWriter{}.uleb(1));

            DebugSections sections;
            sections.debugLine = debugLine;
            sections.debugInfo = debugInfo;
            if (filePathForm == formLineStrp) {
                sections.debugLineStr = program.lineStrings.bytes;
            } else {
                sections.debugStr = program.lineStrings.bytes;
            }
            for (const auto &[offset, addend] : program.encodedLineStringRelocations) {
                sections.debugLineRelocations[offset] = static_cast<uint64_t>(addend);
            }
            sections.debugLineAddresses[program.encodedSetAddressOperandOffsets[0]] = {".text.k", 0};

            std::string warnings;
            auto tables = decodeLineTables(sections, "", warnings);
            EXPECT_TRUE(warnings.empty()) << warnings;
            const std::filesystem::path compilationDirectory{"/comp"};
            const std::filesystem::path systemFile = compilationDirectory / "/sys" / "s.h";
            expectRows({row(0, compilationDirectory / "k.cl", 2),
                        row(0x10, compilationDirectory / "inc" / "h.h", 2),
                        row(0x18, systemFile, 2),
                        row(0x1c, compilationDirectory / "../up" / "u.h", 2),
                        endOfSequence(0x20)},
                       tables[".text.k"]);

            tables = decodeLineTables(sections, "src", warnings);
            EXPECT_TRUE(warnings.empty()) << warnings;
            ASSERT_EQ(5U, tables[".text.k"].size());
            EXPECT_EQ((std::filesystem::path{"src"} / "k.cl").string(), tables[".text.k"][0].filePath);
            EXPECT_EQ((std::filesystem::path{"src"} / "inc" / "h.h").string(), tables[".text.k"][1].filePath);
            EXPECT_EQ(systemFile.string(), tables[".text.k"][2].filePath);
            EXPECT_EQ((std::filesystem::path{"src"} / "../up" / "u.h").string(), tables[".text.k"][3].filePath);
        }
    }
}

TEST(DwarfDecoderTests, GivenCompileUnitWithVariousAttributeFormsWhenDecodingLineTablesThenCompilationDirectoryFromStringTableIsUsed) {
    const std::vector<uint8_t> skippedForms = {0x01, 0x03, 0x04, 0x05, 0x07, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
                                               0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x18, 0x19, 0x20,
                                               0x1a, 0x1e, 0x1f, 0x25, 0x26, 0x27, 0x28, 0x06, 0x17};
    ByteWriter abbrev;
    abbrev.uleb(1).uleb(tagCompileUnit).u8(0);
    for (auto form : skippedForms) {
        abbrev.uleb(attributeOther).uleb(form);
    }
    abbrev.uleb(attributeStmtList).uleb(formData4).uleb(attributeCompDir).uleb(formStrp).uleb(0).uleb(0).uleb(0);

    ByteWriter debugStr;
    debugStr.string("unused");
    const auto compDirStringOffset = debugStr.size();
    debugStr.string("/from/str");

    for (const uint16_t version : {2, 4}) {
        ByteWriter die;
        die.uleb(1);
        die.u64(0x1000);
        die.u16(2).u16(0);
        die.u32(1).u8(0);
        die.u16(0);
        die.u64(0);
        die.uleb(1).u8(0);
        die.u8(1).u8(0);
        die.u8(0);
        die.u8(1);
        die.sleb(-2);
        die.u32(0);
        die.uleb(300);
        if (version == 2) {
            die.u64(0);
        } else {
            die.u32(0);
        }
        die.u8(0);
        die.u16(0);
        die.u32(0);
        die.u64(0);
        die.uleb(0);
        die.uleb(2).u16(0);
        die.u64(0);
        die.uleb(0);
        die.u64(0).u64(0);
        die.u32(0);
        die.u8(0);
        die.u16(0);
        die.u8(0).u16(0);
        die.u32(0);
        die.u32(0).u32(0);
        die.u32(0);
        const auto compDirFieldOffset = compileUnitHeaderSize + die.size();
        die.u32(0);

        auto program = createSingleRowProgram();
        auto debugLine = program.encode();
        auto debugInfo = encodeCompileUnit(version, 0, die);

        DebugSections sections;
        sections.debugLine = debugLine;
        sections.debugInfo = debugInfo;
        sections.debugAbbrev = abbrev.bytes;
        sections.debugStr = debugStr.bytes;
        sections.debugInfoRelocations[compDirFieldOffset] = compDirStringOffset;
        sections.debugLineAddresses[program.encodedSetAddressOperandOffsets[0]] = {".text.k", 0};

        std::string warnings;
        auto tables = decodeLineTables(sections, "", warnings);
        EXPECT_TRUE(warnings.empty()) << warnings;
        expectRows({row(0, std::filesystem::path{"/from/str"} / "k.cl", 1), endOfSequence(0x10)}, tables[".text.k"]);
    }
}

TEST(DwarfDecoderTests, GivenUnsupportedOrMalformedDebugInfoWhenDecodingLineTablesThenWarningIsReturnedAndRelativePathsAreUsed) {
    ByteWriter abbrev;
    abbrev.uleb(1).uleb(tagCompileUnit).u8(0).uleb(attributeStmtList).uleb(formSecOffset).uleb(attributeOther).uleb(0x99).uleb(0).uleb(0);
    abbrev.uleb(2).uleb(tagCompileUnit).u8(0).uleb(attributeStmtList).uleb(formSecOffset).uleb(attributeCompDir).uleb(formString).uleb(0).uleb(0);
    abbrev.uleb(4).uleb(tagCompileUnit).u8(0).uleb(attributeOther).uleb(formBlock1).uleb(0).uleb(0);
    abbrev.uleb(5).uleb(tagCompileUnit).u8(0).uleb(0).uleb(0x99).uleb(0).uleb(0);
    abbrev.uleb(7).uleb(tagCompileUnit).u8(0).uleb(attributeStmtList).uleb(formSecOffset).uleb(attributeCompDir).uleb(formStrp).uleb(0).uleb(0);
    abbrev.uleb(0);
    const auto truncatedAbbrevOffset = static_cast<uint32_t>(abbrev.size());
    abbrev.uleb(6).uleb(tagCompileUnit).u8(0).uleb(attributeStmtList);

    ByteWriter validDie;
    validDie.uleb(2).u32(0).string("/dir");
    ByteWriter unknownFormDie;
    unknownFormDie.uleb(1).u32(0).u32(0);
    ByteWriter unknownCodeDie;
    unknownCodeDie.uleb(3).u32(0);
    ByteWriter truncatedDie;
    truncatedDie.uleb(2).u32(0).u8('/');
    ByteWriter oversizedBlockDie;
    oversizedBlockDie.uleb(4).u8(0x10);
    ByteWriter zeroAttributeDie;
    zeroAttributeDie.uleb(5).u32(0);
    ByteWriter truncatedAbbrevDie;
    truncatedAbbrevDie.uleb(6).u32(0);
    ByteWriter missingStringDie;
    missingStringDie.uleb(7).u32(0).u32(0);

    ByteWriter dwarf64Unit;
    dwarf64Unit.u32(0xffffffff).u64(0);
    ByteWriter oversizedUnit;
    oversizedUnit.u32(0x1000);

    const std::vector<std::vector<uint8_t>> malformedDebugInfos = {
        ByteWriter{}.u16(0).bytes,
        dwarf64Unit.bytes,
        oversizedUnit.bytes,
        encodeCompileUnit(1, 0, validDie),
        encodeCompileUnit(6, 0, validDie),
        encodeCompileUnit(4, 0, ByteWriter{}),
        encodeCompileUnit(4, 0, zeroAttributeDie),
        encodeCompileUnit(4, truncatedAbbrevOffset, truncatedAbbrevDie),
        encodeCompileUnit(4, 0, missingStringDie),
        encodeCompileUnit(4, 0, unknownFormDie),
        encodeCompileUnit(4, 0, unknownCodeDie),
        encodeCompileUnit(4, 0, truncatedDie),
        encodeCompileUnit(4, 0, oversizedBlockDie),
        encodeCompileUnit(4, 0x1000, validDie)};

    auto program = createSingleRowProgram();
    auto debugLine = program.encode();
    for (const auto &debugInfo : malformedDebugInfos) {
        DebugSections sections;
        sections.debugLine = debugLine;
        sections.debugInfo = debugInfo;
        sections.debugAbbrev = abbrev.bytes;
        sections.debugLineAddresses[program.encodedSetAddressOperandOffsets[0]] = {".text.k", 0};

        std::string warnings;
        auto tables = decodeLineTables(sections, "", warnings);
        EXPECT_EQ(debugInfoWarning, warnings);
        expectRows({row(0, "k.cl", 1), endOfSequence(0x10)}, tables[".text.k"]);
    }
}

TEST(DwarfDecoderTests, GivenUnsupportedOrMalformedLineProgramWhenDecodingLineTablesThenWarningIsReturnedAndValidProgramsAreStillDecoded) {
    LineProgram unsupportedVersionProgram = createSingleRowProgram();
    unsupportedVersionProgram.version = 6;
    LineProgram version1Program = createSingleRowProgram();
    version1Program.version = 1;
    LineProgram unknownFilePathFormProgram = createSingleRowProgram();
    unknownFilePathFormProgram.version = 5;
    unknownFilePathFormProgram.includeDirectories = {"."};
    unknownFilePathFormProgram.filePathForm = 0x99;
    LineProgram missingLineStringsProgram = createSingleRowProgram();
    missingLineStringsProgram.version = 5;
    missingLineStringsProgram.includeDirectories = {"."};
    auto headerPastUnitEnd = createSingleRowProgram().encode();
    constexpr size_t headerLengthFieldOffset = 6;
    headerPastUnitEnd[headerLengthFieldOffset + 1] = 0x10;
    LineProgram noDirectoriesProgram = createSingleRowProgram();
    noDirectoriesProgram.version = 5;
    noDirectoriesProgram.files.clear();
    LineProgram emptyDirectoryEntryProgram = createSingleRowProgram();
    emptyDirectoryEntryProgram.version = 5;
    emptyDirectoryEntryProgram.rawDirectoryTable = ByteWriter{}.u8(1).uleb(lineContentPath).uleb(0x19).uleb(1).bytes;
    LineProgram unknownDirectoryFormProgram = createSingleRowProgram();
    unknownDirectoryFormProgram.version = 5;
    unknownDirectoryFormProgram.rawDirectoryTable = ByteWriter{}.u8(1).uleb(lineContentPath).uleb(0x99).uleb(1).u8(0).bytes;
    LineProgram zeroLineRangeProgram = createSingleRowProgram();
    zeroLineRangeProgram.lineRange = 0;
    LineProgram truncatedProgram;
    truncatedProgram.files = {{"k.cl", 0}};
    truncatedProgram.program.u8(2).u8(0x80);

    ByteWriter unterminatedIncludeDirectory;
    unterminatedIncludeDirectory.u32(2 + 4 + 18 + 3).u16(4).u32(18 + 3).u8(1).u8(1).u8(1).u8(0xfb).u8(14).u8(13);
    for (uint8_t length : {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1}) {
        unterminatedIncludeDirectory.u8(length);
    }
    unterminatedIncludeDirectory.u8('i').u8('n').u8('c');
    ByteWriter dwarf64Unit;
    dwarf64Unit.u32(0xffffffff).u64(0);
    ByteWriter oversizedUnit;
    oversizedUnit.u32(0x1000);

    const std::vector<std::vector<uint8_t>> malformedPrograms = {
        unsupportedVersionProgram.encode(),
        version1Program.encode(),
        unknownFilePathFormProgram.encode(),
        missingLineStringsProgram.encode(),
        headerPastUnitEnd,
        ByteWriter{}.u16(0).bytes,
        noDirectoriesProgram.encode(),
        emptyDirectoryEntryProgram.encode(),
        unknownDirectoryFormProgram.encode(),
        zeroLineRangeProgram.encode(),
        truncatedProgram.encode(),
        unterminatedIncludeDirectory.bytes,
        dwarf64Unit.bytes,
        oversizedUnit.bytes};

    for (const auto &malformedProgram : malformedPrograms) {
        auto validProgram = createSingleRowProgram();
        ByteWriter debugLine;
        debugLine.append(validProgram.encode());
        debugLine.append(malformedProgram);

        DebugSections sections;
        sections.debugLine = debugLine.bytes;
        sections.debugLineAddresses[validProgram.encodedSetAddressOperandOffsets[0]] = {".text.k", 0};

        std::string warnings;
        auto tables = decodeLineTables(sections, "", warnings);
        EXPECT_EQ(debugLineWarning, warnings);
        expectRows({row(0, "k.cl", 1), endOfSequence(0x10)}, tables[".text.k"]);
    }
}

TEST(DwarfDecoderTests, GivenStmtListOrCompDirInFormThatCannotHoldItWhenDecodingLineTablesThenAttributeIsSkipped) {
    ByteWriter abbrev;
    abbrev.uleb(1).uleb(tagCompileUnit).u8(0).uleb(attributeStmtList).uleb(formSecOffset).uleb(attributeCompDir).uleb(formData1).uleb(0).uleb(0);
    abbrev.uleb(2).uleb(tagCompileUnit).u8(0).uleb(attributeStmtList).uleb(formUdata).uleb(attributeCompDir).uleb(formString).uleb(0).uleb(0);
    abbrev.uleb(0);

    ByteWriter debugInfo;
    debugInfo.append(encodeCompileUnit(4, 0, ByteWriter{}.uleb(1).u32(0).u8('/')));
    debugInfo.append(encodeCompileUnit(4, 0, ByteWriter{}.uleb(2).uleb(0).string("/udata")));

    auto program = createSingleRowProgram();
    auto debugLine = program.encode();
    DebugSections sections;
    sections.debugLine = debugLine;
    sections.debugInfo = debugInfo.bytes;
    sections.debugAbbrev = abbrev.bytes;
    sections.debugLineAddresses[program.encodedSetAddressOperandOffsets[0]] = {".text.k", 0};

    std::string warnings;
    auto tables = decodeLineTables(sections, "", warnings);
    EXPECT_TRUE(warnings.empty()) << warnings;
    expectRows({row(0, "k.cl", 1), endOfSequence(0x10)}, tables[".text.k"]);
}

TEST(DwarfDecoderTests, GivenDwarf5DirectoryIndexInFormNotAllowedForItWhenDecodingLineTablesThenFileIsResolvedAgainstCompilationDirectory) {
    LineProgram program;
    program.version = 5;
    program.fileDirectoryIndexForm = formData4;
    program.includeDirectories = {"/comp", "inc"};
    program.files = {{"h.h", 1}};
    program.program.u8(4).uleb(0);
    program.setAddress(0).special(0, 0);
    program.program.u8(2).uleb(0x10);
    program.endSequence();
    auto debugLine = program.encode();

    DebugSections sections;
    sections.debugLine = debugLine;
    sections.debugLineStr = program.lineStrings.bytes;
    for (const auto &[offset, addend] : program.encodedLineStringRelocations) {
        sections.debugLineRelocations[offset] = static_cast<uint64_t>(addend);
    }
    sections.debugLineAddresses[program.encodedSetAddressOperandOffsets[0]] = {".text.k", 0};

    std::string warnings;
    auto tables = decodeLineTables(sections, "", warnings);
    EXPECT_TRUE(warnings.empty()) << warnings;
    expectRows({row(0, std::filesystem::path{"/comp"} / "h.h", 1), endOfSequence(0x10)}, tables[".text.k"]);
}
