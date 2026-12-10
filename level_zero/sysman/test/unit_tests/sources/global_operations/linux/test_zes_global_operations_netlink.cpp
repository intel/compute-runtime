/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"

#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_imp.h"
#include "level_zero/sysman/source/api/global_operations/linux/sysman_os_global_operations_netlink.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/nl_api/mock_sysman_drm_nl_api.h"

namespace L0 {
namespace Sysman {
namespace ult {

struct MockRetiredPagesNetlink {
    ze_result_t listNodesReturnStatus = ZE_RESULT_SUCCESS;
    ze_result_t getRetiredPagesReturnStatus = ZE_RESULT_SUCCESS;
    ze_result_t getRetiredPagesInfoReturnStatus = ZE_RESULT_SUCCESS;
    std::vector<DrmRasNode> nodes;
    std::vector<DrmRetiredPage> pages;
    uint64_t maxPages = 0;
};

static MockRetiredPagesNetlink mockRetiredPagesNetlink;

static std::unique_ptr<DrmNlApi> createMockRetiredPagesDrmNlApi() {
    auto mockApi = std::make_unique<MockDrmNlApi>("testCard");
    mockApi->useMockRetiredPages = true;
    mockApi->listNodesReturnStatus = mockRetiredPagesNetlink.listNodesReturnStatus;
    mockApi->mockListNodesReturnData = mockRetiredPagesNetlink.nodes;
    mockApi->getRetiredPagesReturnStatus = mockRetiredPagesNetlink.getRetiredPagesReturnStatus;
    mockApi->getRetiredPagesInfoReturnStatus = mockRetiredPagesNetlink.getRetiredPagesInfoReturnStatus;
    mockApi->mockRetiredPages = mockRetiredPagesNetlink.pages;
    mockApi->mockRetiredPagesMax = mockRetiredPagesNetlink.maxPages;
    return mockApi;
}

class SysmanGlobalOperationsNetlinkFixture : public SysmanDeviceFixture {
  protected:
    std::unique_ptr<VariableBackup<decltype(NetlinkRetiredPages::createDrmNlApi)>> createDrmNlApiBackup;
    std::unique_ptr<LinuxGlobalOperationsImp> pLinuxGlobalOperationsImp;

    void SetUp() override {
        SysmanDeviceFixture::SetUp();
        createDrmNlApiBackup = std::make_unique<VariableBackup<decltype(NetlinkRetiredPages::createDrmNlApi)>>(&NetlinkRetiredPages::createDrmNlApi, &createMockRetiredPagesDrmNlApi);
        mockRetiredPagesNetlink = {};
        const std::string devicePciBdf = pLinuxSysmanImp->getDevicePciBdf();
        mockRetiredPagesNetlink.nodes = {{0, devicePciBdf, "correctable-errors", DRM_RAS_NODE_TYPE_ERROR_COUNTER},
                                         {2, devicePciBdf, "vram-retired-pages", DRM_RAS_NODE_TYPE_RETIRED_PAGES},
                                         {3, "0000:ff:00.0", "vram-retired-pages", DRM_RAS_NODE_TYPE_RETIRED_PAGES}};
        mockRetiredPagesNetlink.pages = {{0x2fb5b6000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED},
                                         {0x2fb5b7000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_PENDING},
                                         {0x2fb5b8000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_FAILED},
                                         {0x2fb5b9000, 0x1000, DRM_RAS_RETIRED_PAGE_STATUS_RETIRED}};
        mockRetiredPagesNetlink.maxPages = 64;
        pLinuxGlobalOperationsImp = std::make_unique<LinuxGlobalOperationsImp>(pOsSysman);
    }

    void TearDown() override {
        pLinuxGlobalOperationsImp.reset();
        createDrmNlApiBackup.reset();
        mockRetiredPagesNetlink = MockRetiredPagesNetlink{};
        SysmanDeviceFixture::TearDown();
    }
};

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenRetiredPagesNodeWhenCallingMemoryGetPageOfflineStateExpThenOfflinePagesAreReturned) {
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &count, nullptr));
    EXPECT_EQ(2u, count);

