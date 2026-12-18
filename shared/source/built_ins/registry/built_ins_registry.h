/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace NEO {

struct EmbeddedChunk {
    uint32_t offset;
    uint32_t size;
};

// links itself into a static list, so the node, its name and its resource must live as long as the module
struct RegisterEmbeddedResource {
    RegisterEmbeddedResource(const char *name, const char *resource, size_t resourceLength);
    RegisterEmbeddedResource(const char *name, const char *pack,
                             const EmbeddedChunk *chunkTable, const uint16_t *chunkIds, size_t chunkCount);
    RegisterEmbeddedResource(const char *name, const char *pack,
                             const EmbeddedChunk *chunkTable, const uint32_t *wideChunkIds, size_t chunkCount);

    RegisterEmbeddedResource(const RegisterEmbeddedResource &) = delete;
    RegisterEmbeddedResource &operator=(const RegisterEmbeddedResource &) = delete;

    static const RegisterEmbeddedResource *find(std::string_view name);

    std::string_view name;
    const char *resource;
    size_t resourceLength;
    const EmbeddedChunk *chunkTable = nullptr;
    const uint16_t *chunkIds = nullptr;
    const uint32_t *wideChunkIds = nullptr;
    size_t chunkCount = 0;
    RegisterEmbeddedResource *next = nullptr;
};

} // namespace NEO
