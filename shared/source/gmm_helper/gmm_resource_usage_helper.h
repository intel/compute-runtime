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

enum class GmmResourceUsageType : uint32_t;

GMM_RESOURCE_USAGE_TYPE_ENUM toGmmResourceUsage(GmmResourceUsageType usage);
GmmResourceUsageType fromGmmResourceUsage(GMM_RESOURCE_USAGE_TYPE_ENUM usage);

} // namespace NEO
