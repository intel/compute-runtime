/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"

#include "level_zero/sysman/source/api/ras/linux/ras_util/sysman_ras_util.h"
#include "level_zero/sysman/source/api/ras/linux/sysman_os_ras_imp.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper_hw.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/nl_api/mock_nl_api.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/nl_api/mock_sysman_drm_nl_api.h"

#include <algorithm>
#include <map>
#include <set>

namespace L0 {
namespace Sysman {
namespace ult {

class MockRasNetlinkUtil : public NetlinkRasUtil {
  public:
    using NetlinkRasUtil::drmNl;
    using NetlinkRasUtil::invalidRasNodeId;
    using NetlinkRasUtil::pLinuxSysmanImp;
    using NetlinkRasUtil::rasErrorList;
    using NetlinkRasUtil::rasNodeId;
    using NetlinkRasUtil::rasNodes;
    MockRasNetlinkUtil(zes_ras_error_type_t type, L0::Sysman::LinuxSysmanImp *pLinuxSysmanImp, uint32_t subdeviceId) : NetlinkRasUtil(type, pLinuxSysmanImp, subdeviceId) {}
    ~MockRasNetlinkUtil() override = default;
};

struct MockSysmanProductHelperRasNetlink : public L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN> {
    const std::set<zes_ras_error_category_exp_t> &getRasNetlinkSupportedErrorCategories() override { return mockSupportedErrorCategories; }
    std::set<zes_ras_error_category_exp_t> mockSupportedErrorCategories = {
        ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS,
        ZES_RAS_ERROR_CATEGORY_EXP_FABRIC_ERRORS,
        ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS,
        ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS,
        ZES_RAS_ERROR_CATEGORY_EXP_SCALE_ERRORS,
        ZES_RAS_ERROR_CATEGORY_EXP_SOC_INTERNAL_ERRORS};
};

class SysmanRasNetlinkFixture : public SysmanDeviceFixture {

  protected:
    static constexpr uint32_t correctableNodeId = 3u;
    static constexpr uint32_t uncorrectableNodeId = 4u;
    std::unique_ptr<MockRasNetlinkUtil> pRasNetlinkUtil = nullptr;
    std::unique_ptr<MockDrmNlApi> drmNlApi = nullptr;
    std::unique_ptr<DrmNlApi> pDrmNlApiOriginal = nullptr;
    std::unique_ptr<SysmanProductHelper> pSysmanProductHelper = std::make_unique<MockSysmanProductHelperRasNetlink>();
    zes_ras_error_type_t errorType;
    std::vector<DrmRasNode> originalRasNodes = MockRasNetlinkUtil::rasNodes;
    std::map<uint32_t, std::vector<DrmErrorCounter>> originalRasErrorList = MockRasNetlinkUtil::rasErrorList;
    VariableBackup<decltype(NetlinkRasUtil::createDrmNlApi)> createDrmNlApiBackup{&NetlinkRasUtil::createDrmNlApi};

    static std::unique_ptr<DrmNlApi> createMockDrmNlApiWithErrorList() {
        auto mockApi = std::make_unique<MockDrmNlApi>("testCard");
        mockApi->getMockErrorList = true;
        return mockApi;
    }

    static std::unique_ptr<DrmNlApi> createMockDrmNlApiFailingGetErrorsList() {
        auto mockApi = std::make_unique<MockDrmNlApi>("testCard");
        mockApi->getErrorsListReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
        return mockApi;
    }

  public:
    void SetUp() override {
        SysmanDeviceFixture::SetUp();
        std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);
        errorType = ZES_RAS_ERROR_TYPE_CORRECTABLE;
        std::string devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();
        MockRasNetlinkUtil::rasNodes = {{correctableNodeId, devicePciBdf, "correctable-errors", 1},
                                        {uncorrectableNodeId, devicePciBdf, "uncorrectable-errors", 1}};
        drmNlApi = std::make_unique<MockDrmNlApi>("testCard");
        drmNlApi->getMockErrorList = true;
        pRasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(errorType, pLinuxSysmanImp, 0u);
        pDrmNlApiOriginal = std::move(pRasNetlinkUtil->drmNl);
        pRasNetlinkUtil->drmNl = std::move(drmNlApi);
    }

