/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/offline_compiler/source/ocloc_api.h"
#include "shared/offline_compiler/source/ocloc_fatbinary.h"
#include "shared/source/device_binary_format/ar/ar_encoder.h"
#include "shared/source/device_binary_format/elf/elf_decoder.h"
#include "shared/source/device_binary_format/elf/elf_encoder.h"
#include "shared/source/device_binary_format/elf/ocl_elf.h"
#include "shared/source/device_binary_format/zebin/zebin_elf.h"
#include "shared/test/common/helpers/spirv_test_helper.h"
#include "shared/test/common/mocks/mock_modules_zebin.h"

#include "gtest/gtest.h"
#include "mock/mock_argument_helper.h"
#include "mock/mock_ocloc_concat.h"
#include "platforms.h"

#include <array>

namespace NEO {
TEST(OclocConcatTest, GivenNoArgumentsWhenInitializingThenErrorIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    std::vector<std::string> args = {"ocloc", "concat"};

    mockArgHelper.messagePrinter.setSuppressMessages(true);
    auto error = oclocConcat.initialize(args);
    const auto output = mockArgHelper.getLog();

    EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_COMMAND_LINE), error);
    const std::string expectedOutput = "No files to concatenate were provided.\n";
    EXPECT_EQ(expectedOutput, output);
}

TEST(OclocConcatTest, GivenMissingFilesWhenInitializingThenErrorIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    std::vector<std::string> args = {"ocloc", "concat", "fatBinary1.ar", "fatBinary2.ar"};

    mockArgHelper.messagePrinter.setSuppressMessages(true);
    auto error = oclocConcat.initialize(args);
    const auto output = mockArgHelper.getLog();

    EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_COMMAND_LINE), error);
    const std::string expectedOutput = "fatBinary1.ar doesn't exist!\nfatBinary2.ar doesn't exist!\n";
    EXPECT_EQ(expectedOutput, output);
}

TEST(OclocConcatTest, GivenValidArgsWhenInitializingThenFileNamesToConcatAndOutputFileNameAreSetCorrectlyAndSuccessIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{
        {"fatBinary1.ar", "fatBinary1Data"},
        {"fatBinary2.ar", "fatBinary2Data"}};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    std::vector<std::string> args = {"ocloc", "concat", "fatBinary1.ar", "fatBinary2.ar", "-out", "fatBinary.ar"};

    mockArgHelper.messagePrinter.setSuppressMessages(true);
    auto error = oclocConcat.initialize(args);
    const auto output = mockArgHelper.getLog();

    EXPECT_EQ(static_cast<uint32_t>(OCLOC_SUCCESS), error);
    EXPECT_TRUE(output.empty());

    EXPECT_EQ(args[2], oclocConcat.fileNamesToConcat[0]);
    EXPECT_EQ(args[3], oclocConcat.fileNamesToConcat[1]);
    EXPECT_EQ(args[5], oclocConcat.fatBinaryName);
}

TEST(OclocConcatTest, GivenMissingOutFileNameAfterOutArgumentWhenInitializingThenErrorIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    std::vector<std::string> args = {"ocloc", "concat", "fatBinary1.ar", "fatBinary2.ar", "-out"};

    mockArgHelper.messagePrinter.setSuppressMessages(true);
    auto error = oclocConcat.initialize(args);
    const auto output = mockArgHelper.getLog();

    EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_COMMAND_LINE), error);
    const std::string expectedOutput = "Missing out file name after \"-out\" argument\n";
    EXPECT_EQ(expectedOutput, output);
}

TEST(OclocConcatTest, GivenErrorDuringDecodingArWhenConcatenatingThenErrorIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{
        {"fatBinary1.ar", "!<arch>\nInvalidAr"},
        {"fatBinary2.ar", "!<arch>\nfatBinary2Data"}};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    mockArgHelper.messagePrinter.setSuppressMessages(true);
    oclocConcat.shouldFailDecodingAr = true;
    oclocConcat.fileNamesToConcat = {"fatBinary1.ar",
                                     "fatBinary2.ar"};
    auto error = oclocConcat.concatenate();
    const auto output = mockArgHelper.messagePrinter.getLog().str();
    EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_FILE), error);
    EXPECT_EQ("fatBinary1.ar : Error while decoding AR file\n", output);
}

