/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/utilities/thread_data_hash.h"

#include "shared/source/utilities/span_helper.h"

#include <string_view>
namespace NEO {

namespace ThreadDataHash {

uint64_t computeThreadDataHash(std::span<const uint8_t> crossThreadData, std::span<const uint8_t> perThreadData) {
    std::hash<std::string_view> hasher;
    uint64_t hash = hasher(asText(crossThreadData));
    if (perThreadData.size() == 0) {
        return hash;
    }
    const uint64_t perThreadHash = hasher(asText(perThreadData));
    hash ^= perThreadHash + 0x9e3779b9u + (hash << 6) + (hash >> 2);
    return hash;
}

} // namespace ThreadDataHash

} // namespace NEO
