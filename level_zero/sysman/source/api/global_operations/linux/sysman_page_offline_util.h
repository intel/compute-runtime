/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/helpers/non_copyable_or_moveable.h"

#include "level_zero/zes_intel_gpu_sysman.h"

#include <cstdint>
#include <memory>

namespace L0 {
namespace Sysman {

class DrmNlApi;
class LinuxSysmanImp;

class NetlinkPageOfflineUtil : public NEO::NonCopyableAndNonMovableClass {
  public:
    NetlinkPageOfflineUtil(LinuxSysmanImp *pLinuxSysmanImp) : pLinuxSysmanImp(pLinuxSysmanImp) {}

    ze_result_t getPageOfflineState(uint64_t *pCount, zes_device_page_info_ext_t *pPageInfo);
    ze_result_t getMaxOfflinePages(uint64_t *pMaxOfflinePages);

    static std::unique_ptr<DrmNlApi> (*createDrmNlApi)();

  protected:
    LinuxSysmanImp *pLinuxSysmanImp = nullptr;
};

} // namespace Sysman
} // namespace L0
