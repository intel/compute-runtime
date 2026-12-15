/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/default_hw_info.h"

#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper.h"
#include "level_zero/sysman/source/shared/linux/product_helper/sysman_product_helper_hw.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_fixture.h"
#include "level_zero/sysman/test/unit_tests/common/sysman_platform_param_fixture.h"
#include "level_zero/sysman/test/unit_tests/sources/global_operations/linux/mock_global_operations.h"
#include "level_zero/sysman/test/unit_tests/sources/linux/mock_sysman_fixture.h"

#include <iomanip>

namespace L0 {
namespace Sysman {
namespace ult {

using SysmanProductHelperGlobalOperationsTest = SysmanDeviceFixture;
using SysmanProductHelperGlobalOperationsTestPvc = SysmanPlatformFixture<SysmanProductHelperGlobalOperationsTest, IGFX_PVC>;

TEST_F(SysmanProductHelperGlobalOperationsTestPvc, GivenValidProductHelperHandleWhenQueryingRepairStatusSupportThenTrueIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_EQ(true, pSysmanProductHelper->isRepairStatusSupported());
}

using SysmanProductHelperGlobalOperationsTestNotPVC = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestNotPVC, IsNotPVC);

TEST_P(SysmanProductHelperGlobalOperationsTestNotPVC, GivenValidProductHelperHandleWhenQueryingRepairStatusSupportThenFalseIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_EQ(false, pSysmanProductHelper->isRepairStatusSupported());
}

using SysmanProductHelperGlobalOperationsTestCri = SysmanPlatformFixture<SysmanProductHelperGlobalOperationsTest, IGFX_CRI>;

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsReadFailsWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockReadError = ZE_RESULT_ERROR_NOT_AVAILABLE;
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, nullptr);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileIsEmptyWhenCallingMemoryGetPageOfflineStateExpThenZeroOfflinePagesAndSuccessIsReturned) {
    uint32_t expectedCount = 0u;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithEmptyLines = true;
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, nullptr));
    EXPECT_EQ(expectedCount, count);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasRepeatedEntriesWhenCallingMemoryGetPageOfflineStateExpThenSingleEntryOfOfflinePagesAndSuccessIsReturned) {

    uint32_t expectedCount = 1u;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithRepeatedEntries = true;
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(expectedCount, count);

    std::vector<zes_intel_mem_page_info_exp_t> pageOfflineInfo(count, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP});
    result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, pageOfflineInfo.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    for (const auto &pageInfo : pageOfflineInfo) {
        EXPECT_EQ(static_cast<uint64_t>(0x00001234), pageInfo.pageAddress);
        EXPECT_EQ(static_cast<uint32_t>(0x00001000), pageInfo.pageSize);
    }
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasNoColonEntryWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithNoColonEntry = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasOneColonEntryWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithOneColonEntry = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasNoFieldsEntryWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithNoFieldsEntry = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasNoSizeFieldWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithNoSizeField = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasInvalidAddressWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithInvalidAddress = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasInvalidSizeWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithInvalidSize = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasNoStatusWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithNoStatus = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasInvalidStatusWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithInvalidStatus = true;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    ze_result_t result = pSysmanProductHelper->memoryGetPageOfflineStateExp(pSysfsAccess.get(), pageStatus, &count, memPageInfoList, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsReadFailsWhenCallingGetMaxMemoryOfflinePagesThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockReadError = ZE_RESULT_ERROR_NOT_AVAILABLE;
    uint32_t maxOfflinePages = 0;
    ze_result_t result = pSysmanProductHelper->getMaxMemoryOfflinePages(pSysfsAccess.get(), &maxOfflinePages);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleWhenCallingGetMaxMemoryOfflinePagesThenProperValuesAndSuccessIsReturned) {
    uint32_t expectedMaxOfflinePages = 10000u;
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    uint32_t maxOfflinePages = 0;
    ze_result_t result = pSysmanProductHelper->getMaxMemoryOfflinePages(pSysfsAccess.get(), &maxOfflinePages);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(expectedMaxOfflinePages, maxOfflinePages);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasNoColonEntryWhenCallingGetMaxMemoryOfflinePagesThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithNoColonEntry = true;
    uint32_t maxOfflinePages = 0;
    ze_result_t result = pSysmanProductHelper->getMaxMemoryOfflinePages(pSysfsAccess.get(), &maxOfflinePages);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasNoMaxPagesLineWhenCallingGetMaxMemoryOfflinePagesThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithEmptyLines = true;
    uint32_t maxOfflinePages = 0;
    ze_result_t result = pSysmanProductHelper->getMaxMemoryOfflinePages(pSysfsAccess.get(), &maxOfflinePages);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasInvalidMaxPageEntryWhenCallingGetMaxMemoryOfflinePagesThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithInvalidMaxPageEntry = true;
    uint32_t maxOfflinePages = 0;
    ze_result_t result = pSysmanProductHelper->getMaxMemoryOfflinePages(pSysfsAccess.get(), &maxOfflinePages);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidProductHelperHandleAndSysfsFileHasMaxPagesWithNoValueWhenCallingGetMaxMemoryOfflinePagesThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockFileWithMaxPagesNoValue = true;
    uint32_t maxOfflinePages = 0;
    ze_result_t result = pSysmanProductHelper->getMaxMemoryOfflinePages(pSysfsAccess.get(), &maxOfflinePages);
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, result);
}

