/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device_binary_format/zebin/zebin_elf.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_elf.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/mutable_cmdlist/mutable_kernel_dispatch.h"
#include "level_zero/core/test/unit_tests/sources/mutable_cmdlist/mocks/mock_mcl_encoder.h"
#include "level_zero/experimental/source/mutable_cmdlist/program/mcl_decoder.h"
#include "level_zero/experimental/source/mutable_cmdlist/program/mcl_encoder.h"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <vector>

namespace L0 {
namespace ult {

using namespace L0::MCL;
using namespace L0::MCL::Program;

struct MockMclDecoder : public Decoder::MclDecoder {
    using Decoder::MclDecoder::instructionHeapHostCopy;
    using Decoder::MclDecoder::program;
};

class MclProgramKernelDataTest : public ::testing::Test {
  public:
    std::vector<std::unique_ptr<KernelData>> createKernelDataVec() {
        auto kernelData = std::make_unique<KernelData>();
        kernelData->kernelName = kernelName;
        kernelData->kernelIsa = {kernelIsa.data(), kernelIsa.size()};
        kernelData->simdSize = simdSize;

        std::vector<std::unique_ptr<KernelData>> kernelDataVec;
        kernelDataVec.push_back(std::move(kernelData));
        return kernelDataVec;
    }

    std::vector<uint8_t> encodeKernelData(uint8_t numLocalIdChannels) {
        auto kernelDataVec = createKernelDataVec();
        kernelDataVec[0]->numLocalIdChannels = numLocalIdChannels;

        Encoder::MclEncoder encoder;
        encoder.parseKernelData(kernelDataVec);
        return encoder.encodeProgram();
    }

