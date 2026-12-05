/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/memory_manager/engine_completion_snapshot.h"
#include "shared/source/utilities/buffer_pool_allocator.h"
#include "shared/source/utilities/pool_allocator_traits.h"
#include "shared/source/utilities/stackvec.h"

#include <memory>
#include <mutex>
#include <vector>

namespace NEO {

class Device;
class GraphicsAllocation;
class ProductHelper;
class SharedPoolAllocation;

struct DeferredChunk {
    GraphicsAllocation *parent = nullptr;
    GraphicsAllocation *view = nullptr;
    size_t offset = 0;
    size_t size = 0;
    EngineCompletionSnapshot snapshot;
};

template <PoolTraits Traits>
class GenericPool;

template <PoolTraits Traits>
class GenericPoolAllocator : public AbstractBuffersAllocator<GenericPool<Traits>, GraphicsAllocation> {
  public:
    explicit GenericPoolAllocator(Device *device);
    ~GenericPoolAllocator();

    [[nodiscard]] SharedPoolAllocation *allocate(size_t size);
    void free(SharedPoolAllocation *allocation);

    size_t getDefaultPoolSize() const { return Traits::defaultPoolSize; }

  private:
    SharedPoolAllocation *allocateFromPools(size_t size);
    size_t alignToPoolSize(size_t size) const;

    Device *device = nullptr;
    std::mutex allocatorMtx;
};

template <PoolTraits Traits>
class GenericViewPool;

template <PoolTraits Traits>
class GenericViewPoolAllocator : public AbstractBuffersAllocator<GenericViewPool<Traits>, GraphicsAllocation> {
  public:
    explicit GenericViewPoolAllocator(Device *device);
    ~GenericViewPoolAllocator();

    [[nodiscard]] GraphicsAllocation *allocate(size_t size);
    void free(GraphicsAllocation *allocation);
    void free(GraphicsAllocation *allocation, const EngineCompletionSnapshot &snapshot);

    void processDeferredFrees();
    void releasePools();

    size_t getDefaultPoolSize() const {
        if constexpr (requires { Traits::getDefaultPoolSize(); }) {
            return Traits::getDefaultPoolSize();
        }
        return Traits::defaultPoolSize;
    }

    static bool isEnabled(const ProductHelper &productHelper) {
        if constexpr (requires { Traits::isEnabled(productHelper); }) {
            return Traits::isEnabled(productHelper);
        }
        return true;
    }

  protected:
    GraphicsAllocation *allocateFromPools(size_t size);
    size_t alignToPoolSize(size_t size) const;

    void processDeferredFreesUnlocked();
    void detachViewFromDevice(GraphicsAllocation &view);
    void returnChunkToPool(const DeferredChunk &chunk);

    Device *device = nullptr;
    std::mutex allocatorMtx;
    std::vector<DeferredChunk> deferredChunks;
};

} // namespace NEO
