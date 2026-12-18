/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "mock_gmm_client_context.h"

#include "shared/source/gmm_helper/gmm_resource_usage_type.h"

namespace NEO {

MEMORY_OBJECT_CONTROL_STATE MockGmmClientContextBase::cachePolicyGetMemoryObject(GMM_RESOURCE_INFO &gmmResourceInfo, GmmResourceUsageType usage) {
    passedResourceInfoForGetMemoryObjectQuery = &gmmResourceInfo;
    passedUsageTypeForGetMemoryObjectQuery = usage;

    MEMORY_OBJECT_CONTROL_STATE retVal = {};
    memset(&retVal, 0, sizeof(MEMORY_OBJECT_CONTROL_STATE));
    switch (usage) {
    case GmmResourceUsageType::oclBuffer:
        retVal.DwordValue = 16u;
        break;
    case GmmResourceUsageType::oclBufferConst:
        retVal.DwordValue = 8u;
        break;
    case GmmResourceUsageType::oclBufferCachelineMisaligned:
        retVal.DwordValue = 6u;
        break;
    case GmmResourceUsageType::oclStateHeapBuffer:
        retVal.DwordValue = 2u;
        break;
    default:
        retVal.DwordValue = 4u;
        break;
    }
    return retVal;
}

uint32_t MockGmmClientContextBase::cachePolicyGetPATIndex(GMM_RESOURCE_INFO &gmmResourceInfo, GmmResourceUsageType usage, bool compressed, bool cpuCacheable) {
    getPatIndexQueryCalled++;
    passedResourceInfoForGetPatIndexQuery = &gmmResourceInfo;
    passedCompressedSettingForGetPatIndexQuery = compressed;
    passedCpuCacheableSettingForGetPatIndexQuery = cpuCacheable;
    passedUsageTypeForGetPatIndexQuery = usage;

    if (returnErrorOnPatIndexQuery) {
        return MockPatIndex::error;
    }

    if (usage == GmmResourceUsageType::oclBufferCachelineMisaligned ||
        usage == GmmResourceUsageType::surfaceUncached) {
        return MockPatIndex::uncached;
    }

    if (usage == GmmResourceUsageType::hwContext ||
        usage == GmmResourceUsageType::fineGrainedCoherent) {
        return MockPatIndex::twoWayCoherent;
    }

    return MockPatIndex::cached;
}

} // namespace NEO