    void TearDown() override {
        pRasNetlinkUtil->drmNl = std::move(pDrmNlApiOriginal);
        MockRasNetlinkUtil::rasNodes = std::move(originalRasNodes);
        MockRasNetlinkUtil::rasErrorList = std::move(originalRasErrorList);
        std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);
        SysmanDeviceFixture::TearDown();
    }
};

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceWhenCallingRasGetStateThenUnsupportedFeatureIsReturned) {
    zes_ras_state_t state = {};
    auto result = pRasNetlinkUtil->rasGetState(state, true);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndLoadEntryPointsFailsWhenCallingRasGetStateExpThenErrorIsReturned) {
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->getErrorsListReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    pRasNetlinkUtil->drmNl = std::move(pDrmNlApi);
    uint32_t numCategories = 1u;
    std::vector<zes_ras_state_exp_t> state(numCategories);
    auto result = pRasNetlinkUtil->rasGetStateExp(numCategories, state.data());
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndValidErrorsAreFetchedWhenCallingRasGetStateExpThenSuccessAndValidErrorCountIsReturned) {
    uint32_t numCategories = 6u;
    std::vector<zes_ras_state_exp_t> state(numCategories);
    auto result = pRasNetlinkUtil->rasGetStateExp(numCategories, state.data());
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    // categoryToListOfErrors is sorted by key: COMPUTE(3) first, MEMORY(7) second
    EXPECT_EQ(state[0].category, ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS);
    EXPECT_EQ(state[0].errorCounter, 10u);
    EXPECT_EQ(state[1].category, ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS);
    EXPECT_EQ(state[1].errorCounter, 0u); // device_memory not in mock data
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndValidUncorrectableErrorsAreFetchedWhenCallingRasGetStateExpThenSuccessAndValidErrorCountIsReturned) {

    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_UNCORRECTABLE, pLinuxSysmanImp, 0u);
    auto localDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    localDrmNlApi->getMockErrorList = true;
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(localDrmNlApi);

    uint32_t numCategories = 6u;
    std::vector<zes_ras_state_exp_t> state(numCategories);
    auto result = rasNetlinkUtil->rasGetStateExp(numCategories, state.data());
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    // categoryToListOfErrors is sorted by key: COMPUTE(3) first, MEMORY(7) second
    EXPECT_EQ(state[0].category, ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS);
    EXPECT_EQ(state[0].errorCounter, 10u);
    EXPECT_EQ(state[1].category, ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS);
    EXPECT_EQ(state[1].errorCounter, 0u); // device_memory not in mock data
    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNetlinkUtilInterfaceWhenCallingRasGetCategoryCountCategoryForCorrectableErrorsThenValidCountIsReturned) {
    std::unique_ptr<NetlinkRasUtil> rasNetlinkUtil(new NetlinkRasUtil(errorType, pLinuxSysmanImp, 0u));
    auto errorCategoryCount = rasNetlinkUtil->rasGetCategoryCount();
    EXPECT_EQ(6u, errorCategoryCount);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNetlinkUtilInterfaceWhenCallingRasGetCategoryCountCategoryForUncorrectableErrorsThenValidCountIsReturned) {
    errorType = ZES_RAS_ERROR_TYPE_UNCORRECTABLE;
    std::unique_ptr<NetlinkRasUtil> rasNetlinkUtil(new NetlinkRasUtil(errorType, pLinuxSysmanImp, 0u));
    auto errorCategoryCount = rasNetlinkUtil->rasGetCategoryCount();
    EXPECT_EQ(6u, errorCategoryCount);
}

