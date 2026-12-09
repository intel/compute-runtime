/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm.h"

#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/cache_settings_helper.h"
#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm_format.h"
#include "shared/source/gmm_helper/gmm_format_helper.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/basic_math.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/allocation_type.h"
#include "shared/source/memory_manager/definitions/storage_info.h"

namespace NEO {
Gmm::Gmm(GmmHelper *gmmHelper, const void *alignedPtr, size_t alignedSize, size_t alignment, GmmResourceUsageType gmmResourceUsage,
         const StorageInfo &storageInfo, const GmmRequirements &gmmRequirements) : gmmHelper(gmmHelper) {
    initializeResourceParams();
    auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());
    resourceParams->Type = RESOURCE_BUFFER;
    resourceParams->Format = GMM_FORMAT_GENERIC_8BIT;
    resourceParams->BaseWidth64 = static_cast<uint64_t>(alignedSize);
    resourceParams->BaseHeight = 1;
    resourceParams->Depth = 1;
    resourceParams->BaseAlignment = static_cast<uint32_t>(alignment);
    if ((nullptr == alignedPtr) && (false == gmmRequirements.allowLargePages)) {
        resourceParams->Flags.Info.NoOptimizationPadding = true;
        if ((resourceParams->BaseWidth64 & MemoryConstants::page64kMask) == 0) {
            resourceParams->BaseWidth64 += MemoryConstants::pageSize;
        }
    }

    resourceParams->Usage = static_cast<GMM_RESOURCE_USAGE_TYPE_ENUM>(gmmResourceUsage);
    resourceParams->Flags.Info.Linear = 1;

    this->preferNoCpuAccess = CacheSettingsHelper::preferNoCpuAccess(gmmResourceUsage, gmmHelper->getRootDeviceEnvironment());
    bool cpuCacheable = !this->preferNoCpuAccess && !this->isLocalMemoryPlacement(storageInfo) && !CacheSettingsHelper::isUncachedType(gmmResourceUsage);

    gmmRequirements.overriderPreferNoCpuAccess.doOverride(this->preferNoCpuAccess);
    gmmRequirements.overriderCpuCacheable.doOverride(cpuCacheable);

    if (NEO::debugManager.flags.OverrideGmmCacheableField.get() != -1) {
        cpuCacheable = !!NEO::debugManager.flags.OverrideGmmCacheableField.get();
    }

    resourceParams->Flags.Info.Cacheable = cpuCacheable;

    resourceParams->Flags.Gpu.Texture = 1;

    if (alignedPtr) {
        resourceParams->Flags.Info.ExistingSysMem = 1;
        resourceParams->pExistingSysMem = castToUint64(alignedPtr);
        resourceParams->ExistingSysMemSize = alignedSize;
    } else {
        resourceParams->NoGfxMemory = 1u;
    }

    if (resourceParams->BaseWidth64 >= GmmHelper::maxPossiblePitch) {
        resourceParams->Flags.Gpu.NoRestriction = 1;
    }

    applyAuxFlagsForBuffer(gmmRequirements.preferCompressed && !storageInfo.isLockable);
    applyMemoryFlags(storageInfo);
    applyAppResource(storageInfo);
    applyDebugOverrides();

    gmmResourceInfo.reset(GmmResourceInfo::create(gmmHelper->getClientContext(), resourceParams));
    applyPhysicalAdapterIndex(storageInfo);
}

Gmm::Gmm(GmmHelper *gmmHelper, GmmResourceInfo *inputGmm) : Gmm(gmmHelper, inputGmm, false) {}

Gmm::Gmm(GmmHelper *gmmHelper, GmmResourceInfo *inputGmm, bool openingHandle) : gmmHelper(gmmHelper) {
    initializeResourceParams();
    gmmResourceInfo.reset(GmmResourceInfo::create(gmmHelper->getClientContext(), inputGmm->peekGmmResourceInfo(), openingHandle));
    applyDebugOverrides();
}

Gmm::~Gmm() = default;

