/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/utilities/arrayref.h"
#include "shared/source/utilities/const_stringref.h"

#include "ocl_igc_interface/code_type.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>

namespace NEO {

inline constexpr ConstStringRef llvmBcMagic = "BC\xc0\xde";
inline constexpr ConstStringRef spirvMagic = "\x07\x23\x02\x03";
inline constexpr ConstStringRef spirvMagicInv = "\x03\x02\x23\x07";

inline constexpr IGC::CodeType::CodeType_t pisaCodeType = IGC::CodeType::CodeTypeCoder::Enc("PISA");

inline bool hasSameMagic(ConstStringRef expectedMagic, std::span<const uint8_t> binary) {
    auto binaryMagicLen = std::min(expectedMagic.size(), binary.size());
    ConstStringRef binaryMagic(reinterpret_cast<const char *>(binary.data()), binaryMagicLen);
    return expectedMagic == binaryMagic;
}

inline bool isLlvmBitcode(std::span<const uint8_t> binary) {
    return hasSameMagic(llvmBcMagic, binary);
}

inline bool isSpirVBitcode(std::span<const uint8_t> binary) {
    return hasSameMagic(spirvMagic, binary) || hasSameMagic(spirvMagicInv, binary);
}

// Return the IGCA target, e.g. "15ra" or "60c", declared by the NonSemantic.IGCA TargetArchitecture instruction in
// SPIR-V or by the ".target" directive in pISA, or an empty string when the module declares none.
std::string getIgcaTargetFromSpirv(std::span<const uint8_t> spirv);
std::string getIgcaTargetFromPisa(std::span<const uint8_t> pisa);

} // namespace NEO
