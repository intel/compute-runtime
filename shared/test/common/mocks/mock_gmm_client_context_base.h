/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"

#include <atomic>
#include <optional>

namespace NEO {
class MockGmmClientContextBase : public GmmClientContext {
  public:
    struct MockPatIndex {
        static constexpr uint32_t uncached = 1;
        static constexpr uint32_t cached = 2;
        static constexpr uint32_t twoWayCoherent = 3;
        static constexpr uint32_t error = GMM_PAT_ERROR;
    };
    void initialize(const RootDeviceEnvironment &rootDeviceEnvironment) override;
    MEMORY_OBJECT_CONTROL_STATE cachePolicyGetMemoryObject(GMM_RESOURCE_INFO &gmmResourceInfo, GmmResourceUsageType usage) override;
    uint32_t cachePolicyGetPATIndex(GMM_RESOURCE_INFO &gmmResourceInfo, GmmResourceUsageType usage, bool compressed, bool cpuCacheable) override;
    GMM_RESOURCE_INFO *createResInfoObject(GMM_RESCREATE_PARAMS *pCreateParams) override;
    GMM_RESOURCE_INFO *createResInfoObject(const GmmResourceCreateDesc &resourceDesc) override;
    GMM_RESOURCE_INFO *copyResInfoObject(GMM_RESOURCE_INFO *pSrcRes) override;
    void destroyResInfoObject(GMM_RESOURCE_INFO *pResInfo) override;
    long deallocate2(DeallocateGmm *deallocateGmm) override;
    uint8_t getSurfaceStateCompressionFormat(GmmFormat format) override;
    uint8_t getMediaSurfaceStateCompressionFormat(GmmFormat format) override;
    uint64_t mapGpuVirtualAddress(MapGpuVirtualAddressGmm *pMapGpuVa) override;
    uint64_t freeGpuVirtualAddress(FreeGpuVirtualAddressGmm *pMapGpuVa) override;
    uint64_t reserveGpuVirtualAddress(ReserveGpuVirtualAddressGmm *pReserveGpuVa) override;
    uint64_t freeReservedGpuVirtualAddress(FreeReservedGpuVirtualAddressGmm *pFreeReservedGpuVa) override;

    GmmFormat capturedFormat = GmmFormat::invalid;
    bool passedWrite = false;
    bool passedNoAccess = false;
    uint8_t compressionFormatToReturn = 1;
    uint32_t getSurfaceStateCompressionFormatCalled = 0u;
    uint32_t getMediaSurfaceStateCompressionFormatCalled = 0u;
    uint32_t mapGpuVirtualAddressCalled = 0u;
    bool failMapGpuVirtualAddress = false;
    uint32_t freeGpuVirtualAddressCalled = 0u;
    uint64_t freeGpuVirtualAddressStatusToReturn = 0u;
    uint64_t freeGpuVirtualAddressBaseAddressPassed = 0u;
    bool freeGpuVirtualAddressExplicitFreeRequiredPassed = false;
    uint32_t reserveGpuVirtualAddressCalled = 0u;
    uint32_t freeReservedGpuVirtualAddressCalled = 0u;
    uint32_t initializeCalled = 0u;
    bool returnErrorOnPatIndexQuery = false;

    bool passedCompressedSettingForGetPatIndexQuery = false;
    bool passedCpuCacheableSettingForGetPatIndexQuery = false;
    std::optional<GmmResourceUsageType> passedUsageTypeForGetPatIndexQuery;
    GMM_RESOURCE_INFO *passedResourceInfoForGetPatIndexQuery = nullptr;
    uint32_t getPatIndexQueryCalled = 0u;

    std::atomic<GmmResourceUsageType> passedUsageTypeForGetMemoryObjectQuery = GmmResourceUsageType::unknown;
    std::atomic<GMM_RESOURCE_INFO *> passedResourceInfoForGetMemoryObjectQuery = nullptr;

  protected:
    using GmmClientContext::GmmClientContext;
};
} // namespace NEO
