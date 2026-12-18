/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/built_ins/registry/built_ins_registry.h"
#include "shared/source/device_binary_format/elf/elf.h"
#include "shared/source/helpers/basic_math.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

constexpr int maxRetryCount = 3;
constexpr size_t packBlockSize = 256;
constexpr int hexDigitsPerWord = 2 * sizeof(uint32_t);
constexpr size_t wordsPerLine = 8;
constexpr size_t chunksPerLine = 4;
constexpr size_t chunkIdsPerLine = 16;
constexpr auto retryDelay = std::chrono::milliseconds(20);

static void showUsage(std::string name) {
    std::cerr << "Usage " << name << "<option(s)> - ALL BUT -d, --device AND -p, --pack MUST BE SPECIFIED\n"
              << "Options :\n"
              << "\t -l, --list\t\tA file with one input file per line, each input file content will be parsed into a uint32_t array named after the file in a single .cpp file\n"
              << "\t -o, --output\t\t.Cpp output file name\n"
              << "\t -d, --device\t\tOPTIONAL - device ip version in format <major>_<minor>_<revision>\n"
              << "\t -p, --pack\t\tOPTIONAL - each list line is <device ip> <file>; all files are split into chunks and each distinct chunk is stored once in a single pack" << std::endl;
}

void writeWords(std::ostringstream &out, const uint8_t *data, size_t size) {
    std::vector<uint32_t> words(Math::divideAndRoundUp(size, sizeof(uint32_t)), 0);
    std::copy(data, data + size, reinterpret_cast<uint8_t *>(words.data()));
    for (size_t i = 0; i < words.size(); i++) {
        out << (i % wordsPerLine == 0 ? "\n    " : " ") << "0x" << std::hex << std::setw(hexDigitsPerWord) << std::setfill('0') << words[i] << std::dec << ",";
    }
}

std::string parseToCharArray(std::unique_ptr<uint8_t[]> &binary, size_t size, const std::string &builtinName, const std::string &deviceIp, bool isSpirV) {
    std::ostringstream out;

    std::string suffix = deviceIp.empty() ? "" : "_" + deviceIp;
    std::string sizeName = builtinName + "BinarySize" + suffix;
    std::string arrayName = builtinName + "Binary" + suffix;

    out << "size_t " << sizeName << " = " << size << ";\n";
    out << "uint32_t " << arrayName << "[" << Math::divideAndRoundUp(size, sizeof(uint32_t)) << "] = {";
    writeWords(out, binary.get(), size);
    out << "\n};" << std::endl;

    out << std::endl;
    out << "namespace NEO {" << std::endl;
    out << "static RegisterEmbeddedResource register" << builtinName;
    isSpirV ? out << "Ir" : out << "Bin";
    out << suffix << "(" << std::endl;
    out << "    \"";
    deviceIp != "" ? out << deviceIp << "_" << builtinName : out << builtinName;
    isSpirV ? out << ".builtin_kernel.spv\"," : out << ".builtin_kernel.bin\",";
    out << std::endl;
    out << "    (const char *)" << arrayName << "," << std::endl;
    out << "    " << sizeName << ");" << std::endl;
    out << "}" << std::endl;

    return out.str();
}

bool readInputFile(const std::string &fileName, std::unique_ptr<uint8_t[]> &memblock, size_t &size) {
    std::fstream inputFile;
    for (int retry = 0; retry < maxRetryCount; retry++) {
        inputFile.open(fileName.c_str(), std::ios::in | std::ios::binary | std::ios::ate);
        if (inputFile.is_open()) {
            size = static_cast<size_t>(inputFile.tellg());
            memblock = std::make_unique<uint8_t[]>(size);
            inputFile.clear();
            inputFile.seekg(0, std::ios::beg);
            inputFile.read(reinterpret_cast<char *>(memblock.get()), size);
            inputFile.close();
            return true;
        }

        std::cerr << "Cannot open input file: " << fileName << std::endl;
        std::this_thread::sleep_for(retryDelay);
    }
    std::cerr << "Failed to open file after retrying." << fileName << std::endl;
    return false;
}

