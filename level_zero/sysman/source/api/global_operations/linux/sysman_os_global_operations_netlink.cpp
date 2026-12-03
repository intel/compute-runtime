/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_netlink.h"

#include "level_zero/sysman/source/shared/linux/nl_api/sysman_drm_nl_api.h"

#include <limits>

namespace L0 {
namespace Sysman {

std::unique_ptr<DrmNlApi> (*NetlinkRetiredPages::createDrmNlApi)() = []() { return std::make_unique<DrmNlApi>(); };

// Without the drm-ras family or a retired-pages node for the device, report
// it as unsupported, so the caller can fall back to the sysfs interface
static ze_result_t getRetiredPagesNodes(DrmNlApi *pDrmNl, const std::string &devicePciBdf, std::vector<uint32_t> &nodeIds) {
    std::vector<DrmRasNode> nodes;
    if (pDrmNl->listNodes(nodes) != ZE_RESULT_SUCCESS) {
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    for (const auto &node : nodes) {
        if (node.nodeType == DRM_RAS_NODE_TYPE_RETIRED_PAGES && node.deviceName == devicePciBdf) {
            nodeIds.push_back(node.nodeId);
        }
    }

    return nodeIds.empty() ? ZE_RESULT_ERROR_UNSUPPORTED_FEATURE : ZE_RESULT_SUCCESS;
}

ze_result_t NetlinkRetiredPages::getPages(const std::string &devicePciBdf, std::vector<MemPageInfo> &pageList) {
    auto pDrmNl = createDrmNlApi();
    std::vector<uint32_t> nodeIds;
    ze_result_t result = getRetiredPagesNodes(pDrmNl.get(), devicePciBdf, nodeIds);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    pageList.clear();
    for (const auto nodeId : nodeIds) {
        std::vector<DrmRetiredPage> pages;
        result = pDrmNl->getRetiredPages(nodeId, pages);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }

        for (const auto &page : pages) {
            MemPageInfo pageInfo = {};
            pageInfo.pageAddress = page.address;
            pageInfo.pageSize = static_cast<uint32_t>(page.size);
            pageInfo.pageStatus = (page.status == DRM_RAS_RETIRED_PAGE_STATUS_RETIRED) ? ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE
                                                                                       : ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE;
            pageList.push_back(pageInfo);
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t NetlinkRetiredPages::getMaxPages(const std::string &devicePciBdf, uint32_t *pMaxPages) {
    auto pDrmNl = createDrmNlApi();
    std::vector<uint32_t> nodeIds;
    ze_result_t result = getRetiredPagesNodes(pDrmNl.get(), devicePciBdf, nodeIds);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    uint64_t maxPages = 0;
    for (const auto nodeId : nodeIds) {
        uint64_t nodeMaxPages = 0;
        result = pDrmNl->getRetiredPagesInfo(nodeId, nodeMaxPages);
        if (result != ZE_RESULT_SUCCESS) {
            return result;
        }
        maxPages += nodeMaxPages;
    }

    *pMaxPages = static_cast<uint32_t>(std::min<uint64_t>(maxPages, std::numeric_limits<uint32_t>::max()));
    return ZE_RESULT_SUCCESS;
}

} // namespace Sysman
} // namespace L0
