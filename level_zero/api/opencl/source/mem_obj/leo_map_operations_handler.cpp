/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/mem_obj/leo_map_operations_handler.h"

#include "shared/source/helpers/ptr_math.h"

#include <algorithm>

namespace NEO {
namespace LEO {

bool MapOperationsHandler::add(void *ptr, size_t ptrLength, cl_map_flags mapFlags, const MemObjSizeArray &size, const MemObjOffsetArray &offset, uint32_t mipLevel) {
    std::lock_guard<std::mutex> lock(this->mtx);
    MapInfo mapInfo(ptr, ptrLength, size, offset, mipLevel);
    mapInfo.readOnly = (mapFlags == CL_MAP_READ);

    if (this->isOverlapping(mapInfo)) {
        return false;
    }

    this->mappedPointers.push_back(mapInfo);
    return true;
}

bool MapOperationsHandler::isOverlapping(const MapInfo &inputMapInfo) const {
    if (inputMapInfo.readOnly) {
        return false;
    }
    const auto inputStartPtr = inputMapInfo.ptr;
    const auto inputEndPtr = ptrOffset(inputStartPtr, inputMapInfo.ptrLength);

    // Both ranges are half open, so touching endpoints are adjacent, not overlapping
    return std::ranges::any_of(this->mappedPointers, [inputStartPtr, inputEndPtr](const MapInfo &mapInfo) {
        return inputStartPtr < ptrOffset(mapInfo.ptr, mapInfo.ptrLength) && inputEndPtr > mapInfo.ptr;
    });
}

bool MapOperationsHandler::find(void *mappedPtr, MapInfo &outMapInfo) const {
    std::lock_guard<std::mutex> lock(this->mtx);

    const auto it = std::ranges::find(this->mappedPointers, mappedPtr, &MapInfo::ptr);
    if (it == this->mappedPointers.end()) {
        return false;
    }
    outMapInfo = *it;
    return true;
}

size_t MapOperationsHandler::size() const {
    std::lock_guard<std::mutex> lock(this->mtx);
    return this->mappedPointers.size();
}

bool MapOperationsHandler::remove(void *mappedPtr, MapInfo &outMapInfo) {
    std::lock_guard<std::mutex> lock(this->mtx);

    const auto it = std::ranges::find(this->mappedPointers, mappedPtr, &MapInfo::ptr);
    if (it == this->mappedPointers.end()) {
        return false;
    }
    outMapInfo = *it;
    *it = this->mappedPointers.back();
    this->mappedPointers.pop_back();
    return true;
}

} // namespace LEO
} // namespace NEO