TEST_F(SysmanRasNetlinkFixture, GivenProductHelperSupportingSubsetOfCategoriesWhenCreatingNetlinkRasUtilThenOnlySupportedCategoriesAreExposed) {
    auto pMockProductHelper = static_cast<MockSysmanProductHelperRasNetlink *>(pLinuxSysmanImp->pSysmanProductHelper.get());
    pMockProductHelper->mockSupportedErrorCategories = {ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS};
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {0, "core-compute", 10, 0}, {0, "device-memory", 20, 0}, {0, "fabric", 30, 0}, {0, "scale", 40, 0}, {0, "pcie", 50, 0}, {0, "soc-internal", 60, 0}};

    EXPECT_EQ(2u, rasNetlinkUtil->rasGetCategoryCount());
    auto categories = rasNetlinkUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ((std::vector<zes_ras_error_category_exp_t>{ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS}), categories);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, rasNetlinkUtil->rasClearStateExp(ZES_RAS_ERROR_CATEGORY_EXP_SCALE_ERRORS));
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceWhenRasNodesIsEmptyAndListNodesFailsThenGetSupportedRasErrorTypesReturnsEmptySet) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    MockRasNetlinkUtil::rasNodes.clear();

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 0u);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceWhenCallingGetSupportedRasErrorTypesThenSupportedErrorTypesAreReturned) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    MockRasNetlinkUtil::rasNodes = {{0, "0000:00:02.0", "correctable-errors", 1},
                                    {1, "0000:00:02.0", "uncorrectable-errors", 1}};

    NetlinkRasUtil::createDrmNlApi = createMockDrmNlApiWithErrorList;

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 2u);
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_CORRECTABLE));
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_UNCORRECTABLE));
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceWhenRasNodesIsEmptyAndListNodesSucceedsThenGetSupportedRasErrorTypesReturnsValidTypes) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    MockRasNetlinkUtil::rasNodes.clear();

    NetlinkRasUtil::createDrmNlApi = []() -> std::unique_ptr<DrmNlApi> {
        auto mockApi = std::make_unique<MockDrmNlApi>("testCard");
        mockApi->mockListNodesReturnData = {{0, "0000:00:02.0", "correctable-errors", 1},
                                            {1, "0000:00:02.0", "uncorrectable-errors", 1}};
        mockApi->getMockErrorList = true;

        return mockApi;
    };

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 2u);
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_CORRECTABLE));
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_UNCORRECTABLE));
}

using SysmanRasNetlinkFixtureCri = SysmanPlatformFixture<SysmanRasNetlinkFixture, IGFX_CRI>;

TEST_F(SysmanRasNetlinkFixtureCri, GivenNetlinkGtRasInterfaceWhenGettingSupportedRasErrorTypesFromGtSourceThenNetlinkErrorTypesAreReturned) {
    NetlinkRasUtil::createDrmNlApi = createMockDrmNlApiWithErrorList;
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);
    std::set<zes_ras_error_type_t> errorType = {};
    LinuxRasSourceGt::getSupportedRasErrorTypes(errorType, pOsSysman, false, 0u);
    std::swap(pLinuxSysmanImp->pSysmanProductHelper, pSysmanProductHelper);

    EXPECT_EQ(errorType.size(), 2u);
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_CORRECTABLE));
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_UNCORRECTABLE));
}

TEST_F(SysmanRasNetlinkFixture, GivenListNodesFailsAfterReturningSomeNodesWhenInitializingRasNodesThenNoNodeIsCached) {
    MockDrmNlApi drmNlApi("testCard");
    drmNlApi.listNodesReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    drmNlApi.mockListNodesReturnData = {{0, "0000:00:02.0", "correctable-errors", 1}};

    MockRasNetlinkUtil::rasNodes.clear();

    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, NetlinkRasUtil::initializeRasNodes(&drmNlApi));
    EXPECT_TRUE(MockRasNetlinkUtil::rasNodes.empty());
}

TEST_F(SysmanRasNetlinkFixture, GivenGetErrorsListFailsWhenCallingGetSupportedRasErrorTypesThenErrorTypesAreReturnedWithoutCachingErrorListsAndNextCallFetchesThem) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    MockRasNetlinkUtil::rasErrorList.clear();

    NetlinkRasUtil::createDrmNlApi = createMockDrmNlApiFailingGetErrorsList;
    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 2u);
    EXPECT_TRUE(MockRasNetlinkUtil::rasErrorList.empty());

    errorType.clear();
    NetlinkRasUtil::createDrmNlApi = createMockDrmNlApiWithErrorList;
    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 2u);
    ASSERT_EQ(MockRasNetlinkUtil::rasErrorList.size(), 2u);
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.at(correctableNodeId).size(), 2u);
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.at(uncorrectableNodeId).size(), 2u);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNetlinkUtilInterfaceWhenCreatingRasUtilPtrThenValidPtrIsReturned) {
    auto rasInterfaceType = RasInterfaceType::netlink;
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;
    auto pRasUtil = RasUtil::create(rasInterfaceType, pLinuxSysmanImp, ZES_RAS_ERROR_TYPE_CORRECTABLE, isSubDevice, subDeviceId);
    EXPECT_NE(pRasUtil.get(), nullptr);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodesWithMatchingNodeNameAndDeviceNameWhenConstructingNetlinkRasUtilThenCorrectRasNodeIdIsSet) {
    MockRasNetlinkUtil::rasNodes = {{0, "0000:00:02.0", "correctable-errors", 1},
                                    {1, "0000:00:02.0", "uncorrectable-errors", 1}};

    auto rasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    EXPECT_EQ(rasUtil->rasNodeId, 0u);

    rasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_UNCORRECTABLE, pLinuxSysmanImp, 0u);
    EXPECT_EQ(rasUtil->rasNodeId, 1u);
}

