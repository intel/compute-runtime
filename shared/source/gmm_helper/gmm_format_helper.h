/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/gmm_helper/gmm_lib.h"

#include <cstdint>

namespace NEO {

enum class GmmFormat : uint32_t;

GMM_RESOURCE_FORMAT toGmmResourceFormat(GmmFormat format);

} // namespace NEO