bool parseInputFile(const std::string &fileName, const std::string &deviceIp, std::ostringstream &out) {
    std::unique_ptr<uint8_t[]> memblock;
    size_t size = 0;
    if (!readInputFile(fileName, memblock, size)) {
        return false;
    }
    std::filesystem::path path(fileName);
    bool isSpirV = path.extension() == ".spv";
    out << std::endl
        << parseToCharArray(memblock, size, path.stem().string(), deviceIp, isSpirV);
    return true;
}

std::vector<size_t> findRegionBoundaries(const uint8_t *data, size_t size) {
    using ElfHeader = NEO::Elf::ElfFileHeader<NEO::Elf::EI_CLASS_64>;
    using SectionHeader = NEO::Elf::ElfSectionHeader<NEO::Elf::EI_CLASS_64>;
    std::vector<size_t> boundaries{0, size};
    if (size < sizeof(ElfHeader) || memcmp(data, NEO::Elf::elfMagic, sizeof(NEO::Elf::elfMagic)) != 0 || data[sizeof(NEO::Elf::elfMagic)] != NEO::Elf::EI_CLASS_64) {
        return boundaries;
    }
    ElfHeader header;
    memcpy(&header, data, sizeof(header));
    if (header.shEntSize != sizeof(SectionHeader) || header.shOff > size || header.shNum > (size - header.shOff) / sizeof(SectionHeader)) {
        return boundaries;
    }
    boundaries.push_back(static_cast<size_t>(header.shOff));
    boundaries.push_back(static_cast<size_t>(header.shOff + header.shNum * sizeof(SectionHeader)));
    for (size_t i = 0; i < header.shNum; i++) {
        SectionHeader section;
        memcpy(&section, data + header.shOff + i * sizeof(SectionHeader), sizeof(section));
        if (section.type != NEO::Elf::SHT_NOBITS && section.offset <= size && section.size <= size - section.offset) {
            boundaries.push_back(static_cast<size_t>(section.offset));
            boundaries.push_back(static_cast<size_t>(section.offset + section.size));
        }
    }
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    return boundaries;
}

std::vector<std::pair<size_t, size_t>> splitIntoChunks(const uint8_t *data, size_t size) {
    const auto boundaries = findRegionBoundaries(data, size);
    std::vector<std::pair<size_t, size_t>> chunks;
    for (size_t region = 0; region + 1 < boundaries.size(); region++) {
        for (size_t start = boundaries[region]; start < boundaries[region + 1]; start += packBlockSize) {
            chunks.push_back({start, std::min(packBlockSize, boundaries[region + 1] - start)});
        }
    }
    return chunks;
}

