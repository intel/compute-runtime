/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/source/device_binary_format/ar/ar.h"
#include "shared/source/device_binary_format/ar/ar_decoder.h"
#include "shared/source/device_binary_format/ar/ar_encoder.h"
#include "shared/source/device_binary_format/device_binary_formats.h"
#include "shared/source/device_binary_format/elf/elf_encoder.h"
#include "shared/source/device_binary_format/elf/ocl_elf.h"
#include "shared/source/device_binary_format/zebin/zebin_elf.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/product_config_helper.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_modules_zebin.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/test_macros/test_base.h"

#include "platforms.h"

TEST(IsDeviceBinaryFormatAr, GivenValidBinaryThenReturnTrue) {
    auto emptyArchive = ArrayRef<const uint8_t>::fromAny(NEO::Ar::arMagic.begin(), NEO::Ar::arMagic.size());
    EXPECT_TRUE(NEO::isDeviceBinaryFormat<NEO::DeviceBinaryFormat::archive>(emptyArchive));
}

TEST(IsDeviceBinaryFormatAr, GivenInvalidBinaryThenReturnTrue) {
    const uint8_t binary[] = "not_ar";
    EXPECT_FALSE(NEO::isDeviceBinaryFormat<NEO::DeviceBinaryFormat::archive>(binary));
}

TEST(UnpackSingleDeviceBinaryAr, WhenFailedToDecodeArThenUnpackingFails) {
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpackResult = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>({}, "", {}, unpackErrors, unpackWarnings);
    EXPECT_EQ(NEO::DeviceBinaryFormat::unknown, unpackResult.format);
    EXPECT_TRUE(unpackResult.deviceBinary.empty());
    EXPECT_TRUE(unpackResult.debugData.empty());
    EXPECT_TRUE(unpackResult.intermediateRepresentation.empty());
    EXPECT_TRUE(unpackResult.buildOptions.empty());
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;
    EXPECT_STREQ("Not an AR archive - mismatched file signature", unpackErrors.c_str());
}

TEST(UnpackSingleDeviceBinaryAr, WhenFailedToFindMatchingBinariesThenUnpackingFails) {
    auto emptyArchive = ArrayRef<const uint8_t>::fromAny(NEO::Ar::arMagic.begin(), NEO::Ar::arMagic.size());
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpackResult = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(emptyArchive, "", {}, unpackErrors, unpackWarnings);
    EXPECT_EQ(NEO::DeviceBinaryFormat::unknown, unpackResult.format);
    EXPECT_TRUE(unpackResult.deviceBinary.empty());
    EXPECT_TRUE(unpackResult.debugData.empty());
    EXPECT_TRUE(unpackResult.intermediateRepresentation.empty());
    EXPECT_TRUE(unpackResult.buildOptions.empty());
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;
    EXPECT_STREQ("Couldn't find matching binary in AR archive", unpackErrors.c_str());
}

TEST(UnpackSingleDeviceBinaryAr, WhenBinaryWithProductConfigIsFoundThenChooseItAsABestMatch) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &compilerProductHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<NEO::CompilerProductHelper>();
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo;
    NEO::HardwareIpVersion aotConfig = {0};
    aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);

    NEO::Ar::ArEncoder encoder;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredProductConfig = ProductConfigHelper::parseMajorMinorRevisionValue(aotConfig);
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";

    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProductConfig, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.aotConfig = aotConfig;
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    unpackErrors.clear();
    unpackWarnings.clear();
    auto decodedAr = NEO::Ar::decodeAr(arData, unpackErrors, unpackWarnings);
    EXPECT_NE(nullptr, decodedAr.magic);
    ASSERT_EQ(4U, decodedAr.files.size());
    EXPECT_EQ(unpacked.deviceBinary.begin(), decodedAr.files[1].fileData.begin());
    EXPECT_EQ(unpacked.deviceBinary.size(), decodedAr.files[1].fileData.size());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
}

TEST(UnpackSingleDeviceBinaryAr, WhenBinaryWithProductConfigIsFoundThenPackedTargetDeviceBinaryIsSet) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &compilerProductHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<NEO::CompilerProductHelper>();
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo;
    NEO::HardwareIpVersion aotConfig = {0};
    aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);

    NEO::Ar::ArEncoder encoder;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredProductConfig = ProductConfigHelper::parseMajorMinorRevisionValue(aotConfig);
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";

    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProductConfig, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.aotConfig = aotConfig;
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_NE(0U, unpacked.packedTargetDeviceBinary.size());
}

