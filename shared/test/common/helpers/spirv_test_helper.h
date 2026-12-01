/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/utilities/const_stringref.h"

#include "spirv/unified1/spirv.hpp"

#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace NEO {
enum class IgcaInstructionPlacement {
    beforeFunction,
    insideFunction,
    afterFunction
};

inline std::vector<uint32_t> createSpirvWithIgcaTarget(uint32_t architecture, std::optional<uint32_t> specifiers, IgcaInstructionPlacement placement) {
    constexpr NEO::ConstStringRef igcaInstructionSetName = "NonSemantic.IGCA";
    std::vector<uint32_t> nameWords(igcaInstructionSetName.size() / sizeof(uint32_t) + 1, 0);
    memcpy(nameWords.data(), igcaInstructionSetName.data(), igcaInstructionSetName.size());

    constexpr uint32_t targetArchitecture = 1;
    constexpr uint32_t igcaSetId = 1, uintType = 2, voidType = 3, architectureId = 4, specifiersId = 5, resultId = 6;
    constexpr uint32_t functionType = 7, functionId = 8, labelId = 9, majorVersionId = 10, minorVersionId = 11;
    auto instruction = [](size_t wordCount, spv::Op opcode) { return static_cast<uint32_t>(wordCount << spv::WordCountShift) | opcode; };

    std::vector<uint32_t> words = {spv::MagicNumber, 0x00010000, 0, 12, 0};
    words.insert(words.end(), {instruction(2 + nameWords.size(), spv::OpExtInstImport), igcaSetId});
    words.insert(words.end(), nameWords.begin(), nameWords.end());
    words.insert(words.end(), {instruction(4, spv::OpTypeInt), uintType, 32, 0});
    words.insert(words.end(), {instruction(2, spv::OpTypeVoid), voidType});
    words.insert(words.end(), {instruction(3, spv::OpTypeFunction), functionType, voidType});
    words.insert(words.end(), {instruction(4, spv::OpConstant), uintType, majorVersionId, 1});
    words.insert(words.end(), {instruction(4, spv::OpConstant), uintType, minorVersionId, 0});
    words.insert(words.end(), {instruction(4, spv::OpConstant), uintType, architectureId, architecture});
    if (specifiers) {
        words.insert(words.end(), {instruction(4, spv::OpConstant), uintType, specifiersId, *specifiers});
    }

    std::vector<uint32_t> igcaInstruction;
    if (specifiers) {
        igcaInstruction = {instruction(9, spv::OpExtInst), voidType, resultId, igcaSetId, targetArchitecture, majorVersionId, minorVersionId, architectureId, specifiersId};
    } else {
        igcaInstruction = {instruction(8, spv::OpExtInst), voidType, resultId, igcaSetId, targetArchitecture, majorVersionId, minorVersionId, architectureId};
    }
    auto appendIgcaInstructionIf = [&](IgcaInstructionPlacement expectedPlacement) {
        if (placement == expectedPlacement) {
            words.insert(words.end(), igcaInstruction.begin(), igcaInstruction.end());
        }
    };

    appendIgcaInstructionIf(IgcaInstructionPlacement::beforeFunction);
    words.insert(words.end(), {instruction(5, spv::OpFunction), voidType, functionId, 0, functionType});
    words.insert(words.end(), {instruction(2, spv::OpLabel), labelId});
    appendIgcaInstructionIf(IgcaInstructionPlacement::insideFunction);
    words.insert(words.end(), {instruction(1, spv::OpReturn), instruction(1, spv::OpFunctionEnd)});
    appendIgcaInstructionIf(IgcaInstructionPlacement::afterFunction);
    return words;
}

inline std::vector<uint32_t> createSpirvWithIgcaTarget(uint32_t architecture, std::optional<uint32_t> specifiers) {
    return createSpirvWithIgcaTarget(architecture, specifiers, IgcaInstructionPlacement::beforeFunction);
}
} // namespace NEO
