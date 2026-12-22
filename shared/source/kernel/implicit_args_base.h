/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/aligned_memory.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace NEO {

struct alignas(1) ImplicitArgsHeader {
    uint8_t structSize;
    uint8_t structVersion;
};

struct alignas(32) ImplicitArgsV0 {
    ImplicitArgsHeader header;
    uint8_t numWorkDim;
    uint8_t simdWidth;
    uint32_t localSizeX;
    uint32_t localSizeY;
    uint32_t localSizeZ;
    uint64_t globalSizeX;
    uint64_t globalSizeY;
    uint64_t globalSizeZ;
    uint64_t printfBufferPtr;
    uint64_t globalOffsetX;
    uint64_t globalOffsetY;
    uint64_t globalOffsetZ;
    uint64_t localIdTablePtr;
    uint32_t groupCountX;
    uint32_t groupCountY;
    uint32_t groupCountZ;
    uint32_t padding0;
    uint64_t rtGlobalBufferPtr;
    uint64_t assertBufferPtr;
    uint8_t reserved[16];

    static constexpr uint8_t getSize() { return static_cast<uint8_t>((offsetof(ImplicitArgsV0, reserved))); }
    static constexpr uint8_t getAlignedSize() {
        return static_cast<uint8_t>(alignUp(sizeof(ImplicitArgsV0), 64));
    }

    static constexpr const char *getStructAsString() {
        return "struct ImplicitArgsV0:\n"
               "uint8_t structSize;\n"
               "uint8_t structVersion;\n"
               "uint8_t numWorkDim;\n"
               "uint8_t simdWidth;\n"
               "uint32_t localSizeX;\n"
               "uint32_t localSizeY;\n"
               "uint32_t localSizeZ;\n"
               "uint64_t globalSizeX;\n"
               "uint64_t globalSizeY;\n"
               "uint64_t globalSizeZ;\n"
               "uint64_t printfBufferPtr;\n"
               "uint64_t globalOffsetX;\n"
               "uint64_t globalOffsetY;\n"
               "uint64_t globalOffsetZ;\n"
               "uint64_t localIdTablePtr;\n"
               "uint32_t groupCountX;\n"
               "uint32_t groupCountY;\n"
               "uint32_t groupCountZ;\n"
               "uint32_t padding0;\n"
               "uint64_t rtGlobalBufferPtr;\n"
               "uint64_t assertBufferPtr;\n"
               "uint8_t reserved[16];\n";
    }
};

static_assert(ImplicitArgsV0::getSize() == (28 * sizeof(uint32_t)));

struct alignas(32) ImplicitArgsV1 {
    ImplicitArgsHeader header;
    uint8_t numWorkDim;
    uint8_t simdWidth;
    uint32_t localSizeX;
    uint32_t localSizeY;
    uint32_t localSizeZ;
    uint64_t globalSizeX;
    uint64_t globalSizeY;
    uint64_t globalSizeZ;
    uint64_t printfBufferPtr;
    uint64_t globalOffsetX;
    uint64_t globalOffsetY;
    uint64_t globalOffsetZ;
    uint64_t localIdTablePtr;
    uint32_t groupCountX;
    uint32_t groupCountY;
    uint32_t groupCountZ;
    uint32_t padding0;
    uint64_t rtGlobalBufferPtr;
    uint64_t assertBufferPtr;
    uint64_t scratchPtr;
    uint64_t syncBufferPtr;
    uint32_t enqueuedLocalSizeX;
    uint32_t enqueuedLocalSizeY;
    uint32_t enqueuedLocalSizeZ;
    uint32_t padding1;
    uint64_t programmaticCounterAddress;
    uint64_t programmaticCounterValue;

    static constexpr uint8_t getSize() { return static_cast<uint8_t>((offsetof(ImplicitArgsV1, programmaticCounterValue) + sizeof(ImplicitArgsV1::programmaticCounterValue))); }
    static constexpr uint8_t getAlignedSize() {
        return static_cast<uint8_t>(alignUp(sizeof(ImplicitArgsV1), 64));
    }

    static constexpr const char *getStructAsString() {
        return "struct ImplicitArgsV1:\n"
               "uint8_t structSize;\n"
               "uint8_t structVersion;\n"
               "uint8_t numWorkDim;\n"
               "uint8_t simdWidth;\n"
               "uint32_t localSizeX;\n"
               "uint32_t localSizeY;\n"
               "uint32_t localSizeZ;\n"
               "uint64_t globalSizeX;\n"
               "uint64_t globalSizeY;\n"
               "uint64_t globalSizeZ;\n"
               "uint64_t printfBufferPtr;\n"
               "uint64_t globalOffsetX;\n"
               "uint64_t globalOffsetY;\n"
               "uint64_t globalOffsetZ;\n"
               "uint64_t localIdTablePtr;\n"
               "uint32_t groupCountX;\n"
               "uint32_t groupCountY;\n"
               "uint32_t groupCountZ;\n"
               "uint32_t padding0;\n"
               "uint64_t rtGlobalBufferPtr;\n"
               "uint64_t assertBufferPtr;\n"
               "uint64_t scratchPtr;\n"
               "uint64_t syncBufferPtr;\n"
               "uint32_t enqueuedLocalSizeX;\n"
               "uint32_t enqueuedLocalSizeY;\n"
               "uint32_t enqueuedLocalSizeZ;\n"
               "uint32_t padding1;\n"
               "uint64_t programmaticCounterAddress;\n"
               "uint64_t programmaticCounterValue;\n";
    }
};

static_assert(ImplicitArgsV1::getSize() == (40 * sizeof(uint32_t)));
static_assert(offsetof(ImplicitArgsV1, programmaticCounterAddress) == 144);
static_assert(offsetof(ImplicitArgsV1, programmaticCounterValue) == 152);
static_assert(ImplicitArgsV1::getAlignedSize() == 192);

} // namespace NEO
