/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/compiler_interface/intermediate_representations.h"

#include "shared/source/helpers/string.h"

#include "spirv/unified1/spirv.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace NEO {
namespace {
std::string_view asText(std::span<const uint8_t> binary) {
    return std::string_view(reinterpret_cast<const char *>(binary.data()), binary.size());
}

bool isCommentStart(std::string_view text) {
    return text.starts_with("//") || text.starts_with("#") || text.starts_with("/*");
}

std::string_view skipWhitespaceAndComments(std::string_view text) {
    while (false == text.empty()) {
        if (std::isspace(static_cast<unsigned char>(text.front()))) {
            text.remove_prefix(1);
        } else if (text.starts_with("/*")) {
            const auto commentEnd = text.find("*/", 2);
            if (std::string_view::npos == commentEnd) {
                return {};
            }
            text.remove_prefix(commentEnd + 2);
        } else if (isCommentStart(text)) {
            text.remove_prefix(std::min(text.find('\n'), text.size()));
        } else {
            break;
        }
    }
    return text;
}

std::string_view takePisaToken(std::string_view &text) {
    text = skipWhitespaceAndComments(text);
    size_t tokenSize = 0;
    if (text.starts_with(";")) {
        tokenSize = 1;
    } else {
        while ((tokenSize < text.size()) && (false == std::isspace(static_cast<unsigned char>(text[tokenSize]))) && (';' != text[tokenSize]) &&
               (false == isCommentStart(text.substr(tokenSize)))) {
            ++tokenSize;
        }
    }
    const auto token = text.substr(0, tokenSize);
    text.remove_prefix(tokenSize);
    return token;
}

// A pISA target is a number with an optional feature-set letter and an optional 'a' suffix, e.g. 60, 60c or 60ca.
bool isValidPisaTarget(std::string_view target) {
    const auto generationSize = std::min(target.find_first_not_of("0123456789"), target.size());
    const auto suffix = target.substr(generationSize);
    return (generationSize > 0) && (suffix.size() <= 2) &&
           std::ranges::all_of(suffix, [](char c) { return std::islower(static_cast<unsigned char>(c)); }) &&
           (false == suffix.starts_with('a')) && ((suffix.size() < 2) || ('a' == suffix[1]));
}
} // namespace

std::string getIgcaTargetFromPisa(std::span<const uint8_t> pisa) {
    auto text = asText(pisa);
    if (takePisaToken(text) != ".version") {
        return {};
    }
    for (auto token = takePisaToken(text); token != ";"; token = takePisaToken(text)) {
        if (token.empty()) {
            return {};
        }
    }
    if (takePisaToken(text) != ".target") {
        return {};
    }
    const auto target = takePisaToken(text);
    if ((takePisaToken(text) != ";") || (false == isValidPisaTarget(target))) {
        return {};
    }
    return std::string(target);
}

std::string getIgcaTargetFromSpirv(std::span<const uint8_t> spirv) {
    constexpr size_t headerSizeInWords = 5;
    constexpr uint32_t targetArchitecture = 1;
    // TargetArchitecture operands follow the result type, result id, set id and instruction number:
    // major version, minor version, architecture and optional specifiers.
    // The specifier bits are defined by NonSemantic.IGCA and differ from IgcaFeatureSet.
    constexpr size_t architectureOperand = 6;
    constexpr size_t specifiersOperand = 7;
    constexpr uint32_t exactSpecifier = 0x1;
    constexpr uint32_t renderingSpecifier = 0x2;
    constexpr uint32_t computeSpecifier = 0x4;

    std::vector<uint32_t> words(spirv.size() / sizeof(uint32_t));
    if ((words.size() < headerSizeInWords) || (false == isSpirVBitcode(spirv))) {
        return {};
    }
    memcpy_s(words.data(), words.size() * sizeof(uint32_t), spirv.data(), words.size() * sizeof(uint32_t));
    if (spv::MagicNumber != words[0]) {
        for (auto &word : words) {
            word = (word >> 24) | ((word >> 8) & 0xff00) | ((word << 8) & 0xff0000) | (word << 24);
        }
    }

    std::optional<uint32_t> igcaInstructionSetId;
    std::unordered_map<uint32_t, uint32_t> constants;
    bool isInFunction = false;
    for (size_t index = headerSizeInWords; index < words.size();) {
        const size_t wordCount = words[index] >> spv::WordCountShift;
        const auto opcode = words[index] & spv::OpCodeMask;
        if ((0 == wordCount) || (index + wordCount > words.size())) {
            break;
        }
        const auto operands = std::span<const uint32_t>(words).subspan(index + 1, wordCount - 1);
        index += wordCount;

        if (spv::OpFunction == opcode) {
            isInFunction = true;
        } else if (spv::OpFunctionEnd == opcode) {
            isInFunction = false;
        } else if ((spv::OpExtInstImport == opcode) && (false == operands.empty())) {
            const std::string_view name(reinterpret_cast<const char *>(operands.data() + 1), (operands.size() - 1) * sizeof(uint32_t));
            if (name.substr(0, name.find('\0')) == "NonSemantic.IGCA") {
                igcaInstructionSetId = operands[0];
            }
        } else if ((spv::OpConstant == opcode) && (3 == operands.size())) {
            constants[operands[1]] = operands[2];
        } else if ((spv::OpExtInst == opcode) && (false == isInFunction) && (operands.size() > architectureOperand) && (igcaInstructionSetId == operands[2]) && (targetArchitecture == operands[3])) {
            const auto architecture = constants.find(operands[architectureOperand]);
            if (constants.end() == architecture) {
                return {};
            }
            uint32_t specifiers = 0;
            if (operands.size() > specifiersOperand) {
                const auto specifiersConstant = constants.find(operands[specifiersOperand]);
                if (constants.end() == specifiersConstant) {
                    return {};
                }
                specifiers = specifiersConstant->second;
            }
            if ((exactSpecifier == specifiers) || (0 != (specifiers & ~(exactSpecifier | renderingSpecifier | computeSpecifier)))) {
                return {};
            }
            auto target = std::to_string(architecture->second);
            if (specifiers & renderingSpecifier) {
                target += 'r';
            }
            if (specifiers & computeSpecifier) {
                target += 'c';
            }
            if (specifiers & exactSpecifier) {
                target += 'a';
            }
            return target;
        }
    }
    return {};
}

} // namespace NEO
