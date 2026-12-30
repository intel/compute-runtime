/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/gmm_helper/gmm_lib.h"
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include <cstdint>
#include <functional>
#include <memory>

namespace NEO {
class GmmClientContext;
class GmmResourceInfo;
struct RootDeviceEnvironment;
class GmmHandleAllocator;
class MapGpuVirtualAddressGmm;
class FreeGpuVirtualAddressGmm;
class ReserveGpuVirtualAddressGmm;
class FreeReservedGpuVirtualAddressGmm;
class DeallocateGmm;
enum class GmmFormat : uint32_t;
enum class GmmResourceUsageType : uint32_t;
struct GmmResourceCreateDesc;

class GmmClientContext : public NonCopyableClass {
  public:
    GmmClientContext();
    MOCKABLE_VIRTUAL ~GmmClientContext();
    MOCKABLE_VIRTUAL bool initialize(const RootDeviceEnvironment &rootDeviceEnvironment);

    MOCKABLE_VIRTUAL MEMORY_OBJECT_CONTROL_STATE cachePolicyGetMemoryObject(GmmResourceInfo &resourceInfo, GmmResourceUsageType usage);
    MOCKABLE_VIRTUAL uint32_t cachePolicyGetPATIndex(GmmResourceInfo &resourceInfo, GmmResourceUsageType usage, bool compressed, bool cpuCacheable);

    MOCKABLE_VIRTUAL GMM_RESOURCE_INFO *createResInfoObject(GMM_RESCREATE_PARAMS *pCreateParams);
    MOCKABLE_VIRTUAL GMM_RESOURCE_INFO *createResInfoObject(const GmmResourceCreateDesc &resourceDesc);
    MOCKABLE_VIRTUAL GMM_RESOURCE_INFO *copyResInfoObject(GMM_RESOURCE_INFO *pSrcRes);
    MOCKABLE_VIRTUAL void destroyResInfoObject(GMM_RESOURCE_INFO *pResInfo);
    MOCKABLE_VIRTUAL std::unique_ptr<GmmResourceInfo> createResInfoFromExternalResourceHandle(const void *externalResourceHandle);
    MOCKABLE_VIRTUAL std::unique_ptr<GmmResourceInfo> createResInfoFromWddmPrivateData(const void *pPrivateDriverData, uint32_t privateDriverDataSize);
    MOCKABLE_VIRTUAL long deallocate2(DeallocateGmm *deallocateGmm);
    MOCKABLE_VIRTUAL uint64_t mapGpuVirtualAddress(MapGpuVirtualAddressGmm *pMapGpuVa);
    MOCKABLE_VIRTUAL uint64_t freeGpuVirtualAddress(FreeGpuVirtualAddressGmm *pFreeGpuVa);
    MOCKABLE_VIRTUAL uint64_t reserveGpuVirtualAddress(ReserveGpuVirtualAddressGmm *pReserveGpuVa);
    MOCKABLE_VIRTUAL uint64_t freeReservedGpuVirtualAddress(FreeReservedGpuVirtualAddressGmm *pFreeReservedGpuVa);
    GMM_CLIENT_CONTEXT *getHandle() const;
    template <typename T>
    static std::unique_ptr<GmmClientContext> create(const RootDeviceEnvironment &rootDeviceEnvironment) {
        auto retVal = std::make_unique<T>();
        if (!retVal->initialize(rootDeviceEnvironment)) {
            return nullptr;
        }
        return retVal;
    }

    MOCKABLE_VIRTUAL uint8_t getSurfaceStateCompressionFormat(GmmFormat format);
    MOCKABLE_VIRTUAL uint8_t getMediaSurfaceStateCompressionFormat(GmmFormat format);

    void setHandleAllocator(std::unique_ptr<GmmHandleAllocator> allocator);

    GmmHandleAllocator *getHandleAllocator() {
        return handleAllocator.get();
    }
    uint64_t getDeviceHandle() const {
        return deviceHandle;
    }

  protected:
    std::unique_ptr<GMM_CLIENT_CONTEXT, std::function<void(GMM_CLIENT_CONTEXT *)>> clientContext;
    std::unique_ptr<GmmHandleAllocator> handleAllocator;
    uint64_t deviceHandle = 0;
};
static_assert(NEO::NonCopyable<GmmClientContext>);

} // namespace NEO
