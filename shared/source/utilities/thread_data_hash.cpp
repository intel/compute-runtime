/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/utilities/thread_data_hash.h"

#include <array>
#include <bit>
#include <cstring>

namespace NEO {

namespace ThreadDataHash {

namespace {
constexpr uint64_t laneMultiplier = 0x9383e8dcd9661a51ull;
constexpr uint64_t finalMultiplier1 = 0xc964fb0708bae0b7ull;
constexpr uint64_t finalMultiplier2 = 0xa889d7a67257d17dull;
constexpr std::array<uint64_t, 4> laneSeeds = {0x47678753448be04full, 0xe99fd26049a89e37ull, 0x6a09e667f3bcc909ull, 0xbb67ae8584caa73bull};
constexpr size_t laneCount = laneSeeds.size();
constexpr size_t blockSize = laneCount * sizeof(uint64_t);
constexpr int laneRotation = 29;
constexpr int mergeRotation = 31;

inline uint64_t loadWord(const uint8_t *data) {
    uint64_t word = 0u;
    std::memcpy(&word, data, sizeof(word));
    return word;
}

inline uint64_t mixWord(uint64_t accumulator, uint64_t word) {
    return std::rotl((accumulator ^ word) * laneMultiplier, laneRotation);
}

inline uint64_t finalize(uint64_t value) {
    value ^= value >> 32;
    value *= finalMultiplier1;
    value ^= value >> 29;
    value *= finalMultiplier2;
    value ^= value >> 32;
    return value;
}

uint64_t hashWords(std::span<const uint8_t> data, uint64_t seed) {
    std::array<uint64_t, laneCount> lanes{};
    for (size_t lane = 0; lane < laneCount; lane++) {
        lanes[lane] = laneSeeds[lane] ^ seed;
    }

    const uint8_t *current = data.data();
    size_t remaining = data.size();
    for (; remaining >= blockSize; remaining -= blockSize, current += blockSize) {
        for (size_t lane = 0; lane < laneCount; lane++) {
            lanes[lane] = mixWord(lanes[lane], loadWord(current + lane * sizeof(uint64_t)));
        }
    }
    for (size_t lane = 0; remaining >= sizeof(uint64_t); remaining -= sizeof(uint64_t), current += sizeof(uint64_t), lane++) {
        lanes[lane] = mixWord(lanes[lane], loadWord(current));
    }
    if (remaining > 0) {
        uint64_t tail = 0u;
        std::memcpy(&tail, current, remaining);
        lanes[laneCount - 1] = mixWord(lanes[laneCount - 1], tail);
    }

    uint64_t hash = static_cast<uint64_t>(data.size()) * laneMultiplier;
    for (const auto lane : lanes) {
        hash = std::rotl((hash ^ finalize(lane)) * laneMultiplier, mergeRotation);
    }
    return finalize(hash);
}
} // namespace

uint64_t computeThreadDataHash(std::span<const uint8_t> crossThreadData, std::span<const uint8_t> perThreadData) {
    const uint64_t crossThreadHash = hashWords(crossThreadData, 0u);
    if (perThreadData.empty()) {
        return crossThreadHash;
    }
    return hashWords(perThreadData, crossThreadHash);
}

} // namespace ThreadDataHash

} // namespace NEO
