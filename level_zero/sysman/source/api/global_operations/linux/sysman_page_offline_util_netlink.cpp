/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"

#include "level_zero/sysman/source/api/global_operations/linux/sysman_page_offline_util.h"
#include "level_zero/sysman/source/shared/linux/nl_api/sysman_drm_nl_api.h"
#include "level_zero/sysman/source/shared/linux/zes_os_sysman_imp.h"

#include <algorithm>
#include <vector>

namespace L0 {
namespace Sysman {

std::unique_ptr<DrmNlApi> (*NetlinkPageOfflineUtil::createDrmNlApi)() = []() { return std::make_unique<DrmNlApi>(); };

static zes_intel_mem_page_status_exp_t toPageStatus(uint32_t retiredPageStatus) {
    switch (retiredPageStatus) {
    case DRM_RAS_RETIRED_PAGE_STATUS_RETIRED:
        return ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    case DRM_RAS_RETIRED_PAGE_STATUS_PENDING:
        return ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE;
    case DRM_RAS_RETIRED_PAGE_STATUS_FAILED:
        return ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE;
    default:
        return ZES_INTEL_MEM_PAGE_STATUS_EXP_UNKNOWN;
    }
}

static ze_result_t getRetiredPagesNodeIds(DrmNlApi *pDrmNl, const std::string &devicePciBdf, std::vector<uint32_t> &nodeIds) {
    std::vector<DrmRasNode> nodeList = {};
    const ze_result_t result = pDrmNl->listNodes(nodeList);
    if (result != ZE_RESULT_SUCCESS) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to list drm-ras nodes and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
        return result;
    }

    for (const auto &node : nodeList) {
        if ((node.nodeType == DRM_RAS_NODE_TYPE_RETIRED_PAGES) && (node.deviceName == devicePciBdf)) {
            nodeIds.push_back(node.nodeId);
        }
    }

    return nodeIds.empty() ? ZE_RESULT_ERROR_UNSUPPORTED_FEATURE : ZE_RESULT_SUCCESS;
}

static ze_result_t readPages(const std::string &devicePciBdf, std::vector<DrmRetiredPage> &pages) {
    auto pDrmNl = NetlinkPageOfflineUtil::createDrmNlApi();
    std::vector<uint32_t> nodeIds = {};
    const ze_result_t nodeIdsResult = getRetiredPagesNodeIds(pDrmNl.get(), devicePciBdf, nodeIds);
    if (nodeIdsResult != ZE_RESULT_SUCCESS) {
        return nodeIdsResult;
    }

    for (const auto nodeId : nodeIds) {
        std::vector<DrmRetiredPage> retiredPages = {};
        const ze_result_t result = pDrmNl->getRetiredPages(nodeId, retiredPages);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to query retired pages and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
            return result;
        }

        pages.insert(pages.end(), retiredPages.begin(), retiredPages.end());
    }

    return ZE_RESULT_SUCCESS;
}

static ze_result_t reportPages(const std::vector<DrmRetiredPage> &pages, uint32_t *pCount, zes_intel_mem_page_info_exp2_t *pPageOfflineInfo) {
    const uint32_t pageCount = static_cast<uint32_t>(pages.size());
    if ((*pCount == 0) || (pPageOfflineInfo == nullptr)) {
        *pCount = pageCount;
        return ZE_RESULT_SUCCESS;
    }

    const uint32_t filledPageCount = std::min(*pCount, pageCount);
    for (uint32_t index = 0; index < filledPageCount; index++) {
        if (pPageOfflineInfo[index].pNext != nullptr) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): pPageOfflineInfo[%u].pNext is not nullptr and returning error:0x%x \n", NEO_FUNCTION_NAME, index, ZE_RESULT_ERROR_INVALID_ARGUMENT);
            return ZE_RESULT_ERROR_INVALID_ARGUMENT;
        }
    }

    *pCount = filledPageCount;
    for (uint32_t index = 0; index < filledPageCount; index++) {
        pPageOfflineInfo[index].pageAddress = pages[index].address;
        pPageOfflineInfo[index].pageSize = pages[index].size;
        pPageOfflineInfo[index].pageStatus = toPageStatus(pages[index].status);
        pPageOfflineInfo[index].pageOfflineCause = ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_DOUBLE_BIT_ECC_ERROR;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t NetlinkPageOfflineUtil::getPageOfflineState(uint32_t *pCount, zes_intel_mem_page_info_exp2_t *pPageOfflineInfo) {
    std::vector<DrmRetiredPage> pages = {};
    ze_result_t result = readPages(pLinuxSysmanImp->getDevicePciBdf(), pages);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    return reportPages(pages, pCount, pPageOfflineInfo);
}

ze_result_t NetlinkPageOfflineUtil::getMaxOfflinePages(uint64_t *pMaxOfflinePages) {
    auto pDrmNl = createDrmNlApi();
    std::vector<uint32_t> nodeIds = {};
    const ze_result_t nodeIdsResult = getRetiredPagesNodeIds(pDrmNl.get(), pLinuxSysmanImp->getDevicePciBdf(), nodeIds);
    if (nodeIdsResult != ZE_RESULT_SUCCESS) {
        return nodeIdsResult;
    }

    uint64_t maxPages = 0;
    for (const auto nodeId : nodeIds) {
        uint64_t nodeMaxPages = 0;
        const ze_result_t result = pDrmNl->getMaxRetiredPages(nodeId, nodeMaxPages);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Failed to query max retired pages and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
            return result;
        }
        maxPages += nodeMaxPages;
    }

    *pMaxOfflinePages = maxPages;

    return ZE_RESULT_SUCCESS;
}

} // namespace Sysman
} // namespace L0