TEST_F(SysmanRasNetlinkFixture, GivenNodeOfAnotherTypeWithTheSameNameBeforeTheErrorCounterNodeWhenConstructingNetlinkRasUtilThenTheErrorCounterNodeIdIsSet) {
    constexpr uint32_t otherTypeNodeId = 5u;
    constexpr uint32_t errorCounterNodeId = 6u;
    const std::string devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();
    MockRasNetlinkUtil::rasNodes = {{otherTypeNodeId, devicePciBdf, "correctable-errors", DRM_RAS_NODE_TYPE_RETIRED_PAGES},
                                    {errorCounterNodeId, devicePciBdf, "correctable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER}};

    auto rasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    EXPECT_EQ(rasUtil->rasNodeId, errorCounterNodeId);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodesWithMatchingNodeNameButNonMatchingDeviceNameWhenConstructingNetlinkRasUtilThenRasNodeIdIsInvalid) {
    MockRasNetlinkUtil::rasNodes = {{5, "0000:00:03.0", "correctable-errors", 1},
                                    {10, "0000:00:04.0", "uncorrectable-errors", 1}};

    auto rasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    EXPECT_EQ(rasUtil->rasNodeId, MockRasNetlinkUtil::invalidRasNodeId);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodesWithMatchingDeviceNameButNonMatchingNodeNameWhenConstructingNetlinkRasUtilThenRasNodeIdIsInvalid) {
    MockRasNetlinkUtil::rasNodes = {{7, "0000:00:02.0", "nonfatal-errors", 1},
                                    {8, "0000:00:02.0", "some-other-errors", 1}};

    auto rasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    EXPECT_EQ(rasUtil->rasNodeId, MockRasNetlinkUtil::invalidRasNodeId);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodesWithNonMatchingNodeNameAndDeviceNameWhenConstructingNetlinkRasUtilThenRasNodeIdIsInvalid) {
    MockRasNetlinkUtil::rasNodes = {{11, "0000:00:05.0", "nonfatal-errors", 1},
                                    {12, "0000:00:06.0", "some-other-errors", 1}};

    auto rasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    EXPECT_EQ(rasUtil->rasNodeId, MockRasNetlinkUtil::invalidRasNodeId);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodesWithMatchingDeviceNameButUnknownNodeNameWhenCallingGetSupportedRasErrorTypesThenNoTypesAreAdded) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    MockRasNetlinkUtil::rasNodes = {{0, "0000:00:02.0", "unknown-errors", 1}};

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 0u);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodeOfAnotherDeviceWhenCallingGetSupportedRasErrorTypesThenOnlyErrorTypesOfThisDeviceAreReturned) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    MockRasNetlinkUtil::rasNodes = {{correctableNodeId, pLinuxSysmanImp->getDevicePciBdf(), "correctable-errors", 1},
                                    {uncorrectableNodeId, "0000:00:03.0", "uncorrectable-errors", 1}};
    NetlinkRasUtil::createDrmNlApi = createMockDrmNlApiWithErrorList;

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 1u);
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_CORRECTABLE));
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodeWithErrorCounterNameButAnotherNodeTypeWhenCallingGetSupportedRasErrorTypesThenNoErrorTypeIsReturnedAndNoErrorListIsReadForIt) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    const std::string devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();
    MockRasNetlinkUtil::rasNodes = {{correctableNodeId, devicePciBdf, "correctable-errors", DRM_RAS_NODE_TYPE_RETIRED_PAGES},
                                    {uncorrectableNodeId, devicePciBdf, "uncorrectable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER}};
    MockRasNetlinkUtil::rasErrorList.clear();
    NetlinkRasUtil::createDrmNlApi = createMockDrmNlApiWithErrorList;

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);
    EXPECT_EQ(errorType.size(), 1u);
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_UNCORRECTABLE));
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.size(), 1u);
    EXPECT_TRUE(MockRasNetlinkUtil::rasErrorList.contains(uncorrectableNodeId));
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNodesOfAnotherDeviceAndARetiredPagesNodeWhenCallingGetSupportedRasErrorTypesThenOnlyTheErrorListsOfTheErrorCounterNodesOfThisDeviceAreRead) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    const std::string devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();
    MockRasNetlinkUtil::rasNodes = {{0, "0000:00:99.0", "correctable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER},
                                    {1, devicePciBdf, "correctable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER},
                                    {2, "0000:00:99.0", "uncorrectable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER},
                                    {3, devicePciBdf, "uncorrectable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER},
                                    {4, devicePciBdf, "retired-pages", DRM_RAS_NODE_TYPE_RETIRED_PAGES}};
    MockRasNetlinkUtil::rasErrorList.clear();
    NetlinkRasUtil::createDrmNlApi = createMockDrmNlApiWithErrorList;

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);

    EXPECT_EQ(2u, MockRasNetlinkUtil::rasErrorList.size());
    EXPECT_EQ(2u, MockRasNetlinkUtil::rasErrorList.at(1).size());
    EXPECT_EQ(2u, MockRasNetlinkUtil::rasErrorList.at(3).size());
}

TEST_F(SysmanRasNetlinkFixture, GivenNumCategoriesRequestedLessThanAvailableWhenCallingRasGetStateExpThenOnlyRequestedCategoriesArePopulated) {
    uint32_t numCategories = 1u;
    std::vector<zes_ras_state_exp_t> pState(numCategories);
    auto result = pRasNetlinkUtil->rasGetStateExp(numCategories, pState.data());
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(pState[0].errorCounter, 10u);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndEmptyErrorListWhenCallingRasGetStateExpThenSuccessIsReturnedWithZeroCounters) {
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->returnEmptyErrorList = true;
    pRasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    uint32_t numCategories = 2u;
    std::vector<zes_ras_state_exp_t> pState(numCategories);
    auto result = pRasNetlinkUtil->rasGetStateExp(numCategories, pState.data());
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(pState[0].category, ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS);
    EXPECT_EQ(pState[0].errorCounter, 0u);
    EXPECT_EQ(pState[1].category, ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS);
    EXPECT_EQ(pState[1].errorCounter, 0u);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNetlinkUtilInterfaceWhenRasErrorListCacheIsEmptyWhenCallingGetSupportedErrorCategoriesExpThenEmptyVectorIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList.erase(rasNetlinkUtil->rasNodeId);
    auto categories = rasNetlinkUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(0u, categories.size());
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNetlinkUtilInterfaceWhenCallingGetSupportedErrorCategoriesExpForCorrectableErrorsThenAllSixCategoriesAreReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {0, "core-compute", 10, 0}, {0, "device-memory", 20, 0}, {0, "fabric", 30, 0}, {0, "scale", 40, 0}, {0, "pcie", 50, 0}, {0, "soc-internal", 60, 0}};
    auto categories = rasNetlinkUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(6u, categories.size());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_SCALE_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_FABRIC_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_SOC_INTERNAL_ERRORS) != categories.end());
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNetlinkUtilInterfaceWhenCallingGetSupportedErrorCategoriesExpForUncorrectableErrorsThenAllSixCategoriesAreReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_UNCORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {0, "core-compute", 10, 0}, {0, "device-memory", 20, 0}, {0, "fabric", 30, 0}, {0, "scale", 40, 0}, {0, "pcie", 50, 0}, {0, "soc-internal", 60, 0}};
    auto categories = rasNetlinkUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(6u, categories.size());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_SCALE_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_PCIE_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_FABRIC_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_SOC_INTERNAL_ERRORS) != categories.end());
}

