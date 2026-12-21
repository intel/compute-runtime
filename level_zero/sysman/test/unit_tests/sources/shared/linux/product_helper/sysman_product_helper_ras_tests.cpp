/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/string.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/os_interface/linux/sys_calls_linux_ult.h"

#include "level_zero/sysman/source/api/ras/linux/ras_util/sysman_ras_util.h"
#include "level_zero/sysman/source/shared/linux/nl_api/sysman_drm_ras_types.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/ras/linux/mock_sysman_ras.h"

#include <algorithm>

namespace L0 {
namespace Sysman {
namespace ult {

using SysmanProductHelperRasTest = SysmanDeviceFixture;

class MockLinuxRasSources : public L0::Sysman::LinuxRasSources {
  public:
    ze_result_t getConfigReturnStatus = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    ze_result_t setConfigReturnStatus = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    ze_result_t stateReturnStatus = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    ze_result_t stateExpReturnStatus = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    ze_result_t stateExp2ReturnStatus = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
    ze_result_t osRasGetState(zes_ras_state_t &state, ze_bool_t clear) override { return stateReturnStatus; }
    ze_result_t osRasGetStateExp(uint32_t numCategoriesRequested, zes_ras_state_exp_t *pState) override { return stateExpReturnStatus; }
    uint32_t osRasGetCategoryCount() override { return 0u; }
    ze_result_t osRasClearStateExp(zes_ras_error_category_exp_t category) override { return ZE_RESULT_ERROR_UNSUPPORTED_FEATURE; }
    ze_result_t osRasGetStateExp2(const uint32_t categoryCount, const zes_ras_error_category_exp_t *pCategories, zes_ras_state_exp2_t *pStates) override { return stateExp2ReturnStatus; }
    std::vector<zes_ras_error_category_exp_t> getSupportedErrorCategoriesExp() override { return {}; }
    ze_result_t osRasSetConfigExp(const uint32_t count, const zes_ras_config_exp_t *pConfig) override { return setConfigReturnStatus; }
    ze_result_t osRasGetConfigExp(const uint32_t count, zes_ras_config_exp_t *pConfig) override { return getConfigReturnStatus; }
};

using SysmanProductHelperRasTestPvc = SysmanPlatformFixture<SysmanProductHelperRasTest, IGFX_PVC>;

TEST_F(SysmanProductHelperRasTestPvc, GivenSysmanProductHelperInstanceWhenQueryingHbmRasInterfaceThenVerifyProperInterfaceIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_EQ(RasInterfaceType::gsc, pSysmanProductHelper->getHbmRasUtilInterface());
}

using SysmanProductHelperRasTestDg2 = SysmanPlatformFixture<SysmanProductHelperRasTest, IGFX_DG2>;

TEST_F(SysmanProductHelperRasTestDg2, GivenSysmanProductHelperInstanceWhenQueryingHbmRasInterfaceThenVerifyProperInterfaceIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_EQ(RasInterfaceType::none, pSysmanProductHelper->getHbmRasUtilInterface());
}

using SysmanProductHelperRasTestCri = SysmanPlatformFixture<SysmanProductHelperRasTest, IGFX_CRI>;

TEST_F(SysmanProductHelperRasTestCri, GivenSysmanProductHelperInstanceWhenQueryingRasInterfaceThenVerifyProperInterfacesAreReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_EQ(RasInterfaceType::netlink, pSysmanProductHelper->getGtRasUtilInterface());
    EXPECT_EQ(RasInterfaceType::netlink, pSysmanProductHelper->getHbmRasUtilInterface());
}

TEST_F(SysmanProductHelperRasTestPvc, GivenValidRasHandleWhenRequestingCountWithRasGetStateExpThenCountIsNotZero) {
    bool isSubDevice = true;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceGt>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));

    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetStateExp(&count, nullptr));
    EXPECT_EQ(4u, count);
}

using SysmanProductHelperRasTestDg1 = SysmanPlatformFixture<SysmanProductHelperRasTest, IGFX_DG1>;

TEST_F(SysmanProductHelperRasTestDg1, GivenValidRasHandleWhenRequestingCountWithRasGetStateExpThenCountIsNotZero) {
    bool isSubDevice = true;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceGt>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));

    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetStateExp(&count, nullptr));
    EXPECT_EQ(3u, count);
}

