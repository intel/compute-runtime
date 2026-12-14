/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/memory_manager/definitions/storage_info.h"
#include "shared/source/memory_manager/graphics_allocation.h"

#include "opencl/source/cl_device/cl_device.h"
#include "opencl/source/context/context.h"
#include "opencl/source/sharings/unified/unified_image.h"

namespace NEO {

void *UnifiedImage::swapGmm(GraphicsAllocation *graphicsAllocation, Context *context, ImageInfo *imgInfo) {
    if (graphicsAllocation->getDefaultGmm()->gmmResourceInfo->getResourceType() == RESOURCE_BUFFER) {
        imgInfo->linearStorage = true;
        auto &rootDeviceEnvironment = *context->getDevice(0)->getExecutionEnvironment()->rootDeviceEnvironments[graphicsAllocation->getRootDeviceIndex()];
        auto gmmHelper = rootDeviceEnvironment.getGmmHelper();
        auto gmm = std::make_unique<Gmm>(gmmHelper, *imgInfo, StorageInfo{}, false);
        gmm->updateImgInfoAndDesc(*imgInfo, 0, NEO::ImagePlane::noPlane);
        graphicsAllocation->setDefaultGmm(std::move(gmm));
    } else {
        graphicsAllocation->getDefaultGmm()->updateImgInfoAndDesc(*imgInfo, 0, NEO::ImagePlane::noPlane);
    }

    return 0;
}

} // namespace NEO