Gmm::Gmm(GmmHelper *gmmHelper, ImageInfo &inputOutputImgInfo, const StorageInfo &storageInfo, bool preferCompressed) : gmmHelper(gmmHelper) {
    initializeResourceParams();
    auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());
    preferCompressed &= !storageInfo.isLockable;
    setupImageResourceParams(inputOutputImgInfo, preferCompressed);
    applyMemoryFlags(storageInfo);
    applyAppResource(storageInfo);
    applyDebugOverrides();

    this->gmmResourceInfo.reset(GmmResourceInfo::create(gmmHelper->getClientContext(), resourceParams));
    UNRECOVERABLE_IF(this->gmmResourceInfo == nullptr);
    applyPhysicalAdapterIndex(storageInfo);

    queryImageParams(inputOutputImgInfo);
}

void Gmm::setupImageResourceParams(ImageInfo &imgInfo, bool preferCompressed) {
    uint64_t imageWidth = static_cast<uint64_t>(imgInfo.imgDesc.imageWidth);
    uint32_t imageHeight = 1;
    uint32_t imageDepth = 1;
    uint32_t imageCount = 1;

    auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());

    switch (imgInfo.imgDesc.imageType) {
    case ImageType::image1D:
    case ImageType::image1DArray:
    case ImageType::image1DBuffer:
        resourceParams->Type = GMM_RESOURCE_TYPE::RESOURCE_1D;
        break;
    case ImageType::image2D:
    case ImageType::image2DArray:
        resourceParams->Type = GMM_RESOURCE_TYPE::RESOURCE_2D;
        imageHeight = static_cast<uint32_t>(imgInfo.imgDesc.imageHeight);
        break;
    case ImageType::image3D:
        resourceParams->Type = GMM_RESOURCE_TYPE::RESOURCE_3D;
        imageHeight = static_cast<uint32_t>(imgInfo.imgDesc.imageHeight);
        imageDepth = static_cast<uint32_t>(imgInfo.imgDesc.imageDepth);
        break;
    default:
        return;
    }

    if (imgInfo.imgDesc.imageType == ImageType::image1DArray ||
        imgInfo.imgDesc.imageType == ImageType::image2DArray) {
        imageCount = static_cast<uint32_t>(imgInfo.imgDesc.imageArraySize);
    }

    resourceParams->Flags.Info.Linear = imgInfo.linearStorage;

    switch (imgInfo.forceTiling) {
    case ImageTilingMode::tiledW:
        resourceParams->Flags.Info.TiledW = true;
        break;
    case ImageTilingMode::tiledX:
        resourceParams->Flags.Info.TiledX = true;
        break;
    case ImageTilingMode::tiledY:
        resourceParams->Flags.Info.TiledY = true;
        break;
    case ImageTilingMode::tiledYf:
        resourceParams->Flags.Info.TiledYf = true;
        break;
    case ImageTilingMode::tiledYs:
        resourceParams->Flags.Info.TiledYs = true;
        break;
    case ImageTilingMode::tiled4:
        resourceParams->Flags.Info.Tile4 = true;
        break;
    case ImageTilingMode::tiled64:
        resourceParams->Flags.Info.Tile64 = true;
        break;
    default:
        break;
    }

    const auto &hwInfo = *gmmHelper->getHardwareInfo();
    auto &productHelper = gmmHelper->getRootDeviceEnvironment().getHelper<ProductHelper>();
    resourceParams->NoGfxMemory = 1; // dont allocate, only query for params

    resourceParams->Usage = static_cast<GMM_RESOURCE_USAGE_TYPE_ENUM>(CacheSettingsHelper::getGmmUsageType(AllocationType::image, false, productHelper, hwInfo));

    resourceParams->Format = toGmmResourceFormat(imgInfo.surfaceFormat->gmmSurfaceFormat);
    resourceParams->Flags.Gpu.Texture = 1;
    resourceParams->BaseWidth64 = imageWidth;
    resourceParams->BaseHeight = imageHeight;
    resourceParams->Depth = imageDepth;
    resourceParams->ArraySize = imageCount;
    resourceParams->Flags.Wa.__ForceOtherHVALIGN4 = hwInfo.caps.hvAlign4Required;
    resourceParams->MaxLod = imgInfo.baseMipLevel + imgInfo.mipCount;

    applyAuxFlagsForImage(imgInfo, preferCompressed);
}