using SysmanProductHelperGlobalOperationsTestNotCRI = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestNotCRI, IsNotCRI);

TEST_P(SysmanProductHelperGlobalOperationsTestNotCRI, GivenValidProductHelperHandleWhenCallingMemoryGetPageOfflineStateExpThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    uint32_t count = 0;
    std::vector<MemPageInfo> memPageInfoList = {};
    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->memoryGetPageOfflineStateExp(&pLinuxSysmanImp->getSysfsAccess(), pageStatus, &count, memPageInfoList, &pageOfflineInfo));
}

TEST_P(SysmanProductHelperGlobalOperationsTestNotCRI, GivenValidProductHelperHandleWhenCallingGetMaxMemoryOfflinePagesThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    uint32_t maxOfflinePages = 0;
    ze_result_t result = pSysmanProductHelper->getMaxMemoryOfflinePages(&pLinuxSysmanImp->getSysfsAccess(), &maxOfflinePages);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenValidDeviceUidWhenCallingGetSocUidThenSocUidIsParsedAndSuccessIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    zes_uuid_t socUid = {};
    memset(socUid.id, 0xff, ZES_MAX_UUID_SIZE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getSocUid(pSysfsAccess.get(), &socUid));
    const uint8_t expectedSocUid[ZES_MAX_UUID_SIZE] = {0x76, 0xf7, 0x02, 0x0e, 0x21, 0x40, 0x76, 0x5b};
    EXPECT_EQ(0, memcmp(expectedSocUid, socUid.id, ZES_MAX_UUID_SIZE));
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenUpperCaseDeviceUidWhenCallingGetSocUidThenSocUidIsParsedAndSuccessIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockSocUidVal = "AABBCCDDEEFF0011";
    zes_uuid_t socUid = {};
    memset(socUid.id, 0xff, ZES_MAX_UUID_SIZE);
    EXPECT_EQ(ZE_RESULT_SUCCESS, pSysmanProductHelper->getSocUid(pSysfsAccess.get(), &socUid));
    const uint8_t expectedSocUid[ZES_MAX_UUID_SIZE] = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00, 0x11};
    EXPECT_EQ(0, memcmp(expectedSocUid, socUid.id, ZES_MAX_UUID_SIZE));
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenSysfsReadFailsWhenCallingGetSocUidThenErrorIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockSocUidReadResult = ZE_RESULT_ERROR_NOT_AVAILABLE;
    zes_uuid_t socUid = {};
    EXPECT_EQ(ZE_RESULT_ERROR_NOT_AVAILABLE, pSysmanProductHelper->getSocUid(pSysfsAccess.get(), &socUid));
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenInvalidDeviceUidWhenCallingGetSocUidThenUnknownErrorIsReturnedAndOutputIsNotModified) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    const std::vector<std::string> invalidSocUids = {
        "",
        "76f7",
        "76f7020e2140765",
        "76f7020e2140765g",
        "0x76f7020e214076",
        "00112233445566778899AABBCCDDEEFF",
        "00112233445566778899aabbccddeeff00",
    };
    for (const auto &invalidSocUid : invalidSocUids) {
        pSysfsAccess->mockSocUidVal = invalidSocUid;
        zes_uuid_t socUid = {};
        memset(socUid.id, 0xab, ZES_MAX_UUID_SIZE);
        EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, pSysmanProductHelper->getSocUid(pSysfsAccess.get(), &socUid)) << "device_uid = \"" << invalidSocUid << "\"";
        for (uint32_t i = 0; i < ZES_MAX_UUID_SIZE; i++) {
            EXPECT_EQ(0xab, socUid.id[i]);
        }
    }
}