TEST(UnpackSingleDeviceBinaryAr, WhenMultipleBinariesMatchedThenChooseBestMatch) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &compilerProductHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<NEO::CompilerProductHelper>();
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo;
    NEO::HardwareIpVersion aotConfig = {0};
    aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);

    NEO::Ar::ArEncoder encoder;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";
    std::string requiredProductConfig = ProductConfigHelper::parseMajorMinorRevisionValue(aotConfig);

    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProductConfig, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    unpackErrors.clear();
    unpackWarnings.clear();
    auto decodedAr = NEO::Ar::decodeAr(arData, unpackErrors, unpackWarnings);
    EXPECT_NE(nullptr, decodedAr.magic);
    ASSERT_EQ(4U, decodedAr.files.size());
    EXPECT_EQ(unpacked.deviceBinary.begin(), decodedAr.files[3].fileData.begin());
    EXPECT_EQ(unpacked.deviceBinary.size(), decodedAr.files[3].fileData.size());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
}

TEST(UnpackSingleDeviceBinaryAr, WhenBestMatchWithProductFamilyIsntFullMatchThenChooseBestMatchButEmitWarnings) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::Ar::ArEncoder encoder;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_FALSE(unpackWarnings.empty());
    EXPECT_STREQ("Couldn't find perfectly matched binary in AR, using best usable", unpackWarnings.c_str());

    unpackErrors.clear();
    unpackWarnings.clear();
    auto decodedAr = NEO::Ar::decodeAr(arData, unpackErrors, unpackWarnings);
    EXPECT_NE(nullptr, decodedAr.magic);
    ASSERT_EQ(3U, decodedAr.files.size());
    EXPECT_EQ(unpacked.deviceBinary.begin(), decodedAr.files[1].fileData.begin());
    EXPECT_EQ(unpacked.deviceBinary.size(), decodedAr.files[1].fileData.size());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
}

TEST(UnpackSingleDeviceBinaryAr, WhenBestMatchWithProductConfigIsntFullMatchThenChooseBestMatchButEmitWarnings) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::Ar::ArEncoder encoder;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_FALSE(unpackWarnings.empty());
    EXPECT_STREQ("Couldn't find perfectly matched binary in AR, using best usable", unpackWarnings.c_str());

    unpackErrors.clear();
    unpackWarnings.clear();
    auto decodedAr = NEO::Ar::decodeAr(arData, unpackErrors, unpackWarnings);
    EXPECT_NE(nullptr, decodedAr.magic);
    ASSERT_EQ(3U, decodedAr.files.size());
    EXPECT_EQ(unpacked.deviceBinary.begin(), decodedAr.files[1].fileData.begin());
    EXPECT_EQ(unpacked.deviceBinary.size(), decodedAr.files[1].fileData.size());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
}

TEST(UnpackSingleDeviceBinaryAr, WhenFailedToUnpackMatchWithProductConfigThenTryUnpackAnyUsable) {
    ZebinTestData::ValidEmptyProgram zebin;
    // invalidBinary must be padded to 8 bytes in the AR so that the subsequent zebin entry
    // (file index 3) lands at an 8-byte aligned offset, satisfying ElfFileHeader alignment.
    const uint8_t invalidBinary[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

    NEO::MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &compilerProductHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<NEO::CompilerProductHelper>();
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo;
    NEO::HardwareIpVersion aotConfig = {0};
    aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);

    std::string requiredProductConfig = ProductConfigHelper::parseMajorMinorRevisionValue(aotConfig);

    NEO::Ar::ArEncoder encoder;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProductConfig, invalidBinary));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty());

    unpackErrors.clear();
    unpackWarnings.clear();
    auto decodedAr = NEO::Ar::decodeAr(arData, unpackErrors, unpackWarnings);
    EXPECT_NE(nullptr, decodedAr.magic);
    ASSERT_EQ(5U, decodedAr.files.size());
    EXPECT_EQ(unpacked.deviceBinary.begin(), decodedAr.files[3].fileData.begin());
    EXPECT_EQ(unpacked.deviceBinary.size(), decodedAr.files[3].fileData.size());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
}