void Gmm::applyAuxFlagsForBuffer(bool preferCompression) {
    auto &rootDeviceEnvironment = gmmHelper->getRootDeviceEnvironment();
    auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();
    auto hardwareInfo = rootDeviceEnvironment.getHardwareInfo();
    bool allowCompression = GfxCoreHelper::compressedBuffersSupported(*hardwareInfo) &&
                            preferCompression;

    auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());

    if (allowCompression) {
        gfxCoreHelper.applyRenderCompressionFlag(*this, 1);
        resourceParams->Flags.Gpu.CCS = 1;
        resourceParams->Flags.Gpu.UnifiedAuxSurface = 1;
        compressionEnabled = true;
    } else {
        gfxCoreHelper.applyRenderCompressionFlag(*this, 0);
        resourceParams->Flags.Gpu.CCS = 0;
        resourceParams->Flags.Gpu.UnifiedAuxSurface = 0;
        compressionEnabled = false;
    }

    PRINT_STRING(debugManager.flags.PrintGmmCompressionParams.get(), stdout,
                 "\nGmm Resource compression params: \n\tFlags.Gpu.CCS: %u\n\tFlags.Gpu.UnifiedAuxSurface: %u\n\tFlags.Info.RenderCompressed: %u",
                 resourceParams->Flags.Gpu.CCS, resourceParams->Flags.Gpu.UnifiedAuxSurface, resourceParams->Flags.Info.RenderCompressed);

    gfxCoreHelper.applyAdditionalCompressionSettings(*this, !compressionEnabled);
}

void Gmm::applyAuxFlagsForImage(ImageInfo &imgInfo, bool preferCompressed) {
    uint8_t compressionFormat;
    auto &rootDeviceEnvironment = gmmHelper->getRootDeviceEnvironment();
    auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();
    auto hardwareInfo = rootDeviceEnvironment.getHardwareInfo();
    auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());

    if (resourceParams->Flags.Info.MediaCompressed) {
        compressionFormat = gmmHelper->getClientContext()->getMediaSurfaceStateCompressionFormat(imgInfo.surfaceFormat->gmmSurfaceFormat);
    } else {
        compressionFormat = gmmHelper->getClientContext()->getSurfaceStateCompressionFormat(imgInfo.surfaceFormat->gmmSurfaceFormat);
    }

    bool compressionFormatSupported = false;
    if (hardwareInfo->featureTable.flags.ftrXe2Compression) {
        compressionFormatSupported = compressionFormat != GMM_XE2_UNIFIED_COMP_FORMAT::GMM_XE2_UNIFIED_COMP_FORMAT_INVALID;
    } else if (hardwareInfo->featureTable.flags.ftrFlatPhysCCS) {
        compressionFormatSupported = compressionFormat != GMM_FLATCCS_FORMAT::GMM_FLATCCS_FORMAT_INVALID;
    } else {
        compressionFormatSupported = compressionFormat != GMM_E2ECOMP_FORMAT::GMM_E2ECOMP_FORMAT_INVALID;
    }

    const bool isPackedYuv = imgInfo.surfaceFormat->gmmSurfaceFormat == GmmFormat::ycrcbNormal ||
                             imgInfo.surfaceFormat->gmmSurfaceFormat == GmmFormat::ycrcbSwapy ||
                             imgInfo.surfaceFormat->gmmSurfaceFormat == GmmFormat::ycrcbSwapuv ||
                             imgInfo.surfaceFormat->gmmSurfaceFormat == GmmFormat::ycrcbSwapuvy;

    bool allowCompression = GfxCoreHelper::compressedImagesSupported(*hardwareInfo) &&
                            preferCompressed &&
                            compressionFormatSupported &&
                            imgInfo.surfaceFormat->gmmSurfaceFormat != GmmFormat::nv12 &&
                            imgInfo.plane == ImagePlane::noPlane &&
                            !isPackedYuv;

    if (imgInfo.useLocalMemory || !hardwareInfo->featureTable.flags.ftrLocalMemory) {
        if (allowCompression) {
            gfxCoreHelper.applyRenderCompressionFlag(*this, 1);
            resourceParams->Flags.Gpu.CCS = 1;
            resourceParams->Flags.Gpu.UnifiedAuxSurface = 1;
            resourceParams->Flags.Gpu.IndirectClearColor = 1;
            this->compressionEnabled = true;
        }
    }

    PRINT_STRING(debugManager.flags.PrintGmmCompressionParams.get(), stdout,
                 "\nGmm Resource compression params: \n\tFlags.Gpu.CCS: %u\n\tFlags.Gpu.UnifiedAuxSurface: %u\n\tFlags.Info.RenderCompressed: %u",
                 resourceParams->Flags.Gpu.CCS, resourceParams->Flags.Gpu.UnifiedAuxSurface, resourceParams->Flags.Info.RenderCompressed);

    gfxCoreHelper.applyAdditionalCompressionSettings(*this, !compressionEnabled);
}

