/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/api/global_operations/linux/sysman_page_offline_util.h"

namespace L0 {
namespace Sysman {

std::unique_ptr<DrmNlApi> (*NetlinkPageOfflineUtil::createDrmNlApi)() = nullptr;

ze_result_t NetlinkPageOfflineUtil::getPageOfflineState(uint32_t *pCount, zes_intel_mem_page_info_exp2_t *pPageOfflineInfo) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t NetlinkPageOfflineUtil::getMaxOfflinePages(uint64_t *pMaxOfflinePages) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

} // namespace Sysman
} // namespace L0