TEST(UnpackSingleDeviceBinaryAr, WhenFailedToUnpackBestMatchWithProductFamilyThenTryUnpackingAnyUsable) {
    ZebinTestData::ValidEmptyProgram zebin;
    const uint8_t invalidBinary[] = {0xFF, 0xFF, 0xFF};
    NEO::Ar::ArEncoder encoder;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, invalidBinary));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_FALSE(unpackWarnings.empty());
    EXPECT_STREQ("Couldn't find perfectly matched binary in AR, using best usable", unpackWarnings.c_str());

    unpackErrors.clear();
    unpackWarnings.clear();
    auto decodedAr = NEO::Ar::decodeAr(arData, unpackErrors, unpackWarnings);
    EXPECT_NE(nullptr, decodedAr.magic);
    ASSERT_EQ(4U, decodedAr.files.size());
    EXPECT_EQ(unpacked.deviceBinary.begin(), decodedAr.files[1].fileData.begin());
    EXPECT_EQ(unpacked.deviceBinary.size(), decodedAr.files[1].fileData.size());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
}

TEST(UnpackSingleDeviceBinaryAr, WhenDeviceBinaryNotMatchedButIrWithProductFamilyAvailableThenUseIr) {
    ZebinTestData::ValidEmptyProgram zebin;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredPointerSize = "64";

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEnc64;
    elfEnc64.getElfFileHeader().type = NEO::Elf::ET_OPENCL_LIBRARY;
    elfEnc64.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, ArrayRef<const uint8_t>::fromAny(NEO::spirvMagic.begin(), NEO::spirvMagic.size()));
    auto elfData = elfEnc64.encode();

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct, ArrayRef<const uint8_t>(elfData)));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    EXPECT_FALSE(unpacked.intermediateRepresentation.empty());
}

TEST(UnpackSingleDeviceBinaryAr, WhenDeviceBinaryNotMatchedButIrWithProductConfigAvailableThenUseIr) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &compilerProductHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<NEO::CompilerProductHelper>();
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo;
    NEO::HardwareIpVersion aotConfig = {0};
    aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);

    std::string requiredProductConfig = ProductConfigHelper::parseMajorMinorRevisionValue(aotConfig);
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredPointerSize = "64";

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEnc64;
    elfEnc64.getElfFileHeader().type = NEO::Elf::ET_OPENCL_LIBRARY;
    elfEnc64.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, ArrayRef<const uint8_t>::fromAny(NEO::spirvMagic.begin(), NEO::spirvMagic.size()));
    auto elfData = elfEnc64.encode();

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProductConfig, ArrayRef<const uint8_t>(elfData)));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;
    target.aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    EXPECT_FALSE(unpacked.intermediateRepresentation.empty());
}

TEST(UnpackSingleDeviceBinaryAr, WhenDeviceBinaryNotMatchedButGenericIrFileAvailableThenUseGenericIr) {
    ZebinTestData::ValidEmptyProgram zebin;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredPointerSize = "64";

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
    elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;

    const auto spirvFile{ArrayRef<const uint8_t>::fromAny(NEO::spirvMagic.begin(), NEO::spirvMagic.size())};
    elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, spirvFile);

    const auto elfData = elfEncoder.encode();
    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry("generic_ir", ArrayRef<const uint8_t>(elfData)));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    EXPECT_FALSE(unpacked.intermediateRepresentation.empty());
}

TEST(UnpackSingleDeviceBinaryAr, GivenInvalidGenericIrFileWhenDeviceBinaryNotMatchedButGenericIrFileAvailableThenIrIsEmpty) {
    ZebinTestData::ValidEmptyProgram zebin;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
    elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;

    const auto elfData = elfEncoder.encode();
    ASSERT_TRUE(encoder.appendFileEntry("generic_ir", ArrayRef<const uint8_t>(elfData)));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    EXPECT_TRUE(unpacked.intermediateRepresentation.empty());
}

TEST(UnpackSingleDeviceBinaryAr, WhenDeviceBinaryMatchedButHasNoIrAndGenericIrFileAvailableThenUseBinaryWithAssignedGenericIr) {
    ZebinTestData::ValidEmptyProgram zebin;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoderIr;
    elfEncoderIr.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;

    const std::string customSprivContent{"\x07\x23\x02\x03This is a custom file, with SPIR-V magic!"};
    const auto spirvFile{ArrayRef<const uint8_t>::fromAny(customSprivContent.data(), customSprivContent.size())};
    elfEncoderIr.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, spirvFile);

    const auto elfIrData = elfEncoderIr.encode();
    ASSERT_TRUE(encoder.appendFileEntry("generic_ir", ArrayRef<const uint8_t>(elfIrData)));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    ASSERT_FALSE(unpacked.intermediateRepresentation.empty());
    ASSERT_EQ(customSprivContent.size(), unpacked.intermediateRepresentation.size());

    const auto isSpirvSameAsInGenericIr = std::memcmp(customSprivContent.data(), unpacked.intermediateRepresentation.begin(), customSprivContent.size()) == 0;
    EXPECT_TRUE(isSpirvSameAsInGenericIr);
    EXPECT_EQ(IGC::CodeType::spirV, unpacked.intermediateRepresentationCodeType);
    EXPECT_TRUE(unpacked.isIntermediateRepresentationFromGenericIr);

    EXPECT_FALSE(unpacked.deviceBinary.empty());
}

