/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/gmm_format_helper.h"
#include "shared/source/gmm_helper/gmm_resource_create_desc_helper.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"

namespace NEO {
std::atomic<uint32_t> MockGmmResourceInfo::createdFromParamsCount{0u};

GmmResourceInfo *GmmResourceInfo::create(GmmClientContext *clientContext, GMM_RESCREATE_PARAMS *resourceCreateParams) {
    if (resourceCreateParams->Type == GMM_RESOURCE_TYPE::RESOURCE_INVALID) {
        return nullptr;
    }
    MockGmmResourceInfo::createdFromParamsCount++;
    auto resourceInfo = new MockGmmResourceInfo(resourceCreateParams);
    resourceInfo->compressionFormatClientContext = clientContext;
    return resourceInfo;
}

GmmResourceInfo *GmmResourceInfo::create(GmmClientContext *clientContext, const GmmResourceCreateDesc &resourceDesc) {
    auto createParams = toGmmResCreateParams(resourceDesc);
    return GmmResourceInfo::create(clientContext, &createParams);
}

GmmResourceInfo *GmmResourceInfo::create(GmmClientContext *clientContext, GMM_RESOURCE_INFO *inputGmmResourceInfo) {
    return GmmResourceInfo::create(clientContext, inputGmmResourceInfo, false);
}

GmmResourceInfo *GmmResourceInfo::create(GmmClientContext *clientContext, GMM_RESOURCE_INFO *inputGmmResourceInfo, bool openingHandle) {
    auto resourceInfo = new MockGmmResourceInfo(inputGmmResourceInfo);
    resourceInfo->compressionFormatClientContext = clientContext;
    return resourceInfo;
}

MockGmmResourceInfo::MockGmmResourceInfo(GMM_RESCREATE_PARAMS *resourceCreateParams) {
    mockResourceCreateParams = *resourceCreateParams;
    setupDefaultActions();
}

MockGmmResourceInfo::MockGmmResourceInfo(GMM_RESOURCE_INFO *inputGmmResourceInfo) {
    mockResourceCreateParams = reinterpret_cast<MockGmmResourceInfo *>(inputGmmResourceInfo)->mockResourceCreateParams;
    setupDefaultActions();
};

// Simulate GMM behaviour. We dont want to test 3rd party lib
void MockGmmResourceInfo::setupDefaultActions() {
    setSurfaceFormat();
    if (surfaceFormatInfo == nullptr) {
        return;
    }
    computeRowPitch();

    size = rowPitch;
    size *= static_cast<size_t>(mockResourceCreateParams.BaseHeight);

    qPitch = alignUp((uint32_t)size, 64);

    size *= mockResourceCreateParams.Depth ? static_cast<size_t>(mockResourceCreateParams.Depth) : 1;
    size *= mockResourceCreateParams.ArraySize ? static_cast<size_t>(mockResourceCreateParams.ArraySize) : 1;
    size = alignUp(size, MemoryConstants::pageSize);

    if (rowPitch == 0) {
        rowPitch = alignUp(surfaceFormatInfo->imageElementSizeInBytes, 64);
    }
}

ImageTilingMode MockGmmResourceInfo::getTilingMode() {
    const auto &flags = mockResourceCreateParams.Flags.Info;
    if (flags.Tile4) {
        return ImageTilingMode::tiled4;
    } else if (flags.Tile64) {
        return ImageTilingMode::tiled64;
    } else if (flags.TiledW) {
        return ImageTilingMode::tiledW;
    } else if (flags.TiledX) {
        return ImageTilingMode::tiledX;
    } else if (flags.TiledY) {
        return ImageTilingMode::tiledY;
    }
    return ImageTilingMode::notTiled;
}

GmmCompressionType MockGmmResourceInfo::getCompressionType() {
    const auto &flags = mockResourceCreateParams.Flags.Info;
    if (flags.NotCompressed) {
        return GmmCompressionType::none;
    }
    UNRECOVERABLE_IF(flags.RenderCompressed && flags.MediaCompressed);
    if (flags.MediaCompressed) {
        return GmmCompressionType::media;
    }
    return flags.RenderCompressed ? GmmCompressionType::render : GmmCompressionType::none;
}

bool MockGmmResourceInfo::hasFormat(GmmFormat format) const {
    return this->mockResourceCreateParams.Format == toGmmResourceFormat(format);
}

uint8_t MockGmmResourceInfo::getSurfaceStateCompressionFormat() {
    return this->compressionFormatClientContext->getSurfaceStateCompressionFormat(this->surfaceFormatInfo->gmmSurfaceFormat);
}

uint8_t MockGmmResourceInfo::getMediaSurfaceStateCompressionFormat() {
    return this->compressionFormatClientContext->getMediaSurfaceStateCompressionFormat(this->surfaceFormatInfo->gmmSurfaceFormat);
}

GMM_STATUS MockGmmResourceInfo::getOffset(GMM_REQ_OFFSET_INFO &reqOffsetInfo) {
    arrayIndexPassedToGetOffset = reqOffsetInfo.ArrayIndex;
    getOffsetCalled++;

    reqOffsetInfo.Lock.Offset = 16;
    reqOffsetInfo.Lock.Pitch = 2;
    reqOffsetInfo.Render.YOffset = 1;
    if (mockResourceCreateParams.Format == GMM_RESOURCE_FORMAT::GMM_FORMAT_NV12) {
        reqOffsetInfo.Render.XOffset = 32;
        reqOffsetInfo.Render.Offset = 64;
    }
    if (reqOffsetInfo.Slice == 1) {
        reqOffsetInfo.Render.YOffset = mockResourceCreateParams.BaseHeight;
    }
    if (reqOffsetInfo.MipLevel > 0) {
        reqOffsetInfo.Lock.Offset = 32;
    }
    if (reqOffsetInfo.ReqRender && (renderOffset != 0u)) {
        reqOffsetInfo.Render.Offset64 = renderOffset;
    }

    return GMM_SUCCESS;
}

void MockGmmResourceInfo::computeRowPitch() {
    rowPitch = static_cast<size_t>(mockResourceCreateParams.BaseWidth64 * (surfaceFormatInfo->imageElementSizeInBytes));
    rowPitch = alignUp(rowPitch, 64);
}

uint32_t MockGmmResourceInfo::getBitsPerPixel() {
    return static_cast<uint32_t>(surfaceFormatInfo->imageElementSizeInBytes * 8);
}

void MockGmmResourceInfo::setUnifiedAuxTranslationCapable() {
    mockResourceCreateParams.Flags.Gpu.CCS = 1;
    mockResourceCreateParams.Flags.Gpu.UnifiedAuxSurface = 1;
    mockResourceCreateParams.Flags.Info.RenderCompressed = 1;
    mockResourceCreateParams.Flags.Info.NotCompressed = 0;
}

void MockGmmResourceInfo::setMultisampleControlSurface() {
    mockResourceCreateParams.Flags.Gpu.MCS = 1;
}

void MockGmmResourceInfo::setUnifiedAuxPitchTiles(uint32_t value) {
    this->unifiedAuxPitch = value;
}
void MockGmmResourceInfo::setAuxQPitch(uint32_t value) {
    this->auxQPitch = value;
}

uint32_t MockGmmResourceInfo::getTileModeSurfaceState() {
    if (mockResourceCreateParams.Flags.Info.Linear == 1) {
        return 0;
    }

    if (mockResourceCreateParams.Type == GMM_RESOURCE_TYPE::RESOURCE_2D ||
        mockResourceCreateParams.Type == GMM_RESOURCE_TYPE::RESOURCE_3D) {
        return yMajorTileModeValue;
    } else {
        return 0;
    }
}

MockGmmResourceInfo::MockGmmResourceInfo() {}
MockGmmResourceInfo::~MockGmmResourceInfo() {}
} // namespace NEO