TEST(OclocConcatTest, GivenBinaryFileNonZebinWhenConcatenatingThenErrorIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{
        {"binary.bin", "NOT Zebin"}};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    mockArgHelper.messagePrinter.setSuppressMessages(true);
    oclocConcat.fileNamesToConcat = {"binary.bin"};
    auto error = oclocConcat.concatenate();
    const auto output = mockArgHelper.messagePrinter.getLog().str();
    EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_FILE), error);
    EXPECT_EQ("binary.bin : Unknown file type, expected a fat binary, a device binary, SPIR-V or a .pisa file\n", output);
}

TEST(OclocConcatTest, GivenZebinWithoutAOTProductConfigWhenConcatenatingThenErrorIsReturned) {
    ZebinTestData::ValidEmptyProgram zebin64;
    ZebinTestData::ValidEmptyProgram<Elf::EI_CLASS_32> zebin32;
    for (auto zebin : {&zebin64.storage, &zebin32.storage}) {
        MockOclocArgHelper::FilesMap mockArgHelperFilesMap{
            {"zebin.bin", std::string(reinterpret_cast<const char *>(zebin->data()), zebin->size())}};
        MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
        auto oclocConcat = MockOclocConcat(&mockArgHelper);
        mockArgHelper.messagePrinter.setSuppressMessages(true);
        oclocConcat.fileNamesToConcat = {"zebin.bin"};
        auto error = oclocConcat.concatenate();
        const auto output = mockArgHelper.messagePrinter.getLog().str();
        EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_FILE), error);
        EXPECT_EQ("zebin.bin : Couldn't find AOT product configuration in intelGTNotes section.\n", output);
    }
}

TEST(OclocConcatTest, GivenZebinWithAOTNoteAndFatBinaryWhenConcatenatingThenCorrectFatBinaryIsProduced) {
    std::vector<uint8_t> fatBinary;
    {
        std::array<uint8_t, 32> file{0};
        NEO::Ar::ArEncoder arEncoder(true);
        arEncoder.appendFileEntry("10.0.0", ArrayRef<const uint8_t>::fromAny(file.data(), file.size()));
        arEncoder.appendFileEntry("11.0.0", ArrayRef<const uint8_t>::fromAny(file.data(), file.size()));
        fatBinary = arEncoder.encode();
    }

    const AOT::PRODUCT_CONFIG productConfig = AOT::PRODUCT_CONFIG::TGL; // 12.0.0
    const auto intelGTNote = ZebinTestData::createIntelGTNoteSection(versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion), productConfig);
    ZebinTestData::ValidEmptyProgram zebin64;
    zebin64.appendSection(Elf::SHT_NOTE, Zebin::Elf::SectionNames::noteIntelGT, intelGTNote);
    ZebinTestData::ValidEmptyProgram<Elf::EI_CLASS_32> zebin32;
    zebin32.appendSection(Elf::SHT_NOTE, Zebin::Elf::SectionNames::noteIntelGT, intelGTNote);

    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{
        {"binary64.bin", std::string(reinterpret_cast<const char *>(zebin64.storage.data()), zebin64.storage.size())},
        {"binary32.bin", std::string(reinterpret_cast<const char *>(zebin32.storage.data()), zebin32.storage.size())},
        {"fatBinary.ar", std::string(reinterpret_cast<const char *>(fatBinary.data()), fatBinary.size())}};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    mockArgHelper.interceptOutput = true;
    mockArgHelper.messagePrinter.setSuppressMessages(true);

    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    oclocConcat.fileNamesToConcat = {
        "fatBinary.ar",
        "binary64.bin",
        "binary32.bin",
    };

    auto error = oclocConcat.concatenate();
    const auto output = mockArgHelper.messagePrinter.getLog().str();

    EXPECT_EQ(static_cast<uint32_t>(OCLOC_SUCCESS), error);
    EXPECT_TRUE(output.empty());
    EXPECT_EQ(1U, mockArgHelper.interceptedFiles.size());

    std::string errors, warnings;
    auto &concatedFatBinary = mockArgHelper.interceptedFiles["concat.ar"];
    auto concatedAr = NEO::Ar::decodeAr(ArrayRef<const uint8_t>::fromAny(reinterpret_cast<const uint8_t *>(concatedFatBinary.data()), concatedFatBinary.size()), errors, warnings);
    EXPECT_TRUE(errors.empty());
    EXPECT_TRUE(warnings.empty());
    ASSERT_EQ(8U, concatedAr.files.size());
    EXPECT_EQ("10.0.0", concatedAr.files[1].fileName);
    EXPECT_EQ("11.0.0", concatedAr.files[3].fileName);
    EXPECT_EQ("64.12.0.0", concatedAr.files[5].fileName);
    EXPECT_EQ("32.12.0.0", concatedAr.files[7].fileName);
}

