/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstddef>
#include <ranges>
#include <span>

template <typename DataType, typename AnyT>
std::span<DataType> reinterpretSpan(AnyT *any, size_t anyCount) {
    static_assert((sizeof(AnyT) % sizeof(DataType)) == 0, "Unhandled type conversion");
    static_assert((alignof(AnyT) % alignof(DataType)) == 0, "Unhandled type alignment");
    return std::span<DataType>(reinterpret_cast<DataType *>(any), (anyCount * sizeof(AnyT)) / sizeof(DataType));
}

template <typename DataType, std::ranges::contiguous_range RangeT>
    requires std::ranges::borrowed_range<RangeT>
std::span<DataType> reinterpretSpan(RangeT &&range) {
    return reinterpretSpan<DataType>(std::ranges::data(range), std::ranges::size(range));
}