    const std::string kernelName = "kernel";
    const std::array<uint8_t, 16> kernelIsa = {};
    const uint8_t simdSize = 32;
};

TEST(MclProgramKernelSymbolTest, givenNumLocalIdChannelsWhenKernelSymbolIsPackedAndUnpackedThenAllFieldsArePreserved) {
    for (uint8_t numLocalIdChannels = 0; numLocalIdChannels <= 3; numLocalIdChannels++) {
        Symbols::KernelSymbol packed(7u, 0x80u, 32u, 1u, 0xau, numLocalIdChannels);
        Symbols::KernelSymbol unpacked(packed.data);

        EXPECT_EQ(7u, unpacked.kernelDataId);
        EXPECT_EQ(0x80u, unpacked.skipPerThreadDataLoad);
        EXPECT_EQ(32u, unpacked.simdSize);
        EXPECT_EQ(1u, unpacked.passInlineData);
        EXPECT_EQ(0xau, unpacked.indirectOffset);
        EXPECT_EQ(1u, unpacked.hasNumLocalIdChannels);
        EXPECT_EQ(numLocalIdChannels, unpacked.numLocalIdChannels);
    }
}

TEST_F(MclProgramKernelDataTest, givenKernelDataWhenEncodedAndDecodedThenNumLocalIdChannelsIsPreserved) {
    for (uint8_t numLocalIdChannels = 0; numLocalIdChannels <= 3; numLocalIdChannels++) {
        auto binary = encodeKernelData(numLocalIdChannels);

        Decoder::MclDecoder decoder;
        ASSERT_TRUE(decoder.decodeElf({binary.data(), binary.size()}));
        decoder.parseSymbols();

        auto &decodedKernelData = decoder.getKernelData();
        ASSERT_EQ(1u, decodedKernelData.size());
        EXPECT_EQ(kernelName, decodedKernelData[0].kernelName);
        EXPECT_EQ(simdSize, decodedKernelData[0].simdSize);
        EXPECT_EQ(numLocalIdChannels, decodedKernelData[0].numLocalIdChannels);
    }
}

TEST_F(MclProgramKernelDataTest, givenKernelSymbolWithoutNumLocalIdChannelsWhenDecodedThenDefaultNumLocalIdChannelsIsUsed) {
    MockMclEncoder encoder;
    encoder.program.ih.insert(encoder.program.ih.end(), kernelIsa.begin(), kernelIsa.end());
    encoder.addSymbol(Symbols::SymbolNames::kernelPrefix.str() + kernelName, Sections::SectionType::shtIh, Symbols::SymbolType::heap, 0u, kernelIsa.size());

    Symbols::KernelSymbol legacyKernelSymbol(0u, 0u, simdSize, 0u, 0u, 1u);
    legacyKernelSymbol.hasNumLocalIdChannels = 0;
    legacyKernelSymbol.numLocalIdChannels = 0;
    encoder.addSymbol(Symbols::SymbolNames::kernelDataPrefix.str() + kernelName, Sections::SectionType::shtUndef, Symbols::SymbolType::kernel, legacyKernelSymbol.data, 0u);
    auto binary = encoder.encodeProgram();

    Decoder::MclDecoder decoder;
    ASSERT_TRUE(decoder.decodeElf({binary.data(), binary.size()}));
    decoder.parseSymbols();

    auto &decodedKernelData = decoder.getKernelData();
    ASSERT_EQ(1u, decodedKernelData.size());
    EXPECT_EQ(simdSize, decodedKernelData[0].simdSize);
    EXPECT_EQ(KernelData{}.numLocalIdChannels, decodedKernelData[0].numLocalIdChannels);
}

TEST_F(MclProgramKernelDataTest, givenDispatchWithoutGroupVariablesWhenEncodedAndDecodedThenGroupVariableIdsAreUndefined) {
    auto kernelDataVec = createKernelDataVec();

    auto dispatch = std::make_unique<KernelDispatch>();
    dispatch->kernelData = kernelDataVec[0].get();
    std::vector<std::unique_ptr<KernelDispatch>> dispatches;
    dispatches.push_back(std::move(dispatch));

    Encoder::MclEncoder encoder;
    encoder.parseKernelData(kernelDataVec);
    encoder.parseDispatches(dispatches);
    auto binary = encoder.encodeProgram();

    Decoder::MclDecoder decoder;
    ASSERT_TRUE(decoder.decodeElf({binary.data(), binary.size()}));
    decoder.parseSymbols();

    auto &dispatchInfos = decoder.getKernelDispatchInfos();
    ASSERT_EQ(1u, dispatchInfos.size());
    EXPECT_TRUE(isUndefined(dispatchInfos[0].groupCountVarId));
    EXPECT_TRUE(isUndefined(dispatchInfos[0].groupSizeVarId));
}

class MclDecoderInstructionHeapTest : public ::testing::Test {
  public:
    void SetUp() override {
        for (size_t i = 0; i < instructionHeapData.size(); i++) {
            instructionHeapData[i] = static_cast<uint8_t>(i + 1);
        }
        decoder.program.segments.ih.initData = {instructionHeapData.data(), instructionHeapData.size()};
        device.reset(NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(NEO::defaultHwInfo.get()));
    }

