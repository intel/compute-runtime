/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device_binary_format/elf/dwarf_decoder.h"

#include "shared/source/device_binary_format/elf/dwarf.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <utility>

namespace NEO::Dwarf {

namespace {

class ByteReader {
  public:
    ByteReader(std::span<const uint8_t> data, uint64_t offset) : data(data) {
        this->seek(offset);
    }

    bool isValid() const {
        return this->valid;
    }

    uint64_t getOffset() const {
        return this->position;
    }

    void seek(uint64_t offset) {
        if (offset > this->data.size()) {
            this->fail();
            return;
        }
        this->position = static_cast<size_t>(offset);
    }

    void skip(uint64_t size) {
        if (size > this->data.size() - this->position) {
            this->fail();
            return;
        }
        this->position += static_cast<size_t>(size);
    }

    uint64_t readUnsigned(size_t size) {
        if (size > this->data.size() - this->position) {
            this->fail();
            return 0;
        }
        uint64_t value = 0;
        for (size_t i = 0; i < size; i++) {
            value |= static_cast<uint64_t>(this->data[this->position + i]) << (8 * i);
        }
        this->position += size;
        return value;
    }

    uint8_t readU8() {
        return static_cast<uint8_t>(this->readUnsigned(1));
    }

    uint16_t readU16() {
        return static_cast<uint16_t>(this->readUnsigned(2));
    }

    uint32_t readU32() {
        return static_cast<uint32_t>(this->readUnsigned(4));
    }

    uint64_t readUleb128() {
        uint64_t value = 0;
        uint32_t shift = 0;
        uint8_t byte = 0;
        do {
            byte = this->readU8();
            if (shift < 64) {
                value |= static_cast<uint64_t>(byte & 0x7f) << shift;
            }
            shift += 7;
        } while (byte & 0x80);
        return value;
    }

    int64_t readSleb128() {
        uint64_t value = 0;
        uint32_t shift = 0;
        uint8_t byte = 0;
        do {
            byte = this->readU8();
            if (shift < 64) {
                value |= static_cast<uint64_t>(byte & 0x7f) << shift;
            }
            shift += 7;
        } while (byte & 0x80);
        if (shift < 64 && (byte & 0x40)) {
            value |= std::numeric_limits<uint64_t>::max() << shift;
        }
        return static_cast<int64_t>(value);
    }

    std::string readString() {
        auto begin = this->data.begin() + this->position;
        auto end = std::find(begin, this->data.end(), 0);
        if (end == this->data.end()) {
            this->fail();
            return {};
        }
        std::string value(begin, end);
        this->position += value.size() + 1;
        return value;
    }

  protected:
    // Moving to the end makes every later read fail too.
    void fail() {
        this->valid = false;
        this->position = this->data.size();
    }

