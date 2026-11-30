/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/test_macros/test_checks_shared.h"

#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"

#include "hw_cmds_xe3p_core.h"
#include "per_product_test_definitions.h"

namespace L0 {
namespace ult {

using L0GfxCoreHelperTestXe3p = Test<DeviceFixture>;

HWTEST_EXCLUDE_PRODUCT(L0GfxCoreHelperTest, givenL0GfxCoreHelperWhenAskingForImageCompressionSupportThenReturnFalse, IGFX_XE3P_CORE);
HWTEST_EXCLUDE_PRODUCT(L0GfxCoreHelperTest, givenL0GfxCoreHelperWhenGettingImplicitSyncDispatchModeForCooperativeKernelsThenReturnFalse, IGFX_XE3P_CORE);
HWTEST_EXCLUDE_PRODUCT(L0GfxCoreHelperTest, whenAlwaysAllocateEventInLocalMemCalledThenReturnFalse_IsNotXeHpcCore, IGFX_XE3P_CORE);

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, givenL0GfxCoreHelperWhenAskingForImageCompressionSupportThenReturnCorrectValue) {
    DebugManagerStateRestore restore;

    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();

    HardwareInfo hwInfo = *NEO::defaultHwInfo;

    hwInfo.capabilityTable.ftrRenderCompressedImages = true;
    EXPECT_TRUE(l0GfxCoreHelper.imageCompressionSupported(hwInfo));

    hwInfo.capabilityTable.ftrRenderCompressedImages = false;
    EXPECT_FALSE(l0GfxCoreHelper.imageCompressionSupported(hwInfo));

    NEO::debugManager.flags.RenderCompressedImagesEnabled.set(1);
    EXPECT_TRUE(l0GfxCoreHelper.imageCompressionSupported(hwInfo));

    hwInfo.capabilityTable.ftrRenderCompressedImages = true;
    NEO::debugManager.flags.RenderCompressedImagesEnabled.set(0);
    EXPECT_FALSE(l0GfxCoreHelper.imageCompressionSupported(hwInfo));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, givenXe3pWhenAskingForOutOfOrderImmediateCopyOffloadSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.isCopyOffloadForOutOfOrderImmediateCmdListSupported());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, whenAlwaysAllocateEventInLocalMemCalledThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.alwaysAllocateEventInLocalMem());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, givenL0GfxCoreHelperWhenAskingForUsmCompressionSupportThenReturnCorrectValue) {
    DebugManagerStateRestore restore;

    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();

    EXPECT_TRUE(l0GfxCoreHelper.forceDefaultUsmCompressionSupport());

    HardwareInfo hwInfo = *NEO::defaultHwInfo;

    hwInfo.capabilityTable.ftrRenderCompressedBuffers = true;
    EXPECT_TRUE(l0GfxCoreHelper.usmCompressionSupported(hwInfo));

    hwInfo.capabilityTable.ftrRenderCompressedBuffers = false;
    EXPECT_FALSE(l0GfxCoreHelper.usmCompressionSupported(hwInfo));

    NEO::debugManager.flags.RenderCompressedBuffersEnabled.set(1);
    EXPECT_TRUE(l0GfxCoreHelper.usmCompressionSupported(hwInfo));

    hwInfo.capabilityTable.ftrRenderCompressedBuffers = true;
    NEO::debugManager.flags.RenderCompressedBuffersEnabled.set(0);
    EXPECT_FALSE(l0GfxCoreHelper.usmCompressionSupported(hwInfo));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenCheckingL0HelperForStateComputeModeTrackingSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsStateComputeModeTracking());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenCheckingL0HelperForFrontEndTrackingSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsFrontEndTracking());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenCheckingL0HelperForPipelineSelectTrackingSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsPipelineSelectTracking());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pAndPlatforSupportsImagesWhenCheckingL0HelperForStateBaseAddressTrackingSupportThenReturnFalse) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    HardwareInfo *hwInfo = device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    auto variableBackupHwInfo = std::make_unique<VariableBackup<HardwareInfo>>(hwInfo);
    hwInfo->capabilityTable.supportsImages = true;
    EXPECT_FALSE(l0GfxCoreHelper.platformSupportsStateBaseAddressTracking(device->getNEODevice()->getRootDeviceEnvironment()));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pAndPlatforDoesNotSupportImagesWhenCheckingL0HelperForStateBaseAddressTrackingSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    HardwareInfo *hwInfo = device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    auto variableBackupHwInfo = std::make_unique<VariableBackup<HardwareInfo>>(hwInfo);
    hwInfo->capabilityTable.supportsImages = false;
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsStateBaseAddressTracking(device->getNEODevice()->getRootDeviceEnvironment()));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreAndPlatforSupportsImagesWhenGettingPlatformDefaultHeapAddressModelThenReturnPrivateHeaps) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    HardwareInfo *hwInfo = device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    auto variableBackupHwInfo = std::make_unique<VariableBackup<HardwareInfo>>(hwInfo);
    hwInfo->capabilityTable.supportsImages = true;
    EXPECT_EQ(NEO::HeapAddressModel::privateHeaps, l0GfxCoreHelper.getPlatformHeapAddressModel(device->getNEODevice()->getRootDeviceEnvironment()));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pHeaplessEnabledAndPlatforDoesNotSupportImagesWhenGettingPlatformDefaultHeapAddressModelThenReturnGlobalStateless) {

    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    HardwareInfo *hwInfo = device->getNEODevice()->getRootDeviceEnvironment().getMutableHardwareInfo();
    auto variableBackupHwInfo = std::make_unique<VariableBackup<HardwareInfo>>(hwInfo);
    hwInfo->capabilityTable.supportsImages = false;
    EXPECT_EQ(NEO::HeapAddressModel::globalStateless, l0GfxCoreHelper.getPlatformHeapAddressModel(device->getNEODevice()->getRootDeviceEnvironment()));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenCheckingL0HelperForPlatformSupportsImmediateFlushTaskThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsImmediateComputeFlushTask());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenGettingCmdlistUpdateCapabilityThenReturnCorrectValue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(127u, l0GfxCoreHelper.getPlatformCmdListUpdateCapabilities());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenGettingRecordReplayGraphCapabilityThenReturnCorrectValue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    constexpr ze_record_replay_graph_ext_flags_t expectedFlags = ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_IMMUTABLE_GRAPH | ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_MUTABLE_GRAPH;
    EXPECT_EQ(expectedFlags, l0GfxCoreHelper.getPlatformRecordReplayGraphCapabilities());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenGettingMutableGraphCapabilityThenReturnCorrectValue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    constexpr ze_mutable_graph_node_exp_flags_t expectedFlags = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT |
                                                                ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GLOBAL_OFFSET;
    EXPECT_EQ(expectedFlags, l0GfxCoreHelper.getPlatformMutableGraphCapabilities());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenCallingThreadResumeRequiresUnlockThenReturnTrue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.threadResumeRequiresUnlock());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenCallingisThreadControlStoppedSupportedThenReturnFalse) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_FALSE(l0GfxCoreHelper.isThreadControlStoppedSupported());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, givenL0GfxCoreHelperWhenGettingImplicitSyncDispatchModeForCooperativeKernelsThenReturnTrue) {
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0].get();
    auto &l0GfxCoreHelper = rootDeviceEnvironment.getHelper<L0GfxCoreHelper>();

    EXPECT_TRUE(l0GfxCoreHelper.implicitSynchronizedDispatchForCooperativeKernelsAllowed());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pWhenGetRegsetTypeForLargeGrfDetectionIsCalledThenSrRegsetTypeIsRetuned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(ZET_DEBUG_REGSET_TYPE_SR_INTEL_GPU, l0GfxCoreHelper.getRegsetTypeForLargeGrfDetection());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXep3WhenGetGrfRegisterCountIsCalledThenCorrectMaskIsRetuned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::vector<uint32_t> val{0, 0, 0, 0, 0, 0, 0, 0};
    val[4] = 0xFFFFFFFF;
    constexpr uint32_t expectedMask = 0x3FF;
    EXPECT_EQ(expectedMask, l0GfxCoreHelper.getGrfRegisterCount(val.data()));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, givenL3FlushInPostSyncWhenGettingMaxPacketThenExpectPacketOne) {

    REQUIRE_DC_FLUSH_OR_SKIP(neoDevice);

    DebugManagerStateRestore restorer;
    debugManager.flags.CompactL3FlushEventPacket.set(0);
    debugManager.flags.EnableL3FlushAfterPostSync.set(1);

    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0].get();
    auto &l0GfxCoreHelper = rootDeviceEnvironment.getHelper<L0GfxCoreHelper>();
    auto &productHelper = rootDeviceEnvironment.getHelper<NEO::ProductHelper>();

    if (!productHelper.isL3FlushAfterPostSyncSupported()) {
        GTEST_SKIP();
    }

    uint32_t expectedPacket = 1;

    EXPECT_EQ(expectedPacket, l0GfxCoreHelper.getEventBaseMaxPacketCount(*executionEnvironment.rootDeviceEnvironments[0]));

    debugManager.flags.EnableL3FlushAfterPostSync.set(0);

    expectedPacket = 2;
    EXPECT_EQ(expectedPacket, l0GfxCoreHelper.getEventBaseMaxPacketCount(*executionEnvironment.rootDeviceEnvironments[0]));
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenCheckingL0HelperForGetIpSamplingIpMaskThenThenCorrectValueIsReturned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(0x1fffffffffffffffull, l0GfxCoreHelper.getIpSamplingIpMask());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenCheckingL0HelperForGetIpSamplingIpBitShiftThenCorrectValueIsReturned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(3u, l0GfxCoreHelper.getIpSamplingIpBitShift());
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenCheckingL0HelperForDeletingIpSamplingMapWithNullValuesThenMapRemainstheSameSize) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::map<uint64_t, void *> stallSumIpDataMap;
    stallSumIpDataMap.emplace(std::pair<uint64_t, void *>(0ull, nullptr));
    l0GfxCoreHelper.stallIpDataMapDeleteSumData(stallSumIpDataMap);
    EXPECT_NE(0u, stallSumIpDataMap.size());
}