    std::array<uint8_t, 16> instructionHeapData;
    std::array<uint8_t, 16> instructionHeapMemory = {};
    MockMclDecoder decoder;
    std::unique_ptr<NEO::MockDevice> device;
};

TEST_F(MclDecoderInstructionHeapTest, givenInstructionHeapAllocationWithoutCpuPointerWhenSettingInstructionHeapCpuPtrThenHostCopyIsPatchedAndUploadedToAllocation) {
    NEO::MockGraphicsAllocation allocationWithoutCpuPtr{nullptr, instructionHeapData.size()};
    decoder.setInstructionHeapCpuPtr(allocationWithoutCpuPtr);
    ASSERT_EQ(instructionHeapData.size(), decoder.instructionHeapHostCopy.size());
    EXPECT_EQ(reinterpret_cast<CpuAddress>(decoder.instructionHeapHostCopy.data()), decoder.getSegments().ih.cpuPtr);
    EXPECT_EQ(0, memcmp(instructionHeapData.data(), decoder.instructionHeapHostCopy.data(), instructionHeapData.size()));

    constexpr uint8_t patchedValue = 0xab;
    *reinterpret_cast<uint8_t *>(decoder.getSegments().ih.cpuPtr + 4) = patchedValue;

    NEO::MockGraphicsAllocation uploadTarget{instructionHeapMemory.data(), instructionHeapMemory.size()};
    decoder.uploadInstructionHeapHostCopy(*device, uploadTarget);
    EXPECT_EQ(0, memcmp(decoder.instructionHeapHostCopy.data(), instructionHeapMemory.data(), instructionHeapMemory.size()));
    EXPECT_EQ(patchedValue, instructionHeapMemory[4]);
}

TEST_F(MclDecoderInstructionHeapTest, givenInstructionHeapAllocationWithCpuPointerWhenSettingInstructionHeapCpuPtrThenAllocationIsPatchedInPlaceAndNothingIsUploaded) {
    NEO::MockGraphicsAllocation allocationWithCpuPtr{instructionHeapMemory.data(), instructionHeapMemory.size()};
    decoder.setInstructionHeapCpuPtr(allocationWithCpuPtr);
    EXPECT_EQ(reinterpret_cast<CpuAddress>(instructionHeapMemory.data()), decoder.getSegments().ih.cpuPtr);
    EXPECT_TRUE(decoder.instructionHeapHostCopy.empty());

    decoder.uploadInstructionHeapHostCopy(*device, allocationWithCpuPtr);
    for (auto byte : instructionHeapMemory) {
        EXPECT_EQ(0u, byte);
    }
}

TEST_F(MclDecoderInstructionHeapTest, givenInstructionHeapHostCopyWhenUploadToAllocationFailsThenAbortIsCalled) {
    NEO::MockGraphicsAllocation allocationWithoutCpuPtr{nullptr, instructionHeapData.size()};
    decoder.setInstructionHeapCpuPtr(allocationWithoutCpuPtr);
    ASSERT_FALSE(decoder.instructionHeapHostCopy.empty());

    EXPECT_THROW(decoder.uploadInstructionHeapHostCopy(*device, allocationWithoutCpuPtr), std::exception);
}

TEST_F(MclProgramKernelDataTest, givenKernelIsaSymbolWithZeroSizeWhenDecodedThenAbortIsCalled) {
    MockMclEncoder encoder;
    encoder.addSymbol(Symbols::SymbolNames::kernelPrefix.str() + kernelName, Sections::SectionType::shtIh, Symbols::SymbolType::heap, 0u, 0u);
    auto binary = encoder.encodeProgram();

    Decoder::MclDecoder decoder;
    ASSERT_TRUE(decoder.decodeElf({binary.data(), binary.size()}));
    EXPECT_THROW(decoder.parseSymbols(), std::exception);
}

class MclDecoderSymbolIdTest : public ::testing::Test {
  public:
    std::vector<uint8_t> encodeSymbol(Symbols::SymbolType type, uint64_t value) {
        MockMclEncoder encoder;
        encoder.addSymbol("symbol", Sections::SectionType::shtUndef, type, value, 4u);
        return encoder.encodeProgram();
    }

    std::vector<uint8_t> encodeSectionIndex(uint16_t sectionIndex) {
        MockMclEncoder encoder;
        encoder.addSymbol("symbol", static_cast<Sections::SectionType>(sectionIndex),
                          Symbols::SymbolType::var, 0u, 4u);
        return encoder.encodeProgram();
    }

    std::vector<uint8_t> encodeVar(uint32_t id) {
        Symbols::VariableSymbolValue varSymbol{};
        varSymbol.id = id;
        return encodeSymbol(Symbols::SymbolType::var, varSymbol.data);
    }

    std::vector<uint8_t> encodeDispatch(uint16_t dispatchId) {
        Symbols::DispatchSymbolValue dispatchSymbol{};
        dispatchSymbol.dispatchId = dispatchId;
        return encodeSymbol(Symbols::SymbolType::dispatch, dispatchSymbol.data);
    }

    bool decodeElf(const std::vector<uint8_t> &binary) {
        MockMclDecoder decoder;
        auto decoded = decoder.decodeElf({binary.data(), binary.size()});
        symbolCount = decoder.program.elfSymbolData.size();
        sectionCount = decoder.program.elfSh.size();
        return decoded;
    }