void Gmm::queryImageParams(ImageInfo &imgInfo) {
    auto imageCount = this->gmmResourceInfo->getArraySize();
    imgInfo.size = this->gmmResourceInfo->getSizeAllocation();

    imgInfo.rowPitch = this->gmmResourceInfo->getRenderPitch();
    if (imgInfo.rowPitch == 0) { // WA
        imgInfo.rowPitch = alignUp(this->gmmResourceInfo->getBaseWidth(), this->gmmResourceInfo->getHAlign());
        imgInfo.rowPitch = imgInfo.rowPitch * (this->gmmResourceInfo->getBitsPerPixel() >> 3);
    }

    auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());

    // calculate slice pitch
    if ((resourceParams->Type == GMM_RESOURCE_TYPE::RESOURCE_2D ||
         resourceParams->Type == GMM_RESOURCE_TYPE::RESOURCE_1D) &&
        imageCount == 1) {
        // 2D or 1D or 1Darray with array_size=1
        imgInfo.slicePitch = imgInfo.size;
    } else {
        // 3D Image or 2D-Array or 1D-Arrays (array_size>1)
        GMM_REQ_OFFSET_INFO reqOffsetInfo = {};
        reqOffsetInfo.ReqRender = 1;
        reqOffsetInfo.Slice = 1;
        reqOffsetInfo.ArrayIndex = (imageCount > 1) ? 1 : 0;

        this->gmmResourceInfo->getOffset(reqOffsetInfo);
        imgInfo.slicePitch = reqOffsetInfo.Render.Offset;
        imgInfo.slicePitch += imgInfo.rowPitch * reqOffsetInfo.Render.YOffset;
        imgInfo.slicePitch += reqOffsetInfo.Render.XOffset;
    }

    if (imgInfo.plane != ImagePlane::noPlane) {
        GMM_REQ_OFFSET_INFO reqOffsetInfo = {};
        reqOffsetInfo.ReqRender = 1;
        reqOffsetInfo.Slice = 0;
        reqOffsetInfo.ArrayIndex = 0;
        reqOffsetInfo.Plane = static_cast<GMM_YUV_PLANE>(imgInfo.plane);
        this->gmmResourceInfo->getOffset(reqOffsetInfo);
        imgInfo.xOffset = reqOffsetInfo.Render.XOffset / (this->gmmResourceInfo->getBitsPerPixel() / 8);
        imgInfo.yOffset = reqOffsetInfo.Render.YOffset;
        imgInfo.offset = reqOffsetInfo.Render.Offset;
    }

    if (imgInfo.surfaceFormat->gmmSurfaceFormat == GmmFormat::nv12 || imgInfo.surfaceFormat->gmmSurfaceFormat == GmmFormat::p010) {
        GMM_REQ_OFFSET_INFO reqOffsetInfo = {};
        reqOffsetInfo.ReqLock = 1;
        reqOffsetInfo.Slice = 1;
        reqOffsetInfo.ArrayIndex = 0;
        reqOffsetInfo.Plane = GMM_PLANE_U;
        this->gmmResourceInfo->getOffset(reqOffsetInfo);
        UNRECOVERABLE_IF(reqOffsetInfo.Lock.Pitch == 0);
        imgInfo.yOffsetForUVPlane = reqOffsetInfo.Lock.Offset / reqOffsetInfo.Lock.Pitch;
    }

    imgInfo.qPitch = queryQPitch();
}

