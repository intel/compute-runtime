/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device_binary_format/ar/ar_decoder.h"
#include "shared/source/device_binary_format/device_binary_formats.h"
#include "shared/source/helpers/product_config_helper.h"
#include "shared/source/helpers/string.h"

#include <bit>
#include <cstring>
#include <optional>
#include <string_view>
#include <tuple>

namespace NEO {
namespace {
struct ArEntryName {
    ConstStringRef baseName;
    std::optional<IgcaTarget> igcaTarget;
};

// ocloc concat names entries with IR <name>.igca_<target>; an invalid target gives std::nullopt.
ArEntryName splitArEntryName(ConstStringRef entryName) {
    const std::string_view name(entryName.data(), entryName.size());
    const std::string_view igcaTargetTag(Ar::SpecialFileNames::igcaTargetTag.data(), Ar::SpecialFileNames::igcaTargetTag.size());
    const auto igcaTargetTagPosition = name.find(igcaTargetTag);
    if (std::string_view::npos == igcaTargetTagPosition) {
        return {entryName, IgcaTarget{}};
    }
    const auto igcaTarget = ProductConfigHelper::parseIgcaTarget(name.substr(igcaTargetTagPosition + igcaTargetTag.size()));
    return {ConstStringRef(entryName.data(), igcaTargetTagPosition), (0u != igcaTarget.target) ? std::optional(igcaTarget) : std::nullopt};
}

IgcaTarget getEntryIgcaTarget(const Ar::ArFileEntryHeaderAndData &entry) {
    return splitArEntryName(entry.fileName).igcaTarget.value_or(IgcaTarget{});
}

bool isMoreSpecific(const IgcaTarget &lhs, const IgcaTarget &rhs) {
    auto specificity = [](const IgcaTarget &igcaTarget) {
        return std::tuple(igcaTarget.target, 0u != (igcaTarget.featureSets & IgcaFeatureSet::exact), std::popcount(igcaTarget.featureSets));
    };
    return specificity(lhs) > specificity(rhs);
}

std::optional<IgcaTarget> getDeviceIgcaTarget(const TargetDevice &targetDevice) {
    IgcaTarget igcaTarget{};
    if (false == ProductConfigHelper::getIgcaTarget(targetDevice.aotConfig, igcaTarget)) {
        return std::nullopt;
    }
    return igcaTarget;
}

// IGCA target only filters out incompatible entries and chooses between variants of the first matching entry.
Ar::ArFileEntryHeaderAndData *searchForBinary(Ar::Ar &archiveData, const ConstStringRef filter, const std::optional<IgcaTarget> &deviceIgcaTarget) {
    Ar::ArFileEntryHeaderAndData *matched = nullptr;
    ArEntryName matchedName;
    for (auto &file : archiveData.files) {
        const auto entryName = splitArEntryName(file.fileName);
        if (false == entryName.baseName.startsWith(filter)) {
            continue;
        }
        if (false == deviceIgcaTarget.has_value()) {
            return &file;
        }
        if ((false == entryName.igcaTarget.has_value()) || (false == ProductConfigHelper::isIgcaTargetCompatible(*entryName.igcaTarget, *deviceIgcaTarget))) {
            continue;
        }
        if ((nullptr == matched) || ((entryName.baseName == matchedName.baseName) && isMoreSpecific(*entryName.igcaTarget, *matchedName.igcaTarget))) {
            matched = &file;
            matchedName = entryName;
        }
    }
    return matched;
}
} // namespace

template <>
bool isDeviceBinaryFormat<NEO::DeviceBinaryFormat::archive>(const ArrayRef<const uint8_t> binary) {
    return NEO::Ar::isAr(binary);
}

template <>
SingleDeviceBinary unpackSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(const ArrayRef<const uint8_t> archive,
                                                                              const ConstStringRef requestedProductAbbreviation,
                                                                              const TargetDevice &requestedTargetDevice,
                                                                              std::string &outErrReason,
                                                                              std::string &outWarning) {
    auto archiveData = NEO::Ar::decodeAr(archive, outErrReason, outWarning);
    if (nullptr == archiveData.magic) {
        return {};
    }

    const auto deviceIgcaTarget = getDeviceIgcaTarget(requestedTargetDevice);

    auto matchedGenericIr = searchForBinary(archiveData, Ar::SpecialFileNames::genericIr, deviceIgcaTarget);

    SingleDeviceBinary binaryForRecompilation{};
    IgcaTarget binaryForRecompilationIgcaTarget{};

    auto tryPlatform = [&](ConstStringRef platformAbbreviation) -> std::optional<SingleDeviceBinary> {
        std::string pointerSize = ((requestedTargetDevice.maxPointerSizeInBytes == 8) ? "64" : "32");
        std::string filterPointerSizeAndMajorMinorRevision = pointerSize + "." + ProductConfigHelper::parseMajorMinorRevisionValue(requestedTargetDevice.aotConfig);
        std::string filterPointerSizeAndMajorMinor = pointerSize + "." + ProductConfigHelper::parseMajorMinorValue(requestedTargetDevice.aotConfig);
        std::string filterPointerSizeAndPlatform = pointerSize + "." + platformAbbreviation.str();
        std::string filterPointerSizeAndPlatformAndStepping = filterPointerSizeAndPlatform + "." + std::to_string(requestedTargetDevice.stepping);

        Ar::ArFileEntryHeaderAndData *matchedFiles[4] = {};
        Ar::ArFileEntryHeaderAndData *&matchedPointerSizeAndMajorMinorRevision = matchedFiles[0];
        Ar::ArFileEntryHeaderAndData *&matchedPointerSizeAndPlatformAndStepping = matchedFiles[1];
        Ar::ArFileEntryHeaderAndData *&matchedPointerSizeAndMajorMinor = matchedFiles[2];
        Ar::ArFileEntryHeaderAndData *&matchedPointerSizeAndPlatform = matchedFiles[3];

        matchedPointerSizeAndMajorMinorRevision = searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndMajorMinorRevision), deviceIgcaTarget);
        matchedPointerSizeAndPlatformAndStepping = searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndPlatformAndStepping), deviceIgcaTarget);
        matchedPointerSizeAndMajorMinor = searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndMajorMinor), deviceIgcaTarget);
        matchedPointerSizeAndPlatform = searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndPlatform), deviceIgcaTarget);

        std::string unpackErrors;
        std::string unpackWarnings;

        for (auto matchedFile : matchedFiles) {
            if (nullptr == matchedFile) {
                continue;
            }
            auto unpacked = unpackSingleDeviceBinary(matchedFile->fileData, platformAbbreviation,
                                                     requestedTargetDevice, unpackErrors, unpackWarnings);

            if (!unpacked.deviceBinary.empty()) {
                if ((matchedFile != matchedPointerSizeAndPlatformAndStepping) &&
                    (matchedFile != matchedPointerSizeAndMajorMinorRevision)) {
                    outWarning = "Couldn't find perfectly matched binary in AR, using best usable";
                }
                if (unpacked.intermediateRepresentation.empty() && matchedGenericIr) {
                    std::string irErrors, irWarnings;
                    auto genericIrResult = unpackSingleDeviceBinary(matchedGenericIr->fileData, platformAbbreviation,
                                                                    requestedTargetDevice, irErrors, irWarnings);
                    if (!genericIrResult.intermediateRepresentation.empty()) {
                        unpacked.intermediateRepresentation = genericIrResult.intermediateRepresentation;
                        unpacked.intermediateRepresentationCodeType = genericIrResult.intermediateRepresentationCodeType;
                        unpacked.isIntermediateRepresentationFromGenericIr = true;
                    }
                }
                unpacked.packedTargetDeviceBinary =
                    ArrayRef<const uint8_t>(matchedFile->fileData.begin(), matchedFile->fileData.size());
                return unpacked;
            }

            if (unpacked.intermediateRepresentation.empty()) {
                continue;
            }
            const auto igcaTarget = getEntryIgcaTarget(*matchedFile);
            if (binaryForRecompilation.intermediateRepresentation.empty() ||
                (deviceIgcaTarget.has_value() && isMoreSpecific(igcaTarget, binaryForRecompilationIgcaTarget))) {
                binaryForRecompilation = unpacked;
                binaryForRecompilationIgcaTarget = igcaTarget;
            }
        }
        return std::nullopt;
    };

    if (auto primary = tryPlatform(requestedProductAbbreviation); primary.has_value()) {
        return *primary;
    }

    auto compatibilityFallbackAbbreviations =
        ProductConfigHelper::getCompatibilityFallbackProductAbbreviations(static_cast<AOT::PRODUCT_CONFIG>(requestedTargetDevice.aotConfig.value));

    for (const auto &compatAbbrev : compatibilityFallbackAbbreviations) {
        if (compatAbbrev == requestedProductAbbreviation.str()) {
            continue;
        }
        ConstStringRef compatRef{compatAbbrev};
        if (auto compatResult = tryPlatform(compatRef); compatResult.has_value()) {
            return *compatResult;
        }
    }

    const bool isGenericIrPreferred = (nullptr != matchedGenericIr) &&
                                      (binaryForRecompilation.intermediateRepresentation.empty() ||
                                       (deviceIgcaTarget.has_value() && isMoreSpecific(getEntryIgcaTarget(*matchedGenericIr), binaryForRecompilationIgcaTarget)));
    if (isGenericIrPreferred) {
        std::string irErrors, irWarnings;
        auto genericIrResult = unpackSingleDeviceBinary(matchedGenericIr->fileData, requestedProductAbbreviation,
                                                        requestedTargetDevice, irErrors, irWarnings);
        if (!genericIrResult.intermediateRepresentation.empty()) {
            // generic_ir holds only IR, even if its ELF passes the target check, e.g. with ForceCompatibilityMode
            genericIrResult.deviceBinary = {};
            return genericIrResult;
        }
    }

    if (!binaryForRecompilation.intermediateRepresentation.empty()) {
        return binaryForRecompilation;
    }

    outErrReason = "Couldn't find matching binary in AR archive";
    return {};
}

template <>
DecodeError decodeSingleDeviceBinary<NEO::DeviceBinaryFormat::archive>(ProgramInfo &dst, const SingleDeviceBinary &src, std::string &outErrReason, std::string &outWarning, const GfxCoreHelper &gfxCoreHelper) {
    // packed binary format
    outErrReason = "Device binary format is packed";
    return DecodeError::invalidBinary;
}

} // namespace NEO