namespace {
std::string toFileData(const std::vector<uint32_t> &words) {
    return std::string(reinterpret_cast<const char *>(words.data()), words.size() * sizeof(uint32_t));
}

std::string concatenateFiles(const MockOclocArgHelper::FilesMap &files, const std::vector<std::string> &fileNames) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap = files;
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    mockArgHelper.interceptOutput = true;
    mockArgHelper.messagePrinter.setSuppressMessages(true);

    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    oclocConcat.fileNamesToConcat = fileNames;
    EXPECT_EQ(static_cast<uint32_t>(OCLOC_SUCCESS), oclocConcat.concatenate());
    EXPECT_TRUE(mockArgHelper.messagePrinter.getLog().str().empty());
    return mockArgHelper.interceptedFiles["concat.ar"];
}

std::vector<Ar::ArFileEntryHeaderAndData> decodeEntries(const std::string &fatBinary) {
    std::string errors, warnings;
    auto ar = NEO::Ar::decodeAr(ArrayRef<const uint8_t>::fromAny(fatBinary.data(), fatBinary.size()), errors, warnings);
    EXPECT_TRUE(errors.empty()) << errors;
    EXPECT_TRUE(warnings.empty()) << warnings;
    std::vector<Ar::ArFileEntryHeaderAndData> entries;
    for (auto &file : ar.files) {
        if (false == file.fileName.startsWith("pad_")) {
            entries.push_back(file);
        }
    }
    return entries;
}
std::vector<Ar::ArFileEntryHeaderAndData> decodeEntries(std::string &&fatBinary) = delete; // entries point into fatBinary

std::string createFatBinary(const std::vector<std::pair<std::string, std::vector<uint8_t>>> &entries) {
    NEO::Ar::ArEncoder arEncoder(true);
    for (const auto &[entryName, entryData] : entries) {
        arEncoder.appendFileEntry(entryName, entryData);
    }
    const auto fatBinary = arEncoder.encode();
    return std::string(reinterpret_cast<const char *>(fatBinary.data()), fatBinary.size());
}

std::vector<uint8_t> createGenericIrWithIgcaTarget(uint32_t architecture, uint32_t specifiers) {
    const auto spirv = createSpirvWithIgcaTarget(architecture, specifiers);
    return createEncodedElfWithSpirv(ArrayRef<const uint8_t>::fromAny(spirv.data(), spirv.size()), {});
}

template <Elf::ElfIdentifierClass numBits>
std::string createZebinWithIr(uint32_t irSectionType, ConstStringRef irSectionName, ArrayRef<const uint8_t> ir) {
    ZebinTestData::ValidEmptyProgram<numBits> zebin;
    zebin.appendSection(Elf::SHT_NOTE, Zebin::Elf::SectionNames::noteIntelGT,
                        ZebinTestData::createIntelGTNoteSection(versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion), AOT::PRODUCT_CONFIG::TGL));
    zebin.appendSection(irSectionType, irSectionName, ir);
    return std::string(reinterpret_cast<const char *>(zebin.storage.data()), zebin.storage.size());
}