bool writePack(const std::vector<std::string> &lines, std::ostringstream &out) {
    struct PackedBuiltin {
        std::string deviceIp;
        std::string name;
        std::string chunkIdsName;
        std::vector<uint32_t> chunkIds;
    };
    std::vector<uint8_t> pack;
    std::vector<NEO::EmbeddedChunk> chunkTable;
    std::map<std::string, uint32_t> chunkIdsByContent;
    std::vector<PackedBuiltin> builtins;
    std::set<std::string> groups;

    for (const auto &line : lines) {
        const auto separator = line.find(' ');
        if (separator == std::string::npos) {
            std::cerr << "Pack list line must be <device ip> <file>: " << line << std::endl;
            return false;
        }
        std::string fileName = line.substr(separator + 1);
        std::unique_ptr<uint8_t[]> memblock;
        size_t size = 0;
        if (!readInputFile(fileName, memblock, size)) {
            return false;
        }
        if (size == 0) {
            std::cerr << "Empty input file: " << fileName << std::endl;
            return false;
        }
        const std::string deviceIp = line.substr(0, separator);
        groups.insert(deviceIp);
        const std::string name = std::filesystem::path(fileName).stem().string();
        PackedBuiltin builtin{deviceIp, name, name + "Chunks_" + deviceIp, {}};
        for (auto [offset, length] : splitIntoChunks(memblock.get(), size)) {
            std::string content(reinterpret_cast<const char *>(memblock.get() + offset), length);
            auto chunk = chunkIdsByContent.find(content);
            if (chunk == chunkIdsByContent.end()) {
                chunkTable.push_back({static_cast<uint32_t>(pack.size()), static_cast<uint32_t>(length)});
                pack.insert(pack.end(), content.begin(), content.end());
                chunk = chunkIdsByContent.emplace(std::move(content), static_cast<uint32_t>(chunkTable.size() - 1)).first;
            }
            builtin.chunkIds.push_back(chunk->second);
        }
        builtins.push_back(std::move(builtin));
    }

    out << "\n// groups:";
    for (const auto &group : groups) {
        out << " " << group;
    }
    out << "\n";
    out << "\nstatic const uint32_t builtinsPack[" << Math::divideAndRoundUp(pack.size(), sizeof(uint32_t)) << "] = {";
    writeWords(out, pack.data(), pack.size());
    out << "\n};\n";
    out << "\nstatic const NEO::EmbeddedChunk builtinsPackChunks[" << chunkTable.size() << "] = {";
    for (size_t i = 0; i < chunkTable.size(); i++) {
        out << (i % chunksPerLine == 0 ? "\n    " : " ") << "{" << chunkTable[i].offset << ", " << chunkTable[i].size << "},";
    }
    out << "\n};\n";
    const bool narrowChunkIds = chunkTable.size() <= std::numeric_limits<uint16_t>::max() + size_t{1};
    for (const auto &builtin : builtins) {
        out << "\nstatic const " << (narrowChunkIds ? "uint16_t " : "uint32_t ") << builtin.chunkIdsName << "[" << builtin.chunkIds.size() << "] = {";
        for (size_t i = 0; i < builtin.chunkIds.size(); i++) {
            out << (i % chunkIdsPerLine == 0 ? "\n    " : " ") << builtin.chunkIds[i] << ",";
        }
        out << "\n};\n";
    }
    out << "\nnamespace NEO {\n";
    for (const auto &builtin : builtins) {
        out << "static RegisterEmbeddedResource register" << builtin.name << "Bin_" << builtin.deviceIp << "(\n"
            << "    \"" << builtin.deviceIp << "_" << builtin.name << ".builtin_kernel.bin\",\n"
            << "    reinterpret_cast<const char *>(builtinsPack),\n"
            << "    builtinsPackChunks, " << builtin.chunkIdsName << ", " << builtin.chunkIds.size() << ");\n";
    }
    out << "}\n";
    return true;
}

bool parseListFile(const std::string &listFileName, std::vector<std::string> &fileNames) {
    std::ifstream listFile(listFileName);
    if (!listFile.is_open()) {
        std::cerr << "Cannot open list file: " << listFileName << std::endl;
        return false;
    }
    std::string line;
    while (std::getline(listFile, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            fileNames.push_back(line);
        }
    }
    return true;
}

int main(int argc, char *argv[]) {
    std::string listFileName;
    std::string cppOutputName;
    std::string deviceIp = "";
    bool packMode = false;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if ((arg == "-p") || (arg == "--pack")) {
            packMode = true;
            continue;
        }
        if (i + 1 == argc) {
            showUsage(argv[0]);
            return 1;
        }
        if ((arg == "-l") || (arg == "--list")) {
            listFileName = argv[++i];
        } else if ((arg == "-o") || (arg == "--output")) {
            cppOutputName = argv[++i];
        } else if ((arg == "-d") || (arg == "--device")) {
            deviceIp = argv[++i];
        } else {
            showUsage(argv[0]);
            return 1;
        }
    }
    if (listFileName.empty() || cppOutputName.empty()) {
        std::cerr << "Both: listFileName and cppOutputName must be specified!" << std::endl;
        showUsage(argv[0]);
        return 1;
    }

    std::vector<std::string> fileNames;
    if (!parseListFile(listFileName, fileNames)) {
        return 1;
    }

    std::ostringstream out;
    out << "#include \"shared/source/built_ins/registry/built_ins_registry.h\"\n\n";
    out << "#include <cstddef>\n";
    out << "#include <cstdint>\n";
    if (packMode) {
        if (!writePack(fileNames, out)) {
            return 1;
        }
    } else {
        for (const auto &fileName : fileNames) {
            if (!parseInputFile(fileName, deviceIp, out)) {
                return 1;
            }
        }
    }

    std::string cpp = out.str();
    std::fstream(cppOutputName.c_str(), std::ios::out | std::ios::binary).write(cpp.c_str(), cpp.size());
    return 0;
}
