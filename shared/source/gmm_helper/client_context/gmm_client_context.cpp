/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/client_context/gmm_client_context.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/client_context/gmm_handle_allocator.h"
#include "shared/source/gmm_helper/gmm_format_helper.h"
#include "shared/source/gmm_helper/gmm_interface.h"
#include "shared/source/gmm_helper/gmm_resource_create_desc_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_helper.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/sku_info/operations/sku_info_transfer.h"

namespace NEO {

GmmClientContext::~GmmClientContext() = default;

bool GmmClientContext::initialize(const RootDeviceEnvironment &rootDeviceEnvironment) {
    auto hardwareInfo = rootDeviceEnvironment.getHardwareInfo();
    _SKU_FEATURE_TABLE gmmFtrTable = {};
    _WA_TABLE gmmWaTable = {};
    SkuInfoTransfer::transferFtrTableForGmm(&gmmFtrTable, &hardwareInfo->featureTable);
    SkuInfoTransfer::transferWaTableForGmm(&gmmWaTable, &hardwareInfo->workaroundTable);

    GMM_INIT_IN_ARGS inArgs{};
    GMM_INIT_OUT_ARGS outArgs{};

    const auto &gtSystemInfo = hardwareInfo->gtSystemInfo;
    inArgs.ClientType = GMM_CLIENT::GMM_OCL_VISTA;
    inArgs.pGtSysInfo = const_cast<GT_SYSTEM_INFO *>(&gtSystemInfo);
    inArgs.pSkuTable = &gmmFtrTable;
    inArgs.pWaTable = &gmmWaTable;
    inArgs.Platform = hardwareInfo->platform;

    auto osInterface = rootDeviceEnvironment.osInterface.get();
    if (osInterface && osInterface->getDriverModel()) {
        osInterface->getDriverModel()->setGmmInputArgs(&inArgs);
    }
    if (debugManager.flags.EnableFtrTile64Optimization.get() != -1) {
        reinterpret_cast<_SKU_FEATURE_TABLE *>(inArgs.pSkuTable)->FtrTile64Optimization = debugManager.flags.EnableFtrTile64Optimization.get();
    }

    auto ret = GmmInterface::initialize(&inArgs, &outArgs);
    if (ret != GMM_SUCCESS) {
        return false;
    }

    auto deleter = [](auto clientContextHandle) {
        GMM_INIT_OUT_ARGS outArgs;
        outArgs.pGmmClientContext = clientContextHandle;
        GmmInterface::destroy(&outArgs);
    };
    clientContext = {outArgs.pGmmClientContext, deleter};
    return true;
}

GMM_RESOURCE_INFO *GmmClientContext::createResInfoObject(GMM_RESCREATE_PARAMS *pCreateParams) {
    return clientContext->CreateResInfoObject(pCreateParams);
}

GMM_RESOURCE_INFO *GmmClientContext::createResInfoObject(const GmmResourceCreateDesc &resourceDesc) {
    auto createParams = toGmmResCreateParams(resourceDesc);
    return this->createResInfoObject(&createParams);
}

GMM_RESOURCE_INFO *GmmClientContext::copyResInfoObject(GMM_RESOURCE_INFO *pSrcRes) {
    return clientContext->CopyResInfoObject(pSrcRes);
}

void GmmClientContext::destroyResInfoObject(GMM_RESOURCE_INFO *pResInfo) {
    clientContext->DestroyResInfoObject(pResInfo);
}

std::unique_ptr<GmmResourceInfo> GmmClientContext::createResInfoFromExternalResourceHandle(const void *externalResourceHandle) {
    if (externalResourceHandle == nullptr) {
        return nullptr;
    }
    return std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(this, static_cast<GMM_RESOURCE_INFO *>(const_cast<void *>(externalResourceHandle))));
}

std::unique_ptr<GmmResourceInfo> GmmClientContext::createResInfoFromWddmPrivateData(const void *pPrivateDriverData, uint32_t privateDriverDataSize) {
    return std::unique_ptr<GmmResourceInfo>(GmmResourceInfo::create(this, static_cast<GMM_RESOURCE_INFO *>(const_cast<void *>(pPrivateDriverData))));
}

MEMORY_OBJECT_CONTROL_STATE GmmClientContext::cachePolicyGetMemoryObject(GmmResourceInfo &resourceInfo, GmmResourceUsageType usage) {
    return clientContext->CachePolicyGetMemoryObject(resourceInfo.peekGmmResourceInfo(), toGmmResourceUsage(usage));
}

uint32_t GmmClientContext::cachePolicyGetPATIndex(GmmResourceInfo &resourceInfo, GmmResourceUsageType usage, bool compressed, bool cpuCacheable) {
    bool outValue = compressed;
    uint32_t patIndex = clientContext->CachePolicyGetPATIndex(resourceInfo.peekGmmResourceInfo(), toGmmResourceUsage(usage), &outValue, cpuCacheable);

    DEBUG_BREAK_IF(outValue != compressed);

    return patIndex;
}

uint8_t GmmClientContext::getSurfaceStateCompressionFormat(GmmFormat format) {
    return clientContext->GetSurfaceStateCompressionFormat(toGmmResourceFormat(format));
}

uint8_t GmmClientContext::getMediaSurfaceStateCompressionFormat(GmmFormat format) {
    return clientContext->GetMediaSurfaceStateCompressionFormat(toGmmResourceFormat(format));
}

} // namespace NEO
