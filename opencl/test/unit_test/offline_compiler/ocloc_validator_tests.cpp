/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/offline_compiler/source/ocloc_validator.h"
#include "shared/source/device_binary_format/device_binary_formats.h"
#include "shared/source/helpers/product_config_helper.h"
#include "shared/source/utilities/span_helper.h"
#include "shared/test/common/mocks/mock_modules_zebin.h"

#include "opencl/test/unit_test/offline_compiler/mock/mock_argument_helper.h"

#include "gtest/gtest.h"
#include "platforms.h"

TEST(OclocValidate, WhenFileArgIsMissingThenFail) {
    std::map<std::string, std::string> files;
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({}, &argHelper);
    EXPECT_EQ(-1, res);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_STREQ("Error : Mandatory argument -file is missing.\n", oclocStdout.c_str());
}

TEST(OclocValidate, WhenInputFileIsMissingThenFail) {
    MockOclocArgHelper::FilesMap files;
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    EXPECT_EQ(-1, res);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_STREQ("Error : Input file missing : src.gen\n", oclocStdout.c_str());
}

TEST(OclocValidate, WhenInputFileIsAvailableThenLogItsSize) {
    MockOclocArgHelper::FilesMap files{{"src.gen", "01234567"}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    EXPECT_NE(0, res);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_NE(nullptr, strstr(oclocStdout.c_str(), "Validating : src.gen (8 bytes).\n")) << oclocStdout;
}

TEST(OclocValidate, WhenInputFileIsNotZebinThenFail) {
    MockOclocArgHelper::FilesMap files{{"src.gen", "01234567"}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    EXPECT_EQ(-2, res);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_NE(nullptr, strstr(oclocStdout.c_str(), "Input is not a Zebin file (not elf or wrong elf object file type)")) << oclocStdout;
}

TEST(OclocValidate, WhenInputIsValidZebinThenReturnSucceed) {
    ZebinTestData::ValidEmptyProgram zebin;
    MockOclocArgHelper::FilesMap files{{"src.gen", MockOclocArgHelper::FileData(reinterpret_cast<const char *>(zebin.storage.data()),
                                                                                reinterpret_cast<const char *>(zebin.storage.data()) + zebin.storage.size())}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_EQ(0, res) << oclocStdout;
}

TEST(OclocValidate, WhenInputIsValid32BitZebinThenReturnSucceed) {
    ZebinTestData::ValidEmptyProgram<NEO::Elf::EI_CLASS_32> zebin;
    MockOclocArgHelper::FilesMap files{{"src.gen", MockOclocArgHelper::FileData(reinterpret_cast<const char *>(zebin.storage.data()),
                                                                                reinterpret_cast<const char *>(zebin.storage.data()) + zebin.storage.size())}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_EQ(0, res) << oclocStdout;
}

TEST(OclocValidate, WhenWarningsEmitedThenRedirectsThemToStdout) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::ConstStringRef miscData{"Miscellaneous data"};
    zebin.appendSection(NEO::Zebin::Elf::SHT_ZEBIN_MISC, ".misc.other", reinterpretSpan<const uint8_t>(miscData));
    MockOclocArgHelper::FilesMap files{{"src.gen", MockOclocArgHelper::FileData(reinterpret_cast<const char *>(zebin.storage.data()),
                                                                                reinterpret_cast<const char *>(zebin.storage.data()) + zebin.storage.size())}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_EQ(0, res) << oclocStdout;
    EXPECT_NE(nullptr, strstr(oclocStdout.c_str(), "Validator detected potential problems :\nDeviceBinaryFormat::zebin : unhandled SHT_ZEBIN_MISC section : .misc.other currently supports only : .misc.buildOptions, .misc.specConstantsIds, .misc.specConstantsValues.")) << oclocStdout;
}

TEST(OclocValidate, WhenErrorsEmitedThenRedirectsThemToStdout) {
    ZebinTestData::ValidEmptyProgram zebin;
    zebin.removeSection(NEO::Zebin::Elf::SHT_ZEBIN_ZEINFO, NEO::Zebin::Elf::SectionNames::zeInfo);
    std::string zeInfo = "version:" + versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion) + "\nkernels : \nkernels :\n";
    zebin.appendSection(NEO::Zebin::Elf::SHT_ZEBIN_ZEINFO, NEO::Zebin::Elf::SectionNames::zeInfo, reinterpretSpan<const uint8_t>(zeInfo));
    MockOclocArgHelper::FilesMap files{{"src.gen", MockOclocArgHelper::FileData(reinterpret_cast<const char *>(zebin.storage.data()),
                                                                                reinterpret_cast<const char *>(zebin.storage.data()) + zebin.storage.size())}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_EQ(static_cast<int>(NEO::DecodeError::invalidBinary), res) << oclocStdout;
    EXPECT_NE(nullptr, strstr(oclocStdout.c_str(), "Validator detected errors :\nDeviceBinaryFormat::zebin::ZeInfo : Expected at most 1 of kernels, got : 2")) << oclocStdout;
}

namespace {
const DeviceAotInfo *findDeviceAotInfoWithGrfSize(ProductConfigHelper &productConfigHelper, uint32_t grfSize) {
    for (const auto &deviceAotInfo : productConfigHelper.getDeviceAotInfo()) {
        if (grfSize == deviceAotInfo.hwInfo->capabilityTable.grfSize) {
            return &deviceAotInfo;
        }
    }
    return nullptr;
}

int validateSimd16LocalId(const std::vector<uint8_t> &intelGTNotes, uint32_t localIdSize, std::string &oclocStdout) {
    std::string zeInfo = "version : \'" + versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion) + R"===('
kernels :
  - name : valid_empty_kernel
    execution_env :
      simd_size : 16
      grf_count : 128
    per_thread_payload_arguments :
      - arg_type : local_id
        offset : 0
        size : )===" + std::to_string(localIdSize) +
                         "\n";
    ZebinTestData::ValidEmptyProgram zebin{zeInfo};
    zebin.appendSection(NEO::Elf::SHT_NOTE, NEO::Zebin::Elf::SectionNames::noteIntelGT, intelGTNotes);
    MockOclocArgHelper::FilesMap files{{"src.gen", MockOclocArgHelper::FileData(reinterpret_cast<const char *>(zebin.storage.data()),
                                                                                reinterpret_cast<const char *>(zebin.storage.data()) + zebin.storage.size())}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    oclocStdout = argHelper.getPrinterRef().getLog().str();
    return res;
}
} // namespace

TEST(OclocValidate, GivenZebinWithProductConfigOfTargetWith64ByteGrfWhenLocalIdIsSizedFor64ByteGrfThenBinaryIsValid) {
    ProductConfigHelper productConfigHelper;
    auto deviceAotInfo = findDeviceAotInfoWithGrfSize(productConfigHelper, 64u);
    if (nullptr == deviceAotInfo) {
        GTEST_SKIP();
    }
    auto intelGTNotes = ZebinTestData::createIntelGTNoteSection(versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion), static_cast<AOT::PRODUCT_CONFIG>(deviceAotInfo->aotConfig.value));
    std::string oclocStdout;
    EXPECT_EQ(0, validateSimd16LocalId(intelGTNotes, 192u, oclocStdout)) << oclocStdout;
}

TEST(OclocValidate, GivenZebinWithProductConfigOfTargetWith64ByteGrfWhenLocalIdIsSizedFor32ByteGrfThenBinaryIsInvalid) {
    ProductConfigHelper productConfigHelper;
    auto deviceAotInfo = findDeviceAotInfoWithGrfSize(productConfigHelper, 64u);
    if (nullptr == deviceAotInfo) {
        GTEST_SKIP();
    }
    auto intelGTNotes = ZebinTestData::createIntelGTNoteSection(versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion), static_cast<AOT::PRODUCT_CONFIG>(deviceAotInfo->aotConfig.value));
    std::string oclocStdout;
    EXPECT_EQ(static_cast<int>(NEO::DecodeError::invalidBinary), validateSimd16LocalId(intelGTNotes, 32u, oclocStdout)) << oclocStdout;
    EXPECT_NE(nullptr, strstr(oclocStdout.c_str(), "For simd=16 expected : 64 or 128 or 192. Got : 32")) << oclocStdout;
}

TEST(OclocValidate, GivenZebinWithUnknownProductConfigWhenLocalIdIsSizedFor32ByteGrfThenBinaryIsValid) {
    auto intelGTNotes = ZebinTestData::createIntelGTNoteSection(versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion), AOT::UNKNOWN_ISA);
    std::string oclocStdout;
    EXPECT_EQ(0, validateSimd16LocalId(intelGTNotes, 32u, oclocStdout)) << oclocStdout;
}

