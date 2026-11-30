/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_netlink.h"

namespace L0 {
namespace Sysman {

std::unique_ptr<DrmNlApi> (*NetlinkRetiredPages::createDrmNlApi)() = []() { return std::unique_ptr<DrmNlApi>(); };

ze_result_t NetlinkRetiredPages::getPages(const std::string &devicePciBdf, std::vector<MemPageInfo> &pageList) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

ze_result_t NetlinkRetiredPages::getMaxPages(const std::string &devicePciBdf, uint32_t *pMaxPages) {
    return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
}

} // namespace Sysman
} // namespace L0