static std::vector<uint8_t> createGenericIrWithPisa(NEO::ConstStringRef pisa) {
    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
    elfEncoder.getElfFileHeader().type = NEO::Elf::ET_REL;
    elfEncoder.getElfFileHeader().machine = NEO::Elf::ElfMachine::EM_INTELGT;
    elfEncoder.appendSection(NEO::Zebin::Elf::SHT_ZEBIN_PISA, NEO::Zebin::Elf::SectionNames::pisa, ArrayRef<const uint8_t>::fromAny(pisa.data(), pisa.size()));
    return elfEncoder.encode();
}

TEST(UnpackSingleDeviceBinaryAr, WhenDeviceBinaryNotMatchedButGenericIrWithPisaAvailableThenUsePisa) {
    ZebinTestData::ValidEmptyProgram zebin;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    const NEO::ConstStringRef pisa = ".version 1.0;\n.target 60c;\n";

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(NEO::Ar::SpecialFileNames::genericIr, ArrayRef<const uint8_t>(createGenericIrWithPisa(pisa))));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    EXPECT_TRUE(unpacked.deviceBinary.empty());
    EXPECT_EQ(pisa, NEO::ConstStringRef(reinterpret_cast<const char *>(unpacked.intermediateRepresentation.begin()), unpacked.intermediateRepresentation.size()));
    EXPECT_EQ(NEO::pisaCodeType, unpacked.intermediateRepresentationCodeType);
}

TEST(UnpackSingleDeviceBinaryAr, GivenForceCompatibilityModeWhenOnlyGenericIrWithPisaAvailableThenPisaIsUsedWithoutDeviceBinary) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.ForceCompatibilityMode.set(true);
    const NEO::ConstStringRef pisa = ".version 1.0;\n.target 60c;\n";

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(NEO::Ar::SpecialFileNames::genericIr, ArrayRef<const uint8_t>(createGenericIrWithPisa(pisa))));

    NEO::TargetDevice target;
    target.productFamily = productFamily;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, NEO::hardwarePrefix[productFamily], target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;

    EXPECT_TRUE(unpacked.deviceBinary.empty());
    EXPECT_EQ(pisa, NEO::ConstStringRef(reinterpret_cast<const char *>(unpacked.intermediateRepresentation.begin()), unpacked.intermediateRepresentation.size()));
    EXPECT_EQ(NEO::pisaCodeType, unpacked.intermediateRepresentationCodeType);
}

TEST(UnpackSingleDeviceBinaryAr, WhenDeviceBinaryMatchedButHasNoIrAndGenericIrWithPisaAvailableThenPisaIsAssignedWithItsCodeType) {
    ZebinTestData::ValidEmptyProgram zebin;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";
    const NEO::ConstStringRef pisa = ".version 1.0;\n.target 60c;\n";

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(NEO::Ar::SpecialFileNames::genericIr, ArrayRef<const uint8_t>(createGenericIrWithPisa(pisa))));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    EXPECT_FALSE(unpacked.deviceBinary.empty());
    EXPECT_EQ(pisa, NEO::ConstStringRef(reinterpret_cast<const char *>(unpacked.intermediateRepresentation.begin()), unpacked.intermediateRepresentation.size()));
    EXPECT_EQ(NEO::pisaCodeType, unpacked.intermediateRepresentationCodeType);
}

