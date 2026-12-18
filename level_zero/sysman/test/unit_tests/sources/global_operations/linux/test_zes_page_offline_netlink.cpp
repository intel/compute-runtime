/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_ostime.h"

#include "level_zero/sysman/source/api/global_operations/linux/sysman_page_offline_util.h"
#include "level_zero/sysman/source/shared/linux/nl_api/sysman_drm_nl_api.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/nl_api/mock_sysman_drm_nl_api.h"

#include <map>

namespace L0 {
namespace Sysman {
namespace ult {

class SysmanPageOfflineNetlinkFixture : public SysmanDeviceFixture {
  protected:
    static constexpr uint32_t retiredPagesNodeId = 7u;
    static constexpr uint32_t secondRetiredPagesNodeId = 8u;
    static constexpr uint32_t otherDeviceRetiredPagesNodeId = 9u;
    static constexpr const char *otherDevicePciBdf = "0000:ff:1f.7";

    std::string nodeDeviceName;
    uint32_t nodeType = 0;
    ze_result_t listNodesResult = ZE_RESULT_SUCCESS;
    ze_result_t retiredPagesResult = ZE_RESULT_SUCCESS;
    ze_result_t maxRetiredPagesResult = ZE_RESULT_SUCCESS;
    std::vector<DrmRetiredPage> retiredPages = {};
    uint64_t maxPages = 0;
    std::vector<DrmRasNode> extraNodes = {};
    std::map<uint32_t, std::vector<DrmRetiredPage>> retiredPagesPerNode = {};
    std::map<uint32_t, uint64_t> maxPagesPerNode = {};

    static SysmanPageOfflineNetlinkFixture *currentFixture;

    std::unique_ptr<NetlinkPageOfflineUtil> pPageOfflineUtil = nullptr;
    VariableBackup<decltype(NetlinkPageOfflineUtil::createDrmNlApi)> createDrmNlApiBackup{&NetlinkPageOfflineUtil::createDrmNlApi};

    std::unique_ptr<DrmNlApi> createMockDrmNlApi() {
        auto mockApi = std::make_unique<MockDrmNlApi>("testCard");
        mockApi->listNodesReturnStatus = listNodesResult;
        mockApi->mockListNodesReturnData = {{0, nodeDeviceName, "correctable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER},
                                            {retiredPagesNodeId, nodeDeviceName, "retired-pages", nodeType}};
        mockApi->mockListNodesReturnData.insert(mockApi->mockListNodesReturnData.end(), extraNodes.begin(), extraNodes.end());
        mockApi->getRetiredPagesReturnStatus = retiredPagesResult;
        mockApi->getMaxRetiredPagesReturnStatus = maxRetiredPagesResult;
        mockApi->mockRetiredPagesPerNode = retiredPagesPerNode;
        mockApi->mockRetiredPagesPerNode[retiredPagesNodeId] = retiredPages;
        mockApi->mockRetiredPagesMaxPerNode = maxPagesPerNode;
        mockApi->mockRetiredPagesMaxPerNode[retiredPagesNodeId] = maxPages;
        return mockApi;
    }

    void SetUp() override {
        SysmanDeviceFixture::SetUp();

        nodeDeviceName = pLinuxSysmanImp->getDevicePciBdf();
        nodeType = DRM_RAS_NODE_TYPE_RETIRED_PAGES;

        currentFixture = this;
        NetlinkPageOfflineUtil::createDrmNlApi = []() -> std::unique_ptr<DrmNlApi> {
            return currentFixture->createMockDrmNlApi();
        };

        pPageOfflineUtil = std::make_unique<NetlinkPageOfflineUtil>(pLinuxSysmanImp);
    }

    void TearDown() override {
        pPageOfflineUtil.reset();
        currentFixture = nullptr;
        SysmanDeviceFixture::TearDown();
    }

    uint64_t queryCount() {
        uint64_t count = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getPageOfflineState(&count, nullptr));
        return count;
    }