TEST_F(SysmanProductHelperRasTestPvc, GivenValidRasHandleAndRasSourcesWhenCallingRasGetStateThenSuccessIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    pPmuInterface->mockPmuReadAfterClear = true;
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceGt>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));

    zes_ras_state_t state = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetState(state, 0));
    EXPECT_EQ(state.category[ZES_RAS_ERROR_CAT_RESET], 0u);
    EXPECT_EQ(state.category[ZES_RAS_ERROR_CAT_PROGRAMMING_ERRORS], 0u);
    EXPECT_EQ(state.category[ZES_RAS_ERROR_CAT_DRIVER_ERRORS], 0u);
    EXPECT_EQ(state.category[ZES_RAS_ERROR_CAT_COMPUTE_ERRORS], correctableGrfErrorCount + correctableEuErrorCount + initialCorrectableComputeErrors);
    EXPECT_EQ(state.category[ZES_RAS_ERROR_CAT_NON_COMPUTE_ERRORS], 0u);
    EXPECT_EQ(state.category[ZES_RAS_ERROR_CAT_CACHE_ERRORS], 0u);
    EXPECT_EQ(state.category[ZES_RAS_ERROR_CAT_DISPLAY_ERRORS], 0u);
}

TEST_F(SysmanProductHelperRasTestPvc, GivenValidRasHandleAndRasSourcesWhenCallingRasGetStateStateExpThenSuccessIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    pPmuInterface->mockPmuReadAfterClear = true;
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceGt>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));

    uint32_t count = 2;
    std::vector<zes_ras_state_exp_t> rasStates(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetStateExp(&count, rasStates.data()));
    for (uint32_t i = 0; i < count; i++) {
        if (rasStates[i].category == ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS) {
            uint32_t expectedErrCount = correctableGrfErrorCount + correctableEuErrorCount + initialCorrectableComputeErrors;
            EXPECT_EQ(rasStates[i].errorCounter, expectedErrCount);
            break;
        } else if (rasStates[i].category == ZES_RAS_ERROR_CATEGORY_EXP_NON_COMPUTE_ERRORS) {
            uint32_t expectedErrCount = 0u;
            EXPECT_EQ(rasStates[i].errorCounter, expectedErrCount);
            break;
        }
    }
}

using SysmanProductHelperRasTestGtRasSupportedProduct = SysmanPlatformParamFixture<SysmanProductHelperRasTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperRasTestGtRasSupportedProduct, IsGtRasSupportedProduct);

TEST_P(SysmanProductHelperRasTestGtRasSupportedProduct, GivenSysmanProductHelperInstanceWhenQueryingGtRasInterfaceThenPmuIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_EQ(RasInterfaceType::pmu, pSysmanProductHelper->getGtRasUtilInterface());
}

TEST_P(SysmanProductHelperRasTestGtRasSupportedProduct, GivenGtRasUtilWhenCallingRasGetAndSetConfigExpThenUnsupportedFeatureIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    auto pRasUtil = RasUtil::create(pSysmanProductHelper->getGtRasUtilInterface(), pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, false, 0u);
    zes_ras_config_exp_t config = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pRasUtil->rasGetConfigExp(0, &config));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pRasUtil->rasSetConfigExp(0, &config));
}

using SysmanProductHelperRasTestWithGtRas = SysmanGtRasSupportFixture<SysmanProductHelperRasTest>;

TEST_F(SysmanProductHelperRasTest, GivenPmuRasUtilForCorrectableErrorTypeWhenCallingGetSupportedErrorCategoriesExpThenCorrectCategoriesAreReturned) {
    auto pRasUtil = std::make_unique<PmuRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, false, 0u);
    auto categories = pRasUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(3u, categories.size());
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_CACHE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_NON_COMPUTE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS));
}

TEST_F(SysmanProductHelperRasTest, GivenPmuRasUtilForUncorrectableErrorTypeWhenCallingGetSupportedErrorCategoriesExpThenCorrectCategoriesAreReturned) {
    auto pRasUtil = std::make_unique<PmuRasUtil>(ZES_RAS_ERROR_TYPE_UNCORRECTABLE, pLinuxSysmanImp, false, 0u);
    auto categories = pRasUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(7u, categories.size());
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_CACHE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_RESET));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_PROGRAMMING_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_NON_COMPUTE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_DRIVER_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_L3FABRIC_ERRORS));
}

