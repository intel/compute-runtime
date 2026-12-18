/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/device_binary_format/elf/elf.h"

#include <cstddef>
#include <cstring>
#include <fstream>

using namespace NEO::Elf;

struct TestElf {
    ElfFileHeader<EI_CLASS_64> header;
    char data[32]{};
    ElfSectionHeader<EI_CLASS_64> sections[3];
};

TestElf makeElf(size_t offset) {
    TestElf elf{};
    elf.header.type = ET_REL;
    elf.header.shOff = offsetof(TestElf, sections);
    elf.header.shNum = 3;
    auto &bss = elf.sections[1];
    bss.type = SHT_NOBITS;
    bss.offset = offsetof(TestElf, data);
    bss.size = 4;
    auto &shared = elf.sections[2];
    shared.type = SHT_PROGBITS;
    shared.offset = offsetof(TestElf, data) + offset;
    constexpr char payload[] = "section";
    shared.size = sizeof(payload) - 1;
    std::memcpy(elf.data + offset, payload, sizeof(payload) - 1);

    return elf;
}

int main() {
    bool success = true;
    auto writeElf = [&success](const char *path, const auto &elf) {
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char *>(&elf), sizeof(elf));
        file.close();
        success = success && file.good();
    };

    const auto first = makeElf(8);
    writeElf("firstElf.elf", first);
    writeElf("secondElf.elf", makeElf(16));
    writeElf("shortHeader.elf", first.header.identity);

    auto invalid = first;
    invalid.header.identity.magic[0] = 0;
    writeElf("badMagic.elf", invalid);
    invalid = first;
    invalid.header.identity.eClass = EI_CLASS_32;
    writeElf("wrongClass.elf", invalid);
    invalid = first;
    invalid.header.shEntSize--;
    writeElf("badEntrySize.elf", invalid);
    invalid = first;
    invalid.header.shOff = sizeof(first) + 1;
    writeElf("badTableOffset.elf", invalid);
    invalid = first;
    invalid.header.shNum++;
    writeElf("badSectionCount.elf", invalid);

    invalid = first;
    auto &section = invalid.sections[1];
    section.type = SHT_PROGBITS;
    section.offset = sizeof(first) + 1;
    writeElf("badSectionOffset.elf", invalid);
    section.offset = offsetof(TestElf, data);
    section.size = sizeof(first) - section.offset + 1;
    writeElf("badSectionSize.elf", invalid);
    return success ? 0 : 1;
}
