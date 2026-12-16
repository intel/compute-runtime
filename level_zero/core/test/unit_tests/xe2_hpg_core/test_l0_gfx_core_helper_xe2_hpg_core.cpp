/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/xe2_hpg_core/hw_cmds.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/default_hw_info.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_memory_operations_handler.h"
#include "shared/test/common/test_macros/header/per_product_test_definitions.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"

namespace L0 {
namespace ult {

using L0GfxCoreHelperTestXe2Hpg = Test<DeviceFixture>;

HWTEST_EXCLUDE_PRODUCT(L0GfxCoreHelperTest, givenL0GfxCoreHelperWhenAskingForImageCompressionSupportThenReturnFalse, IGFX_XE2_HPG_CORE);
HWTEST_EXCLUDE_PRODUCT(L0GfxCoreHelperTest, whenAlwaysAllocateEventInLocalMemCalledThenReturnFalse_IsNotXeHpcCore, IGFX_XE2_HPG_CORE);

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, givenL0GfxCoreHelperWhenGetRegsetTypeForLargeGrfDetectionIsCalledThenSrRegsetTypeIsRetuned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(ZET_DEBUG_REGSET_TYPE_SR_INTEL_GPU, l0GfxCoreHelper.getRegsetTypeForLargeGrfDetection());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, whenAlwaysAllocateEventInLocalMemCalledThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.alwaysAllocateEventInLocalMem());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, givenL0GfxCoreHelperWhenAskingForImageCompressionSupportThenReturnCorrectValue) {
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

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, givenL0GfxCoreHelperWhenAskingForUsmCompressionSupportThenReturnCorrectValue) {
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

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForStateComputeModeTrackingSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsStateComputeModeTracking());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForFrontEndTrackingSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsFrontEndTracking());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForPipelineSelectTrackingSupportThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsPipelineSelectTracking());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForStateBaseAddressTrackingSupportThenReturnFalse) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_FALSE(l0GfxCoreHelper.platformSupportsStateBaseAddressTracking(device->getNEODevice()->getRootDeviceEnvironment()));
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForPlatformSupportsImmediateFlushTaskThenReturnTrue) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.platformSupportsImmediateComputeFlushTask());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenGettingCmdlistUpdateCapabilityThenReturnCorrectValue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(127u, l0GfxCoreHelper.getPlatformCmdListUpdateCapabilities());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenGettingRecordReplayGraphCapabilityThenReturnCorrectValue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    constexpr ze_record_replay_graph_ext_flags_t expectedFlags = ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_IMMUTABLE_GRAPH | ZE_RECORD_REPLAY_GRAPH_EXT_FLAG_MUTABLE_GRAPH;
    EXPECT_EQ(expectedFlags, l0GfxCoreHelper.getPlatformRecordReplayGraphCapabilities());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenGettingMutableGraphCapabilityThenReturnCorrectValue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    constexpr ze_mutable_graph_node_exp_flags_t expectedFlags = ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_KERNEL_ARGUMENT | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_COUNT |
                                                                ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GROUP_SIZE | ZE_MUTABLE_GRAPH_NODE_EXP_FLAG_GLOBAL_OFFSET;
    EXPECT_EQ(expectedFlags, l0GfxCoreHelper.getPlatformMutableGraphCapabilities());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCallingThreadResumeRequiresUnlockThenReturnFalse) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_FALSE(l0GfxCoreHelper.threadResumeRequiresUnlock());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe3pWhenCallingisThreadControlStoppedSupportedThenReturnTrue) {
    const auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_TRUE(l0GfxCoreHelper.isThreadControlStoppedSupported());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForDeletingIpSamplingMapWithNullValuesThenMapRemainstheSameSize) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::map<uint64_t, void *> stallSumIpDataMap;
    stallSumIpDataMap.emplace(std::pair<uint64_t, void *>(0ull, nullptr));
    l0GfxCoreHelper.stallIpDataMapDeleteSumData(stallSumIpDataMap);
    EXPECT_NE(0u, stallSumIpDataMap.size());
}