TEST_F(SysmanProductHelperGlobalOperationsTestCri, GivenDeviceUidWithNonHexFirstCharacterOfByteWhenCallingGetSocUidThenUnknownErrorIsReturnedAndOutputIsNotModified) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pSysfsAccess->mockSocUidVal = "76f7020e2140g65b";
    zes_uuid_t socUid = {};
    memset(socUid.id, 0xab, ZES_MAX_UUID_SIZE);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, pSysmanProductHelper->getSocUid(pSysfsAccess.get(), &socUid));
    for (uint32_t i = 0; i < ZES_MAX_UUID_SIZE; i++) {
        EXPECT_EQ(0xab, socUid.id[i]);
    }
}

TEST_P(SysmanProductHelperGlobalOperationsTestNotCRI, GivenValidProductHelperHandleWhenCallingGetSocUidThenUnsupportedFeatureIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    zes_uuid_t socUid = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, pSysmanProductHelper->getSocUid(pSysfsAccess.get(), &socUid));
}

using SysmanDeviceFixtureCri = SysmanPlatformFixture<SysmanDeviceFixture, IGFX_CRI>;

TEST_F(SysmanDeviceFixtureCri, GivenValidDeviceHandleWhenCallingMemoryGetPageOfflineStateExpThenSuccessIsReturned) {
    uint32_t expectedNumberMemoryPageOffline = 1u;
    uint32_t expectedNumberMemoryPagePendingOffline = 2u; // Both 'P' and 'F' status map to pending offline
    auto pSysfsAccess = std::make_unique<MockGlobalOperationsSysfsAccess>();
    pLinuxSysmanImp->pSysfsAccess = pSysfsAccess.get();

    uint32_t count = 0;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    ze_result_t result = zesIntelDeviceMemoryGetPageOfflineStateExp(pSysmanDevice->toHandle(), pageStatus, &count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(expectedNumberMemoryPageOffline, count);

    std::vector<zes_intel_mem_page_info_exp_t> pageOfflineInfo(count, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP});
    result = zesIntelDeviceMemoryGetPageOfflineStateExp(pSysmanDevice->toHandle(), pageStatus, &count, pageOfflineInfo.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    for (const auto &pageInfo : pageOfflineInfo) {
        EXPECT_EQ(static_cast<uint64_t>(0x00001234), pageInfo.pageAddress);
        EXPECT_EQ(static_cast<uint32_t>(0x00001000), pageInfo.pageSize);
    }

    count = 0;
    pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_PENDING_OFFLINE;
    result = zesIntelDeviceMemoryGetPageOfflineStateExp(pSysmanDevice->toHandle(), pageStatus, &count, nullptr);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(expectedNumberMemoryPagePendingOffline, count);

    pageOfflineInfo.clear();
    pageOfflineInfo.resize(count, {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP});
    result = zesIntelDeviceMemoryGetPageOfflineStateExp(pSysmanDevice->toHandle(), pageStatus, &count, pageOfflineInfo.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(static_cast<uint64_t>(0x00005678), pageOfflineInfo[0].pageAddress);
    EXPECT_EQ(static_cast<uint32_t>(0x00001000), pageOfflineInfo[0].pageSize);
    EXPECT_EQ(static_cast<uint64_t>(0x00007890), pageOfflineInfo[1].pageAddress);
    EXPECT_EQ(static_cast<uint32_t>(0x00001000), pageOfflineInfo[1].pageSize);
}

using SysmanDeviceFixtureNotCRI = SysmanPlatformParamFixture<SysmanDeviceFixture>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanDeviceFixtureNotCRI, IsNotCRI);

TEST_P(SysmanDeviceFixtureNotCRI, GivenValidDeviceHandleWhenCallingZesIntelDeviceMemoryGetPageOfflineStateExpThenErrorIsReturned) {

    zes_intel_mem_page_info_exp_t pageOfflineInfo = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_INFO_EXP};
    uint32_t count = 0;
    zes_intel_mem_page_status_exp_t pageStatus = ZES_INTEL_MEM_PAGE_STATUS_EXP_OFFLINE;
    ze_result_t result = zesIntelDeviceMemoryGetPageOfflineStateExp(pSysmanDevice->toHandle(), pageStatus, &count, &pageOfflineInfo);
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
}

