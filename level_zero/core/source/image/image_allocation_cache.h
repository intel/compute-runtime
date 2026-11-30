/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/allocation_reuse_cache.h"

#include "level_zero/core/source/image/image_allocation_cache_types.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

namespace NEO {
class Device;
class GraphicsAllocation;
class UnifiedMemoryReuseCleaner;
struct UsmReuseInfo;
} // namespace NEO

namespace L0 {

class ImageAllocationCache : public NEO::AllocationReuseCache {
  public:
    struct CachedAllocation {
        ImageAllocationCacheKey key;
        NEO::ImageInfo imgInfo;
        NEO::GraphicsAllocation *allocation;
        std::chrono::high_resolution_clock::time_point saveTime;
        ImageBindlessState bindlessState;
    };

    static std::unique_ptr<ImageAllocationCache> create(NEO::Device &device);

    ImageAllocationCache(NEO::Device &device, NEO::UnifiedMemoryReuseCleaner *reuseCleaner);
    ~ImageAllocationCache() override;

    bool insert(const ImageAllocationCacheKey &key, const NEO::ImageInfo &imgInfo, NEO::GraphicsAllocation *allocation);
    bool insert(const ImageAllocationCacheKey &key, const NEO::ImageInfo &imgInfo, NEO::GraphicsAllocation *allocation, ImageBindlessState &bindlessState);
    NEO::GraphicsAllocation *get(const ImageAllocationCacheKey &key, NEO::ImageInfo &imgInfo);
    NEO::GraphicsAllocation *get(const ImageAllocationCacheKey &key, NEO::ImageInfo &imgInfo, ImageBindlessState &bindlessState);
    void releaseBindlessState(NEO::GraphicsAllocation &allocation, ImageBindlessState &bindlessState);
    void trim();
    void cleanup();

    bool isEmpty() override { return this->empty; }
    void trimOldAllocsUnderMemoryPressure(std::chrono::high_resolution_clock::time_point trimTimePoint) override;
    void trimOldAllocs(std::chrono::high_resolution_clock::time_point trimTimePoint, bool trimAll) override;
    NEO::MemoryManager *getMemoryManager() const override { return this->memoryManager; }

  protected:
    void freeCachedAllocation(CachedAllocation &cachedAllocation);

    std::vector<CachedAllocation> allocations;
    std::mutex mtx;
    NEO::MemoryManager *memoryManager = nullptr;
    NEO::UsmReuseInfo &usmReuseInfo;
    NEO::UnifiedMemoryReuseCleaner *reuseCleaner = nullptr;
    NEO::Device &device;
    std::atomic_bool empty = true;
    bool acceptsAllocations = true;
};

} // namespace L0
