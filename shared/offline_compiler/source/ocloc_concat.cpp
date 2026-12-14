/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/offline_compiler/source/ocloc_concat.h"

#include "shared/offline_compiler/source/ocloc_api.h"
#include "shared/offline_compiler/source/ocloc_arg_helper.h"
#include "shared/offline_compiler/source/ocloc_fatbinary.h"
#include "shared/source/compiler_interface/intermediate_representations.h"
#include "shared/source/device_binary_format/ar/ar_decoder.h"
#include "shared/source/device_binary_format/ar/ar_encoder.h"
#include "shared/source/device_binary_format/elf/elf_decoder.h"
#include "shared/source/device_binary_format/zebin/zebin_decoder.h"
#include "shared/source/device_binary_format/zebin/zebin_elf.h"
#include "shared/source/device_binary_format/zebin/zeinfo_decoder.h"
#include "shared/source/helpers/product_config_helper.h"
#include "shared/source/utilities/span_helper.h"

#include <algorithm>
#include <span>

namespace NEO {
namespace {
template <Elf::ElfIdentifierClass numBits>
std::string getIgcaTargetFromElf(std::span<const uint8_t> binary) {
    std::string errors;
    std::string warnings;
    const auto elf = Elf::decodeElf<numBits>(binary, errors, warnings);
    // The runtime rebuilds from the last IR section, so the target is taken from the same one.
    std::string igcaTarget;
    ConstStringRef zeInfo;
    for (const auto &section : elf.sectionHeaders) {
        if (Zebin::Elf::SHT_ZEBIN_SPIRV == section.header->type) {
            igcaTarget = getIgcaTargetFromSpirv(section.data);
        } else if (Zebin::Elf::SHT_ZEBIN_PISA == section.header->type) {
            igcaTarget = getIgcaTargetFromPisa(section.data);
        } else if (Zebin::Elf::SHT_ZEBIN_ZEINFO == section.header->type) {
            zeInfo = ConstStringRef(reinterpret_cast<const char *>(section.data.data()), section.data.size());
        }
    }
    if (igcaTarget.empty()) {
        igcaTarget = Zebin::ZeInfo::decodeZeInfoIgcaTargetValue(zeInfo);
    }
    return igcaTarget;
}

// Reads the IGCA target from the SPIR-V or pISA embedded in a zebin or in a generic_ir OCL ELF (both use the same SPIR-V
// section type), then from igca_target in .ze_info, or returns an empty string when there is none.
std::string getIgcaTargetFromElf(std::span<const uint8_t> binary) {
    if (Elf::isElf<Elf::EI_CLASS_64>(binary)) {
        return getIgcaTargetFromElf<Elf::EI_CLASS_64>(binary);
    }
    if (Elf::isElf<Elf::EI_CLASS_32>(binary)) {
        return getIgcaTargetFromElf<Elf::EI_CLASS_32>(binary);
    }
    return {};
}

bool hasIgcaTarget(ConstStringRef entryName) {
    return entryName.contains(Ar::SpecialFileNames::igcaTargetTag.data());
}

std::string withIgcaTarget(std::string entryName, const std::string &igcaTarget) {
    if (false == igcaTarget.empty()) {
        entryName.append(Ar::SpecialFileNames::igcaTargetTag.data(), Ar::SpecialFileNames::igcaTargetTag.size()).append(igcaTarget);
    }
    return entryName;
}
} // namespace

OclocConcat::ErrorCode OclocConcat::initialize(const std::vector<std::string> &args) {
    auto error = parseArguments(args);
    if (error) {
        return error;
    }
    error = checkIfFatBinariesExist();
    return error;
}

Ar::Ar OclocConcat::decodeAr(std::span<const uint8_t> arFile, std::string &outErrors, std::string &outWarnings) {
    return NEO::Ar::decodeAr(arFile, outErrors, outWarnings);
}

OclocConcat::ErrorCode OclocConcat::parseArguments(const std::vector<std::string> &args) {
    for (size_t i = 2; i < args.size(); i++) {
        if (NEO::ConstStringRef("-out") == args[i]) {
            if (i + 1 >= args.size()) {
                argHelper->printf("Missing out file name after \"-out\" argument\n");
                return OCLOC_INVALID_COMMAND_LINE;
            }
            fatBinaryName = args[++i];
        } else {
            fileNamesToConcat.push_back(args[i]);
        }
    }

    if (fileNamesToConcat.empty()) {
        argHelper->printf("No files to concatenate were provided.\n");
        return OCLOC_INVALID_COMMAND_LINE;
    }

    return OCLOC_SUCCESS;
}

OclocConcat::ErrorCode OclocConcat::checkIfFatBinariesExist() {
    bool filesExist = true;
    for (auto &fileName : fileNamesToConcat) {
        if (false == argHelper->fileExists(fileName)) {
            filesExist = false;
            auto errorMsg = fileName + " doesn't exist!\n";
            argHelper->printf(errorMsg.c_str());
        }
    }
    return filesExist ? OCLOC_SUCCESS : OCLOC_INVALID_COMMAND_LINE;
}

void OclocConcat::printMsg(ConstStringRef fileName, const std::string &message) {
    if (false == message.empty()) {
        argHelper->printf(fileName.data());
        argHelper->printf(" : ");
        argHelper->printf(message.c_str());
    }
}

AOT::PRODUCT_CONFIG OclocConcat::getAOTProductConfigFromBinary(std::span<const uint8_t> binary, std::string &outErrors) {
    std::vector<Zebin::Elf::IntelGTNote> intelGTNotes;
    if (Zebin::isZebin<Elf::EI_CLASS_64>(binary)) {
        std::string warnings;
        auto elf = NEO::Elf::decodeElf(binary, outErrors, warnings);
        Zebin::getIntelGTNotes<Elf::EI_CLASS_64>(elf, intelGTNotes, outErrors, warnings);
    } else if (Zebin::isZebin<Elf::EI_CLASS_32>(binary)) {
        std::string warnings;
        auto elf = NEO::Elf::decodeElf<Elf::EI_CLASS_32>(binary, outErrors, warnings);
        Zebin::getIntelGTNotes<Elf::EI_CLASS_32>(elf, intelGTNotes, outErrors, warnings);
    } else {
        outErrors.append("Unknown file type, expected a fat binary, a device binary, SPIR-V or a .pisa file\n");
        return {};
    }

    AOT::PRODUCT_CONFIG productConfig{};
    bool productConfigFound = false;
    for (auto &note : intelGTNotes) {
        if (note.type == Zebin::Elf::IntelGTSectionType::productConfig) {
            productConfig = *reinterpret_cast<const AOT::PRODUCT_CONFIG *>(note.data.data());
            productConfigFound = true;
            break;
        }
    }
    if (false == productConfigFound) {
        outErrors.append("Couldn't find AOT product configuration in intelGTNotes section.\n");
    }
    return productConfig;
}

OclocConcat::ErrorCode OclocConcat::concatenate() {
    using Entries = std::vector<std::pair<std::string, std::vector<uint8_t>>>;
    Entries entries;
    for (auto &fileName : fileNamesToConcat) {
        auto file = argHelper->readBinaryFile(fileName);
        auto fileRef = reinterpretSpan<const uint8_t>(file);

        Entries fileEntries;
        if (NEO::Ar::isAr(fileRef)) {
            std::string warnings;
            std::string errors;
            auto ar = decodeAr(fileRef, errors, warnings);

            if (false == errors.empty()) {
                printMsg(fileName, errors);
                return OCLOC_INVALID_FILE;
            }
            printMsg(fileName, warnings);

            for (auto &fileEntry : ar.files) {
                if (NEO::ConstStringRef(fileEntry.fileName).startsWith("pad_")) {
                    continue;
                }
                auto entryName = fileEntry.fileName.str();
                if (false == hasIgcaTarget(fileEntry.fileName)) {
                    entryName = withIgcaTarget(entryName, getIgcaTargetFromElf(fileEntry.fileData));
                }
                fileEntries.emplace_back(std::move(entryName), std::vector<uint8_t>(fileEntry.fileData.begin(), fileEntry.fileData.end()));
            }
        } else if (isSpirVBitcode(fileRef)) {
            fileEntries.emplace_back(withIgcaTarget(Ar::SpecialFileNames::genericIr.str(), getIgcaTargetFromSpirv(fileRef)), createEncodedElfWithSpirv(fileRef, {}));
        } else if (fileName.ends_with(".pisa")) {
            fileEntries.emplace_back(withIgcaTarget(Ar::SpecialFileNames::genericIr.str(), getIgcaTargetFromPisa(fileRef)), createEncodedElfWithPisa(fileRef));
        } else {
            std::string errors;
            auto productConfig = getAOTProductConfigFromBinary(fileRef, errors);
            if (false == errors.empty()) {
                printMsg(fileName, errors);
                return OCLOC_INVALID_FILE;
            }
            const std::string pointerSize = Elf::isElf<Elf::EI_CLASS_64>(fileRef) ? "64" : "32";
            fileEntries.emplace_back(withIgcaTarget(pointerSize + "." + ProductConfigHelper::parseMajorMinorRevisionValue(productConfig), getIgcaTargetFromElf(fileRef)),
                                     std::vector<uint8_t>(fileRef.begin(), fileRef.end()));
        }

        for (auto &[entryName, entryData] : fileEntries) {
            const auto entryWithSameName = std::ranges::find(entries, entryName, &Entries::value_type::first);
            if (entries.end() == entryWithSameName) {
                entries.emplace_back(std::move(entryName), std::move(entryData));
            } else if (entryWithSameName->second != entryData) {
                printMsg(fileName, "Entry " + entryName + " differs from an earlier entry with the same name\n");
                return OCLOC_INVALID_FILE;
            }
        }
    }

    NEO::Ar::ArEncoder arEncoder(true);
    for (const auto &[entryName, entryData] : entries) {
        arEncoder.appendFileEntry(entryName, entryData);
    }
    auto arFile = arEncoder.encode();
    argHelper->saveOutput(fatBinaryName, arFile.data(), arFile.size());
    return OCLOC_SUCCESS;
}

void OclocConcat::printHelp() {
    argHelper->printf(helpMessage.data());
}

} // namespace NEO
