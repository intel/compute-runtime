/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_resource_usage_helper.h"

#include "shared/source/gmm_helper/gmm_resource_usage_type.h"

namespace NEO {

GMM_RESOURCE_USAGE_TYPE_ENUM toGmmResourceUsage(GmmResourceUsageType usage) {
    switch (usage) {
#define NEO_GMM_RESOURCE_USAGE(neoName, gmmUsage) \
    case GmmResourceUsageType::neoName:           \
        return gmmUsage;
#include "gmm_resource_usages.inl"
#undef NEO_GMM_RESOURCE_USAGE
    default:
        return GMM_RESOURCE_USAGE_UNKNOWN;
    }
}

GmmResourceUsageType fromGmmResourceUsage(GMM_RESOURCE_USAGE_TYPE_ENUM usage) {
    switch (usage) {
#define NEO_GMM_RESOURCE_USAGE(neoName, gmmUsage) \
    case gmmUsage:                                \
        return GmmResourceUsageType::neoName;
#include "gmm_resource_usages.inl"
#undef NEO_GMM_RESOURCE_USAGE
    default:
        return GmmResourceUsageType::unknown;
    }
}

} // namespace NEO