TEST_P(SysmanDeviceFixtureNotCRI, GivenValidExtensionStructureWhenCallingZesDeviceGetPropertiesThenProperValuesAndSuccessIsReturned) {

    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();

    uint32_t expectedMaxOfflinePages = 0;
    zes_intel_mem_page_offline_properties_exp_t memPageOfflineProperties = {ZES_INTEL_STRUCTURE_TYPE_MEMORY_PAGE_OFFLINE_PROPERTIES_EXP, nullptr, 10};
    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES, &memPageOfflineProperties};
    ze_result_t result = zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties);
    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ(expectedMaxOfflinePages, memPageOfflineProperties.maxOfflinePages);
}

TEST_F(SysmanDeviceFixtureCri, GivenDeviceNameIsEmptyWhenCallingZesDeviceGetPropertiesThenModelNameIsDefaultNameWithProductCodeName) {
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();
    auto pHwInfo = pLinuxSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    pHwInfo->capabilityTable.deviceName = "";

    std::stringstream expectedModelName;
    expectedModelName << "Intel(R) Graphics [0x" << std::hex << std::setw(4) << std::setfill('0') << pHwInfo->platform.usDeviceID << "] Crescent Island";

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_STREQ(expectedModelName.str().c_str(), properties.modelName);
}

TEST_F(SysmanDeviceFixtureCri, GivenDeviceNameIsSetWhenCallingZesDeviceGetPropertiesThenModelNameIsDeviceNameWithProductCodeName) {
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();
    auto pHwInfo = pLinuxSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    pHwInfo->capabilityTable.deviceName = "IntelTestDevice";

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    EXPECT_STREQ("IntelTestDevice Crescent Island", properties.modelName);
}

