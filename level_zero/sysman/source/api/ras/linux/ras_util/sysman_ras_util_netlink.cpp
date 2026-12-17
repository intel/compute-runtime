/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"

#include "level_zero/sysman/source/api/ras/linux/ras_util/sysman_ras_util.h"
#include "level_zero/sysman/source/api/ras/linux/sysman_os_ras_imp.h"
#include "level_zero/sysman/source/shared/linux/nl_api/sysman_drm_nl_api.h"
#include "level_zero/sysman/source/shared/linux/sysman_fs_access_interface.h"
#include "level_zero/sysman/source/shared/linux/zes_os_sysman_imp.h"

#include <algorithm>

namespace L0 {
namespace Sysman {

std::vector<DrmRasNode> NetlinkRasUtil::rasNodes;
std::map<uint32_t, std::vector<DrmErrorCounter>> NetlinkRasUtil::rasErrorList;
std::mutex NetlinkRasUtil::rasNodesMutex;
std::mutex NetlinkRasUtil::rasErrorListMutex;
std::unique_ptr<DrmNlApi> (*NetlinkRasUtil::createDrmNlApi)() = []() { return std::make_unique<DrmNlApi>(); };

ze_result_t NetlinkRasUtil::initializeRasNodes(DrmNlApi *pDrmNl) {
    std::lock_guard<std::mutex> lock(rasNodesMutex);
    if (rasNodes.empty()) {
        // listNodes may fill a partial list before failing; readers treat a non-empty rasNodes as complete
        std::vector<DrmRasNode> listedNodes;
        ze_result_t result = pDrmNl->listNodes(listedNodes);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                         "Failed to list netlink RAS nodes: 0x%x\n", result);
            return result;
        }
        rasNodes = std::move(listedNodes);
    }
    return ZE_RESULT_SUCCESS;
}

void NetlinkRasUtil::getSupportedRasErrorTypes(std::set<zes_ras_error_type_t> &errorType, LinuxSysmanImp *pLinuxSysmanImp, ze_bool_t isSubDevice, uint32_t subDeviceId) {
    auto pDrmNlApi = createDrmNlApi();

    // Populate rasNodes via initializeRasNodes if not already done.
    if (initializeRasNodes(pDrmNlApi.get()) != ZE_RESULT_SUCCESS) {
        return;
    }

    const std::string &devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();
    for (const auto &node : rasNodes) {
        // rasNodes holds the nodes of every device, and reading the error list of a node resumes its device
        if ((node.deviceName != devicePciBdf) || (node.nodeType != DRM_RAS_NODE_TYPE_ERROR_COUNTER)) {
            continue;
        }

        if (node.nodeName == "correctable-errors") {
            errorType.insert(ZES_RAS_ERROR_TYPE_CORRECTABLE);
        } else if (node.nodeName == "uncorrectable-errors") {
            errorType.insert(ZES_RAS_ERROR_TYPE_UNCORRECTABLE);
        } else {
            continue;
        }

        if (findCachedErrorList(node.nodeId) == nullptr) {
            std::vector<DrmErrorCounter> errorList;
            ze_result_t result = pDrmNlApi->getErrorsList(node.nodeId, errorList);
            if (result != ZE_RESULT_SUCCESS) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr,
                             "Failed to list netlink RAS errors of node %u: 0x%x\n", node.nodeId, result);
                continue;
            }
            std::lock_guard<std::mutex> lock(rasErrorListMutex);
            rasErrorList.try_emplace(node.nodeId, std::move(errorList));
        }
    }
}

const std::vector<DrmErrorCounter> *NetlinkRasUtil::findCachedErrorList(const uint32_t nodeId) {
    std::lock_guard<std::mutex> lock(rasErrorListMutex);
    const auto it = rasErrorList.find(nodeId);
    return (it != rasErrorList.end()) ? &it->second : nullptr;
}