TEST_F(SysmanRasNetlinkFixture, GivenRasNetlinkUtilInterfaceWhenErrorListContainsSubsetOfCategoriesThenOnlyMatchingCategoriesAreReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {0, "core-compute", 10, 0},
        {0, "soc-internal", 20, 0}};
    auto categories = rasNetlinkUtil->getSupportedErrorCategoriesExp();
    EXPECT_EQ(2u, categories.size());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS) != categories.end());
    EXPECT_TRUE(std::find(categories.begin(), categories.end(), ZES_RAS_ERROR_CATEGORY_EXP_SOC_INTERNAL_ERRORS) != categories.end());
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndGetErrorListFailsWhenCallingRasGetStateExp2ThenErrorIsReturned) {
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->getErrorsListReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    pRasNetlinkUtil->drmNl = std::move(pDrmNlApi);
    std::vector<zes_ras_error_category_exp_t> categories = {ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS};
    std::vector<zes_ras_state_exp2_t> states(categories.size());
    auto result = pRasNetlinkUtil->rasGetStateExp2(static_cast<uint32_t>(categories.size()), categories.data(), states.data());
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceWhenCallingRasGetStateExp2ThenSuccessAndValidCounterIsReturned) {
    std::vector<zes_ras_error_category_exp_t> categories = {
        ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS,
        ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS,
    };
    std::vector<zes_ras_state_exp2_t> states(categories.size());
    auto result = pRasNetlinkUtil->rasGetStateExp2(static_cast<uint32_t>(categories.size()), categories.data(), states.data());
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(states[0].errorCounter, 10u);
    EXPECT_EQ(states[1].errorCounter, 0u);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceWhenCallingRasGetStateExp2WithCategoryNotInMapThenZeroCounterIsReturned) {
    std::vector<zes_ras_error_category_exp_t> categories = {ZES_RAS_ERROR_CATEGORY_EXP_CACHE_ERRORS};
    std::vector<zes_ras_state_exp2_t> states(categories.size());
    auto result = pRasNetlinkUtil->rasGetStateExp2(static_cast<uint32_t>(categories.size()), categories.data(), states.data());
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(states[0].errorCounter, 0u);
}

