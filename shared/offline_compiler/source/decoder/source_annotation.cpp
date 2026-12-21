/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/offline_compiler/source/decoder/source_annotation.h"

#include "shared/offline_compiler/source/ocloc_arg_helper.h"
#include "shared/source/device_binary_format/elf/dwarf.h"
#include "shared/source/device_binary_format/elf/elf_decoder.h"
#include "shared/source/device_binary_format/zebin/zebin_elf.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <functional>
#include <string_view>

namespace NEO::Zebin::Manipulator {

namespace {

std::vector<std::string> splitLines(std::string_view content) {
    content = content.substr(0, content.find('\0'));
    std::vector<std::string> lines;
    size_t lineStart = 0;
    while (lineStart < content.size()) {
        auto lineEnd = std::min(content.find('\n', lineStart), content.size());
        auto line = content.substr(lineStart, lineEnd - lineStart);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.emplace_back(line);
        lineStart = lineEnd + 1;
    }
    return lines;
}

std::string_view trimWhitespace(std::string_view text) {
    constexpr std::string_view whitespace = " \t";
    auto first = text.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    auto last = text.find_last_not_of(whitespace);
    return text.substr(first, last - first + 1);
}

bool parseInstructionOffset(std::string_view line, uint64_t &outOffset, size_t &outPrefixLength) {
    constexpr std::string_view prefixBegin = "/* [";
    constexpr std::string_view prefixEnd = "*/";
    if (false == line.starts_with(prefixBegin)) {
        return false;
    }
    auto offsetEnd = line.find(']', prefixBegin.size());
    auto commentEnd = line.find(prefixEnd, prefixBegin.size());
    if (offsetEnd == std::string_view::npos || commentEnd == std::string_view::npos || offsetEnd > commentEnd) {
        return false;
    }
    auto offsetText = line.substr(prefixBegin.size(), offsetEnd - prefixBegin.size());
    auto [parsedEnd, error] = std::from_chars(offsetText.data(), offsetText.data() + offsetText.size(), outOffset, 16);
    if (error != std::errc{} || parsedEnd != offsetText.data() + offsetText.size()) {
        return false;
    }
    outPrefixLength = commentEnd + prefixEnd.size();
    if (line.substr(outPrefixLength).starts_with(' ')) {
        outPrefixLength++;
    }
    return true;
}

const Dwarf::LineTableRow *findRow(std::span<const Dwarf::LineTableRow> rows, uint64_t address) {
    auto next = std::ranges::upper_bound(rows, address, std::less{}, &Dwarf::LineTableRow::address);
    if (next == rows.begin()) {
        return nullptr;
    }
    return &*std::prev(next);
}

} // namespace

template <Elf::ElfIdentifierClass numBits>
Dwarf::DebugSections getDebugSections(const Elf::Elf<numBits> &elf) {
    Dwarf::DebugSections sections;
    int debugLineIndex = -1;
    int debugInfoIndex = -1;
    for (uint32_t sectionIndex = 1; sectionIndex < elf.sectionHeaders.size(); sectionIndex++) {
        auto sectionName = elf.getSectionName(sectionIndex);
        auto sectionData = elf.sectionHeaders[sectionIndex].data;
        if (sectionName == Dwarf::SectionNames::debugLine) {
            sections.debugLine = sectionData;
            debugLineIndex = static_cast<int>(sectionIndex);
        } else if (sectionName == Dwarf::SectionNames::debugInfo) {
            sections.debugInfo = sectionData;
            debugInfoIndex = static_cast<int>(sectionIndex);
        } else if (sectionName == Dwarf::SectionNames::debugAbbrev) {
            sections.debugAbbrev = sectionData;
        } else if (sectionName == Dwarf::SectionNames::debugStr) {
            sections.debugStr = sectionData;
        } else if (sectionName == Dwarf::SectionNames::debugLineStr) {
            sections.debugLineStr = sectionData;
        }
    }

    const auto &symbols = elf.getSymbols();
    for (const auto &relocation : elf.getDebugInfoRelocations()) {
        if (relocation.targetSectionIndex != debugInfoIndex && relocation.targetSectionIndex != debugLineIndex) {
            continue;
        }
        const auto &symbol = symbols[relocation.symbolTableIndex];
        const uint64_t value = static_cast<uint64_t>(symbol.value) + static_cast<uint64_t>(relocation.addend);
        if (relocation.targetSectionIndex == debugInfoIndex) {
            sections.debugInfoRelocations[relocation.offset] = value;
            continue;
        }
        auto sectionName = elf.getSectionName(symbol.shndx);
        if (false == ConstStringRef(sectionName).startsWith(Zebin::Elf::SectionNames::textPrefix)) {
            sectionName = relocation.symbolName;
        }
        if (ConstStringRef(sectionName).startsWith(Zebin::Elf::SectionNames::textPrefix)) {
            sections.debugLineAddresses[relocation.offset] = {std::move(sectionName), value};
        } else {
            sections.debugLineRelocations[relocation.offset] = value;
        }
    }
    return sections;
}

template Dwarf::DebugSections getDebugSections<Elf::EI_CLASS_32>(const Elf::Elf<Elf::EI_CLASS_32> &elf);
template Dwarf::DebugSections getDebugSections<Elf::EI_CLASS_64>(const Elf::Elf<Elf::EI_CLASS_64> &elf);

SourceReader::SourceReader(OclocArgHelper *argHelper, const std::string &sourceDir) : argHelper(argHelper), sourceDir(sourceDir) {}

std::optional<std::string> SourceReader::getLine(const std::string &filePath, uint32_t line) {
    const auto &file = this->getFile(filePath);
    if (false == file.has_value() || line == 0 || line > file->size()) {
        return std::nullopt;
    }
    return (*file)[line - 1];
}

const std::optional<std::vector<std::string>> &SourceReader::getFile(const std::string &filePath) {
    auto file = this->files.find(filePath);
    if (file == this->files.end()) {
        file = this->files.emplace(filePath, this->loadFile(filePath)).first;
        if (false == file->second.has_value()) {
            this->argHelper->printf("Warning: could not read source file %s\n", filePath.c_str());
        }
    }
    return file->second;
}

std::optional<std::vector<std::string>> SourceReader::loadFile(const std::string &filePath) {
    std::vector<std::string> candidates = {filePath};
    if (false == this->sourceDir.empty()) {
        candidates.push_back((std::filesystem::path{this->sourceDir} / filePath.substr(filePath.find_last_of("/\\") + 1)).string());
    }
    for (const auto &candidate : candidates) {
        if (false == this->argHelper->fileExists(candidate)) {
            continue;
        }
        size_t size = 0;
        auto data = this->argHelper->loadDataFromFile(candidate, size);
        if (data != nullptr) {
            return splitLines(std::string_view(data.get(), size));
        }
    }
    return std::nullopt;
}

std::string annotateDisassembly(std::string_view disassembly, std::span<const Dwarf::LineTableRow> rows, SourceReader &sourceReader) {
    std::string annotated;
    std::string lastFilePath;
    uint32_t lastLine = 0;
    size_t lineStart = 0;
    while (lineStart < disassembly.size()) {
        auto lineEnd = disassembly.find('\n', lineStart);
        lineEnd = (lineEnd == std::string_view::npos) ? disassembly.size() : lineEnd + 1;
        auto line = disassembly.substr(lineStart, lineEnd - lineStart);
        lineStart = lineEnd;

        uint64_t instructionOffset = 0;
        size_t prefixLength = 0;
        if (false == parseInstructionOffset(line, instructionOffset, prefixLength)) {
            annotated.append(line);
            continue;
        }

        const auto *row = findRow(rows, instructionOffset);
        if (row != nullptr && false == row->endSequence && row->line != 0 &&
            (row->filePath != lastFilePath || row->line != lastLine)) {
            if (false == annotated.empty()) {
                annotated.append("\n");
            }
            if (row->filePath != lastFilePath) {
                annotated.append("// File: " + row->filePath + "\n");
            }
            annotated.append("// Line " + std::to_string(row->line) + ":");
            auto sourceLine = sourceReader.getLine(row->filePath, row->line);
            auto sourceText = sourceLine.has_value() ? trimWhitespace(*sourceLine) : std::string_view{};
            if (false == sourceText.empty()) {
                annotated.append("  ");
                annotated.append(sourceText);
            }
            annotated.append("\n");
            lastFilePath = row->filePath;
            lastLine = row->line;
        }
        annotated.append(line.substr(prefixLength));
    }
    return annotated;
}

} // namespace NEO::Zebin::Manipulator
