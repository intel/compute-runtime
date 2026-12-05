/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/api/ecc/sysman_ecc_imp.h"
#include "level_zero/sysman/source/shared/windows/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/shared/windows/zes_os_sysman_imp.h"

namespace L0 {
namespace Sysman {

bool EccImp::usesFirmwareForEcc(OsSysman *pOsSysman) {
    WddmSysmanImp *pWddmSysmanImp = static_cast<WddmSysmanImp *>(pOsSysman);
    return pWddmSysmanImp->getSysmanProductHelper()->isEccConfigurationSupported();
}

FirmwareUtil *EccImp::getFirmwareUtilInterface(OsSysman *pOsSysman) {
    WddmSysmanImp *pWddmSysmanImp = static_cast<WddmSysmanImp *>(pOsSysman);
    return pWddmSysmanImp->getFwUtilInterface();
}

ze_result_t EccImp::getEccAvailable(OsSysman *pOsSysman, ze_bool_t *pAvailable) {
    WddmSysmanImp *pWddmSysmanImp = static_cast<WddmSysmanImp *>(pOsSysman);
    return pWddmSysmanImp->getSysmanProductHelper()->getEccAvailable(pWddmSysmanImp, pAvailable);
}

ze_result_t EccImp::getEccConfigurable(OsSysman *pOsSysman, ze_bool_t *pConfigurable) {
    WddmSysmanImp *pWddmSysmanImp = static_cast<WddmSysmanImp *>(pOsSysman);
    return pWddmSysmanImp->getSysmanProductHelper()->getEccConfigurable(pWddmSysmanImp, pConfigurable);
}

ze_result_t EccImp::getEccState(OsSysman *pOsSysman, zes_device_ecc_properties_t *pState) {
    WddmSysmanImp *pWddmSysmanImp = static_cast<WddmSysmanImp *>(pOsSysman);
    return pWddmSysmanImp->getSysmanProductHelper()->getEccState(pWddmSysmanImp, pState);
}

} // namespace Sysman
} // namespace L0