TEST_F(SysmanRasNetlinkFixture, GivenInvalidRasErrorCategoryWhenCallingRasClearStateExpThenErrorIsReturned) {
    std::unique_ptr<NetlinkRasUtil> rasNetlinkUtil(new NetlinkRasUtil(errorType, pLinuxSysmanImp, 0u));
    zes_ras_error_category_exp_t errorCat = ZES_RAS_ERROR_CATEGORY_EXP_L3FABRIC_ERRORS;
    auto result = rasNetlinkUtil->rasClearStateExp(errorCat);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndErrorListIsEmptyWhenCallingRasClearStateExpThenErrorIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList.erase(rasNetlinkUtil->rasNodeId);
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_error_category_exp_t errorCat = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    auto result = rasNetlinkUtil->rasClearStateExp(errorCat);
    EXPECT_EQ(result, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndClearErrorCounterFailsWithUnknownErrorWhenCallingRasClearStateExpThenUnknownErrorIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {0, "core-compute", 10, 0}, {0, "device-memory", 20, 0}, {0, "fabric", 30, 0}, {0, "scale", 40, 0}, {0, "pcie", 50, 0}, {0, "soc-internal", 60, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->clearErrorCounterReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_error_category_exp_t errorCat = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS;
    auto result = rasNetlinkUtil->rasClearStateExp(errorCat);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndErrorCounterNotFoundInErrorListWhenCallingRasClearStateExpThenErrorIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);

    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {0, "core-compute", 10, 0}, {0, "fabric", 30, 0}, {0, "scale", 40, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_error_category_exp_t errorCat = ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS;
    auto result = rasNetlinkUtil->rasClearStateExp(errorCat);
    EXPECT_EQ(result, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndErrorListNotFoundWhenCallingRasSetConfigExpThenDependencyUnavailableIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList.erase(rasNetlinkUtil->rasNodeId);
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 100};
    auto result = rasNetlinkUtil->rasSetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndValidConfigWhenCallingRasSetConfigExpThenSuccessIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {1, "core-compute", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 500};
    auto result = rasNetlinkUtil->rasSetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndUnknownCategoryWhenCallingRasSetConfigExpThenSuccessIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "core-compute", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_L3FABRIC_ERRORS, .threshold = 500};
    auto result = rasNetlinkUtil->rasSetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndCounterNotFoundWhenCallingRasSetConfigExpThenSuccessIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "device-memory", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 500};
    auto result = rasNetlinkUtil->rasSetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndSetThresholdFailsWhenCallingRasSetConfigExpThenErrorIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "core-compute", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->setErrorThresholdReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 500};
    auto result = rasNetlinkUtil->rasSetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndErrorListNotFoundWhenCallingRasGetConfigExpThenDependencyUnavailableIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList.erase(rasNetlinkUtil->rasNodeId);
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 0};
    auto result = rasNetlinkUtil->rasGetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndValidConfigWhenCallingRasGetConfigExpThenSuccessAndThresholdIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "core-compute", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->mockThresholdResponse.threshold = 200u;
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 0};
    auto result = rasNetlinkUtil->rasGetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(config.threshold, 200u);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndUnknownCategoryWhenCallingRasGetConfigExpThenSuccessIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "core-compute", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_L3FABRIC_ERRORS, .threshold = 0};
    auto result = rasNetlinkUtil->rasGetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndCounterNotFoundWhenCallingRasGetConfigExpThenSuccessIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "device-memory", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 0};
    auto result = rasNetlinkUtil->rasGetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenNetlinkRasUtilInterfaceAndGetThresholdFailsWhenCallingRasGetConfigExpThenErrorIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "core-compute", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->getErrorThresholdReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 0};
    auto result = rasNetlinkUtil->rasGetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenRasErrorListAlreadyPopulatedWhenCallingGetSupportedRasErrorTypesThenValidValuesAreReturned) {
    std::set<zes_ras_error_type_t> errorType = {};
    bool isSubDevice = false;
    uint32_t subDeviceId = 0;

    std::string devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();
    MockRasNetlinkUtil::rasNodes = {{0, devicePciBdf, "correctable-errors", 1},
                                    {1, devicePciBdf, "uncorrectable-errors", 1}};

    std::vector<DrmErrorCounter> prePopulatedList = {{0, "core-compute", 99, 0}};
    MockRasNetlinkUtil::rasErrorList[0] = prePopulatedList;
    MockRasNetlinkUtil::rasErrorList[1] = prePopulatedList;

    MockRasNetlinkUtil::getSupportedRasErrorTypes(errorType, pLinuxSysmanImp, isSubDevice, subDeviceId);

    EXPECT_EQ(errorType.size(), 2u);
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_CORRECTABLE));
    EXPECT_TRUE(errorType.contains(ZES_RAS_ERROR_TYPE_UNCORRECTABLE));

    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.count(0), 1u);
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.at(0).size(), 1u);
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.at(0).at(0).errorName, "core-compute");
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.count(1), 1u);
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.at(1).size(), 1u);
    EXPECT_EQ(MockRasNetlinkUtil::rasErrorList.at(1).at(0).errorName, "core-compute");
}

