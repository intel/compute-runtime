/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/device_binary_format/elf/dwarf.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace DwarfTestData {

using namespace NEO::Dwarf;

inline constexpr uint16_t tagCompileUnit = 0x11;
inline constexpr uint16_t attributeName = 0x03;
inline constexpr uint16_t lineContentMd5 = 0x5;

struct ByteWriter {
    ByteWriter &u8(uint8_t value) {
        bytes.push_back(value);
        return *this;
    }

    ByteWriter &unsignedValue(uint64_t value, size_t size) {
        for (size_t i = 0; i < size; i++) {
            bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
        }
        return *this;
    }

    ByteWriter &u16(uint16_t value) {
        return unsignedValue(value, 2);
    }

    ByteWriter &u32(uint32_t value) {
        return unsignedValue(value, 4);
    }

    ByteWriter &u64(uint64_t value) {
        return unsignedValue(value, 8);
    }

    ByteWriter &uleb(uint64_t value) {
        do {
            auto byte = static_cast<uint8_t>(value & 0x7f);
            value >>= 7;
            if (value != 0) {
                byte |= 0x80;
            }
            bytes.push_back(byte);
        } while (value != 0);
        return *this;
    }

    ByteWriter &sleb(int64_t value) {
        bool more = true;
        while (more) {
            auto byte = static_cast<uint8_t>(value & 0x7f);
            value >>= 7;
            more = false == ((value == 0 && (byte & 0x40) == 0) || (value == -1 && (byte & 0x40) != 0));
            if (more) {
                byte |= 0x80;
            }
            bytes.push_back(byte);
        }
        return *this;
    }

    ByteWriter &string(const std::string &value) {
        bytes.insert(bytes.end(), value.begin(), value.end());
        bytes.push_back(0);
        return *this;
    }

    ByteWriter &append(const std::vector<uint8_t> &other) {
        bytes.insert(bytes.end(), other.begin(), other.end());
        return *this;
    }

    size_t size() const {
        return bytes.size();
    }

    std::vector<uint8_t> bytes;
};

struct LineProgram {
    static constexpr uint8_t opcodeBase = 13;
    static constexpr int8_t lineBase = -5;

    LineProgram &setAddress(uint64_t address) {
        program.u8(0).uleb(9).u8(2);
        setAddressOperandOffsets.push_back(program.size());
        program.u64(address);
        return *this;
    }

    LineProgram &special(uint64_t addressAdvance, int64_t lineAdvance) {
        program.u8(static_cast<uint8_t>((lineAdvance - lineBase) + lineRange * addressAdvance + opcodeBase));
        return *this;
    }

    LineProgram &endSequence() {
        program.u8(0).uleb(1).u8(1);
        return *this;
    }

    std::vector<uint8_t> encode() {
        const size_t headerStart = sizeof(uint32_t) + sizeof(uint16_t) + (version >= 5 ? 2 : 0) + sizeof(uint32_t);
        ByteWriter header;
        header.u8(1);
        if (version >= 4) {
            header.u8(1);
        }
        header.u8(1).u8(static_cast<uint8_t>(lineBase)).u8(lineRange).u8(opcodeBase);
        for (uint8_t length : {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1}) {
            header.u8(length);
        }
        encodedLineStringRelocations.clear();
        if (version >= 5) {
            if (rawDirectoryTable.empty()) {
                header.u8(1).uleb(lineContentPath).uleb(formString).uleb(includeDirectories.size());
                for (const auto &directory : includeDirectories) {
                    header.string(directory);
                }
            } else {
                header.append(rawDirectoryTable);
            }
            header.u8(3).uleb(lineContentPath).uleb(filePathForm).uleb(lineContentDirectoryIndex).uleb(fileDirectoryIndexForm).uleb(lineContentMd5).uleb(formData16);
            header.uleb(files.size());
            for (const auto &[name, directoryIndex] : files) {
                encodedLineStringRelocations.emplace_back(headerStart + header.size(), static_cast<int64_t>(lineStrings.size()));
                lineStrings.string(name);
                header.u32(0);
                if (fileDirectoryIndexForm == formData1) {
                    header.u8(static_cast<uint8_t>(directoryIndex));
                } else if (fileDirectoryIndexForm == formData2) {
                    header.u16(static_cast<uint16_t>(directoryIndex));
                } else if (fileDirectoryIndexForm == formData4) {
                    header.u32(static_cast<uint32_t>(directoryIndex));
                } else {
                    header.uleb(directoryIndex);
                }
                header.u64(0).u64(0);
            }
        } else {
            for (const auto &directory : includeDirectories) {
                header.string(directory);
            }
            header.u8(0);
            for (const auto &[name, directoryIndex] : files) {
                header.string(name).uleb(directoryIndex).uleb(0).uleb(0);
            }
            header.u8(0);
        }

        const size_t programStart = headerStart + header.size();
        encodedSetAddressOperandOffsets.clear();
        for (auto offset : setAddressOperandOffsets) {
            encodedSetAddressOperandOffsets.push_back(programStart + offset);
        }

        ByteWriter unit;
        unit.u32(static_cast<uint32_t>(programStart - sizeof(uint32_t) + program.size())).u16(version);
        if (version >= 5) {
            unit.u8(8).u8(0);
        }
        unit.u32(static_cast<uint32_t>(header.size()))
            .append(header.bytes)
            .append(program.bytes);
        return unit.bytes;
    }

    uint16_t version = 4;
    uint8_t lineRange = 14;
    std::vector<std::string> includeDirectories;
    std::vector<std::pair<std::string, uint64_t>> files;
    ByteWriter program;
    std::vector<size_t> setAddressOperandOffsets;
    std::vector<size_t> encodedSetAddressOperandOffsets;
    std::vector<uint8_t> rawDirectoryTable;
    uint8_t filePathForm = formLineStrp;
    uint8_t fileDirectoryIndexForm = formUdata;
    ByteWriter lineStrings;
    std::vector<std::pair<size_t, int64_t>> encodedLineStringRelocations;
};

inline constexpr size_t compileUnitAbbrevOffsetFieldOffset = 6;
inline constexpr size_t compileUnitHeaderSize = 11;

inline std::vector<uint8_t> encodeCompileUnit(uint16_t version, uint32_t abbrevOffset, const ByteWriter &die) {
    ByteWriter unit;
    unit.u32(static_cast<uint32_t>(compileUnitHeaderSize - sizeof(uint32_t) + die.size())).u16(version).u32(abbrevOffset).u8(8).append(die.bytes);
    return unit.bytes;
}

} // namespace DwarfTestData
