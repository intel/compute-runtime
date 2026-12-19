/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/device_binary_format/elf/dwarf_decoder.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class OclocArgHelper;

namespace NEO::Elf {
enum ElfIdentifierClass : uint8_t;
template <ElfIdentifierClass numBits>
struct Elf;
} // namespace NEO::Elf

namespace NEO::Zebin::Manipulator {

template <Elf::ElfIdentifierClass numBits>
Dwarf::DebugSections getDebugSections(const Elf::Elf<numBits> &elf);

class SourceReader {
  public:
    SourceReader(OclocArgHelper *argHelper, const std::string &sourceDir);

    std::optional<std::string> getLine(const std::string &filePath, uint32_t line);

  protected:
    const std::optional<std::vector<std::string>> &getFile(const std::string &filePath);
    std::optional<std::vector<std::string>> loadFile(const std::string &filePath);

    OclocArgHelper *argHelper;
    std::string sourceDir;
    std::unordered_map<std::string, std::optional<std::vector<std::string>>> files;
};

std::string annotateDisassembly(std::string_view disassembly, std::span<const Dwarf::LineTableRow> rows, SourceReader &sourceReader);

} // namespace NEO::Zebin::Manipulator
