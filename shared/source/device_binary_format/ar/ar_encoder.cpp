/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device_binary_format/ar/ar_encoder.h"

#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/string.h"

#include <string>
#include <vector>

namespace NEO {
namespace Ar {

ArFileEntryHeader *ArEncoder::appendFileEntry(const ConstStringRef fileName, const std::span<const uint8_t> fileData) {
    if (fileName.empty()) {
        return nullptr;
    }

    std::string identifier = fileName.str();
    if (identifier.size() < sizeof(ArFileEntryHeader::identifier)) {
        identifier += SpecialFileNames::fileNameTerminator;
    } else {
        identifier = SpecialFileNames::longFileNamePrefix + std::to_string(this->longFileNames.size());
        this->longFileNames += fileName.str() + SpecialFileNames::fileNameTerminator + '\n';
    }

    auto alignedFileSize = fileData.size() + (fileData.size() & 1U);
    ArFileEntryHeader header = {};

    if (padTo8Bytes && (0 != ((fileEntries.size() + sizeof(ArFileEntryHeader)) % 8))) {
        ArFileEntryHeader paddingHeader = {};
        auto paddingName = "pad_" + std::to_string(paddingEntry++);
        UNRECOVERABLE_IF(paddingName.length() > sizeof(paddingHeader.identifier));
        memcpy_s(paddingHeader.identifier, sizeof(paddingHeader.identifier), paddingName.c_str(), paddingName.size());
        paddingHeader.identifier[paddingName.size()] = SpecialFileNames::fileNameTerminator;
        size_t paddingSize = 8U - ((fileEntries.size() + 2 * sizeof(ArFileEntryHeader)) % 8);
        auto padSizeString = std::to_string(paddingSize);
        memcpy_s(paddingHeader.fileSizeInBytes, sizeof(paddingHeader.fileSizeInBytes), padSizeString.c_str(), padSizeString.size());
        this->fileEntries.reserve(this->fileEntries.size() + sizeof(paddingHeader) + paddingSize + sizeof(header) + alignedFileSize);
        this->fileEntries.insert(this->fileEntries.end(), reinterpret_cast<uint8_t *>(&paddingHeader), reinterpret_cast<uint8_t *>(&paddingHeader + 1));
        this->fileEntries.resize(this->fileEntries.size() + paddingSize, ' ');
    }

    memcpy_s(header.identifier, sizeof(header.identifier), identifier.c_str(), identifier.size());
    auto sizeString = std::to_string(fileData.size());
    UNRECOVERABLE_IF(sizeString.length() > sizeof(header.fileSizeInBytes));
    memcpy_s(header.fileSizeInBytes, sizeof(header.fileSizeInBytes), sizeString.c_str(), sizeString.size());
    this->fileEntries.reserve(this->fileEntries.size() + sizeof(header) + alignedFileSize);
    auto newFileHeaderOffset = this->fileEntries.size();
    this->fileEntries.insert(this->fileEntries.end(), reinterpret_cast<uint8_t *>(&header), reinterpret_cast<uint8_t *>(&header + 1));
    this->fileEntries.insert(this->fileEntries.end(), fileData.begin(), fileData.end());
    this->fileEntries.resize(this->fileEntries.size() + alignedFileSize - fileData.size(), 0U); // implicit 2-byte alignment
    return reinterpret_cast<ArFileEntryHeader *>(this->fileEntries.data() + newFileHeaderOffset);
}

std::vector<uint8_t> ArEncoder::encode() const {
    std::vector<uint8_t> ret;
    ret.reserve(arMagic.size() + 1);
    ret.insert(ret.end(), reinterpret_cast<const uint8_t *>(arMagic.begin()), reinterpret_cast<const uint8_t *>(arMagic.end()));
    if (false == this->longFileNames.empty()) {
        // padded so that the entries that follow keep their alignment
        auto longFileNamesData = this->longFileNames;
        longFileNamesData.resize(alignUp(sizeof(ArFileEntryHeader) + longFileNamesData.size(), 8U) - sizeof(ArFileEntryHeader), '\n');
        ArFileEntryHeader header = {};
        memcpy_s(header.identifier, sizeof(header.identifier), SpecialFileNames::longFileNamesFile.data(), SpecialFileNames::longFileNamesFile.size());
        auto sizeString = std::to_string(longFileNamesData.size());
        memcpy_s(header.fileSizeInBytes, sizeof(header.fileSizeInBytes), sizeString.c_str(), sizeString.size());
        ret.insert(ret.end(), reinterpret_cast<uint8_t *>(&header), reinterpret_cast<uint8_t *>(&header + 1));
        ret.insert(ret.end(), longFileNamesData.begin(), longFileNamesData.end());
    }
    ret.insert(ret.end(), this->fileEntries.begin(), this->fileEntries.end());
    return ret;
}

} // namespace Ar
} // namespace NEO
