/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstdint>

namespace NEO {

enum class EngineGroupType : uint32_t {
    compute = 0,
    renderCompute,
    copy,
    linkedCopy,
    cooperativeCompute,
    maxEngineGroups
};

inline constexpr uint32_t engineGroupCount = static_cast<uint32_t>(EngineGroupType::maxEngineGroups);

struct EngineHelper {
    static bool isCopyOnlyEngineType(EngineGroupType type) {
        return (EngineGroupType::copy == type || EngineGroupType::linkedCopy == type);
    }
};

} // namespace NEO