TEST(UnpackSingleDeviceBinaryAr, WhenDeviceBinaryMatchedAlreadyHasIrAndGenericIrFileAvailableThenGenericIrIsIgnored) {
    ZebinTestData::ValidEmptyProgram zebin;
    const auto spirvContent = ArrayRef<const uint8_t>::fromAny(NEO::spirvMagic.begin(), NEO::spirvMagic.size());
    zebin.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, "spirv", spirvContent);

    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoderIr;
    elfEncoderIr.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;
    const std::string differentSpirv{"\x07\x23\x02\x03 different-spirv-in-generic-ir"};
    elfEncoderIr.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject,
                               ArrayRef<const uint8_t>::fromAny(differentSpirv.data(), differentSpirv.size()));
    auto elfIrData = elfEncoderIr.encode();
    ASSERT_TRUE(encoder.appendFileEntry("generic_ir", ArrayRef<const uint8_t>(elfIrData)));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    ASSERT_FALSE(unpacked.deviceBinary.empty());
    ASSERT_FALSE(unpacked.intermediateRepresentation.empty());
    ASSERT_EQ(NEO::spirvMagic.size(), unpacked.intermediateRepresentation.size());
    EXPECT_EQ(0, memcmp(NEO::spirvMagic.begin(), unpacked.intermediateRepresentation.begin(), NEO::spirvMagic.size()));
    EXPECT_FALSE(unpacked.isIntermediateRepresentationFromGenericIr);
}

TEST(UnpackSingleDeviceBinaryAr, WhenOnlyIrIsAvailableThenUseOneFromBestMatchedBinary) {
    ZebinTestData::ValidEmptyProgram zebin;
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEnc64Best;
    elfEnc64Best.getElfFileHeader().type = NEO::Elf::ET_OPENCL_LIBRARY;
    elfEnc64Best.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, ArrayRef<const uint8_t>::fromAny(NEO::llvmBcMagic.begin(), NEO::llvmBcMagic.size()));
    auto elfDataBest = elfEnc64Best.encode();

    NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEnc64Second;
    elfEnc64Second.getElfFileHeader().type = NEO::Elf::ET_OPENCL_LIBRARY;
    elfEnc64Second.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, ArrayRef<const uint8_t>::fromAny(NEO::spirvMagic.begin(), NEO::spirvMagic.size()));
    auto elfDataSecond = elfEnc64Second.encode();

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct, ArrayRef<const uint8_t>(elfDataSecond)));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "." + requiredProduct + "." + requiredStepping, ArrayRef<const uint8_t>(elfDataBest)));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;

    EXPECT_FALSE(unpacked.intermediateRepresentation.empty());
    EXPECT_TRUE(NEO::isLlvmBitcode(unpacked.intermediateRepresentation));
}