TEST(OclocValidate, GivenZebinWithNoteSectionAndUndefinedSectionNamesIndexWhenValidatingThenReturnInvalidBinary) {
    ZebinTestData::ValidEmptyProgram zebin;
    auto intelGTNotes = ZebinTestData::createIntelGTNoteSection(IGFX_UNKNOWN, IGFX_UNKNOWN_CORE, {}, versionToString(NEO::Zebin::ZeInfo::zeInfoDecoderVersion));
    zebin.appendSection(NEO::Elf::SHT_NOTE, NEO::Zebin::Elf::SectionNames::noteIntelGT, intelGTNotes);
    zebin.elfHeader->shStrNdx = NEO::Elf::SHN_UNDEF;
    MockOclocArgHelper::FilesMap files{{"src.gen", MockOclocArgHelper::FileData(reinterpret_cast<const char *>(zebin.storage.data()),
                                                                                reinterpret_cast<const char *>(zebin.storage.data()) + zebin.storage.size())}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_EQ(static_cast<int>(NEO::DecodeError::invalidBinary), res) << oclocStdout;
    EXPECT_NE(nullptr, strstr(oclocStdout.c_str(), "Invalid or missing shStrNdx in elf header")) << oclocStdout;
}

TEST(OclocValidate, GivenZebinWithSectionHeadersOutOfBoundsWhenValidatingThenReturnInvalidBinary) {
    ZebinTestData::ValidEmptyProgram zebin;
    zebin.elfHeader->shOff = zebin.storage.size();
    MockOclocArgHelper::FilesMap files{{"src.gen", MockOclocArgHelper::FileData(reinterpret_cast<const char *>(zebin.storage.data()),
                                                                                reinterpret_cast<const char *>(zebin.storage.data()) + zebin.storage.size())}};
    MockOclocArgHelper argHelper{files};
    argHelper.getPrinterRef().setSuppressMessages(true);
    int res = Ocloc::validate({"-file", "src.gen"}, &argHelper);
    std::string oclocStdout = argHelper.getPrinterRef().getLog().str();
    EXPECT_EQ(static_cast<int>(NEO::DecodeError::invalidBinary), res) << oclocStdout;
}