std::vector<std::string> getEntryNames(const std::vector<Ar::ArFileEntryHeaderAndData> &entries) {
    std::vector<std::string> entryNames;
    for (const auto &entry : entries) {
        entryNames.push_back(entry.fileName.str());
    }
    return entryNames;
}
} // namespace

TEST(OclocConcatTest, GivenSpirvAndPisaFilesWhenConcatenatingThenTheyAreWrappedIntoGenericIrEntriesNamedWithIgcaTarget) {
    const std::string spirv = toFileData(createSpirvWithIgcaTarget(15, 0x3));
    const std::string pisa = ".version 1.0;\n.target 60c;\n";
    const auto fatBinary = concatenateFiles({{"module.spv", spirv}, {"module.pisa", pisa}}, {"module.spv", "module.pisa"});
    const auto entries = decodeEntries(fatBinary);
    ASSERT_EQ(2U, entries.size());
    EXPECT_EQ("generic_ir.igca_15ra", entries[0].fileName);
    EXPECT_EQ("generic_ir.igca_60c", entries[1].fileName);

    std::string errors, warnings;
    auto spirvElf = Elf::decodeElf(entries[0].fileData, errors, warnings);
    ASSERT_NE(nullptr, spirvElf.elfFileHeader);
    EXPECT_EQ(Elf::ET_OPENCL_OBJECTS, spirvElf.elfFileHeader->type);
    auto spirvSection = std::find_if(spirvElf.sectionHeaders.begin(), spirvElf.sectionHeaders.end(),
                                     [](const auto &section) { return section.header->type == Elf::SHT_OPENCL_SPIRV; });
    ASSERT_NE(spirvElf.sectionHeaders.end(), spirvSection);
    EXPECT_EQ(spirv, std::string(reinterpret_cast<const char *>(spirvSection->data.begin()), spirvSection->data.size()));

    auto pisaElf = Elf::decodeElf(entries[1].fileData, errors, warnings);
    ASSERT_NE(nullptr, pisaElf.elfFileHeader);
    EXPECT_EQ(Elf::ET_REL, pisaElf.elfFileHeader->type);
    EXPECT_EQ(Elf::ElfMachine::EM_INTELGT, pisaElf.elfFileHeader->machine);
    auto pisaSection = std::find_if(pisaElf.sectionHeaders.begin(), pisaElf.sectionHeaders.end(),
                                    [](const auto &section) { return section.header->type == Zebin::Elf::SHT_ZEBIN_PISA; });
    ASSERT_NE(pisaElf.sectionHeaders.end(), pisaSection);
    EXPECT_EQ(pisa, std::string(reinterpret_cast<const char *>(pisaSection->data.begin()), pisaSection->data.size()));
}

TEST(OclocConcatTest, GivenPisaFileWithoutPisaExtensionWhenConcatenatingThenErrorIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{{"module.txt", ".version 1.0;\n.target 60c;\n"}};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    mockArgHelper.messagePrinter.setSuppressMessages(true);

    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    oclocConcat.fileNamesToConcat = {"module.txt"};

    EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_FILE), oclocConcat.concatenate());
    EXPECT_EQ("module.txt : Unknown file type, expected a fat binary, a device binary, SPIR-V or a .pisa file\n", mockArgHelper.messagePrinter.getLog().str());
}

