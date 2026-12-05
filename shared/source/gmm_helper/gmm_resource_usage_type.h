/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include <cstdint>

namespace NEO {

enum class GmmResourceUsageType : uint32_t {
    unknown = 0,
#define NEO_GMM_RESOURCE_USAGE(neoName, gmmUsage) neoName,
#include "gmm_resource_usages.inl"
#undef NEO_GMM_RESOURCE_USAGE
};

} // namespace NEO