TEST_F(SysmanProductHelperRasTest, GivenGscRasUtilWhenCallingGetSupportedErrorCategoriesExpThenMemoryErrorCategoryIsReturned) {
    auto pRasUtil = std::make_unique<GscRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    auto categories = pRasUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(1u, categories.size());
    EXPECT_EQ(ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS, categories[0]);
}

TEST_F(SysmanProductHelperRasTestCri, GivenNetlinkRasUtilWhenCallingGetSupportedErrorCategoriesExpThenAllCategoriesExceptScaleErrorsAreReturned) {
    auto pRasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[pRasUtil->rasNodeId] = {
        {0, "core-compute", 10, 0}, {0, "device-memory", 20, 0}, {0, "fabric", 30, 0}, {0, "scale", 40, 0}, {0, "pcie", 50, 0}, {0, "soc-internal", 60, 0}};
    auto categories = pRasUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(5u, categories.size());
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_FABRIC_ERRORS));
    EXPECT_EQ(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_SCALE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_SOC_INTERNAL_ERRORS));
    MockRasNetlinkUtil::rasErrorList.erase(pRasUtil->rasNodeId);
}

TEST_F(SysmanProductHelperRasTest, GivenSysmanProductHelperWhenCallingGetRasNetlinkSupportedErrorCategoriesThenEmptySetIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->getRasNetlinkSupportedErrorCategories().empty());
}

TEST_F(SysmanProductHelperRasTestWithGtRas, GivenLinuxRasImpWhenCallingOsRasGetSupportedCategoriesExpWithZeroCountThenCorrectCountIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImpCorr = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    uint32_t count = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImpCorr->osRasGetSupportedCategoriesExp(&count, nullptr));
    EXPECT_EQ(3u, count);

    auto pLinuxRasImpUncorr = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_UNCORRECTABLE, isSubDevice, subDeviceId);
    count = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImpUncorr->osRasGetSupportedCategoriesExp(&count, nullptr));
    EXPECT_EQ(7u, count);
}

TEST_F(SysmanProductHelperRasTestWithGtRas, GivenLinuxRasImpWhenCallingOsRasGetSupportedCategoriesExpWithNonZeroCountThenCategoriesArePopulated) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    uint32_t count = 3u;
    std::vector<zes_ras_error_category_exp_t> categories(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetSupportedCategoriesExp(&count, categories.data()));
    EXPECT_EQ(3u, count);
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_CACHE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_NON_COMPUTE_ERRORS));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS));
}

TEST_F(SysmanProductHelperRasTestWithGtRas, GivenLinuxRasImpWhenCallingOsRasGetSupportedCategoriesExpWithLowerCountThenRequestedCountIsPopulated) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_UNCORRECTABLE, isSubDevice, subDeviceId);
    uint32_t fullCount = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetSupportedCategoriesExp(&fullCount, nullptr));
    EXPECT_EQ(7u, fullCount);

    uint32_t partialCount = fullCount - 1u;
    std::vector<zes_ras_error_category_exp_t> categories(fullCount, ZES_RAS_ERROR_CATEGORY_EXP_FORCE_UINT32);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetSupportedCategoriesExp(&partialCount, categories.data()));
    EXPECT_EQ(fullCount - 1u, partialCount);
}

TEST_F(SysmanProductHelperRasTestPvc, GivenLinuxRasImpWithHbmSourceWhenCallingOsRasGetSupportedCategoriesExpThenMemoryErrorCategoryIsIncluded) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->supportedErrorCategoriesExp.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceGt>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));
    for (const auto &rasSource : pLinuxRasImp->rasSources) {
        auto cats = rasSource->getSupportedErrorCategoriesExp();
        pLinuxRasImp->supportedErrorCategoriesExp.insert(pLinuxRasImp->supportedErrorCategoriesExp.end(), cats.begin(), cats.end());
    }

    uint32_t count = 0u;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetSupportedCategoriesExp(&count, nullptr));
    EXPECT_EQ(4u, count);

    std::vector<zes_ras_error_category_exp_t> categories(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetSupportedCategoriesExp(&count, categories.data()));
    EXPECT_NE(categories.end(), std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS));
}

TEST_F(SysmanProductHelperRasTestCri, GivenSysmanProductHelperInstanceWhenCallingIsNetlinkEventSupportedThenTrueValueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_TRUE(pSysmanProductHelper->isNetlinkEventSupported());
}