#pragma pack(1)
typedef struct StallSumIpDataXe2Core {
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
} StallSumIpDataXe2Core_t;
#pragma pack()

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForDeletingValidMapIpSamplingEntryThenMapRemainstheSameSize) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::map<uint64_t, void *> stallSumIpDataMap;

    StallSumIpDataXe2Core *stallSumData = new StallSumIpDataXe2Core;
    stallSumIpDataMap.emplace(std::pair<uint64_t, void *>(0ull, stallSumData));
    std::map<uint64_t, void *>::iterator it = stallSumIpDataMap.begin();
    l0GfxCoreHelper.stallIpDataMapDeleteSumDataEntry(it);
    EXPECT_EQ(1u, stallSumIpDataMap.size());

    l0GfxCoreHelper.stallIpDataMapDeleteSumDataEntry(it); // if entry not found it is skipped
    EXPECT_EQ(1u, stallSumIpDataMap.size());
    stallSumIpDataMap.clear();
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenL0HelperCanAddIPsFromDataThenSuccess) {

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

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenUpdatingStallIpDataMapFromDataThenMaskedIpIsShiftedOnlyWhenRequested) {
    constexpr uint64_t rawIp = 0x00000000f0000001ull;
    constexpr uint64_t maskedIp = 0x10000001ull;
    constexpr uint64_t maskedAndShiftedIp = 0x80000008ull;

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

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenL0HelperCanAddIPsFromMapThenSuccess) {

    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();

    std::map<uint64_t, void *> stallSourceIpDataMap;
    StallSumIpDataXe2Core_t *stallSumData = new StallSumIpDataXe2Core_t;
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

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForGetIpSamplingIpMaskThenCorrectValueIsReturned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(0x1fffffffull, l0GfxCoreHelper.getIpSamplingIpMask());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForGetIpSamplingIpBitShiftThenCorrectValueIsReturned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(3u, l0GfxCoreHelper.getIpSamplingIpBitShift());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenCheckingL0HelperForGetOaTimestampValidBitsThenCorrectValueIsReturned) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    EXPECT_EQ(56u, l0GfxCoreHelper.getOaTimestampValidBits());
}

struct OutputReportMetrics {
    const char *metricName;
    uint64_t value;
};

std::vector<OutputReportMetrics> expectedOutputMetricsXe2 = {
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

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenGetIpSamplingReportMetricsIsCalledThenOrderOfMetricsIsCorrect) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    std::vector<std::pair<const char *, const char *>> metrics{};
    metrics = l0GfxCoreHelper.getStallSamplingReportMetrics();
    EXPECT_EQ(expectedOutputMetricsXe2.size(), metrics.size());
    for (size_t i = 0; i < expectedOutputMetricsXe2.size(); i++) {
        EXPECT_STREQ(expectedOutputMetricsXe2[i].metricName, metrics[i].first);
    }
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenXe2HpgWhenStallSumIpDataToTypedValuesIsCalledThenValuesAreCorrectlyConverted) {
    auto &l0GfxCoreHelper = getHelper<L0GfxCoreHelper>();
    uint64_t ip = 10ull;

    StallSumIpDataXe2Core reportData = {
        expectedOutputMetricsXe2[1].value, // tdrCount
        expectedOutputMetricsXe2[9].value, // otherCount
        expectedOutputMetricsXe2[2].value, // controlCount
        expectedOutputMetricsXe2[3].value, // pipeStallCount
        expectedOutputMetricsXe2[4].value, // sendCount
        expectedOutputMetricsXe2[5].value, // distAccCount
        expectedOutputMetricsXe2[6].value, // sbidCount
        expectedOutputMetricsXe2[7].value, // syncStallCount
        expectedOutputMetricsXe2[8].value, // instrFetchStallCount
        expectedOutputMetricsXe2[0].value  // activeCount
    };

    void *sumIpData = reinterpret_cast<void *>(&reportData);
    std::vector<zet_typed_value_t> ipDataValues{};
    l0GfxCoreHelper.stallSumIpDataToTypedValues(ip, sumIpData, ipDataValues);
    EXPECT_EQ(11u, ipDataValues.size());
    // IP goes first
    EXPECT_EQ(ip, ipDataValues[0].value.ui64);
    for (uint64_t i = 0; i < static_cast<uint64_t>(expectedOutputMetricsXe2.size()); i++) {
        EXPECT_EQ(expectedOutputMetricsXe2[i].value, ipDataValues[i + 1].value.ui64);
    }
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, GivenL0GfxCoreHelperWhenCheckingMetricsAggregationSupportThenReturnFalse) {
    MockExecutionEnvironment executionEnvironment;
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0].get();
    auto &l0GfxCoreHelper = rootDeviceEnvironment.getHelper<L0GfxCoreHelper>();

    EXPECT_FALSE(l0GfxCoreHelper.supportMetricsAggregation());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, givenDecompressStatusWhenDecompressingForP2pThenOnlyFailureIsReported) {
    auto memoryOperations = new NEO::MockMemoryOperations;
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(memoryOperations);
    auto &l0GfxCoreHelper = neoDevice->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    NEO::MockGraphicsAllocation allocation(0u, nullptr, MemoryConstants::pageSize);

    memoryOperations->decompressResult = NEO::MemoryOperationsStatus::failed;
    EXPECT_FALSE(l0GfxCoreHelper.p2pDecompressBufferIfRequired(&allocation, driverHandle.get()));
    memoryOperations->decompressResult = NEO::MemoryOperationsStatus::success;
    EXPECT_TRUE(l0GfxCoreHelper.p2pDecompressBufferIfRequired(&allocation, driverHandle.get()));
    memoryOperations->decompressResult = NEO::MemoryOperationsStatus::unsupported;
    EXPECT_TRUE(l0GfxCoreHelper.p2pDecompressBufferIfRequired(&allocation, driverHandle.get()));
    EXPECT_EQ(3u, memoryOperations->decompressDevices.size());

    memoryOperations->decompressResult = NEO::MemoryOperationsStatus::failed;
    NEO::MockGraphicsAllocation allocationOfRootOutsideDriverHandle(1u, nullptr, MemoryConstants::pageSize);
    EXPECT_TRUE(l0GfxCoreHelper.p2pDecompressBufferIfRequired(&allocationOfRootOutsideDriverHandle, driverHandle.get()));
    EXPECT_EQ(3u, memoryOperations->decompressDevices.size());
}