#pragma pack(1)
typedef struct StallSumIpDataXe3pCore {
    uint64_t tdrCount;
    uint64_t otherCount;
    uint64_t controlCount;
    uint64_t pipeStallCount;
    uint64_t sendCount;
    uint64_t distAccCount;
    uint64_t sbidCount;
    uint64_t syncCount;
    uint64_t instFetchCount;
    uint64_t activeCount;
} StallSumIpDataXe3pCore_t;
#pragma pack()

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenCheckingL0HelperForDeletingValidMapIpSamplingEntryThenMapRemainstheSameSize) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::map<uint64_t, void *> stallSumIpDataMap;

    StallSumIpDataXe3pCore *stallSumData = new StallSumIpDataXe3pCore;
    stallSumIpDataMap.emplace(std::pair<uint64_t, void *>(0ull, stallSumData));
    std::map<uint64_t, void *>::iterator it = stallSumIpDataMap.begin();
    l0GfxCoreHelper.stallIpDataMapDeleteSumDataEntry(it);
    EXPECT_EQ(1u, stallSumIpDataMap.size());

    l0GfxCoreHelper.stallIpDataMapDeleteSumDataEntry(it); // if entry not found it is skipped
    EXPECT_EQ(1u, stallSumIpDataMap.size());
    stallSumIpDataMap.clear();
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenL0HelperCanAddIPsFromDataThenSuccess) {

    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::map<uint64_t, void *> stallSumIpDataMap;

    // Raw reports are 64Bytes, 8 x uint64_t
    std::array<uint64_t, 8> ipData = {
        0x0000000000000001,
        0x0000000000000002,
        0x0000000000000003,
        0x0000000000000004,
        0x0000000000000005,
        0x0000000000000006,
        0x0000000000000007,
        0x0000000000000008};
    uint8_t *data = reinterpret_cast<uint8_t *>(ipData.data());
    // Call for new IP
    l0GfxCoreHelper.stallIpDataMapUpdateFromData(data, stallSumIpDataMap, false);
    // Call for repeated IP
    l0GfxCoreHelper.stallIpDataMapUpdateFromData(data, stallSumIpDataMap, false);

    // Delete the sumData
    l0GfxCoreHelper.stallIpDataMapDeleteSumData(stallSumIpDataMap);
    stallSumIpDataMap.clear();
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenUpdatingStallIpDataMapFromDataThenMaskedIpIsShiftedOnlyWhenRequested) {
    constexpr uint64_t rawIp = 0xf000000000000001ull;
    constexpr uint64_t maskedIp = 0x1000000000000001ull;
    constexpr uint64_t maskedAndShiftedIp = 0x8000000000000008ull;

    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::map<uint64_t, void *> stallSumIpDataMap;
    std::array<uint64_t, 8> ipData = {rawIp, 0, 0, 0, 0, 0, 0, 0};
    const uint8_t *data = reinterpret_cast<const uint8_t *>(ipData.data());

    l0GfxCoreHelper.stallIpDataMapUpdateFromData(data, stallSumIpDataMap, false);
    l0GfxCoreHelper.stallIpDataMapUpdateFromData(data, stallSumIpDataMap, true);

    EXPECT_EQ(2u, stallSumIpDataMap.size());
    EXPECT_TRUE(stallSumIpDataMap.contains(maskedIp));
    EXPECT_TRUE(stallSumIpDataMap.contains(maskedAndShiftedIp));

    l0GfxCoreHelper.stallIpDataMapDeleteSumData(stallSumIpDataMap);
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenL0HelperCanAddIPsFromMapThenSuccess) {

    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();

    std::map<uint64_t, void *> stallSourceIpDataMap;
    StallSumIpDataXe3pCore_t *stallSumData = new StallSumIpDataXe3pCore_t;
    stallSourceIpDataMap.emplace(std::pair<uint64_t, void *>(0ull, stallSumData));

    std::map<uint64_t, void *> stallSumIpDataMap;
    // Call for new IP
    l0GfxCoreHelper.stallIpDataMapUpdateFromMap(stallSourceIpDataMap, stallSumIpDataMap);
    // Call for repeated IP
    l0GfxCoreHelper.stallIpDataMapUpdateFromMap(stallSourceIpDataMap, stallSumIpDataMap);

    // Delete the sumData
    l0GfxCoreHelper.stallIpDataMapDeleteSumData(stallSourceIpDataMap);
    stallSourceIpDataMap.clear();
    l0GfxCoreHelper.stallIpDataMapDeleteSumData(stallSumIpDataMap);
    stallSumIpDataMap.clear();
}

