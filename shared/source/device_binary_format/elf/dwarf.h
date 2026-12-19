/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstdint>
#include <string_view>

namespace NEO::Dwarf {

namespace SectionNames {
inline constexpr std::string_view debugInfo = ".debug_info";
inline constexpr std::string_view debugAbbrev = ".debug_abbrev";
inline constexpr std::string_view debugLine = ".debug_line";
inline constexpr std::string_view debugStr = ".debug_str";
inline constexpr std::string_view debugLineStr = ".debug_line_str";
} // namespace SectionNames

inline constexpr uint32_t dwarf64UnitLengthEscape = 0xffffffffu;
inline constexpr uint16_t dwarfVersion2 = 2;
inline constexpr uint16_t dwarfVersion4 = 4;
inline constexpr uint16_t dwarfVersion5 = 5;

enum Attribute : uint16_t {
    attributeStmtList = 0x10,
    attributeCompDir = 0x1b,
};

enum Form : uint8_t {
    formAddr = 0x01,
    formBlock2 = 0x03,
    formBlock4 = 0x04,
    formData2 = 0x05,
    formData4 = 0x06,
    formData8 = 0x07,
    formString = 0x08,
    formBlock = 0x09,
    formBlock1 = 0x0a,
    formData1 = 0x0b,
    formFlag = 0x0c,
    formSdata = 0x0d,
    formStrp = 0x0e,
    formUdata = 0x0f,
    formRefAddr = 0x10,
    formRef1 = 0x11,
    formRef2 = 0x12,
    formRef4 = 0x13,
    formRef8 = 0x14,
    formRefUdata = 0x15,
    formSecOffset = 0x17,
    formExprloc = 0x18,
    formFlagPresent = 0x19,
    formStrx = 0x1a,
    formData16 = 0x1e,
    formLineStrp = 0x1f,
    formRefSig8 = 0x20,
    formStrx1 = 0x25,
    formStrx2 = 0x26,
    formStrx3 = 0x27,
    formStrx4 = 0x28,
};

enum LineContentType : uint16_t {
    lineContentPath = 0x1,
    lineContentDirectoryIndex = 0x2,
};

enum StandardOpcode : uint8_t {
    opcodeCopy = 1,
    opcodeAdvancePc = 2,
    opcodeAdvanceLine = 3,
    opcodeSetFile = 4,
    opcodeConstAddPc = 8,
    opcodeFixedAdvancePc = 9,
};

enum ExtendedOpcode : uint8_t {
    extendedOpcodeEndSequence = 1,
    extendedOpcodeSetAddress = 2,
    extendedOpcodeDefineFile = 3,
};

} // namespace NEO::Dwarf
