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

#include <cstring>
#include <optional>

namespace NEO {
void searchForBinary(Ar::Ar &archiveData, const ConstStringRef filter, Ar::ArFileEntryHeaderAndData *&matched) {
    for (auto &file : archiveData.files) {
        if (file.fileName.startsWith(filter.str().c_str())) {
            matched = &file;
            return;
        }
    }
}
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

    Ar::ArFileEntryHeaderAndData *matchedGenericIr = nullptr;
    searchForBinary(archiveData, Ar::SpecialFileNames::genericIr, matchedGenericIr);

    SingleDeviceBinary binaryForRecompilation{};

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

        searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndMajorMinorRevision), matchedPointerSizeAndMajorMinorRevision);
        searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndPlatformAndStepping), matchedPointerSizeAndPlatformAndStepping);
        searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndMajorMinor), matchedPointerSizeAndMajorMinor);
        searchForBinary(archiveData, ConstStringRef(filterPointerSizeAndPlatform), matchedPointerSizeAndPlatform);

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

            if (binaryForRecompilation.intermediateRepresentation.empty() &&
                !unpacked.intermediateRepresentation.empty()) {
                binaryForRecompilation = unpacked;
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

    if (!binaryForRecompilation.intermediateRepresentation.empty()) {
        return binaryForRecompilation;
    }

    if (matchedGenericIr) {
        std::string irErrors, irWarnings;
        auto genericIrResult = unpackSingleDeviceBinary(matchedGenericIr->fileData, requestedProductAbbreviation,
                                                        requestedTargetDevice, irErrors, irWarnings);
        if (!genericIrResult.intermediateRepresentation.empty()) {
            // generic_ir holds only IR, even if its ELF passes the target check, e.g. with ForceCompatibilityMode
            genericIrResult.deviceBinary = {};
            return genericIrResult;
        }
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
