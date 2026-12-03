/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include <cstdint>

namespace NEO {

enum class GmmFormat : uint32_t {
    invalid = 0,
#define NEO_GMM_FORMAT(neoName, gmmName) neoName,
#include "shared/source/gmm_helper/gmm_formats.inl"
#undef NEO_GMM_FORMAT
};

} // namespace NEO