ze_result_t NetlinkRasUtil::rasGetState(zes_ras_state_t &state, ze_bool_t clear) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t NetlinkRasUtil::rasGetStateExp(uint32_t numCategoriesRequested, zes_ras_state_exp_t *pState) {
    // Step 1: Get ErrorsList for this RAS node type (correctable or uncorrectable)
    std::vector<DrmErrorCounter> errorList;
    ze_result_t result = drmNl->getErrorsList(rasNodeId, errorList);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    // Step 2: Aggregate error counts based on category
    uint32_t categoryIdx = 0u;
    for (auto const &categoryToErrorPair : this->categoryToErrorNameMap) {
        if (categoryIdx >= numCategoriesRequested) {
            break;
        }

        uint64_t errorCountForCategory = 0;

        auto err = std::find_if(errorList.begin(), errorList.end(),
                                [&](const DrmErrorCounter &counter) -> bool {
                                    return (counter.errorName == categoryToErrorPair.second);
                                });

        if (err != errorList.end()) {
            errorCountForCategory += err->errorValue;
        }

        pState[categoryIdx].category = categoryToErrorPair.first;
        pState[categoryIdx].errorCounter = errorCountForCategory;
        categoryIdx++;
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t NetlinkRasUtil::rasGetStateExp2(const uint32_t count, const zes_ras_error_category_exp_t *pCategories, zes_ras_state_exp2_t *pStates) {
    std::vector<DrmErrorCounter> errorList;
    ze_result_t result = drmNl->getErrorsList(rasNodeId, errorList);
    if (result != ZE_RESULT_SUCCESS) {
        return result;
    }

    for (uint32_t i = 0; i < count; i++) {
        pStates[i].errorCounter = 0;
        auto it = this->categoryToErrorNameMap.find(pCategories[i]);
        if (it != this->categoryToErrorNameMap.end()) {
            auto err = std::find_if(errorList.begin(), errorList.end(),
                                    [&](const DrmErrorCounter &counter) -> bool {
                                        return counter.errorName == it->second;
                                    });
            if (err != errorList.end()) {
                pStates[i].errorCounter = err->errorValue;
            }
        }
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t NetlinkRasUtil::rasClearStateExp(zes_ras_error_category_exp_t category) {
    auto categoryToErrorNameIt = this->categoryToErrorNameMap.find(category);
    if (categoryToErrorNameIt == this->categoryToErrorNameMap.end()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): RAS error category not supported by Netlink and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }
    std::string_view errorName = categoryToErrorNameIt->second;

    const auto *cachedErrorList = findCachedErrorList(rasNodeId);
    if (cachedErrorList == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): No error list found for RAS node and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }
    const auto &errorList = *cachedErrorList;

    auto err = std::find_if(errorList.begin(), errorList.end(),
                            [&](const DrmErrorCounter &counter) -> bool {
                                return (counter.errorName == errorName);
                            });

    if (err == errorList.end()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): No error counter found for RAS error category and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }
    uint32_t errorId = err->errorId;
    return drmNl->clearErrorCounter(rasNodeId, errorId);
}

ze_result_t NetlinkRasUtil::rasGetConfigExp(const uint32_t count, zes_ras_config_exp_t *pConfig) {
    // Retrieve the cached Netlink error counters associated with this RAS node.
    // These counters are used to map a Level Zero RAS category to the
    // corresponding Netlink error ID required for threshold queries.
    const auto *cachedErrorList = findCachedErrorList(rasNodeId);
    if (cachedErrorList == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): No error list found for RAS node and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }

    const auto &errorList = *cachedErrorList;

    for (uint32_t i = 0; i < count; i++) {
        // Translate the requested RAS category into its corresponding Netlink error name.
        // Categories not supported by the netlink backend are skipped.
        auto categoryIt = this->categoryToErrorNameMap.find(pConfig[i].category);
        if (categoryIt == this->categoryToErrorNameMap.end()) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stdout, "Debug@ %s(): RAS category 0x%x not supported by Netlink, skipping \n", NEO_FUNCTION_NAME, pConfig[i].category);
            continue;
        }

        auto errIt = std::find_if(errorList.begin(), errorList.end(),
                                  [&](const DrmErrorCounter &counter) {
                                      return counter.errorName == categoryIt->second;
                                  });
        if (errIt == errorList.end()) {
            continue;
        }

        // Uncorrectable errors are reported with a fixed threshold of 1
        // and do not require a Netlink Get threshold query.
        if (rasErrorType == ZES_RAS_ERROR_TYPE_UNCORRECTABLE) {
            pConfig[i].threshold = 1u;
            continue;
        }

        // Query the current threshold configured for the corresponding Netlink error counter
        DrmErrorThreshold threshold = {};
        ze_result_t result = drmNl->getErrorThreshold(rasNodeId, errIt->errorId, threshold);
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): getErrorThreshold failed and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
            return result;
        }

        pConfig[i].threshold = static_cast<uint64_t>(threshold.threshold);
    }

    return ZE_RESULT_SUCCESS;
}