TEST_F(SysmanProductHelperRasTest, GivenSysmanProductHelperInstanceWhenCallingIsNetlinkEventSupportedThenFalseValueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    EXPECT_FALSE(pSysmanProductHelper->isNetlinkEventSupported());
}

TEST_F(SysmanProductHelperRasTest, GivenPmuRasUtilWhenGroupFdIsInvalidAndCallingRasGetStateExp2ThenDependencyUnavailableIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pFsAccess->mockReadDirectoryWithoutRasEvents = true;
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    auto pRasUtil = std::make_unique<PmuRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, false, 0u);
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, pRasUtil->rasGetStateExp2(1u, &category, &state2));
}

TEST_F(SysmanProductHelperRasTest, GivenPmuRasUtilWhenPmuReadFailsAndCallingRasGetStateExp2ThenUnknownErrorIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    pPmuInterface->mockPmuReadResult = true;
    pPmuInterface->mockErrorNumber = EIO;
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    auto pRasUtil = std::make_unique<PmuRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, false, 0u);
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, pRasUtil->rasGetStateExp2(1u, &category, &state2));
}

TEST_F(SysmanProductHelperRasTest, GivenPmuRasUtilWhenCallingRasGetStateExp2WithUnsupportedCategoryThenZeroCounterIsReturned) {
    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    pPmuInterface->mockPmuReadAfterClear = true;
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    auto pRasUtil = std::make_unique<PmuRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, false, 0u);
    // ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS is not in correctable PMU category map
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pRasUtil->rasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(state2.errorCounter, 0u);
}

TEST_F(SysmanProductHelperRasTest, GivenGscRasUtilWhenCallingRasGetStateExp2WithMemoryErrorCategoryThenSuccessAndValidCounterIsReturned) {
    auto pFwInterface = std::make_unique<MockRasFwInterface>();
    pFwInterface->mockMemorySuccess = true;
    VariableBackup<L0::Sysman::FirmwareUtil *> fwBackup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = pFwInterface.get();

    auto pRasUtil = std::make_unique<GscRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pRasUtil->rasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(state2.errorCounter, hbmCorrectableErrorCount);
}

TEST_F(SysmanProductHelperRasTest, GivenGscRasUtilWhenCallingRasGetStateExp2WithNonMemoryErrorCategoryThenZeroCounterIsReturned) {
    auto pFwInterface = std::make_unique<MockRasFwInterface>();
    pFwInterface->mockMemorySuccess = true;
    VariableBackup<L0::Sysman::FirmwareUtil *> fwBackup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = pFwInterface.get();

    auto pRasUtil = std::make_unique<GscRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pRasUtil->rasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(state2.errorCounter, 0u);
}

TEST_F(SysmanProductHelperRasTest, GivenGscRasUtilWhenFwCallFailsAndCallingRasGetStateExp2ThenErrorIsReturned) {
    auto pFwInterface = std::make_unique<MockRasFwInterface>();
    VariableBackup<L0::Sysman::FirmwareUtil *> fwBackup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = pFwInterface.get();

    auto pRasUtil = std::make_unique<GscRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pRasUtil->rasGetStateExp2(1u, &category, &state2));
}

TEST_F(SysmanProductHelperRasTest, GivenGscRasUtilWhenCallingRasGetStateExp2WithNonMemoryErrorCategoryAndFwFailsThenSuccessAndZeroCounterIsReturned) {
    auto pFwInterface = std::make_unique<MockRasFwInterface>();
    VariableBackup<L0::Sysman::FirmwareUtil *> fwBackup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = pFwInterface.get();

    auto pRasUtil = std::make_unique<GscRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pRasUtil->rasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(0u, state2.errorCounter);
}

TEST_F(SysmanProductHelperRasTest, GivenGscRasUtilWhenCallingRasGetStateExp2WithMixedCategoriesIncludingMemoryThenMemoryCounterIsValidAndOthersAreZero) {
    auto pFwInterface = std::make_unique<MockRasFwInterface>();
    pFwInterface->mockMemorySuccess = true;
    VariableBackup<L0::Sysman::FirmwareUtil *> fwBackup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = pFwInterface.get();

    auto pRasUtil = std::make_unique<GscRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    std::vector<zes_ras_error_category_exp_t> categories = {ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS};
    std::vector<zes_ras_state_exp2_t> states(categories.size());
    EXPECT_EQ(ZE_RESULT_SUCCESS, pRasUtil->rasGetStateExp2(static_cast<uint32_t>(categories.size()), categories.data(), states.data()));
    EXPECT_EQ(0u, states[0].errorCounter);
    EXPECT_EQ(hbmCorrectableErrorCount, states[1].errorCounter);
}