TEST(UnpackSingleDeviceBinaryAr, WhenCouldNotFindBinaryWithRightPointerSizeThenUnpackingFails) {
    ZebinTestData::ValidEmptyProgram zebin;
    NEO::Ar::ArEncoder encoder;

    NEO::MockExecutionEnvironment mockExecutionEnvironment{};
    const auto &compilerProductHelper = mockExecutionEnvironment.rootDeviceEnvironments[0]->getHelper<NEO::CompilerProductHelper>();
    NEO::HardwareInfo hwInfo = *NEO::defaultHwInfo;
    NEO::HardwareIpVersion aotConfig = {0};
    aotConfig.value = compilerProductHelper.getHwIpVersion(hwInfo);

    std::string requiredProductConfig = ProductConfigHelper::parseMajorMinorRevisionValue(aotConfig);
    std::string requiredProduct = NEO::hardwarePrefix[productFamily];
    std::string requiredStepping = "0";
    std::string requiredPointerSize = "64";
    std::string wrongPointerSize = "32";

    ASSERT_TRUE(encoder.appendFileEntry(wrongPointerSize, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(wrongPointerSize + "." + requiredProduct, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(wrongPointerSize + "." + requiredProduct + "." + requiredStepping, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(requiredPointerSize + "unk." + requiredStepping, zebin.storage));
    ASSERT_TRUE(encoder.appendFileEntry(wrongPointerSize + requiredProductConfig, zebin.storage));

    NEO::TargetDevice target;
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;
    target.aotConfig = aotConfig;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;
    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requiredProduct, target, unpackErrors, unpackWarnings);
    EXPECT_EQ(NEO::DeviceBinaryFormat::unknown, unpacked.format);
    EXPECT_TRUE(unpacked.deviceBinary.empty());
    EXPECT_TRUE(unpacked.debugData.empty());
    EXPECT_TRUE(unpacked.intermediateRepresentation.empty());
    EXPECT_TRUE(unpacked.buildOptions.empty());
    EXPECT_TRUE(unpackWarnings.empty()) << unpackWarnings;
    EXPECT_STREQ("Couldn't find matching binary in AR archive", unpackErrors.c_str());
}

TEST(UnpackSingleDeviceBinaryAr, WhenRequestedDeviceHasCompatibleFallbackThenUseFallbackDevice) {
    ZebinTestData::ValidEmptyProgram zebin;

    std::string requestedProduct = "lnl";
    std::string fallbackProduct = "bmg";

    {
        auto compatibleDevices = ProductConfigHelper::getCompatibilityFallbackProductAbbreviations(AOT::LNL_B0);

        if (compatibleDevices.empty() ||
            std::find(compatibleDevices.begin(), compatibleDevices.end(), fallbackProduct) == compatibleDevices.end()) {
            GTEST_SKIP();
        }
    }

    NEO::Ar::ArEncoder encoder{true};
    std::string pointerSize = "64";

    ASSERT_TRUE(encoder.appendFileEntry(pointerSize + "." + fallbackProduct, zebin.storage));

    NEO::TargetDevice target{};
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;
    target.aotConfig.value = AOT::LNL_B0;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;

    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, requestedProduct, target, unpackErrors, unpackWarnings);

    EXPECT_TRUE(unpackErrors.empty());
    EXPECT_FALSE(unpacked.deviceBinary.empty());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
    EXPECT_STREQ("Couldn't find perfectly matched binary in AR, using best usable", unpackWarnings.c_str());
}

TEST(ProductConfigHelper, GivenUnknownDeviceWhenGettingCompatibilityFallbacksThenReturnEmpty) {
    auto result = ProductConfigHelper::getCompatibilityFallbackProductAbbreviations(AOT::UNKNOWN_ISA);

    EXPECT_TRUE(result.empty());
}

TEST(UnpackSingleDeviceBinaryAr, GivenProductAbbreviationWithoutDeviceAcronymWhenTargetConfigHasCompatibleFallbackThenUseFallbackDevice) {
    auto compatibleConfigs = AOT::compatibilityMapping.find(AOT::PTL_H_B0);
    if (AOT::deviceAcronyms.find("ptl-h") == AOT::deviceAcronyms.end() ||
        compatibleConfigs == AOT::compatibilityMapping.end() ||
        std::find(compatibleConfigs->second.begin(), compatibleConfigs->second.end(), AOT::NVL_U_B0) == compatibleConfigs->second.end()) {
        GTEST_SKIP();
    }

    ZebinTestData::ValidEmptyProgram zebin;

    NEO::Ar::ArEncoder encoder{true};
    ASSERT_TRUE(encoder.appendFileEntry("64.ptl", zebin.storage));

    NEO::TargetDevice target{};
    target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
    target.aotConfig.value = AOT::NVL_U_B0;
    target.stepping = 0U;
    target.maxPointerSizeInBytes = 8U;

    auto arData = encoder.encode();
    std::string unpackErrors;
    std::string unpackWarnings;

    auto unpacked = NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, "nvls", target, unpackErrors, unpackWarnings);

    EXPECT_TRUE(unpackErrors.empty()) << unpackErrors;
    EXPECT_FALSE(unpacked.deviceBinary.empty());
    EXPECT_EQ(NEO::DeviceBinaryFormat::zebin, unpacked.format);
    EXPECT_STREQ("Couldn't find perfectly matched binary in AR, using best usable", unpackWarnings.c_str());
}

struct UnpackSingleDeviceBinaryArIgcaTest : public ::testing::Test {
    void SetUp() override {
        target.productFamily = static_cast<PRODUCT_FAMILY>(zebin.elfHeader->machine);
        target.aotConfig.value = AOT::BMG_G21_A0;
        target.stepping = 0U;
        target.maxPointerSizeInBytes = 8U;
    }

    std::string deviceBinaryName(const std::string &igcaTargetSuffix) const {
        return "64." + ProductConfigHelper::parseMajorMinorRevisionValue(target.aotConfig) + igcaTargetSuffix;
    }

    void appendIr(const std::string &entryName) {
        NEO::Elf::ElfEncoder<NEO::Elf::EI_CLASS_64> elfEncoder;
        elfEncoder.getElfFileHeader().type = NEO::Elf::ET_OPENCL_OBJECTS;
        const auto spirv = std::string(reinterpret_cast<const char *>(NEO::spirvMagic.begin()), NEO::spirvMagic.size()) + entryName;
        elfEncoder.appendSection(NEO::Elf::SHT_OPENCL_SPIRV, NEO::Elf::SectionNamesOpenCl::spirvObject, ArrayRef<const uint8_t>::fromAny(spirv.data(), spirv.size()));
        ASSERT_TRUE(encoder.appendFileEntry(entryName, ArrayRef<const uint8_t>(elfEncoder.encode())));
    }