TEST(OclocConcatTest, GivenZebinsWithSpirvOrPisaSectionWhenConcatenatingThenIgcaTargetIsAddedToEntryName) {
    const auto spirv = createSpirvWithIgcaTarget(15, 0x3);
    const auto spirvData = ArrayRef<const uint8_t>::fromAny(spirv.data(), spirv.size());
    const NEO::ConstStringRef pisa = ".version 1.0;\n.target 60c;\n";
    const auto pisaData = ArrayRef<const uint8_t>::fromAny(pisa.data(), pisa.size());

    const auto fatBinary64 = concatenateFiles({{"spirv.bin", createZebinWithIr<Elf::EI_CLASS_64>(Zebin::Elf::SHT_ZEBIN_SPIRV, Zebin::Elf::SectionNames::spv, spirvData)},
                                               {"pisa.bin", createZebinWithIr<Elf::EI_CLASS_64>(Zebin::Elf::SHT_ZEBIN_PISA, Zebin::Elf::SectionNames::pisa, pisaData)}},
                                              {"spirv.bin", "pisa.bin"});
    EXPECT_EQ((std::vector<std::string>{"64.12.0.0.igca_15ra", "64.12.0.0.igca_60c"}), getEntryNames(decodeEntries(fatBinary64)));

    const auto fatBinary32 = concatenateFiles({{"spirv.bin", createZebinWithIr<Elf::EI_CLASS_32>(Zebin::Elf::SHT_ZEBIN_SPIRV, Zebin::Elf::SectionNames::spv, spirvData)},
                                               {"pisa.bin", createZebinWithIr<Elf::EI_CLASS_32>(Zebin::Elf::SHT_ZEBIN_PISA, Zebin::Elf::SectionNames::pisa, pisaData)}},
                                              {"spirv.bin", "pisa.bin"});
    EXPECT_EQ((std::vector<std::string>{"32.12.0.0.igca_15ra", "32.12.0.0.igca_60c"}), getEntryNames(decodeEntries(fatBinary32)));
}

TEST(OclocConcatTest, GivenZebinWithSpirvAndPisaSectionsWhenConcatenatingThenIgcaTargetIsTakenFromTheLastIrSection) {
    const auto spirv = createSpirvWithIgcaTarget(15, 0x3);
    const NEO::ConstStringRef pisa = ".version 1.0;\n.target 60c;\n";
    ZebinTestData::ValidEmptyProgram<Elf::EI_CLASS_64> zebin;
    zebin.appendSection(Elf::SHT_NOTE, Zebin::Elf::SectionNames::noteIntelGT,
                        ZebinTestData::createIntelGTNoteSection(versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion), AOT::PRODUCT_CONFIG::TGL));
    zebin.appendSection(Zebin::Elf::SHT_ZEBIN_SPIRV, Zebin::Elf::SectionNames::spv, ArrayRef<const uint8_t>::fromAny(spirv.data(), spirv.size()));
    zebin.appendSection(Zebin::Elf::SHT_ZEBIN_PISA, Zebin::Elf::SectionNames::pisa, ArrayRef<const uint8_t>::fromAny(pisa.data(), pisa.size()));

    const auto fatBinary = concatenateFiles({{"zebin.bin", std::string(reinterpret_cast<const char *>(zebin.storage.data()), zebin.storage.size())}}, {"zebin.bin"});
    EXPECT_EQ((std::vector<std::string>{"64.12.0.0.igca_60c"}), getEntryNames(decodeEntries(fatBinary)));
}

TEST(OclocConcatTest, GivenZebinWithIgcaTargetInZeInfoWhenConcatenatingThenItIsUsedOnlyIfValidAndIrHasNoIgcaTarget) {
    const NEO::ConstStringRef pisa = ".version 1.0;\n.target 60c;\n";
    const struct {
        std::string zeInfoIgcaTarget;
        bool hasPisa;
        std::string expectedEntryName;
    } testCases[] = {
        {"'15ra'", false, "64.12.0.0.igca_15ra"},
        {"abc", false, "64.12.0.0"},
        {"15ra", true, "64.12.0.0.igca_60c"},
    };
    for (const auto &testCase : testCases) {
        ZebinTestData::ValidEmptyProgram<Elf::EI_CLASS_64> zebin(std::string{"---\nversion : '"} + versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion) + "'\nigca_target : " + testCase.zeInfoIgcaTarget + ZebinTestData::ValidEmptyProgram<>::defaultZeInfo);
        zebin.appendSection(Elf::SHT_NOTE, Zebin::Elf::SectionNames::noteIntelGT,
                            ZebinTestData::createIntelGTNoteSection(versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion), AOT::PRODUCT_CONFIG::TGL));
        if (testCase.hasPisa) {
            zebin.appendSection(Zebin::Elf::SHT_ZEBIN_PISA, Zebin::Elf::SectionNames::pisa, ArrayRef<const uint8_t>::fromAny(pisa.data(), pisa.size()));
        }
        const auto fatBinary = concatenateFiles({{"zebin.bin", std::string(reinterpret_cast<const char *>(zebin.storage.data()), zebin.storage.size())}}, {"zebin.bin"});
        EXPECT_EQ(std::vector<std::string>{testCase.expectedEntryName}, getEntryNames(decodeEntries(fatBinary)));
    }
}

