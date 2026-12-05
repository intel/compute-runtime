/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/helpers/leo_properties_helper.h"

#include <mutex>
#include <vector>

namespace NEO {
namespace LEO {

class MapOperationsHandler {
  public:
    bool add(void *ptr, size_t ptrLength, cl_map_flags mapFlags, const MemObjSizeArray &size, const MemObjOffsetArray &offset, uint32_t mipLevel = 0);
    bool remove(void *mappedPtr, MapInfo &outMapInfo);
    bool find(void *mappedPtr, MapInfo &outMapInfo) const;
    size_t size() const;

  protected:
    bool isOverlapping(const MapInfo &inputMapInfo) const;
    std::vector<MapInfo> mappedPointers;
    mutable std::mutex mtx;
};

} // namespace LEO
} // namespace NEO