TEST_F(SysmanProductHelperRasTestWithGtRas, GivenLinuxRasImpWhenCallingOsRasGetStateExp2ForGtThenSuccessIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    pPmuInterface->mockPmuReadAfterClear = true;
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;
    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);

    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetStateExp2(1u, &category, &state2));
    uint64_t expectedErrCount = correctableGrfErrorCount + correctableEuErrorCount + initialCorrectableComputeErrors;
    EXPECT_EQ(state2.errorCounter, expectedErrCount);
}

TEST_F(SysmanProductHelperRasTestWithGtRas, GivenLinuxRasImpWhenCallingOsRasGetStateExp2WithUnsupportedCategoryForGtThenZeroCounterIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    pPmuInterface->mockPmuReadAfterClear = true;
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;
    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);

    // MEMORY_ERRORS is not in the correctable errorCategoryToEventCount (GT only tracks COMPUTE),
    // so the ternary false branch fires and errorCounter stays 0.
    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(state2.errorCounter, 0u);
}

TEST_F(SysmanProductHelperRasTestWithGtRas, GivenPmuOpenFailsWhenCallingOsRasGetStateExp2ForGtThenUnsupportedFeatureIsReturned) {

    VariableBackup<decltype(NEO::SysCalls::sysCallsReadlink)> mockReadLink(&NEO::SysCalls::sysCallsReadlink, [](const char *path, char *buf, size_t bufsize) -> int {
        constexpr size_t sizeofPath = sizeof("/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        strcpy_s(buf, sizeofPath, "/sys/devices/pci0000:00/0000:00:01.0/0000:01:00.0/0000:02:01.0/0000:03:00.0");
        return sizeofPath;
    });

    VariableBackup<decltype(NEO::SysCalls::sysCallsPread)> mockPread(&NEO::SysCalls::sysCallsPread, [](int fd, void *buf, size_t count, off_t offset) -> ssize_t {
        std::ostringstream oStream;
        oStream << pmuDriverType;
        std::string value = oStream.str();
        memcpy(buf, value.data(), count);
        return count;
    });

    VariableBackup<L0::Sysman::FsAccessInterface *> fsBackup(&pLinuxSysmanImp->pFsAccess);
    auto pFsAccess = std::make_unique<MockRasFsAccess>();
    pLinuxSysmanImp->pFsAccess = pFsAccess.get();

    VariableBackup<L0::Sysman::SysFsAccessInterface *> sysfsBackup(&pLinuxSysmanImp->pSysfsAccess);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    auto pPmuInterface = std::make_unique<MockRasPmuInterfaceImp>(pLinuxSysmanImp);
    pPmuInterface->mockPerfEvent = true;
    VariableBackup<L0::Sysman::PmuInterface *> pmuBackup(&pLinuxSysmanImp->pPmuInterface);
    pLinuxSysmanImp->pPmuInterface = pPmuInterface.get();

    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;
    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);

    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pLinuxRasImp->osRasGetStateExp2(1u, &category, &state2));
}

TEST_F(SysmanProductHelperRasTestPvc, GivenLinuxRasImpWhenCallingOsRasGetStateExp2ForHbmThenSuccessIsReturned) {
    auto pFwInterface = std::make_unique<MockRasFwInterface>();
    pFwInterface->mockMemorySuccess = true;
    VariableBackup<L0::Sysman::FirmwareUtil *> fwBackup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = pFwInterface.get();

    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImpCorr = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImpCorr->rasSources.clear();
    pLinuxRasImpCorr->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));

    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImpCorr->osRasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(state2.errorCounter, hbmCorrectableErrorCount);

    auto pLinuxRasImpUncorr = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_UNCORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImpUncorr->rasSources.clear();
    pLinuxRasImpUncorr->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_UNCORRECTABLE, isSubDevice, subDeviceId));

    state2.errorCounter = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImpUncorr->osRasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(state2.errorCounter, hbmUncorrectableErrorCount);
}

