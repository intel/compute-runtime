/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace NEO::Dwarf {

struct LineTableRow {
    uint64_t address = 0;
    std::string filePath;
    uint32_t line = 0;
    bool endSequence = false;
};

using SectionLineTables = std::unordered_map<std::string, std::vector<LineTableRow>>;

struct SectionAddress {
    std::string sectionName;
    uint64_t address = 0;
};

struct DebugSections {
    std::span<const uint8_t> debugLine;
    std::span<const uint8_t> debugInfo;
    std::span<const uint8_t> debugAbbrev;
    std::span<const uint8_t> debugStr;
    std::span<const uint8_t> debugLineStr;
    std::unordered_map<uint64_t, uint64_t> debugInfoRelocations;
    std::unordered_map<uint64_t, uint64_t> debugLineRelocations;
    std::unordered_map<uint64_t, SectionAddress> debugLineAddresses;
};

SectionLineTables decodeLineTables(const DebugSections &sections, const std::string &sourceDir, std::string &outWarnings);

} // namespace NEO::Dwarf