    std::span<const uint8_t> data;
    size_t position = 0;
    bool valid = true;
};

using AttributeSpecs = std::vector<std::pair<uint64_t, uint64_t>>;

uint64_t readRelocatedOffset(ByteReader &reader, const std::unordered_map<uint64_t, uint64_t> &relocations) {
    auto fieldOffset = reader.getOffset();
    auto value = reader.readU32();
    auto relocation = relocations.find(fieldOffset);
    if (relocation != relocations.end()) {
        return relocation->second;
    }
    return value;
}

bool readSectionString(ByteReader &reader, std::span<const uint8_t> strings, const std::unordered_map<uint64_t, uint64_t> &relocations, std::string &outValue) {
    ByteReader stringReader(strings, readRelocatedOffset(reader, relocations));
    outValue = stringReader.readString();
    return stringReader.isValid();
}

bool findAbbreviation(std::span<const uint8_t> debugAbbrev, uint64_t tableOffset, uint64_t code, AttributeSpecs &outSpecs) {
    ByteReader reader(debugAbbrev, tableOffset);
    while (reader.isValid()) {
        auto entryCode = reader.readUleb128();
        if (entryCode == 0) {
            return false;
        }
        reader.readUleb128();
        reader.readU8();
        outSpecs.clear();
        while (reader.isValid()) {
            auto attribute = reader.readUleb128();
            auto form = reader.readUleb128();
            if (attribute == 0 && form == 0) {
                break;
            }
            outSpecs.emplace_back(attribute, form);
        }
        if (entryCode == code) {
            return reader.isValid();
        }
    }
    return false;
}

bool skipForm(ByteReader &reader, uint64_t form, uint8_t addressSize, uint16_t version) {
    switch (form) {
    case formFlagPresent:
        break;
    case formData1:
    case formRef1:
    case formFlag:
    case formStrx1:
        reader.skip(1);
        break;
    case formData2:
    case formRef2:
    case formStrx2:
        reader.skip(2);
        break;
    case formStrx3:
        reader.skip(3);
        break;
    case formData4:
    case formRef4:
    case formStrp:
    case formLineStrp:
    case formSecOffset:
    case formStrx4:
        reader.skip(4);
        break;
    case formData8:
    case formRef8:
    case formRefSig8:
        reader.skip(8);
        break;
    case formData16:
        reader.skip(16);
        break;
    case formAddr:
        reader.skip(addressSize);
        break;
    case formRefAddr:
        reader.skip(version == 2 ? addressSize : 4);
        break;
    case formSdata:
    case formUdata:
    case formRefUdata:
    case formStrx:
        reader.readUleb128();
        break;
    case formString:
        reader.readString();
        break;
    case formBlock1:
        reader.skip(reader.readU8());
        break;
    case formBlock2:
        reader.skip(reader.readU16());
        break;
    case formBlock4:
        reader.skip(reader.readU32());
        break;
    case formBlock:
    case formExprloc:
        reader.skip(reader.readUleb128());
        break;
    default:
        return false;
    }
    return reader.isValid();
}

bool decodeCompileUnit(const DebugSections &sections, ByteReader &reader, uint16_t version, std::unordered_map<uint64_t, std::string> &compilationDirectories) {
    auto abbrevOffset = readRelocatedOffset(reader, sections.debugInfoRelocations);
    auto addressSize = reader.readU8();
    auto code = reader.readUleb128();
    AttributeSpecs specs;
    if (false == reader.isValid() || false == findAbbreviation(sections.debugAbbrev, abbrevOffset, code, specs)) {
        return false;
    }

    std::optional<uint64_t> stmtList;
    std::string compilationDirectory;
    for (const auto &[attribute, form] : specs) {
        if (attribute == attributeStmtList && (form == formSecOffset || form == formData4)) {
            stmtList = readRelocatedOffset(reader, sections.debugInfoRelocations);
        } else if (attribute == attributeCompDir && form == formString) {
            compilationDirectory = reader.readString();
        } else if (attribute == attributeCompDir && form == formStrp) {
            if (false == readSectionString(reader, sections.debugStr, sections.debugInfoRelocations, compilationDirectory)) {
                return false;
            }
        } else if (false == skipForm(reader, form, addressSize, version)) {
            return false;
        }
    }
    if (false == reader.isValid()) {
        return false;
    }
    if (stmtList.has_value()) {
        compilationDirectories[*stmtList] = std::move(compilationDirectory);
    }
    return true;
}

std::unordered_map<uint64_t, std::string> decodeCompilationDirectories(const DebugSections &sections, std::string &outWarnings) {
    std::unordered_map<uint64_t, std::string> compilationDirectories;
    bool success = true;
    uint64_t unitOffset = 0;
    while (unitOffset < sections.debugInfo.size()) {
        ByteReader reader(sections.debugInfo, unitOffset);
        auto unitLength = reader.readU32();
        if (false == reader.isValid() || unitLength == dwarf64UnitLengthEscape || unitLength > sections.debugInfo.size() - reader.getOffset()) {
            success = false;
            break;
        }
        auto nextUnitOffset = reader.getOffset() + unitLength;
        ByteReader unitReader(sections.debugInfo.first(static_cast<size_t>(nextUnitOffset)), reader.getOffset());
        auto version = unitReader.readU16();
        if (version == dwarfVersion5) {
            unitOffset = nextUnitOffset;
            continue;
        }
        if (version < dwarfVersion2 || version > dwarfVersion4 ||
            false == decodeCompileUnit(sections, unitReader, version, compilationDirectories)) {
            success = false;
        }
        unitOffset = nextUnitOffset;
    }
    if (false == success) {
        outWarnings.append("Warning: unsupported or malformed .debug_info - source file paths may be incomplete.\n");
    }
    return compilationDirectories;
}

std::filesystem::path toDirectoryPath(const std::string &directory) {
    return directory == "." ? std::filesystem::path{} : std::filesystem::path{directory};
}

std::string joinPath(const std::string &baseDirectory, const std::string &directory, const std::string &fileName) {
    return (toDirectoryPath(baseDirectory) / toDirectoryPath(directory) / std::filesystem::path{fileName}).string();
}

std::string resolveFilePath(const std::string &baseDirectory, const std::string &directory, const std::string &fileName, const std::string &sourceDir) {
    if (sourceDir.empty()) {
        return joinPath(baseDirectory, directory, fileName);
    }
    std::filesystem::path entryPath{joinPath("", directory, fileName)};
    if (false == entryPath.has_root_path()) {
        return joinPath(sourceDir, "", entryPath.string());
    }
    auto relativePath = entryPath.lexically_normal().lexically_relative(toDirectoryPath(baseDirectory).lexically_normal());
    if (relativePath.empty() || *relativePath.begin() == "..") {
        return entryPath.string();
    }
    return (std::filesystem::path{sourceDir} / relativePath).string();
}

struct FileEntry {
    std::string path;
    uint64_t directoryIndex = 0;
};

bool readEntries(ByteReader &reader, const DebugSections &sections, uint8_t addressSize, std::vector<FileEntry> &outEntries) {
    AttributeSpecs formats;
    auto formatCount = reader.readU8();
    for (uint8_t format = 0; format < formatCount; format++) {
        auto contentType = reader.readUleb128();
        auto form = reader.readUleb128();
        formats.emplace_back(contentType, form);
    }
    auto entryCount = reader.readUleb128();
    for (uint64_t entry = 0; entry < entryCount; entry++) {
        auto entryStart = reader.getOffset();
        FileEntry fileEntry;
        for (const auto &[contentType, form] : formats) {
            if (contentType == lineContentPath && form == formString) {
                fileEntry.path = reader.readString();
            } else if (contentType == lineContentPath && (form == formLineStrp || form == formStrp)) {
                if (false == readSectionString(reader, form == formLineStrp ? sections.debugLineStr : sections.debugStr, sections.debugLineRelocations, fileEntry.path)) {
                    return false;
                }
            } else if (contentType == lineContentDirectoryIndex && (form == formData1 || form == formData2 || form == formUdata)) {
                fileEntry.directoryIndex = (form == formUdata) ? reader.readUleb128() : reader.readUnsigned(form == formData1 ? 1 : 2);
            } else if (false == skipForm(reader, form, addressSize, dwarfVersion5)) {
                return false;
            }
        }
        if (reader.getOffset() == entryStart) {
            return false;
        }
        outEntries.push_back(std::move(fileEntry));
    }
    return reader.isValid();
}

void readEntriesBeforeVersion5(ByteReader &reader, std::vector<FileEntry> &outDirectories, std::vector<FileEntry> &outFiles) {
    outDirectories.push_back({});
    for (auto directory = reader.readString(); false == directory.empty(); directory = reader.readString()) {
        outDirectories.push_back({directory, 0});
    }
    for (auto fileName = reader.readString(); false == fileName.empty(); fileName = reader.readString()) {
        auto directoryIndex = reader.readUleb128();
        reader.readUleb128();
        reader.readUleb128();
        outFiles.push_back({fileName, directoryIndex});
    }
}

bool decodeLineProgram(const DebugSections &sections, uint64_t programOffset, uint64_t programEnd, const std::string &compilationDirectory,
                       const std::string &sourceDir, SectionLineTables &tables) {
    auto programData = sections.debugLine.first(static_cast<size_t>(programEnd));
    ByteReader reader(programData, programOffset + sizeof(uint32_t));
    auto version = reader.readU16();
    if (version < dwarfVersion2 || version > dwarfVersion5) {
        return false;
    }
    uint8_t addressSize = 0;
    if (version >= dwarfVersion5) {
        addressSize = reader.readU8();
        reader.readU8();
    }
    auto headerLength = reader.readU32();
    auto programStart = reader.getOffset() + headerLength;
    auto minInstructionLength = reader.readU8();
    if (version >= dwarfVersion4) {
        reader.readU8();
    }
    reader.readU8();
    auto lineBase = static_cast<int8_t>(reader.readU8());
    auto lineRange = reader.readU8();
    auto opcodeBase = reader.readU8();
    std::vector<uint8_t> standardOpcodeLengths;
    for (uint8_t opcode = 1; opcode < opcodeBase; opcode++) {
        standardOpcodeLengths.push_back(reader.readU8());
    }

    std::vector<FileEntry> directories;
    std::vector<FileEntry> files;
    uint64_t firstFileIndex = 1;
    std::string baseDirectory = compilationDirectory;
    if (version >= dwarfVersion5) {
        if (false == readEntries(reader, sections, addressSize, directories) || false == readEntries(reader, sections, addressSize, files) || directories.empty()) {
            return false;
        }
        firstFileIndex = 0;
        baseDirectory = directories[0].path;
    } else {
        readEntriesBeforeVersion5(reader, directories, files);
    }
    if (false == reader.isValid() || lineRange == 0) {
        return false;
    }
    auto fileEntryPath = [&](const FileEntry &file) {
        if (file.path.empty()) {
            return std::string{};
        }
        if (file.directoryIndex == 0 || file.directoryIndex >= directories.size()) {
            return resolveFilePath(baseDirectory, "", file.path, sourceDir);
        }
        return resolveFilePath(baseDirectory, directories[static_cast<size_t>(file.directoryIndex)].path, file.path, sourceDir);
    };
    std::vector<std::string> filePaths;
    for (const auto &file : files) {
        filePaths.push_back(fileEntryPath(file));
    }

    uint64_t address = 0;
    uint64_t fileIndex = 1;
    uint64_t line = 1;
    std::string sectionName;
    auto emitRow = [&](bool endSequence) {
        if (sectionName.empty()) {
            return;
        }
        LineTableRow row;
        row.address = address;
        row.endSequence = endSequence;
        if (false == endSequence) {
            if (fileIndex < firstFileIndex || fileIndex - firstFileIndex >= filePaths.size() || line > std::numeric_limits<uint32_t>::max()) {
                return;
            }
            row.filePath = filePaths[static_cast<size_t>(fileIndex - firstFileIndex)];
            if (row.filePath.empty()) {
                return;
            }
            row.line = static_cast<uint32_t>(line);
        }
        tables[sectionName].push_back(std::move(row));
    };

    ByteReader program(programData, programStart);
    while (program.isValid() && program.getOffset() < programEnd) {
        auto opcode = program.readU8();
        if (opcode >= opcodeBase) {
            auto adjustedOpcode = static_cast<uint8_t>(opcode - opcodeBase);
            address += static_cast<uint64_t>(adjustedOpcode / lineRange) * minInstructionLength;
            line += static_cast<uint64_t>(static_cast<int64_t>(lineBase + (adjustedOpcode % lineRange)));
            emitRow(false);
        } else if (opcode == 0) {
            auto length = program.readUleb128();
            auto instructionStart = program.getOffset();
            auto extendedOpcode = program.readU8();
            if (extendedOpcode == extendedOpcodeEndSequence) {
                emitRow(true);
                address = 0;
                fileIndex = 1;
                line = 1;
                sectionName.clear();
            } else if (extendedOpcode == extendedOpcodeSetAddress) {
                auto relocation = sections.debugLineAddresses.find(program.getOffset());
                if (relocation != sections.debugLineAddresses.end()) {
                    sectionName = relocation->second.sectionName;
                    address = relocation->second.address;
                } else {
                    sectionName.clear();
                }
            } else if (extendedOpcode == extendedOpcodeDefineFile && version < dwarfVersion5) {
                FileEntry file;
                file.path = program.readString();
                file.directoryIndex = program.readUleb128();
                filePaths.push_back(fileEntryPath(file));
            }
            program.seek(instructionStart);
            program.skip(length);
        } else if (opcode == opcodeCopy) {
            emitRow(false);
        } else if (opcode == opcodeAdvancePc) {
            address += program.readUleb128() * minInstructionLength;
        } else if (opcode == opcodeAdvanceLine) {
            line += static_cast<uint64_t>(program.readSleb128());
        } else if (opcode == opcodeSetFile) {
            fileIndex = program.readUleb128();
        } else if (opcode == opcodeConstAddPc) {
            address += static_cast<uint64_t>((255 - opcodeBase) / lineRange) * minInstructionLength;
        } else if (opcode == opcodeFixedAdvancePc) {
            address += program.readU16();
        } else {
            for (uint8_t operand = 0; operand < standardOpcodeLengths[opcode - 1]; operand++) {
                program.readUleb128();
            }
        }
    }
    return program.isValid();
}

} // namespace

SectionLineTables decodeLineTables(const DebugSections &sections, const std::string &sourceDir, std::string &outWarnings) {
    if (sections.debugLine.empty()) {
        return {};
    }
    auto compilationDirectories = decodeCompilationDirectories(sections, outWarnings);

    SectionLineTables tables;
    bool success = true;
    uint64_t programOffset = 0;
    while (programOffset < sections.debugLine.size()) {
        ByteReader reader(sections.debugLine, programOffset);
        auto unitLength = reader.readU32();
        if (false == reader.isValid() || unitLength == dwarf64UnitLengthEscape || unitLength > sections.debugLine.size() - reader.getOffset()) {
            success = false;
            break;
        }
        auto programEnd = reader.getOffset() + unitLength;
        auto compilationDirectory = compilationDirectories.find(programOffset);
        success &= decodeLineProgram(sections, programOffset, programEnd,
                                     compilationDirectory != compilationDirectories.end() ? compilationDirectory->second : std::string{},
                                     sourceDir, tables);
        programOffset = programEnd;
    }
    if (false == success) {
        outWarnings.append("Warning: unsupported or malformed .debug_line - source annotation may be incomplete.\n");
    }

    for (auto &[sectionName, rows] : tables) {
        std::ranges::stable_sort(rows, std::less{}, [](const LineTableRow &row) { return std::pair{row.address, false == row.endSequence}; });
    }
    return tables;
}

} // namespace NEO::Dwarf