    std::vector<zes_device_page_info_ext_t> queryPages() {
        uint64_t count = queryCount();
        std::vector<zes_device_page_info_ext_t> pageInfo(count, {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT});
        EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getPageOfflineState(&count, pageInfo.data()));
        pageInfo.resize(count);
        return pageInfo;
    }
};

SysmanPageOfflineNetlinkFixture *SysmanPageOfflineNetlinkFixture::currentFixture = nullptr;

TEST_F(SysmanPageOfflineNetlinkFixture, GivenNoRetiredPagesNodeIsPublishedWhenQueryingPageOfflineStateThenUnsupportedFeatureIsReturned) {
    nodeType = DRM_RAS_NODE_TYPE_ERROR_COUNTER;
    uint64_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPageOfflineUtil->getPageOfflineState(&count, nullptr));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenNodeBelongsToAnotherDeviceWhenQueryingPageOfflineStateThenUnsupportedFeatureIsReturned) {
    nodeDeviceName = otherDevicePciBdf;
    uint64_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPageOfflineUtil->getPageOfflineState(&count, nullptr));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenSeveralRetiredPagesNodesWhenQueryingPageOfflineStateThenThePagesOfEveryNodeOfTheDeviceAreReported) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};
    extraNodes = {{otherDeviceRetiredPagesNodeId, otherDevicePciBdf, "retired-pages", DRM_RAS_NODE_TYPE_RETIRED_PAGES},
                  {secondRetiredPagesNodeId, nodeDeviceName, "second-retired-pages", DRM_RAS_NODE_TYPE_RETIRED_PAGES}};
    retiredPagesPerNode = {{secondRetiredPagesNodeId, {{0x3fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_PENDING}}},
                           {otherDeviceRetiredPagesNodeId, {{0x4fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}}}};

    auto pages = queryPages();
    ASSERT_EQ(2u, pages.size());
    EXPECT_EQ(0x2fc000000u, pages[0].pageAddress);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_OFFLINE, pages[0].pageStatus);
    EXPECT_EQ(0x3fc000000u, pages[1].pageAddress);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_PENDING_OFFLINE, pages[1].pageStatus);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenListNodesFailsWhenQueryingPageOfflineStateThenTheErrorIsReturned) {
    listNodesResult = ZE_RESULT_NOT_READY;
    uint64_t count = 0;
    EXPECT_EQ(ZE_RESULT_NOT_READY, pPageOfflineUtil->getPageOfflineState(&count, nullptr));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenListNodesFailsWhenQueryingMaxOfflinePagesThenTheErrorIsReturned) {
    listNodesResult = ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;
    uint64_t maxOfflinePages = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE, pPageOfflineUtil->getMaxOfflinePages(&maxOfflinePages));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenTheDumpFailsWhenFillingThePagesThenTheErrorIsReturnedAndNothingIsWritten) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};
    retiredPagesResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
    uint64_t count = 1;
    zes_device_page_info_ext_t pageInfo = {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pPageOfflineUtil->getPageOfflineState(&count, &pageInfo));
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0u, pageInfo.pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenTheDumpCarriesNoPagesWhenQueryingPageOfflineStateThenZeroPagesAndSuccessAreReturned) {
    EXPECT_EQ(0u, queryCount());
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenANonZeroCountAndNoArrayWhenQueryingPageOfflineStateThenTheCountOfAllPagesIsReturned) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};

    uint64_t count = 5;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getPageOfflineState(&count, nullptr));
    EXPECT_EQ(1u, count);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenPagesOfEveryStatusWhenFetchingThePagesThenEachPageIsReportedWithItsStatusAndADoubleBitEccCause) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                    {0x2fc001000, 0x2000, DRM_RAS_RETIRED_PAGE_STATUS_PENDING},
                    {0x2fc003000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_FAILED},
                    {0x2fc004000, 0x1000, 0xabcdu}};

    uint64_t count = 4;
    zes_device_page_info_ext_t initialPageInfo = {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT};
    initialPageInfo.pageOfflineCause = ZES_DEVICE_PAGE_OFFLINE_CAUSE_EXT_SINGLE_BIT_ECC_ERROR;
    std::vector<zes_device_page_info_ext_t> pageInfo(count, initialPageInfo);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getPageOfflineState(&count, pageInfo.data()));
    ASSERT_EQ(4u, count);

    EXPECT_EQ(0x2fc000000u, pageInfo[0].pageAddress);
    EXPECT_EQ(0x1000u, pageInfo[0].pageSize);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_OFFLINE, pageInfo[0].pageStatus);
    EXPECT_EQ(0x2fc001000u, pageInfo[1].pageAddress);
    EXPECT_EQ(0x2000u, pageInfo[1].pageSize);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_PENDING_OFFLINE, pageInfo[1].pageStatus);
    EXPECT_EQ(0x2fc003000u, pageInfo[2].pageAddress);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_ERROR_OFFLINE, pageInfo[2].pageStatus);
    EXPECT_EQ(0x2fc004000u, pageInfo[3].pageAddress);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_UNKNOWN, pageInfo[3].pageStatus);
    for (const auto &page : pageInfo) {
        EXPECT_EQ(ZES_DEVICE_PAGE_OFFLINE_CAUSE_EXT_DOUBLE_BIT_ECC_ERROR, page.pageOfflineCause);
    }
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenAFetchWithASmallerCountWhenFetchingThePagesThenOnlyThatManyPagesAreWritten) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                    {0x2fc001000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_PENDING},
                    {0x2fc002000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_FAILED}};

    uint64_t count = 1;
    std::vector<zes_device_page_info_ext_t> pageInfo(2, {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT});
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getPageOfflineState(&count, pageInfo.data()));
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0x2fc000000u, pageInfo[0].pageAddress);
    EXPECT_EQ(0u, pageInfo[1].pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenAFetchWithALargerCountWhenFetchingThePagesThenTheCountIsSetToThePagesWritten) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};

    uint64_t count = 3;
    std::vector<zes_device_page_info_ext_t> pageInfo(count, {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT});
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getPageOfflineState(&count, pageInfo.data()));
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0x2fc000000u, pageInfo[0].pageAddress);
    EXPECT_EQ(0u, pageInfo[1].pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenAnElementWithNonNullPNextWhenFetchingThePagesThenInvalidArgumentIsReturnedAndNothingIsWritten) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                    {0x2fc001000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};

    uint64_t count = 2;
    zes_device_page_info_ext_t extension = {};
    std::vector<zes_device_page_info_ext_t> pageInfo(count, {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT});
    pageInfo[1].pNext = &extension;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, pPageOfflineUtil->getPageOfflineState(&count, pageInfo.data()));
    EXPECT_EQ(2u, count);
    EXPECT_EQ(0u, pageInfo[0].pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenNonNullPNextOnElementBeyondThePagesAvailableWhenFetchingThePagesThenSuccessIsReturned) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};

    uint64_t count = 2;
    zes_device_page_info_ext_t extension = {};
    std::vector<zes_device_page_info_ext_t> pageInfo(count, {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT});
    pageInfo[1].pNext = &extension;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getPageOfflineState(&count, pageInfo.data()));
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0x2fc000000u, pageInfo[0].pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenAPageIsQueuedWhenItIsRetiredLaterThenTheNextQueryReportsTheNewStatus) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_PENDING}};
    auto pages = queryPages();
    ASSERT_EQ(1u, pages.size());
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_PENDING_OFFLINE, pages[0].pageStatus);

    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};
    pages = queryPages();
    ASSERT_EQ(1u, pages.size());
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_OFFLINE, pages[0].pageStatus);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenAPageLargerThan4GiBWhenFetchingThePagesThenTheFullSizeAndTheAddressAreReported) {
    retiredPages = {{0x2fc000000, 0x100000000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};
    auto pages = queryPages();
    ASSERT_EQ(1u, pages.size());
    EXPECT_EQ(0x100000000u, pages[0].pageSize);
    EXPECT_EQ(0x2fc000000u, pages[0].pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenRetiredPagesNodeWhenQueryingMaxOfflinePagesThenTheMaxPagesOfTheNodeIsReported) {
    maxPages = 64;
    uint64_t maxOfflinePages = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getMaxOfflinePages(&maxOfflinePages));
    EXPECT_EQ(64u, maxOfflinePages);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenSeveralRetiredPagesNodesWhenQueryingMaxOfflinePagesThenTheSumOfTheMaxPagesOfTheNodesOfTheDeviceIsReported) {
    maxPages = 64;
    extraNodes = {{otherDeviceRetiredPagesNodeId, otherDevicePciBdf, "retired-pages", DRM_RAS_NODE_TYPE_RETIRED_PAGES},
                  {secondRetiredPagesNodeId, nodeDeviceName, "second-retired-pages", DRM_RAS_NODE_TYPE_RETIRED_PAGES}};
    maxPagesPerNode = {{secondRetiredPagesNodeId, 32}, {otherDeviceRetiredPagesNodeId, 1000}};

    uint64_t maxOfflinePages = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pPageOfflineUtil->getMaxOfflinePages(&maxOfflinePages));
    EXPECT_EQ(96u, maxOfflinePages);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenTheMaxRetiredPagesRequestFailsWhenQueryingMaxOfflinePagesThenTheErrorIsReturned) {
    maxRetiredPagesResult = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    uint64_t maxOfflinePages = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pPageOfflineUtil->getMaxOfflinePages(&maxOfflinePages));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenNoRetiredPagesNodeIsPublishedWhenQueryingMaxOfflinePagesThenUnsupportedFeatureIsReturned) {
    nodeType = DRM_RAS_NODE_TYPE_ERROR_COUNTER;
    uint64_t maxOfflinePages = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPageOfflineUtil->getMaxOfflinePages(&maxOfflinePages));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenTheNodeIsGoneAfterAQueryWhenQueryingAgainThenUnsupportedFeatureIsReturned) {
    EXPECT_EQ(0u, queryCount());

    nodeType = DRM_RAS_NODE_TYPE_ERROR_COUNTER;

    uint64_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pPageOfflineUtil->getPageOfflineState(&count, nullptr));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenValidDeviceHandleWhenCallingZesDeviceGetMemoryPageOfflineStateExtThenEveryPageOfTheDeviceIsReported) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                    {0x2fc001000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_FAILED}};

    uint64_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetMemoryPageOfflineStateExt(pSysmanDevice->toHandle(), &count, nullptr));
    ASSERT_EQ(2u, count);

    std::vector<zes_device_page_info_ext_t> pageInfo(count, {ZES_STRUCTURE_TYPE_DEVICE_PAGE_INFO_EXT});
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetMemoryPageOfflineStateExt(pSysmanDevice->toHandle(), &count, pageInfo.data()));
    EXPECT_EQ(2u, count);
    EXPECT_EQ(0x2fc000000u, pageInfo[0].pageAddress);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_OFFLINE, pageInfo[0].pageStatus);
    EXPECT_EQ(0x2fc001000u, pageInfo[1].pageAddress);
    EXPECT_EQ(ZES_DEVICE_PAGE_STATUS_EXT_ERROR_OFFLINE, pageInfo[1].pageStatus);
    EXPECT_EQ(ZES_DEVICE_PAGE_OFFLINE_CAUSE_EXT_DOUBLE_BIT_ECC_ERROR, pageInfo[1].pageOfflineCause);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenPageOfflineExtPropertiesStructureWhenCallingZesDeviceGetPropertiesThenMaxLimitOfflinePagesIsReported) {
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();

    maxPages = 1ull << 40;
    zes_device_page_offline_ext_properties_t pageOfflineProperties = {ZES_STRUCTURE_TYPE_DEVICE_PAGE_OFFLINE_EXT_PROPERTIES, nullptr, 0};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &pageOfflineProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(1ull << 40, pageOfflineProperties.maxLimitOfflinePages);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenNoRetiredPagesNodeWhenCallingZesDeviceGetPropertiesWithPageOfflineExtPropertiesStructureThenMaxLimitOfflinePagesIsZero) {
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();

    nodeType = DRM_RAS_NODE_TYPE_ERROR_COUNTER;
    zes_device_page_offline_ext_properties_t pageOfflineProperties = {ZES_STRUCTURE_TYPE_DEVICE_PAGE_OFFLINE_EXT_PROPERTIES, nullptr, 10};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &pageOfflineProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(0u, pageOfflineProperties.maxLimitOfflinePages);
}

