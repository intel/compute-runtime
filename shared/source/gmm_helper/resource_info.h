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

#include <functional>
#include <memory>

namespace NEO {
class GmmClientContext;
class SharedSection;
enum class GmmFormat : uint32_t;
struct GmmResourceCreateDesc;
enum class ImageTilingMode;

enum class GmmCompressionType : uint8_t {
    none,
    render,
    media
};

struct GmmCpuBltParams {
    void *gpuData = nullptr;
    void *sysData = nullptr;
    uint32_t sysRowPitch = 0;
    uint32_t sysBufferSize = 0;
    bool upload = false;

    bool operator==(const GmmCpuBltParams &) const = default;
};

class GmmResourceInfo : NonCopyableAndNonMovableClass {
  public:
    static GmmResourceInfo *create(GmmClientContext *clientContext, const SharedSection &sharedSection);

    static GmmResourceInfo *create(GmmClientContext *clientContext, const GmmResourceCreateDesc &resourceDesc);

    static GmmResourceInfo *create(GmmClientContext *clientContext, const GmmResourceInfo &sourceResourceInfo, bool openingHandle);

    MOCKABLE_VIRTUAL ~GmmResourceInfo();

    MOCKABLE_VIRTUAL size_t getSizeAllocation();

    MOCKABLE_VIRTUAL size_t getBaseWidth();

    MOCKABLE_VIRTUAL size_t getBaseHeight();

    MOCKABLE_VIRTUAL size_t getBaseDepth();

    MOCKABLE_VIRTUAL size_t getArraySize();

    MOCKABLE_VIRTUAL size_t getRenderPitch();

    MOCKABLE_VIRTUAL uint64_t getDriverProtectionBits();

    MOCKABLE_VIRTUAL uint32_t getNumSamples();

    MOCKABLE_VIRTUAL uint32_t getQPitch();

    MOCKABLE_VIRTUAL uint32_t getBitsPerPixel();

    MOCKABLE_VIRTUAL uint32_t getHAlign();

    MOCKABLE_VIRTUAL uint32_t getHAlignSurfaceState();

    MOCKABLE_VIRTUAL uint32_t getVAlignSurfaceState();

    MOCKABLE_VIRTUAL uint32_t getMaxLod();

    MOCKABLE_VIRTUAL uint32_t getTileModeSurfaceState();

    MOCKABLE_VIRTUAL bool hasFormat(GmmFormat format) const;

    MOCKABLE_VIRTUAL GMM_SURFACESTATE_FORMAT getResourceFormatSurfaceState();

    MOCKABLE_VIRTUAL GMM_RESOURCE_TYPE getResourceType();

    MOCKABLE_VIRTUAL ImageTilingMode getTilingMode();

    MOCKABLE_VIRTUAL GmmCompressionType getCompressionType();

    MOCKABLE_VIRTUAL uint8_t getSurfaceStateCompressionFormat();

    MOCKABLE_VIRTUAL uint8_t getMediaSurfaceStateCompressionFormat();

    MOCKABLE_VIRTUAL bool isCacheable();

    MOCKABLE_VIRTUAL bool isDepthResource();

    MOCKABLE_VIRTUAL bool isMCS();

    MOCKABLE_VIRTUAL bool isIndirectClearColor();

    MOCKABLE_VIRTUAL bool isCCS();

    MOCKABLE_VIRTUAL GMM_STATUS getOffset(GMM_REQ_OFFSET_INFO &reqOffsetInfo);

    MOCKABLE_VIRTUAL uint8_t cpuBlt(const GmmCpuBltParams &params);

    MOCKABLE_VIRTUAL void *getSystemMemPointer();

    MOCKABLE_VIRTUAL uint32_t getRenderAuxPitchTiles();

    MOCKABLE_VIRTUAL uint32_t getAuxQPitch();

    MOCKABLE_VIRTUAL uint64_t getUnifiedAuxSurfaceOffset(GMM_UNIFIED_AUX_TYPE auxType);

    MOCKABLE_VIRTUAL uint32_t getMipTailStartLODSurfaceState();

    MOCKABLE_VIRTUAL bool is64KBPageSuitable() const;

    MOCKABLE_VIRTUAL bool isDisplayable() const;

    MOCKABLE_VIRTUAL GMM_RESOURCE_INFO *peekGmmResourceInfo() const;

    MOCKABLE_VIRTUAL GMM_RESOURCE_USAGE_TYPE getCachePolicyUsage() const;

    MOCKABLE_VIRTUAL void *peekHandle() const { return handle; }

    MOCKABLE_VIRTUAL size_t peekHandleSize() const { return handleSize; }

    MOCKABLE_VIRTUAL void refreshHandle();

    MOCKABLE_VIRTUAL void setPhysicalAdapterIndex(uint32_t physicalAdapterIndex);

  protected:
    friend class GmmClientContext;

    static GmmResourceInfo *create(GmmClientContext *clientContext, GMM_RESOURCE_INFO *inputGmmResourceInfo);

    MOCKABLE_VIRTUAL GMM_RESOURCE_FLAG *getResourceFlags() { return &resourceInfo->GetResFlags(); }
    MOCKABLE_VIRTUAL GMM_RESOURCE_FORMAT getResourceFormat() const { return this->resourceInfo->GetResourceFormat(); }

    using UniquePtrType = std::unique_ptr<GMM_RESOURCE_INFO, std::function<void(GMM_RESOURCE_INFO *)>>;

    GmmResourceInfo() = default;

    GmmResourceInfo(GmmClientContext *clientContext, const SharedSection &sharedSection);

    GmmResourceInfo(GmmClientContext *clientContext, const GmmResourceCreateDesc &resourceDesc);

    GmmResourceInfo(GmmClientContext *clientContext, GMM_RESOURCE_INFO *inputGmmResourceInfo);

    GmmResourceInfo(GmmClientContext *clientContext, const GmmResourceInfo &sourceResourceInfo, bool openingHandle);

    void createResourceInfo(GMM_RESOURCE_INFO *resourceInfoPtr);
    void decodeResourceInfo(GMM_RESOURCE_INFO *inputGmmResourceInfo);

    UniquePtrType resourceInfo;

    GmmClientContext *clientContext = nullptr;

    uint64_t gmmResourceHandle = 0;
    void *handle = nullptr;
    size_t handleSize = 0;
};

static_assert(NEO::NonCopyableAndNonMovable<GmmResourceInfo>);

} // namespace NEO
