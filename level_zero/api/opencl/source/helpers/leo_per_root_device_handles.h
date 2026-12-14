/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <level_zero/ze_api.h>

#include <cstdint>
#include <map>

namespace NEO {
namespace LEO {

template <typename HandleT, typename RangeT, typename RootDeviceIndexFuncT, typename CreateFuncT, typename DestroyFuncT>
ze_result_t createPerRootDevice(RangeT &&items, RootDeviceIndexFuncT &&rootDeviceIndexOf, CreateFuncT &&create, DestroyFuncT &&destroy,
                                std::map<uint32_t, HandleT> &handles) {
    for (const auto &item : items) {
        const uint32_t rootDeviceIndex = rootDeviceIndexOf(item);
        if (handles.contains(rootDeviceIndex)) {
            continue;
        }
        HandleT handle{};
        const ze_result_t result = create(item, handle);
        if (result != ZE_RESULT_SUCCESS) [[unlikely]] {
            for (auto &[index, createdHandle] : handles) {
                destroy(createdHandle);
            }
            handles.clear();
            return result;
        }
        handles[rootDeviceIndex] = handle;
    }
    return ZE_RESULT_SUCCESS;
}

} // namespace LEO
} // namespace NEO