struct OutputReportMetrics {
    const char *metricName;
    uint64_t value;
};

std::vector<OutputReportMetrics> expectedOutputMetricsXe3p = {
    // IP goes first, but is not in the raw report, so it is not included in this mapping
    {"Active", 1},
    {"PSDepStall", 2}, // HW spec calls it tdr count
    {"ControlStall", 3},
    {"PipeStall", 4},
    {"SendStall", 5},
    {"DistStall", 6},
    {"SbidStall", 7},
    {"SyncStall", 8},
    {"InstrFetchStall", 9},
    {"OtherStall", 10}};

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenGetIpSamplingReportMetricsIsCalledThenOrderOfMetricsIsCorrect) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::vector<std::pair<const char *, const char *>> metrics{};
    metrics = l0GfxCoreHelper.getStallSamplingReportMetrics();
    EXPECT_EQ(expectedOutputMetricsXe3p.size(), metrics.size());
    for (size_t i = 0; i < expectedOutputMetricsXe3p.size(); i++) {
        EXPECT_STREQ(expectedOutputMetricsXe3p[i].metricName, metrics[i].first);
    }
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenXe3pCoreWhenStallSumIpDataToTypedValuesIsCalledThenValuesAreCorrectlyConverted) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    uint64_t ip = 10ull;

    StallSumIpDataXe3pCore reportData = {
        expectedOutputMetricsXe3p[1].value, // tdrCount
        expectedOutputMetricsXe3p[9].value, // otherCount
        expectedOutputMetricsXe3p[2].value, // controlCount
        expectedOutputMetricsXe3p[3].value, // pipeStallCount
        expectedOutputMetricsXe3p[4].value, // sendCount
        expectedOutputMetricsXe3p[5].value, // distAccCount
        expectedOutputMetricsXe3p[6].value, // sbidCount
        expectedOutputMetricsXe3p[7].value, // syncStallCount
        expectedOutputMetricsXe3p[8].value, // instrFetchStallCount
        expectedOutputMetricsXe3p[0].value  // activeCount
    };

    void *sumIpData = reinterpret_cast<void *>(&reportData);
    std::vector<zet_typed_value_t> ipDataValues{};
    l0GfxCoreHelper.stallSumIpDataToTypedValues(ip, sumIpData, ipDataValues);
    EXPECT_EQ(11u, ipDataValues.size());
    // IP goes first
    EXPECT_EQ(ip, ipDataValues[0].value.ui64);
    for (uint64_t i = 0; i < static_cast<uint64_t>(expectedOutputMetricsXe3p.size()); i++) {
        EXPECT_EQ(expectedOutputMetricsXe3p[i].value, ipDataValues[i + 1].value.ui64);
    }
}

XE3P_CORETEST_F(L0GfxCoreHelperTestXe3p, GivenL0GfxCoreHelperWhenCheckingMetricsAggregationSupportThenReturnFalse) {
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0].get();
    auto &l0GfxCoreHelper = rootDeviceEnvironment.getHelper<L0GfxCoreHelper>();

    EXPECT_FALSE(l0GfxCoreHelper.supportMetricsAggregation());
}

} // namespace ult
} // namespace L0