TEST_F(SysmanDeviceFixtureCri, GivenDeviceNameIsLongerThanModelNameWhenCallingZesDeviceGetPropertiesThenModelNameIsTruncatedAndNullTerminated) {
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime = MockOSTime::create();
    pLinuxSysmanImp->getParentSysmanDeviceImp()->getRootDeviceEnvironmentRef().osTime->setDeviceTimerResolution();
    auto pHwInfo = pLinuxSysmanImp->getSysmanDeviceImp()->getRootDeviceEnvironment().getMutableHardwareInfo();
    const std::string longDeviceName(ZES_STRING_PROPERTY_SIZE, 'A');
    pHwInfo->capabilityTable.deviceName = longDeviceName.c_str();
    const std::string expectedModelName = longDeviceName.substr(0, ZES_STRING_PROPERTY_SIZE - 1);

    zes_device_properties_t properties = {ZES_STRUCTURE_TYPE_DEVICE_PROPERTIES};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zesDeviceGetProperties(pSysmanDevice->toHandle(), &properties));
    ASSERT_EQ(expectedModelName.length(), strnlen(properties.modelName, ZES_STRING_PROPERTY_SIZE));
    EXPECT_STREQ(expectedModelName.c_str(), properties.modelName);
}

using SysmanProductHelperGlobalOperationsTestGen12LP = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestGen12LP, IsGen12LP);

TEST_P(SysmanProductHelperGlobalOperationsTestGen12LP, GivenValidProductHelperHandleWhenQueryingGpuGenerationThenXeIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_STREQ("xe", pSysmanProductHelper->getGpuGeneration().c_str());
}

using SysmanProductHelperGlobalOperationsTestXeHpgCore = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestXeHpgCore, IsXeHpgCore);

TEST_P(SysmanProductHelperGlobalOperationsTestXeHpgCore, GivenValidProductHelperHandleWhenQueryingGpuGenerationThenXeIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_STREQ("xe", pSysmanProductHelper->getGpuGeneration().c_str());
}

using SysmanProductHelperGlobalOperationsTestXeHpcCore = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestXeHpcCore, IsXeHpcCore);

TEST_P(SysmanProductHelperGlobalOperationsTestXeHpcCore, GivenValidProductHelperHandleWhenQueryingGpuGenerationThenXeIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_STREQ("xe", pSysmanProductHelper->getGpuGeneration().c_str());
}

using SysmanProductHelperGlobalOperationsTestXe2HpgCore = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestXe2HpgCore, IsXe2HpgCore);

TEST_P(SysmanProductHelperGlobalOperationsTestXe2HpgCore, GivenValidProductHelperHandleWhenQueryingGpuGenerationThenXe2IsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_STREQ("xe2", pSysmanProductHelper->getGpuGeneration().c_str());
}

using SysmanProductHelperGlobalOperationsTestXe3Core = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestXe3Core, IsXe3Core);

TEST_P(SysmanProductHelperGlobalOperationsTestXe3Core, GivenValidProductHelperHandleWhenQueryingGpuGenerationThenXe3IsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_STREQ("xe3", pSysmanProductHelper->getGpuGeneration().c_str());
}

using SysmanProductHelperGlobalOperationsTestXe3pCore = SysmanPlatformParamFixture<SysmanProductHelperGlobalOperationsTest>;
SYSMAN_INSTANTIATE_FOR_PRODUCTS(SysmanProductHelperGlobalOperationsTestXe3pCore, IsXe3pCore);

TEST_P(SysmanProductHelperGlobalOperationsTestXe3pCore, GivenValidProductHelperHandleWhenQueryingGpuGenerationThenXe3pIsReturned) {
    auto pSysmanProductHelper = L0::Sysman::SysmanProductHelper::create(defaultHwInfo->platform.eProductFamily);
    EXPECT_STREQ("xe3p", pSysmanProductHelper->getGpuGeneration().c_str());
}

TEST_F(SysmanProductHelperGlobalOperationsTest, GivenProductHelperWithoutGpuGenerationWhenQueryingGpuGenerationThenUnknownIsReturned) {
    auto pSysmanProductHelper = std::make_unique<L0::Sysman::SysmanProductHelperHw<IGFX_UNKNOWN>>();
    EXPECT_STREQ("unknown", pSysmanProductHelper->getGpuGeneration().c_str());
}

} // namespace ult
} // namespace Sysman
} // namespace L0