uint32_t Gmm::getHAlignSurfaceState() const {
    return gmmResourceInfo->getHAlignSurfaceState();
}

uint32_t Gmm::getVAlignSurfaceState() const {
    return gmmResourceInfo->getVAlignSurfaceState();
}

uint32_t Gmm::getTileModeSurfaceState() const {
    return gmmResourceInfo->getTileModeSurfaceState();
}

uint64_t Gmm::getAuxSurfaceOffset() const {
    return gmmResourceInfo->getUnifiedAuxSurfaceOffset(GMM_UNIFIED_AUX_TYPE::GMM_AUX_SURF);
}

uint32_t Gmm::getMipTailStartLODSurfaceState() const {
    return gmmResourceInfo->getMipTailStartLODSurfaceState();
}

uint32_t Gmm::queryQPitch() {
    return gmmResourceInfo->getQPitch();
}

void Gmm::updateImgInfoAndDesc(ImageInfo &imgInfo, uint32_t arrayIndex, ImagePlane yuvPlaneType) {
    imgInfo.imgDesc.imageWidth = gmmResourceInfo->getBaseWidth();
    imgInfo.imgDesc.imageRowPitch = gmmResourceInfo->getRenderPitch();
    if (imgInfo.imgDesc.imageRowPitch == 0) {
        size_t width = alignUp(imgInfo.imgDesc.imageWidth, gmmResourceInfo->getHAlign());
        imgInfo.imgDesc.imageRowPitch = width * (gmmResourceInfo->getBitsPerPixel() >> 3);
    }
    imgInfo.imgDesc.imageHeight = gmmResourceInfo->getBaseHeight();
    if ((yuvPlaneType != ImagePlane::noPlane) && (yuvPlaneType != ImagePlane::planeY)) {
        imgInfo.imgDesc.imageWidth /= 2;
        imgInfo.imgDesc.imageHeight /= 2;
        if (yuvPlaneType != ImagePlane::planeUV) {
            imgInfo.imgDesc.imageRowPitch /= 2;
        }
    }
    imgInfo.imgDesc.imageDepth = gmmResourceInfo->getBaseDepth();
    imgInfo.imgDesc.imageArraySize = gmmResourceInfo->getArraySize();
    if (imgInfo.imgDesc.imageDepth > 1 || imgInfo.imgDesc.imageArraySize > 1) {
        GMM_REQ_OFFSET_INFO reqOffsetInfo = {};
        reqOffsetInfo.Slice = imgInfo.imgDesc.imageDepth > 1 ? 1 : 0;
        reqOffsetInfo.ArrayIndex = imgInfo.imgDesc.imageArraySize > 1 ? 1 : 0;
        reqOffsetInfo.ReqLock = 1;
        gmmResourceInfo->getOffset(reqOffsetInfo);
        imgInfo.imgDesc.imageSlicePitch = static_cast<size_t>(reqOffsetInfo.Lock.Offset);
    } else {
        imgInfo.imgDesc.imageSlicePitch = gmmResourceInfo->getSizeAllocation();
    }
    imgInfo.qPitch = queryQPitch();

    updateOffsetsInImgInfo(imgInfo, arrayIndex);
}