    void appendDeviceBinary(const std::string &entryName) {
        ASSERT_TRUE(encoder.appendFileEntry(entryName, zebin.storage));
    }

    NEO::SingleDeviceBinary unpack() {
        arData = encoder.encode();
        unpackErrors.clear();
        std::string unpackWarnings;
        return NEO::unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(arData, NEO::hardwarePrefix[productFamily], target, unpackErrors, unpackWarnings);
    }

    std::string getSourceEntryName(ArrayRef<const uint8_t> data) {
        std::string errors, warnings;
        const auto decodedAr = NEO::Ar::decodeAr(arData, errors, warnings);
        for (const auto &file : decodedAr.files) {
            if ((false == data.empty()) && (data.begin() >= file.fileData.begin()) && (data.end() <= file.fileData.end())) {
                return file.fileName.str();
            }
        }
        return {};
    }

    ZebinTestData::ValidEmptyProgram<> zebin;
    NEO::TargetDevice target;
    NEO::Ar::ArEncoder encoder{true};
    std::vector<uint8_t> arData;
    std::string unpackErrors;
};

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenGenericIrsWithIgcaTargetsWhenUnpackingThenHighestCompatibleTargetWithMostSpecificFeatureSetIsUsed) {
    const std::pair<std::vector<std::string>, std::string> testCases[] = {
        {{"generic_ir", "generic_ir.igca_10r", "generic_ir.igca_40r", "generic_ir.igca_50r", "generic_ir.igca_20c", "generic_ir.igca_40ra", "generic_ir.igca_15ra"}, "generic_ir.igca_40ra"},
        {{"generic_ir.igca_30r", "generic_ir.igca_40"}, "generic_ir.igca_40"},
        {{"generic_ir.igca_40", "generic_ir.igca_40r", "generic_ir"}, "generic_ir.igca_40r"},
        {{"generic_ir.igca_40x", "generic_ir.igca_bad.igca_40r", "generic_ir.igca_10r"}, "generic_ir.igca_10r"},
        {{"generic_ir.igca_50r", "generic_ir.igca_20c"}, ""},
    };
    for (const auto &[entryNames, expectedEntryName] : testCases) {
        encoder = NEO::Ar::ArEncoder{true};
        for (const auto &entryName : entryNames) {
            appendIr(entryName);
        }
        const auto unpacked = unpack();
        EXPECT_TRUE(unpacked.deviceBinary.empty());
        EXPECT_EQ(expectedEntryName, getSourceEntryName(unpacked.intermediateRepresentation)) << entryNames[0];
        EXPECT_EQ(expectedEntryName.empty(), false == unpackErrors.empty()) << entryNames[0];
    }
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenDeviceBinariesWithIgcaTargetsWhenUnpackingThenMostSpecificCompatibleDeviceBinaryIsPreferredOverGenericIr) {
    appendDeviceBinary(deviceBinaryName(".igca_15ra"));
    appendDeviceBinary(deviceBinaryName(".igca_10r"));
    appendDeviceBinary(deviceBinaryName(".igca_30r"));
    appendDeviceBinary(deviceBinaryName(".igca_50r"));
    appendDeviceBinary(deviceBinaryName(""));
    appendIr("generic_ir.igca_40r");

    const auto unpacked = unpack();
    EXPECT_EQ(deviceBinaryName(".igca_30r"), getSourceEntryName(unpacked.packedTargetDeviceBinary));
    EXPECT_EQ("generic_ir.igca_40r", getSourceEntryName(unpacked.intermediateRepresentation));
    EXPECT_TRUE(unpacked.isIntermediateRepresentationFromGenericIr);
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenDeviceBinaryForProductWithHigherIgcaTargetWhenUnpackingThenDeviceBinaryForExactConfigIsUsed) {
    appendDeviceBinary("64." + std::string(NEO::hardwarePrefix[productFamily]) + ".igca_40r");
    appendDeviceBinary(deviceBinaryName(".igca_30r"));

    const auto unpacked = unpack();
    EXPECT_EQ(deviceBinaryName(".igca_30r"), getSourceEntryName(unpacked.packedTargetDeviceBinary));
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenDeviceBinaryWithoutIgcaTargetWhenUnpackingThenMostSpecificCompatibleGenericIrIsAttachedForRebuild) {
    appendDeviceBinary(deviceBinaryName(""));
    appendIr("generic_ir.igca_50r");
    appendIr("generic_ir.igca_30r");
    appendIr("generic_ir.igca_40r");

    const auto unpacked = unpack();
    EXPECT_EQ(deviceBinaryName(""), getSourceEntryName(unpacked.packedTargetDeviceBinary));
    EXPECT_EQ("generic_ir.igca_40r", getSourceEntryName(unpacked.intermediateRepresentation));
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenOnlyIncompatibleDeviceBinaryWhenUnpackingThenCompatibleGenericIrIsUsedOrUnpackingFails) {
    appendDeviceBinary(deviceBinaryName(".igca_50r"));
    appendIr("generic_ir.igca_20c");
    auto unpacked = unpack();
    EXPECT_TRUE(unpacked.deviceBinary.empty());
    EXPECT_TRUE(unpacked.intermediateRepresentation.empty());
    EXPECT_FALSE(unpackErrors.empty());

    appendIr("generic_ir.igca_40r");
    unpacked = unpack();
    EXPECT_TRUE(unpacked.deviceBinary.empty());
    EXPECT_EQ("generic_ir.igca_40r", getSourceEntryName(unpacked.intermediateRepresentation));
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenIrInDeviceEntryAndInGenericIrWhenUnpackingThenGenericIrIsUsedOnlyIfMoreSpecific) {
    const std::pair<std::string, std::string> testCases[] = {
        {".igca_10r", "generic_ir.igca_40r"},
        {".igca_40r", deviceBinaryName(".igca_40r")},
    };
    for (const auto &[deviceEntryIgcaTarget, expectedEntryName] : testCases) {
        encoder = NEO::Ar::ArEncoder{true};
        appendIr(deviceBinaryName(deviceEntryIgcaTarget));
        appendIr("generic_ir.igca_40r");
        const auto unpacked = unpack();
        EXPECT_TRUE(unpacked.deviceBinary.empty());
        EXPECT_EQ(expectedEntryName, getSourceEntryName(unpacked.intermediateRepresentation));
    }
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenIrInDeviceEntriesMatchingDifferentFiltersWhenUnpackingThenMostSpecificIrIsUsed) {
    const auto majorMinorEntryName = "64." + ProductConfigHelper::parseMajorMinorValue(target.aotConfig) + ".igca_40r";
    appendIr(majorMinorEntryName);
    appendIr(deviceBinaryName(".igca_10r"));

    const auto unpacked = unpack();
    EXPECT_TRUE(unpacked.deviceBinary.empty());
    EXPECT_EQ(majorMinorEntryName, getSourceEntryName(unpacked.intermediateRepresentation));
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenEntriesWithDifferentNamesMatchingSameFilterWhenUnpackingThenArchiveOrderIsKept) {
    const auto majorMinor = ProductConfigHelper::parseMajorMinorValue(target.aotConfig);
    appendDeviceBinary("64." + majorMinor + ".5");
    appendDeviceBinary("64." + majorMinor + "0.0.igca_40r");

    const auto unpacked = unpack();
    EXPECT_EQ("64." + majorMinor + ".5", getSourceEntryName(unpacked.packedTargetDeviceBinary));
}

TEST_F(UnpackSingleDeviceBinaryArIgcaTest, givenDeviceWithoutIgcaTargetWhenUnpackingThenIgcaTargetsAreIgnored) {
    target.aotConfig.value = AOT::UNKNOWN_ISA;
    const auto majorMinorEntryName = "64." + ProductConfigHelper::parseMajorMinorValue(target.aotConfig) + ".igca_40r";
    const std::pair<std::vector<std::string>, std::string> testCases[] = {
        {{"generic_ir.igca_50r", "generic_ir.igca_40r"}, "generic_ir.igca_50r"},
        {{majorMinorEntryName, deviceBinaryName(".igca_10r")}, deviceBinaryName(".igca_10r")},
        {{deviceBinaryName(".igca_10r"), "generic_ir.igca_40r"}, deviceBinaryName(".igca_10r")},
    };
    for (const auto &[entryNames, expectedEntryName] : testCases) {
        encoder = NEO::Ar::ArEncoder{true};
        for (const auto &entryName : entryNames) {
            appendIr(entryName);
        }
        const auto unpacked = unpack();
        EXPECT_EQ(expectedEntryName, getSourceEntryName(unpacked.intermediateRepresentation)) << entryNames[0];
    }
}
