/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper_hw.h"
#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper_hw.inl"
#include "level_zero/sysman/test/unit_tests/common/sysman_test_hw_info.h"

template class L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN>;

namespace L0::Sysman::ult {

ScopedGenericSysmanProductHelper::ScopedGenericSysmanProductHelper() {
    sysmanProductHelperFactory[IGFX_UNKNOWN] = SysmanProductHelperHw<IGFX_UNKNOWN>::create;
}

ScopedGenericSysmanProductHelper::~ScopedGenericSysmanProductHelper() {
    sysmanProductHelperFactory[IGFX_UNKNOWN] = nullptr;
}

} // namespace L0::Sysman::ult