void Gmm::updateOffsetsInImgInfo(ImageInfo &imgInfo, uint32_t arrayIndex) {
    GMM_REQ_OFFSET_INFO reqOffsetInfo = {};
    reqOffsetInfo.ReqRender = 1;
    reqOffsetInfo.Slice = 0;
    reqOffsetInfo.ArrayIndex = arrayIndex;
    reqOffsetInfo.Plane = static_cast<GMM_YUV_PLANE>(imgInfo.plane);
    gmmResourceInfo->getOffset(reqOffsetInfo);
    UNRECOVERABLE_IF(gmmResourceInfo->getBitsPerPixel() == 0u);
    imgInfo.xOffset = reqOffsetInfo.Render.XOffset / (gmmResourceInfo->getBitsPerPixel() / 8);
    imgInfo.yOffset = reqOffsetInfo.Render.YOffset;
    imgInfo.offset = reqOffsetInfo.Render.Offset;
}

uint8_t Gmm::resourceCopyBlt(void *sys, void *gpu, uint32_t pitch, uint32_t height, unsigned char upload, ImagePlane plane) {
    if (plane == ImagePlane::planeV) {
        sys = ptrOffset(sys, height * pitch * 2);
        pitch /= 2;
    } else if (plane == ImagePlane::planeU) {
        sys = ptrOffset(sys, height * pitch * 2 + height * pitch / 2);
        pitch /= 2;
    } else if (plane == ImagePlane::planeUV) {
        sys = ptrOffset(sys, height * pitch * 2);
    }

    return this->gmmResourceInfo->cpuBlt({.gpuData = gpu, .sysData = sys, .sysRowPitch = pitch, .sysBufferSize = pitch * height, .upload = upload != 0});
}

bool Gmm::unifiedAuxTranslationCapable() const {
    return this->gmmResourceInfo->isCCS() && this->gmmResourceInfo->getCompressionType() != GmmCompressionType::none;
}

bool Gmm::hasMultisampleControlSurface() const {
    return this->gmmResourceInfo->isMCS();
}

GmmHelper *Gmm::getGmmHelper() const {
    return this->gmmHelper;
}

size_t Gmm::getSizeAllocation() const {
    return this->gmmResourceInfo->getSizeAllocation();
}

uint32_t Gmm::getUnifiedAuxPitchTiles() {
    return this->gmmResourceInfo->getRenderAuxPitchTiles();
}
uint32_t Gmm::getAuxQPitch() {
    return this->gmmResourceInfo->getAuxQPitch();
}

void Gmm::applyMemoryFlags(const StorageInfo &storageInfo) {
    auto hardwareInfo = gmmHelper->getHardwareInfo();

    auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());

    if (hardwareInfo->featureTable.flags.ftrLocalMemory) {
        if (storageInfo.systemMemoryPlacement) {
            resourceParams->Flags.Info.NonLocalOnly = 1;
        } else {
            // `extraMemoryFlagsRequired()` is only virtual in tests where it is overridden by a mock for no better alternative
            const bool extraFlagsRequired{extraMemoryFlagsRequired()}; // NOLINT(clang-analyzer-optin.cplusplus.VirtualCall)
            if (extraFlagsRequired) {
                applyExtraMemoryFlags(storageInfo);
            }
            if (!extraFlagsRequired || gmmHelper->isLocalOnlyAllocationMode()) {
                if (!storageInfo.isLockable) {
                    if (storageInfo.localOnlyRequired) {
                        resourceParams->Flags.Info.LocalOnly = 1;
                    }
                }
            }
        }
    }
    if (!storageInfo.isLockable) {
        resourceParams->Flags.Info.NotLockable = 1;
    }

    if (hardwareInfo->featureTable.flags.ftrMultiTileArch) {
        resourceParams->MultiTileArch.Enable = 1;
        if (storageInfo.systemMemoryPlacement) {
            resourceParams->MultiTileArch.GpuVaMappingSet = hardwareInfo->gtSystemInfo.MultiTileArchInfo.TileMask;
            resourceParams->MultiTileArch.LocalMemPreferredSet = 0;
            resourceParams->MultiTileArch.LocalMemEligibilitySet = 0;

        } else {
            auto tileSelected = std::max(storageInfo.memoryBanks.to_ulong(), 1lu);

            if (storageInfo.cloningOfPageTables) {
                resourceParams->MultiTileArch.GpuVaMappingSet = static_cast<uint8_t>(storageInfo.pageTablesVisibility.to_ulong());
            } else {
                resourceParams->MultiTileArch.TileInstanced = storageInfo.tileInstanced;
                resourceParams->MultiTileArch.GpuVaMappingSet = static_cast<uint8_t>(tileSelected);
            }

            resourceParams->MultiTileArch.LocalMemPreferredSet = static_cast<uint8_t>(tileSelected);
            resourceParams->MultiTileArch.LocalMemEligibilitySet = static_cast<uint8_t>(tileSelected);
        }
    }
}