TEST(SysmanPageOfflineNetlinkTest, GivenTheDefaultDrmNlApiFactoryWhenCreatingTheDrmNlApiThenAnInstanceIsReturned) {
    EXPECT_NE(nullptr, NetlinkPageOfflineUtil::createDrmNlApi());
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenValidDeviceHandleWhenCallingZesIntelDeviceMemoryGetPageOfflineStateExp2ThenEveryPageOfTheDeviceIsReported) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                    {0x2fc001000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_FAILED}};

    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, nullptr));
    ASSERT_EQ(2u, count);

    std::vector<zes_intel_mem_page_info_exp2_t> pageInfo(count, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP2});
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, pageInfo.data()));
    EXPECT_EQ(2u, count);
    EXPECT_EQ(0x2fc000000u, pageInfo[0].pageAddress);
    EXPECT_EQ(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, pageInfo[0].pageStatus);
    EXPECT_EQ(0x2fc001000u, pageInfo[1].pageAddress);
    EXPECT_EQ(ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE, pageInfo[1].pageStatus);
    EXPECT_EQ(ZES_INTEL_MEM_PAGE_OFFLINE_CAUSE_EXP_DOUBLE_BIT_ECC_ERROR, pageInfo[1].pageOfflineCause);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenPageOfflinePropertiesExp2StructureWhenCallingZesDeviceGetPropertiesThenMaxOfflinePagesIsReported) {
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();

    maxPages = 1ull << 40;
    zes_intel_mem_page_offline_properties_exp2_t memPageOfflineProperties = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP2, nullptr, 0};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &memPageOfflineProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(1ull << 40, memPageOfflineProperties.maxOfflinePages);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenNoRetiredPagesNodeWhenCallingZesDeviceGetPropertiesWithPageOfflinePropertiesExp2StructureThenMaxOfflinePagesIsZero) {
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();

    nodeType = DRM_RAS_NODE_TYPE_ERROR_COUNTER;
    zes_intel_mem_page_offline_properties_exp2_t memPageOfflineProperties = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP2, nullptr, 10};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &memPageOfflineProperties};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_EQ(0u, memPageOfflineProperties.maxOfflinePages);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenListNodesFailsWhenQueryingPageOfflineStateExp2ThenTheErrorIsReturned) {
    listNodesResult = ZE_RESULT_NOT_READY;
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_NOT_READY, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, nullptr));
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenListNodesFailsWhenFetchingThePagesWithExp2ThenTheErrorIsReturnedAndNothingIsWritten) {
    listNodesResult = ZE_RESULT_NOT_READY;
    uint32_t count = 1;
    zes_intel_mem_page_info_exp2_t pageInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP2};
    EXPECT_EQ(ZE_RESULT_NOT_READY, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, &pageInfo));
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0u, pageInfo.pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenPagesOfEveryStatusWhenFetchingThePagesWithExp2ThenEachStatusIsMapped) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                    {0x2fc001000, 0x2000, DRM_RAS_RETIRED_PAGE_STATUS_PENDING},
                    {0x2fc003000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_FAILED},
                    {0x2fc004000, 0x1000, 0xabcdu}};

    uint32_t count = 4;
    std::vector<zes_intel_mem_page_info_exp2_t> pageInfo(count, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP2});
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, pageInfo.data()));
    ASSERT_EQ(4u, count);

    EXPECT_EQ(0x2fc001000u, pageInfo[1].pageAddress);
    EXPECT_EQ(0x2000u, pageInfo[1].pageSize);
    EXPECT_EQ(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, pageInfo[0].pageStatus);
    EXPECT_EQ(ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE, pageInfo[1].pageStatus);
    EXPECT_EQ(ZES_INTEL_MEM_PAGE_STATUS_EXP_ERROR_OFFLINE, pageInfo[2].pageStatus);
    EXPECT_EQ(ZES_INTEL_MEM_PAGE_STATUS_EXP_UNKNOWN, pageInfo[3].pageStatus);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenAFetchWithASmallerCountWhenFetchingThePagesWithExp2ThenOnlyThatManyPagesAreWritten) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                    {0x2fc001000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_PENDING}};

    uint32_t count = 1;
    std::vector<zes_intel_mem_page_info_exp2_t> pageInfo(2, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP2});
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, pageInfo.data()));
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0x2fc000000u, pageInfo[0].pageAddress);
    EXPECT_EQ(0u, pageInfo[1].pageAddress);
}

TEST_F(SysmanPageOfflineNetlinkFixture, GivenAnElementWithNonNullPNextWhenFetchingThePagesWithExp2ThenInvalidArgumentIsReturned) {
    retiredPages = {{0x2fc000000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};

    uint32_t count = 1;
    zes_intel_mem_page_info_exp2_t extension = {};
    zes_intel_mem_page_info_exp2_t pageInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP2, &extension};
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zesIntelDeviceMemoryGetPageOfflineStateExp2(pSysmanDevice->toHandle(), &count, &pageInfo));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