    size_t symbolCount = 0u;
    size_t sectionCount = 0u;
};

TEST_F(MclDecoderSymbolIdTest, givenVarSymbolIdWhenDecodingElfThenOnlyIdsBelowSymbolCountAreAccepted) {
    ASSERT_TRUE(decodeElf(encodeVar(0u)));
    ASSERT_LT(1u, symbolCount);

    EXPECT_TRUE(decodeElf(encodeVar(static_cast<uint32_t>(symbolCount - 1))));
    EXPECT_FALSE(decodeElf(encodeVar(static_cast<uint32_t>(symbolCount))));
    EXPECT_FALSE(decodeElf(encodeVar(std::numeric_limits<uint32_t>::max())));
}

TEST_F(MclDecoderSymbolIdTest, givenDispatchSymbolIdWhenDecodingElfThenOnlyIdsBelowSymbolCountAreAccepted) {
    ASSERT_TRUE(decodeElf(encodeDispatch(0u)));
    ASSERT_LT(1u, symbolCount);

    EXPECT_TRUE(decodeElf(encodeDispatch(static_cast<uint16_t>(symbolCount - 1))));
    EXPECT_FALSE(decodeElf(encodeDispatch(static_cast<uint16_t>(symbolCount))));
    EXPECT_FALSE(decodeElf(encodeDispatch(std::numeric_limits<uint16_t>::max())));
}

TEST_F(MclDecoderSymbolIdTest, givenSymbolSectionIndexWhenDecodingElfThenOnlyIndicesBelowSectionCountAreAccepted) {
    ASSERT_TRUE(decodeElf(encodeSectionIndex(0u)));
    ASSERT_LT(0u, sectionCount);

    EXPECT_TRUE(decodeElf(encodeSectionIndex(static_cast<uint16_t>(sectionCount - 1))));
    EXPECT_FALSE(decodeElf(encodeSectionIndex(static_cast<uint16_t>(sectionCount))));
    EXPECT_FALSE(decodeElf(encodeSectionIndex(std::numeric_limits<uint16_t>::max())));
}

class MclEncoderZebinTest : public ::testing::Test {
  public:
    using ElfSymbol = NEO::Elf::ElfSymbolEntry<NEO::Elf::EI_CLASS_64>;
    using ElfRel = NEO::Elf::ElfRel<NEO::Elf::EI_CLASS_64>;

    std::vector<uint8_t> encodeZebinWithFunctionRelocation(const std::string &relSectionName, uint64_t functionOffset, uint64_t functionSize) {
        MockElfEncoder<> elfEncoder;
        elfEncoder.appendSection(NEO::Elf::SHT_PROGBITS, NEO::Zebin::Elf::SectionNames::functions, std::span<const uint8_t>(functions));

        std::array<ElfSymbol, 2> symbols = {};
        symbols[1].shndx = static_cast<ElfSymbol::Shndx>(elfEncoder.getLastSectionHeaderIndex());
        symbols[1].value = functionOffset;
        symbols[1].size = functionSize;
        if (false == textSection.empty()) {
            elfEncoder.appendSection(NEO::Elf::SHT_PROGBITS, NEO::Zebin::Elf::SectionNames::text, std::span<const uint8_t>(textSection));
        }
        elfEncoder.appendSection(NEO::Elf::SHT_SYMTAB, NEO::Zebin::Elf::SectionNames::symtab, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(symbols.data()), sizeof(symbols)));

        ElfRel relocation = {};
        relocation.setSymbolTableIndex(1u);
        elfEncoder.appendSection(NEO::Elf::SHT_REL, relSectionName, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&relocation), sizeof(relocation)));
        return elfEncoder.encode();
    }

    std::vector<uint8_t> parseFunctionIntoInstructionHeap(uint64_t functionOffset, uint64_t functionSize) {
        MockMclEncoder encoder;
        encoder.parseZebin(encodeZebinWithFunctionRelocation(relDataConstSectionName, functionOffset, functionSize));
        return encoder.program.ih;
    }

    const std::string relDataConstSectionName = ".rel" + NEO::Zebin::Elf::SectionNames::dataConst.str();
    const std::array<uint8_t, 16> functions = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::vector<uint8_t> textSection;
};