TEST(OclocConcatTest, GivenFatBinariesWhenConcatenatingThenEntriesGetIgcaTargetOnlyFromTheirOwnIr) {
    const std::vector<uint32_t> spirvWithoutIgcaTarget = {0x07230203, 0x00010000, 0, 1, 0};
    const auto irWithoutIgcaTarget = createEncodedElfWithSpirv(ArrayRef<const uint8_t>::fromAny(spirvWithoutIgcaTarget.data(), spirvWithoutIgcaTarget.size()), {});
    const auto fatBinary15ra = createFatBinary({{"64.bmg", {1}}, {"64.dg2", createGenericIrWithIgcaTarget(15, 0x3)}, {"generic_ir", createGenericIrWithIgcaTarget(15, 0x3)}});
    const auto fatBinary20ca = createFatBinary({{"64.lnl", {2}}, {"64.ptl", irWithoutIgcaTarget}, {"generic_ir.igca_20ca", createGenericIrWithIgcaTarget(20, 0x5)}});
    const std::vector<std::string> expectedEntryNames = {"64.bmg", "64.dg2.igca_15ra", "generic_ir.igca_15ra", "64.lnl", "64.ptl", "generic_ir.igca_20ca"};

    const auto concatenatedFatBinary = concatenateFiles({{"fat15ra.ar", fatBinary15ra}, {"fat20ca.ar", fatBinary20ca}}, {"fat15ra.ar", "fat20ca.ar"});
    EXPECT_EQ(expectedEntryNames, getEntryNames(decodeEntries(concatenatedFatBinary)));

    const auto concatenatedAgain = concatenateFiles({{"concat.ar", concatenatedFatBinary}}, {"concat.ar"});
    EXPECT_EQ(expectedEntryNames, getEntryNames(decodeEntries(concatenatedAgain)));
}

TEST(OclocConcatTest, GivenFatBinariesWithIdenticalEntriesWhenConcatenatingThenTheyAreAddedOnce) {
    const auto fatBinary = createFatBinary({{"64.12.0.0", {1}}, {"generic_ir", {2}}});
    const auto otherFatBinary = createFatBinary({{"64.dg2", {3}}, {"generic_ir", {2}}});

    const auto concatenatedFatBinary = concatenateFiles({{"fat1.ar", fatBinary}, {"fat2.ar", fatBinary}, {"other.ar", otherFatBinary}}, {"fat1.ar", "fat2.ar", "other.ar"});
    const std::vector<std::string> expectedEntryNames = {"64.12.0.0", "generic_ir", "64.dg2"};
    EXPECT_EQ(expectedEntryNames, getEntryNames(decodeEntries(concatenatedFatBinary)));
}

TEST(OclocConcatTest, GivenEntriesWithSameNameAndDifferentContentWhenConcatenatingThenErrorIsReturned) {
    MockOclocArgHelper::FilesMap mockArgHelperFilesMap{
        {"fat.ar", createFatBinary({{"64.12.0.0", {1}}})},
        {"other.ar", createFatBinary({{"64.12.0.0", {3}}})}};
    MockOclocArgHelper mockArgHelper{mockArgHelperFilesMap};
    mockArgHelper.interceptOutput = true;
    mockArgHelper.messagePrinter.setSuppressMessages(true);

    auto oclocConcat = MockOclocConcat(&mockArgHelper);
    oclocConcat.fileNamesToConcat = {"fat.ar", "other.ar"};

    EXPECT_EQ(static_cast<uint32_t>(OCLOC_INVALID_FILE), oclocConcat.concatenate());
    EXPECT_EQ("other.ar : Entry 64.12.0.0 differs from an earlier entry with the same name\n", mockArgHelper.messagePrinter.getLog().str());
    EXPECT_FALSE(mockArgHelper.interceptedFiles.contains("concat.ar"));
}

} // namespace NEO