bool Gmm::isLocalMemoryPlacement(const StorageInfo &storageInfo) const {
    return this->gmmHelper->getRootDeviceEnvironment().getHelper<GfxCoreHelper>().getEnableLocalMemory(*this->gmmHelper->getHardwareInfo()) && !storageInfo.systemMemoryPlacement;
}

void Gmm::applyPhysicalAdapterIndex(const StorageInfo &storageInfo) {
    const auto hardwareInfo = this->gmmHelper->getHardwareInfo();
    if (hardwareInfo->capabilityTable.numPhysicalAdapters <= 1u) {
        return;
    }
    const auto *resourceParams = reinterpret_cast<const GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());
    if (!this->isLocalMemoryPlacement(storageInfo) || resourceParams->Flags.Info.ExistingSysMem || storageInfo.subDeviceBitfield.count() != 1u) {
        return;
    }
    const auto physicalAdapterIndex = Math::getMinLsbSet(static_cast<uint32_t>(storageInfo.subDeviceBitfield.to_ulong()));
    if (physicalAdapterIndex < hardwareInfo->capabilityTable.numPhysicalAdapters) {
        this->gmmResourceInfo->setPhysicalAdapterIndex(physicalAdapterIndex);
    }
}

void Gmm::applyDebugOverrides() {
    if (-1 != debugManager.flags.OverrideGmmResourceUsageField.get()) {
        auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());
        resourceParams->Usage = static_cast<GMM_RESOURCE_USAGE_TYPE>(debugManager.flags.OverrideGmmResourceUsageField.get());
    }

    if (true == (debugManager.flags.ForceAllResourcesUncached.get())) {
        auto *resourceParams = reinterpret_cast<GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());
        resourceParams->Usage = GMM_RESOURCE_USAGE_SURFACE_UNCACHED;
    }
}

std::string Gmm::getUsageTypeString() {
    switch (this->getResourceUsageType()) {
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER_CACHELINE_MISALIGNED:
        return "GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER_CACHELINE_MISALIGNED";
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_BUFFER_CACHELINE_MISALIGNED:
        return "GMM_RESOURCE_USAGE_OCL_BUFFER_CACHELINE_MISALIGNED";
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER:
        return "GMM_RESOURCE_USAGE_OCL_SYSTEM_MEMORY_BUFFER";
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_BUFFER_CSR_UC:
        return "GMM_RESOURCE_USAGE_OCL_BUFFER_CSR_UC";
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_BUFFER_CONST:
        return "GMM_RESOURCE_USAGE_OCL_BUFFER_CONST";
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_STATE_HEAP_BUFFER:
        return "GMM_RESOURCE_USAGE_OCL_STATE_HEAP_BUFFER";
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_BUFFER:
        return "GMM_RESOURCE_USAGE_OCL_BUFFER";
    case GMM_RESOURCE_USAGE_TYPE_ENUM::GMM_RESOURCE_USAGE_OCL_IMAGE:
        return "GMM_RESOURCE_USAGE_OCL_IMAGE";
    default:
        return "UNKNOWN GMM USAGE TYPE " + std::to_string(gmmResourceInfo->getCachePolicyUsage());
    }
}

GmmResourceUsageType Gmm::getResourceUsageType() const {
    auto *resourceParams = reinterpret_cast<const GMM_RESCREATE_PARAMS *>(this->resourceParamsData.data());
    return static_cast<GmmResourceUsageType>(resourceParams->Usage);
}

} // namespace NEO