TEST_F(MclEncoderZebinTest, givenZebinWithDataSectionsWhenEncodedAndDecodedThenDataSegmentsContainSectionData) {
    const std::array<uint8_t, 8> constData = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::array<uint8_t, 12> globalData = {11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22};
    const std::array<uint8_t, 4> stringData = {'a', 'b', 'c', '\0'};

    MockElfEncoder<> elfEncoder;
    elfEncoder.appendSection(NEO::Elf::SHT_PROGBITS, NEO::Zebin::Elf::SectionNames::dataConst, std::span<const uint8_t>(constData));
    elfEncoder.appendSection(NEO::Elf::SHT_PROGBITS, NEO::Zebin::Elf::SectionNames::dataGlobal, std::span<const uint8_t>(globalData));
    elfEncoder.appendSection(NEO::Elf::SHT_PROGBITS, NEO::Zebin::Elf::SectionNames::dataConstString, std::span<const uint8_t>(stringData));
    auto zebin = elfEncoder.encode();

    MockMclEncoder encoder;
    encoder.parseZebin(zebin);
    auto binary = encoder.encodeProgram();

    Decoder::MclDecoder decoder;
    ASSERT_TRUE(decoder.decodeElf({binary.data(), binary.size()}));
    auto &segments = decoder.getSegments();
    EXPECT_TRUE(std::ranges::equal(constData, segments.consts.initData));
    EXPECT_TRUE(std::ranges::equal(globalData, segments.vars.initData));
    EXPECT_TRUE(std::ranges::equal(stringData, segments.strings.initData));
}

TEST_F(MclEncoderZebinTest, givenZebinWithInvalidSectionHeadersTableWhenParsedThenZebinIsNotUsed) {
    auto zebin = encodeZebinWithFunctionRelocation(relDataConstSectionName, 0u, functions.size());
    reinterpret_cast<NEO::Elf::ElfFileHeader<NEO::Elf::EI_CLASS_64> *>(zebin.data())->shOff = zebin.size();

    MockMclEncoder encoder;
    encoder.parseZebin(zebin);
    EXPECT_FALSE(encoder.usesZebin);
}

TEST_F(MclEncoderZebinTest, givenFunctionSymbolWithinFunctionsSectionWhenParsedThenFunctionIsCopiedToInstructionHeap) {
    constexpr uint64_t functionOffset = 4u;
    auto instructionHeap = parseFunctionIntoInstructionHeap(functionOffset, functions.size() - functionOffset);
    EXPECT_TRUE(std::ranges::equal(std::span<const uint8_t>(functions).subspan(functionOffset), instructionHeap));
}

TEST_F(MclEncoderZebinTest, givenTextSectionAfterFunctionsSectionWhenFunctionSymbolIsParsedThenFunctionIsCopiedFromFunctionsSection) {
    textSection = {101, 102, 103, 104};
    auto instructionHeap = parseFunctionIntoInstructionHeap(0u, functions.size());
    EXPECT_TRUE(std::ranges::equal(functions, instructionHeap));
}

TEST_F(MclEncoderZebinTest, givenFunctionSymbolOutsideFunctionsSectionWhenParsedThenFunctionIsNotCopiedToInstructionHeap) {
    constexpr uint64_t maxValue = std::numeric_limits<uint64_t>::max();
    const std::array<std::pair<uint64_t, uint64_t>, 4> outOfBoundsFunctions = {{{0u, functions.size() + 1},
                                                                                {1u, functions.size()},
                                                                                {functions.size() + 1, 0u},
                                                                                {maxValue, 2u}}};
    for (const auto &[functionOffset, functionSize] : outOfBoundsFunctions) {
        EXPECT_TRUE(parseFunctionIntoInstructionHeap(functionOffset, functionSize).empty());
    }
}

TEST_F(MclEncoderZebinTest, givenRelocationSectionNameWithoutRelTablePrefixWhenParsedThenSectionIsSkipped) {
    MockMclEncoder encoder;
    EXPECT_NO_THROW(encoder.parseZebin(encodeZebinWithFunctionRelocation("r", 0u, functions.size())));
    EXPECT_TRUE(encoder.usesZebin);
    EXPECT_TRUE(encoder.program.ih.empty());
}

} // namespace ult
} // namespace L0