TEST_F(SysmanProductHelperRasTestPvc, GivenLinuxRasImpWhenCallingOsRasGetStateExp2WithNonMemoryErrorCategoryForHbmThenZeroCounterIsReturned) {
    auto pFwInterface = std::make_unique<MockRasFwInterface>();
    pFwInterface->mockMemorySuccess = true;
    VariableBackup<L0::Sysman::FirmwareUtil *> fwBackup(&pLinuxSysmanImp->pFwUtilInterface);
    pLinuxSysmanImp->pFwUtilInterface = pFwInterface.get();

    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));

    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state2 = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetStateExp2(1u, &category, &state2));
    EXPECT_EQ(state2.errorCounter, 0u);
}

TEST_F(SysmanProductHelperRasTestPvc, GivenLinuxRasSourceHbmWhenCallingOsRasGetConfigExpThenUnsupportedFeatureIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;
    auto hbmSource = std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    zes_ras_config_exp_t config = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, hbmSource->osRasGetConfigExp(0, &config));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, hbmSource->osRasSetConfigExp(0, &config));
}

TEST_F(SysmanProductHelperRasTest, GivenGscRasUtilWhenCallingRasGetConfigExpThenUnsupportedFeatureIsReturned) {
    auto pRasUtil = std::make_unique<GscRasUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    zes_ras_config_exp_t config = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pRasUtil->rasGetConfigExp(0, &config));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pRasUtil->rasSetConfigExp(0, &config));
}

TEST_F(SysmanProductHelperRasTestPvc, GivenLinuxRasImpWithHbmSourceWhenCallingOsRasGetConfigExpThenUnsupportedFeatureIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<L0::Sysman::LinuxRasSourceHbm>(pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId));

    zes_ras_config_exp_t config = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pLinuxRasImp->osRasGetConfigExp(0, &config));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pLinuxRasImp->osRasSetConfigExp(0, &config));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetConfigExpSucceedsThenSuccessIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    auto mockSource = std::make_unique<MockLinuxRasSources>();
    mockSource->getConfigReturnStatus = ZE_RESULT_SUCCESS;
    mockSource->setConfigReturnStatus = ZE_RESULT_SUCCESS;
    pLinuxRasImp->rasSources.push_back(std::move(mockSource));

    zes_ras_config_exp_t config = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasGetConfigExp(0, &config));
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxRasImp->osRasSetConfigExp(0, &config));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetConfigExpFailsThenErrorIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    auto mockSource = std::make_unique<MockLinuxRasSources>();
    mockSource->getConfigReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    mockSource->setConfigReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    pLinuxRasImp->rasSources.push_back(std::move(mockSource));

    zes_ras_config_exp_t config = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, pLinuxRasImp->osRasGetConfigExp(0, &config));
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, pLinuxRasImp->osRasSetConfigExp(0, &config));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetStateAndSourceReturnsInsufficientPermissionsThenInsufficientPermissionsIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    auto mockSource = std::make_unique<MockLinuxRasSources>();
    mockSource->stateReturnStatus = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    pLinuxRasImp->rasSources.push_back(std::move(mockSource));

    zes_ras_state_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pLinuxRasImp->osRasGetState(state, false));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetStateAndSourceReturnsUnsupportedFeatureThenUnsupportedFeatureIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<MockLinuxRasSources>());

    zes_ras_state_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pLinuxRasImp->osRasGetState(state, false));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMixedMockSourcesWhenCallingOsRasGetStateThenInsufficientPermissionsIsPreserved) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();

    auto firstMockSource = std::make_unique<MockLinuxRasSources>();
    firstMockSource->stateReturnStatus = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    pLinuxRasImp->rasSources.push_back(std::move(firstMockSource));

    pLinuxRasImp->rasSources.push_back(std::make_unique<MockLinuxRasSources>());

    zes_ras_state_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pLinuxRasImp->osRasGetState(state, false));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetStateExpAndSourceReturnsUnsupportedFeatureThenDependencyUnavailableIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<MockLinuxRasSources>());

    uint32_t count = 1u;
    zes_ras_state_exp_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, pLinuxRasImp->osRasGetStateExp(&count, &state));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMixedMockSourcesWhenCallingOsRasGetStateExpThenInsufficientPermissionsIsPreserved) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();

    auto firstMockSource = std::make_unique<MockLinuxRasSources>();
    firstMockSource->stateExpReturnStatus = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    pLinuxRasImp->rasSources.push_back(std::move(firstMockSource));

    pLinuxRasImp->rasSources.push_back(std::make_unique<MockLinuxRasSources>());

    uint32_t count = 1u;
    zes_ras_state_exp_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pLinuxRasImp->osRasGetStateExp(&count, &state));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetStateExp2AndSourceReturnsUnsupportedFeatureThenUnsupportedFeatureIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    pLinuxRasImp->rasSources.push_back(std::make_unique<MockLinuxRasSources>());

    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pLinuxRasImp->osRasGetStateExp2(1u, &category, &state));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMixedMockSourcesWhenCallingOsRasGetStateExp2ThenInsufficientPermissionsIsPreserved) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();

    auto firstMockSource = std::make_unique<MockLinuxRasSources>();
    firstMockSource->stateExp2ReturnStatus = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    pLinuxRasImp->rasSources.push_back(std::move(firstMockSource));

    pLinuxRasImp->rasSources.push_back(std::make_unique<MockLinuxRasSources>());

    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pLinuxRasImp->osRasGetStateExp2(1u, &category, &state));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetStateExpAndSourceReturnsInsufficientPermissionsThenInsufficientPermissionsIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    auto mockSource = std::make_unique<MockLinuxRasSources>();
    mockSource->stateExpReturnStatus = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    pLinuxRasImp->rasSources.push_back(std::move(mockSource));

    uint32_t count = 1u;
    zes_ras_state_exp_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pLinuxRasImp->osRasGetStateExp(&count, &state));
}