ze_result_t NetlinkRasUtil::rasSetConfigExp(const uint32_t count, const zes_ras_config_exp_t *pConfig) {
    // Threshold functionality is only supported for correctable errors.
    // Setting a threshold for uncorrectable errors is not supported.
    if (rasErrorType == ZES_RAS_ERROR_TYPE_UNCORRECTABLE) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): Setting config not supported for uncorrectable error type and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    }

    // For each requested category, look up the corresponding Netlink error name via categoryToErrorNameMap,
    // then find the matching error counter in the cached error list and call setErrorThreshold on the
    // Netlink interface.
    const auto *cachedErrorList = findCachedErrorList(rasNodeId);
    if (cachedErrorList == nullptr) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): No error list found for RAS node and returning error:0x%x \n", NEO_FUNCTION_NAME, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
        return ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    }
    const auto &errorList = *cachedErrorList;

    for (uint32_t i = 0; i < count; i++) {
        auto categoryIt = this->categoryToErrorNameMap.find(pConfig[i].category);
        if (categoryIt == this->categoryToErrorNameMap.end()) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stdout, "Debug@ %s(): RAS category 0x%x not supported by Netlink, skipping \n", NEO_FUNCTION_NAME, pConfig[i].category);
            continue;
        }

        auto errIt = std::find_if(errorList.begin(), errorList.end(),
                                  [&](const DrmErrorCounter &counter) {
                                      return counter.errorName == categoryIt->second;
                                  });
        if (errIt == errorList.end()) {
            continue;
        }

        ze_result_t result = drmNl->setErrorThreshold(rasNodeId, errIt->errorId, static_cast<uint32_t>(pConfig[i].threshold));
        if (result != ZE_RESULT_SUCCESS) {
            PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): setErrorThreshold failed and returning error:0x%x \n", NEO_FUNCTION_NAME, result);
            return result;
        }
    }
    return ZE_RESULT_SUCCESS;
}

NetlinkRasUtil::NetlinkRasUtil(zes_ras_error_type_t type, LinuxSysmanImp *pLinuxSysmanImp, uint32_t subdeviceId) : pLinuxSysmanImp(pLinuxSysmanImp), categoryToErrorNameMap(createCategoryToErrorNameMap(pLinuxSysmanImp)), rasErrorType(type) {
    std::string devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();

    drmNl = std::make_unique<DrmNlApi>();

    // Determine the appropriate node name based on RAS error type
    std::string targetNodeName = "";
    if (rasErrorType == ZES_RAS_ERROR_TYPE_CORRECTABLE) {
        targetNodeName = "correctable-errors";
    } else {
        targetNodeName = "uncorrectable-errors";
    }

    // Find the error counter node matching the target node name and device name from the static nodes list
    for (const auto &node : rasNodes) {
        if ((node.nodeName == targetNodeName) && (node.deviceName == devicePciBdf) && (node.nodeType == DRM_RAS_NODE_TYPE_ERROR_COUNTER)) {
            rasNodeId = node.nodeId;
            break;
        }
    }

    if (!isRasNodeResolved()) {
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Error@ %s(): No %s RAS node found for device %s \n", NEO_FUNCTION_NAME, targetNodeName.c_str(), devicePciBdf.c_str());
    }
    DEBUG_BREAK_IF(!isRasNodeResolved());
}

NetlinkRasUtil::~NetlinkRasUtil() = default;

} // namespace Sysman
} // namespace L0
