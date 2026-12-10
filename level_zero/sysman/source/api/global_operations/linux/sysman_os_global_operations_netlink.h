/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_imp.h"

#include <memory>
#include <string>
#include <vector>

namespace L0 {
namespace Sysman {
class DrmNlApi;

class NetlinkRetiredPages {
  public:
    static ze_result_t getPages(const std::string &devicePciBdf, std::vector<MemPageInfo> &pageList);
    static ze_result_t getMaxPages(const std::string &devicePciBdf, uint32_t *pMaxPages);
    static std::unique_ptr<DrmNlApi> (*createDrmNlApi)();
};

} // namespace Sysman
} // namespace L0