XE2_HPG_CORETEST_F(L0GfxCoreHelperTestXe2Hpg, givenP2pDecompressFailsWhenGettingIpcHandleOrExportFdThenIncompatibleResourceIsReturned) {
    auto memoryOperations = new NEO::MockMemoryOperations;
    neoDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(memoryOperations);

    ze_device_mem_alloc_desc_t deviceDesc{ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC};
    void *ptr = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, context->allocDeviceMem(device->toHandle(), &deviceDesc, MemoryConstants::pageSize64k, 0u, &ptr));

    memoryOperations->decompressResult = NEO::MemoryOperationsStatus::failed;
    ze_ipc_mem_handle_t ipcHandle{};
    EXPECT_EQ(ZE_RESULT_ERROR_INCOMPATIBLE_RESOURCE, context->getIpcMemHandle(ptr, nullptr, &ipcHandle));

    ze_external_memory_export_fd_t exportFd{ZE_STRUCTURE_TYPE_EXTERNAL_MEMORY_EXPORT_FD};
    exportFd.flags = ZE_EXTERNAL_MEMORY_TYPE_FLAG_DMA_BUF;
    exportFd.fd = -1;
    ze_memory_allocation_properties_t memoryProperties{ZE_STRUCTURE_TYPE_MEMORY_ALLOCATION_PROPERTIES, &exportFd};
    EXPECT_EQ(ZE_RESULT_ERROR_INCOMPATIBLE_RESOURCE, context->getMemAllocProperties(ptr, &memoryProperties, nullptr));
    EXPECT_EQ(-1, exportFd.fd);

    memoryOperations->decompressResult = NEO::MemoryOperationsStatus::success;
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->getIpcMemHandle(ptr, nullptr, &ipcHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, context->putIpcMemHandle(ipcHandle));

    EXPECT_EQ(ZE_RESULT_SUCCESS, context->freeMem(ptr));
}

using L0GfxCoreHelperMultiDeviceTestXe2Hpg = Test<MultiDeviceFixture>;

XE2_HPG_CORETEST_F(L0GfxCoreHelperMultiDeviceTestXe2Hpg, givenDriverHandleWhoseOnlyDeviceIsRootDeviceOneWhenDecompressingForP2pThenThatDeviceIsUsed) {
    auto deviceOfRootOne = driverHandle->devices[1];
    ASSERT_EQ(1u, deviceOfRootOne->getNEODevice()->getRootDeviceIndex());
    VariableBackup<std::vector<L0::Device *>> devicesBackup(&driverHandle->devices, std::vector<L0::Device *>{deviceOfRootOne});

    auto memoryOperations = new NEO::MockMemoryOperations;
    deviceOfRootOne->getNEODevice()->getExecutionEnvironment()->rootDeviceEnvironments[1]->memoryOperationsInterface.reset(memoryOperations);
    auto &l0GfxCoreHelper = deviceOfRootOne->getNEODevice()->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();

    NEO::MockGraphicsAllocation allocation(1u, nullptr, MemoryConstants::pageSize);
    l0GfxCoreHelper.p2pDecompressBufferIfRequired(&allocation, driverHandle.get());
    ASSERT_EQ(1u, memoryOperations->decompressDevices.size());
    EXPECT_EQ(deviceOfRootOne->getNEODevice(), memoryOperations->decompressDevices[0]);

    NEO::MockGraphicsAllocation allocationOfRootOutsideDriverHandle(0u, nullptr, MemoryConstants::pageSize);
    l0GfxCoreHelper.p2pDecompressBufferIfRequired(&allocationOfRootOutsideDriverHandle, driverHandle.get());
    EXPECT_EQ(1u, memoryOperations->decompressDevices.size());
}

} // namespace ult
} // namespace L0
