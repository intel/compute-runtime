/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/debug_helpers.h"

#include "level_zero/sysman/source/api/ras/linux/ras_util/sysman_ras_util.h"
#include "level_zero/sysman/source/api/ras/linux/sysman_os_ras_imp.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/shared/linux/zes_os_sysman_imp.h"

namespace L0 {
namespace Sysman {

LinuxRasSourceHbm::~LinuxRasSourceHbm() {
}

void LinuxRasSourceHbm::getSupportedRasErrorTypes(std::set<zes_ras_error_type_t> &errorType, OsSysman *pOsSysman, ze_bool_t isSubDevice, uint32_t subDeviceId) {
    LinuxSysmanImp *pLinuxSysmanImp = static_cast<LinuxSysmanImp *>(pOsSysman);
    auto pSysmanProductHelper = pLinuxSysmanImp->getSysmanProductHelper();
    auto rasUtilInterface = pSysmanProductHelper->getHbmRasUtilInterface();
    switch (rasUtilInterface) {
    case RasInterfaceType::gsc:
        GscRasUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
        break;
    default:
        PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stdout, "No Supported Ras Error Types for HBM \n", NEO_FUNCTION_NAME);
        break;
    }
}

ze_result_t LinuxRasSourceHbm::osRasGetState(zes_ras_state_t &state, ze_bool_t clear) {
    return pRasUtil->rasGetState(state, clear);
}

ze_result_t LinuxRasSourceHbm::osRasGetStateExp(uint32_t numCategoriesRequested, zes_ras_state_exp_t *pState) {
    return pRasUtil->rasGetStateExp(numCategoriesRequested, pState);
}

ze_result_t LinuxRasSourceHbm::osRasGetStateExp2(const uint32_t categoryCount, const zes_ras_error_category_exp_t *pCategories, zes_ras_state_exp2_t *pStates) {
    return pRasUtil->rasGetStateExp2(categoryCount, pCategories, pStates);
}

uint32_t LinuxRasSourceHbm::osRasGetCategoryCount() {
    return pRasUtil->rasGetCategoryCount();
}

std::vector<zes_ras_error_category_exp_t> LinuxRasSourceHbm::getSupportedErrorCategoriesExp() {
    return pRasUtil->getSupportedErrorCategoriesExp();
}

ze_result_t LinuxRasSourceHbm::osRasClearStateExp(zes_ras_error_category_exp_t category) {
    return pRasUtil->rasClearStateExp(category);
}

LinuxRasSourceHbm::LinuxRasSourceHbm(LinuxSysmanImp *pLinuxSysmanImp, zes_ras_error_type_t type, ze_bool_t isSubDevice, uint32_t subdeviceId) {
    auto pSysmanProductHelper = pLinuxSysmanImp->getSysmanProductHelper();
    pRasUtil = RasUtil::create(pSysmanProductHelper->getHbmRasUtilInterface(), pLinuxSysmanImp, type, isSubDevice, subdeviceId);
    UNRECOVERABLE_IF(pRasUtil == nullptr);
}

} // namespace Sysman
} // namespace L0