TEST_F(SysmanRasNetlinkFixture, GivenUncorrectableNetlinkRasUtilWhenCallingRasSetConfigExpThenUnsupportedFeatureIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_UNCORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {{1, "core-compute", 10, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t config = {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 500};
    auto result = rasNetlinkUtil->rasSetConfigExp(1, &config);
    EXPECT_EQ(result, ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenUncorrectableNetlinkRasUtilWhenCallingRasGetConfigExpThenSuccessAndThresholdOfOneIsReturned) {
    auto rasNetlinkUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_UNCORRECTABLE, pLinuxSysmanImp, 0u);
    MockRasNetlinkUtil::rasErrorList[rasNetlinkUtil->rasNodeId] = {
        {1, "core-compute", 10, 0}, {2, "device-memory", 20, 0}};
    auto pDrmNlApi = std::make_unique<MockDrmNlApi>("testCard");
    pDrmNlApi->mockThresholdResponse.threshold = 999u;
    auto drmNlApiOriginal = std::move(rasNetlinkUtil->drmNl);
    rasNetlinkUtil->drmNl = std::move(pDrmNlApi);

    zes_ras_config_exp_t configs[2] = {
        {.category = ZES_RAS_ERROR_CATEGORY_EXP_COMPUTE_ERRORS, .threshold = 0},
        {.category = ZES_RAS_ERROR_CATEGORY_EXP_MEMORY_ERRORS, .threshold = 0}};
    auto result = rasNetlinkUtil->rasGetConfigExp(2, configs);
    EXPECT_EQ(result, ZE_RESULT_SUCCESS);
    EXPECT_EQ(configs[0].threshold, 1u);
    EXPECT_EQ(configs[1].threshold, 1u);

    rasNetlinkUtil->drmNl = std::move(drmNlApiOriginal);
}

TEST_F(SysmanRasNetlinkFixture, GivenEmptyRasNodesWhenConstructingNetlinkRasUtilThenRasNodeIdIsInvalid) {
    MockRasNetlinkUtil::rasNodes.clear();

    auto rasUtil = std::make_unique<MockRasNetlinkUtil>(ZES_RAS_ERROR_TYPE_CORRECTABLE, pLinuxSysmanImp, 0u);
    EXPECT_EQ(rasUtil->rasNodeId, MockRasNetlinkUtil::invalidRasNodeId);
}

} // namespace ult
} // namespace Sysman
} // namespace L0