TEST_F(SysmanProductHelperRasTest, GivenLinuxRasImpWithMockSourceWhenCallingOsRasGetStateExp2AndSourceReturnsInsufficientPermissionsThenInsufficientPermissionsIsReturned) {
    bool isSubDevice = false;
    uint32_t subDeviceId = 0u;

    auto pLinuxRasImp = std::make_unique<PublicLinuxRasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    pLinuxRasImp->rasSources.clear();
    auto mockSource = std::make_unique<MockLinuxRasSources>();
    mockSource->stateExp2ReturnStatus = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    pLinuxRasImp->rasSources.push_back(std::move(mockSource));

    zes_ras_error_category_exp_t category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    zes_ras_state_exp2_t state = {};
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pLinuxRasImp->osRasGetStateExp2(1u, &category, &state));
}

TEST_F(SysmanProductHelperRasTest, GivenValidRasHandleWhenCallingRasGetAndSetConfigExpThenUnsupportedFeatureIsReturned) {
    auto pRasImp = std::make_unique<RasImp>(pOsSysman, ZES_RAS_ERROR_TYPE_CORRECTABLE, false, 0);
    const uint32_t count = 0u;
    zes_ras_config_exp_t config = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pRasImp->rasGetConfigExp(count, &config));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pRasImp->rasSetConfigExp(count, &config));
}

TEST_F(SysmanProductHelperRasTest, GivenProductWithoutCperOnQuerySupportWhenCallingGetAndSetRasCperOnQueryExtThenUnsupportedFeatureIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(sysmanHwInfo.platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockRasSysfsAccess>();

    ze_bool_t enabled = false;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getRasCperOnQueryExt(pSysfsAccess.get(), &enabled));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->setRasCperOnQueryExt(pSysfsAccess.get(), true));
}

TEST_F(SysmanProductHelperRasTest, GivenProductWithoutCperOnQuerySupportWhenCallingRasGetAndSetCperOnQueryExtThenUnsupportedFeatureIsReturned) {
    ze_bool_t enabled = false;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, SysmanDevice::rasGetCperOnQueryExt(pSysmanDevice->toHandle(), &enabled));
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, SysmanDevice::rasSetCperOnQueryExt(pSysmanDevice->toHandle(), true));
}

TEST_F(SysmanProductHelperRasTest, GivenNetlinkRasUtilInterfaceWhenCallingRasGetCategoryCountThenValidCategoryCountIsReturned) {

    uint32_t subDeviceId = 0;
    zes_ras_error_type_t errorType = ZES_RAS_ERROR_TYPE_CORRECTABLE;
    auto pNetlinkRasUtil = std::make_unique<NetlinkRasUtil>(errorType, pLinuxSysmanImp, subDeviceId);
    EXPECT_EQ(pNetlinkRasUtil->rasGetCategoryCount(), 0u);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
