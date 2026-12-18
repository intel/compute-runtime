/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/built_ins/registry/built_ins_registry.h"

#include <type_traits>

namespace NEO {

static_assert(std::is_trivially_destructible_v<RegisterEmbeddedResource>);

namespace {
constinit RegisterEmbeddedResource *firstEmbeddedResource = nullptr;
constinit RegisterEmbeddedResource *lastEmbeddedResource = nullptr;
} // namespace

RegisterEmbeddedResource::RegisterEmbeddedResource(const char *name, const char *resource, size_t resourceLength)
    : name(name), resource(resource), resourceLength(resourceLength) {
    if (lastEmbeddedResource == nullptr) {
        firstEmbeddedResource = this;
    } else {
        lastEmbeddedResource->next = this;
    }
    lastEmbeddedResource = this;
}

RegisterEmbeddedResource::RegisterEmbeddedResource(const char *name, const char *pack,
                                                   const EmbeddedChunk *chunkTable, const uint16_t *chunkIds, size_t chunkCount)
    : RegisterEmbeddedResource(name, pack, 0) {
    this->chunkTable = chunkTable;
    this->chunkIds = chunkIds;
    this->chunkCount = chunkCount;
}

RegisterEmbeddedResource::RegisterEmbeddedResource(const char *name, const char *pack,
                                                   const EmbeddedChunk *chunkTable, const uint32_t *wideChunkIds, size_t chunkCount)
    : RegisterEmbeddedResource(name, pack, 0) {
    this->chunkTable = chunkTable;
    this->wideChunkIds = wideChunkIds;
    this->chunkCount = chunkCount;
}

const RegisterEmbeddedResource *RegisterEmbeddedResource::find(std::string_view name) {
    for (auto *embeddedResource = firstEmbeddedResource; embeddedResource != nullptr; embeddedResource = embeddedResource->next) {
        if (embeddedResource->name == name) {
            return embeddedResource;
        }
    }
    return nullptr;
}

} // namespace NEO
