/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/device_binary_format/ar/ar.h"
#include "shared/source/utilities/arrayref.h"
#include "shared/source/utilities/const_stringref.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace NEO {
namespace Ar {

struct ArEncoder {
    ArEncoder(bool padTo8Bytes = false) : padTo8Bytes(padTo8Bytes) {}
    ArFileEntryHeader *appendFileEntry(const ConstStringRef fileName, const std::span<const uint8_t> fileData);
    std::vector<uint8_t> encode() const;

  protected:
    std::vector<uint8_t> fileEntries;
    std::string longFileNames;
    bool padTo8Bytes = false;
    uint32_t paddingEntry = 0U;
};

} // namespace Ar

} // namespace NEO