    std::vector<zes_intel_mem_page_info_exp_t> pages(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &count, pages.data()));
    EXPECT_EQ(2u, count);
    EXPECT_EQ(0x2fb5b6000u, pages[0].pageAddress);
    EXPECT_EQ(0x1000u, pages[0].pageSize);
    EXPECT_EQ(0x2fb5b9000u, pages[1].pageAddress);
    EXPECT_EQ(0x1000u, pages[1].pageSize);
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenRetiredPagesNodeWhenCallingMemoryGetPageOfflineStateExpThenPendingAndFailedPagesAreReturnedAsPendingOffline) {
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE, &count, nullptr));
    EXPECT_EQ(2u, count);

    std::vector<zes_intel_mem_page_info_exp_t> pages(count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE, &count, pages.data()));
    EXPECT_EQ(2u, count);
    EXPECT_EQ(0x2fb5b7000u, pages[0].pageAddress);
    EXPECT_EQ(0x2fb5b8000u, pages[1].pageAddress);
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenRetiredPagesNodeAndSmallerCountWhenCallingMemoryGetPageOfflineStateExpThenOnlyCountPagesAreReturned) {
    uint32_t count = 1;
    zes_intel_mem_page_info_exp_t page = {};
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &count, &page));
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0x2fb5b6000u, page.pageAddress);
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenRetiredPagesNodeAndRetiredPagesDumpFailsWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    mockRetiredPagesNetlink.getRetiredPagesReturnStatus = ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS;
    uint32_t count = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_INSUFFICIENT_PERMISSIONS, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &count, nullptr));
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenNoRetiredPagesNodeForDeviceWhenCallingMemoryGetPageOfflineStateExpThenProductHelperResultIsReturned) {
    mockRetiredPagesNetlink.nodes.erase(mockRetiredPagesNetlink.nodes.begin() + 1);
    uint32_t count = 0;
    uint32_t helperCount = 0;
    std::vector<MemPageInfo> memPageInfoList;
    auto expected = pLinuxSysmanImp->getSysmanProductHelper()->memoryGetPageOfflineStateExp(&pLinuxSysmanImp->getSysfsAccess(), ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &helperCount, memPageInfoList, nullptr);
    EXPECT_EQ(expected, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &count, nullptr));
    EXPECT_EQ(helperCount, count);
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenListNodesFailsWhenCallingMemoryGetPageOfflineStateExpThenProductHelperResultIsReturned) {
    mockRetiredPagesNetlink.listNodesReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    uint32_t count = 0;
    uint32_t helperCount = 0;
    std::vector<MemPageInfo> memPageInfoList;
    auto expected = pLinuxSysmanImp->getSysmanProductHelper()->memoryGetPageOfflineStateExp(&pLinuxSysmanImp->getSysfsAccess(), ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &helperCount, memPageInfoList, nullptr);
    EXPECT_EQ(expected, pLinuxGlobalOperationsImp->memoryGetPageOfflineStateExp(ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE, &count, nullptr));
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenRetiredPagesNodeWhenCallingGetMaxMemoryOfflinePagesThenMaxPagesIsReturned) {
    uint32_t maxPages = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxGlobalOperationsImp->getMaxMemoryOfflinePages(&maxPages));
    EXPECT_EQ(64u, maxPages);
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenRetiredPagesNodeWithMaxPagesAboveUint32WhenCallingGetMaxMemoryOfflinePagesThenMaxUint32IsReturned) {
    mockRetiredPagesNetlink.maxPages = 1ULL << 40;
    uint32_t maxPages = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pLinuxGlobalOperationsImp->getMaxMemoryOfflinePages(&maxPages));
    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), maxPages);
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenRetiredPagesNodeAndInfoFailsWhenCallingGetMaxMemoryOfflinePagesThenErrorIsReturned) {
    mockRetiredPagesNetlink.getRetiredPagesInfoReturnStatus = ZE_RESULT_ERROR_UNKNOWN;
    uint32_t maxPages = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, pLinuxGlobalOperationsImp->getMaxMemoryOfflinePages(&maxPages));
}

TEST_F(SysmanGlobalOperationsNetlinkFixture, GivenNoRetiredPagesNodeWhenCallingGetMaxMemoryOfflinePagesThenProductHelperResultIsReturned) {
    mockRetiredPagesNetlink.nodes.erase(mockRetiredPagesNetlink.nodes.begin() + 1);
    uint32_t maxPages = 0;
    uint32_t helperMaxPages = 0;
    auto expected = pLinuxSysmanImp->getSysmanProductHelper()->getMaxMemoryOfflinePages(&pLinuxSysmanImp->getSysfsAccess(), &helperMaxPages);
    EXPECT_EQ(expected, pLinuxGlobalOperationsImp->getMaxMemoryOfflinePages(&maxPages));
}

} // namespace ult
} // namespace Sysman
} // namespace L0
