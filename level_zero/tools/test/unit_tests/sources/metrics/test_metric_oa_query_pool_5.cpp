/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/extensions/public/ze_exp_ext.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/tools/source/metrics/metric_oa_source.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/metric_query_pool_fixture.h"

#include "gtest/gtest.h"

namespace L0 {
namespace ult {
TEST_F(MultiDeviceMetricQueryPoolTest, givenUninitializedMetricsLibraryWhenGetGpuCommandsIsCalledThenReturnsFail) {

    auto &metricSource = devices[0]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    auto &metricsLibrary = metricSource.getMetricsLibrary();
    CommandBufferData_1_0 commandBuffer = {};

    mockMetricEnumeration->isInitializedResult = false;

    const bool result = metricsLibrary.getGpuCommands(commandBuffer);

    EXPECT_EQ(result, false);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenValidArgumentsWhenZetMetricGroupCalculateMetricValuesExpThenReturnsSuccess) {

    zet_device_handle_t metricDevice = devices[0]->toHandle();
    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    zet_metric_group_handle_t metricGroupHandle = {};

    zet_metric_query_handle_t queryHandle = {};
    zet_metric_query_pool_handle_t poolHandle = {};
    zet_metric_query_pool_desc_t poolDesc = {};
    poolDesc.stype = ZET_STRUCTURE_TYPE_METRIC_QUERY_POOL_DESC;
    poolDesc.count = 1;
    poolDesc.type = ZET_METRIC_QUERY_POOL_TYPE_PERFORMANCE;

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    QueryHandle_1_0 metricsLibraryQueryHandle = {&value};
    ContextHandle_1_0 metricsLibraryContextHandle = {&value};

    uint32_t returnedMetricCount = 1;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    for (uint32_t i = 0; i < subDeviceCount; ++i) {

        mockMetricsLibrarySubDevices[i]->getMetricQueryReportSizeOutSize = oaConcurrentGroup.metricSetParams.QueryReportSize;
    }

    mockMetricsLibrary->getMetricQueryReportSizeOutSize = oaConcurrentGroup.metricSetParams.QueryReportSize;

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = metricsLibraryContextHandle;
    mockMetricsLibrary->g_mockApi->queryCreateOutHandle = metricsLibraryQueryHandle;
    mockMetricsLibrary->g_mockApi->getParameterOutValue = value;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Create metric query pool.
    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroupHandle, &poolDesc, &poolHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);

    // Create metric query.
    EXPECT_EQ(zetMetricQueryCreate(poolHandle, 0, &queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(queryHandle, nullptr);

    // Get desired raw data size.
    size_t rawSize = 0;
    EXPECT_EQ(zetMetricQueryGetData(queryHandle, &rawSize, nullptr), ZE_RESULT_SUCCESS);
    const size_t expectedRawSize = (oaConcurrentGroup.metricSetParams.QueryReportSize * subDeviceCount) + sizeof(OaMetricGroupCalculateHeader) + (2 * sizeof(uint32_t) * subDeviceCount);
    EXPECT_EQ(rawSize, expectedRawSize);

    // Get data.
    std::vector<uint8_t> rawData;
    rawData.resize(rawSize);
    EXPECT_EQ(zetMetricQueryGetData(queryHandle, &rawSize, rawData.data()), ZE_RESULT_SUCCESS);

    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawSize, rawData.data(), &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, subDeviceCount);
    EXPECT_EQ(totalMetricCount, subDeviceCount * oaConcurrentGroup.metricSetParams.MetricsCount);

    std::vector<uint32_t> metricCounts(dataCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawSize, rawData.data(), &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCounts[0], oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(metricCounts[1], oaConcurrentGroup.metricSetParams.MetricsCount);

    // Destroy query and its pool.
    EXPECT_EQ(zetMetricQueryDestroy(queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenCorrectArgumentsWhenActivateMetricGroupsIsCalledThenReturnsSuccess) {

    zet_device_handle_t metricDevice = devices[0]->toHandle();
    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    zet_metric_group_handle_t metricGroupHandle = {};

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    ConfigurationHandle_1_0 metricsLibraryConfigurationHandle = {&value};
    ContextHandle_1_0 metricsLibraryContextHandle = {&value};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = metricsLibraryContextHandle;
    mockMetricsLibrary->g_mockApi->configurationCreateOutHandle = metricsLibraryConfigurationHandle;
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = subDeviceCount;
    mockMetricsLibrary->g_mockApi->configurationDeactivationCounter = subDeviceCount;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Activate metric group (deferred).
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Activate metric groups.
    devices[0]->activateMetricGroups();

    // Deactivate metric groups.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDevice, 0, nullptr), ZE_RESULT_SUCCESS);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenActivationAndDeactivationFailOnSubDevicesWhenMetricGroupsAreActivatedAndDeactivatedThenErrorIsReturnedAndAllSubDevicesAreDeactivated) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    TypedValue_1_0 value = {};

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = {&value};
    mockMetricsLibrary->g_mockApi->configurationCreateOutHandle = {&value};

    zet_metric_group_handle_t metricGroupHandle = {};
    uint32_t metricGroupCount = 1;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zetMetricGroupGet(l0Device.toHandle(), &metricGroupCount, &metricGroupHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), l0Device.toHandle(), 1, &metricGroupHandle));

    mockMetricsLibrary->g_mockApi->configurationActivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, l0Device.activateMetricGroups());

    mockMetricsLibrary->g_mockApi->configurationActivateResult = StatusCode::Success;
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = subDeviceCount;
    EXPECT_EQ(ZE_RESULT_SUCCESS, l0Device.activateMetricGroups());

    mockMetricsLibrary->g_mockApi->configurationDeactivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationDeactivationCounter = subDeviceCount;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zetContextActivateMetricGroups(context->toHandle(), l0Device.toHandle(), 0, nullptr));
    EXPECT_EQ(0u, mockMetricsLibrary->g_mockApi->configurationDeactivationCounter);
    for (auto &subDevice : l0Device.subDevices) {
        auto &subDeviceSource = subDevice->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
        EXPECT_FALSE(subDeviceSource.isMetricGroupActivatedInHw());
    }
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenDeactivationOfReplacedMetricGroupFailsWhenAnotherMetricGroupIsActivatedThenErrorIsReturnedAndNoSubDeviceKeepsAnyMetricGroupActivated) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.concurrentGroupParams.MetricSetsCount = 2;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    Mock<IMetricSet_1_13> secondMetricSet;
    MetricsDiscovery::TMetricSetParams_1_11 secondMetricSetParams = {};
    secondMetricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    secondMetricSet.GetParamsResult = &secondMetricSetParams;
    oaConcurrentGroup.concurrentGroup.getMetricSetResults = {&oaConcurrentGroup.metricSet, &secondMetricSet};

    TypedValue_1_0 value = {};

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = {&value};
    mockMetricsLibrary->g_mockApi->configurationCreateOutHandle = {&value};

    zet_metric_group_handle_t metricGroupHandles[2] = {};
    uint32_t metricGroupCount = 2;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zetMetricGroupGet(l0Device.toHandle(), &metricGroupCount, metricGroupHandles));
    ASSERT_EQ(2u, metricGroupCount);
    ASSERT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), l0Device.toHandle(), 1, &metricGroupHandles[0]));
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = subDeviceCount;
    ASSERT_EQ(ZE_RESULT_SUCCESS, l0Device.activateMetricGroups());

    mockMetricsLibrary->g_mockApi->configurationDeactivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationDeactivationCounter = subDeviceCount;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zetContextActivateMetricGroups(context->toHandle(), l0Device.toHandle(), 1, &metricGroupHandles[1]));
    EXPECT_EQ(0u, mockMetricsLibrary->g_mockApi->configurationDeactivationCounter);

    EXPECT_EQ(ZE_RESULT_SUCCESS, l0Device.activateMetricGroups());
    for (auto &subDevice : l0Device.subDevices) {
        auto &subDeviceSource = subDevice->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
        EXPECT_FALSE(subDeviceSource.isMetricGroupActivatedInHw());
    }
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenMetricQueryPoolIsDestroyedWhenMetricsLibraryIsReleasedThenImplicitScalingStatusIsNotModified) {

    zet_device_handle_t metricDevice = devices[0]->toHandle();
    auto &l0Device = *static_cast<Device *>(devices[0]);

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    zet_metric_group_handle_t metricGroupHandle = {};

    zet_metric_query_handle_t queryHandle = {};
    zet_metric_query_pool_handle_t poolHandle = {};
    zet_metric_query_pool_desc_t poolDesc = {};
    poolDesc.stype = ZET_STRUCTURE_TYPE_METRIC_QUERY_POOL_DESC;
    poolDesc.count = 1;
    poolDesc.type = ZET_METRIC_QUERY_POOL_TYPE_PERFORMANCE;

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    QueryHandle_1_0 metricsLibraryQueryHandle = {&value};
    ContextHandle_1_0 metricsLibraryContextHandle = {&value};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = metricsLibraryContextHandle;
    mockMetricsLibrary->g_mockApi->queryCreateOutHandle = metricsLibraryQueryHandle;
    mockMetricsLibrary->g_mockApi->getParameterOutValue = value;

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    auto &metricSource = l0Device.subDevices[0]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    auto &metricsLibrary = metricSource.getMetricsLibrary();
    auto dummy = ClientOptionsData_1_0{};
    auto workloadPartition = ClientOptionsData_1_0{};

    // Verify that workload partition is set, before Metrics Library release
    metricsLibrary.getSubDeviceClientOptions(dummy, dummy, dummy, workloadPartition);
    EXPECT_EQ(workloadPartition.Type, MetricsLibraryApi::ClientOptionsType::WorkloadPartition);
    EXPECT_EQ(workloadPartition.WorkloadPartition.Enabled, true);

    // Initiate a Metrics Library Release by releasing Metric Query Pool
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroupHandle, &poolDesc, &poolHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryCreate(poolHandle, 0, &queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 0, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryDestroy(queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);

    // Verify again that workload partition is not reset
    metricsLibrary.getSubDeviceClientOptions(dummy, dummy, dummy, workloadPartition);
    EXPECT_EQ(workloadPartition.Type, MetricsLibraryApi::ClientOptionsType::WorkloadPartition);
    EXPECT_EQ(workloadPartition.WorkloadPartition.Enabled, true);
}

TEST_F(MultiDeviceMetricQueryPoolAffinityMaskTest, givenAffinityMaskEnabledWhenGetSubDeviceClientOptionsIsCalledThenReturnCorrectSubDeviceNumber) {

    auto subDevice = ClientOptionsData_1_0{};
    auto subDeviceIndex = ClientOptionsData_1_0{};
    auto subDeviceCount = ClientOptionsData_1_0{};
    auto workloadPartition = ClientOptionsData_1_0{};

    // Root Device is used with Affinity Mask 0.1
    auto &metricSource = devices[0]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    auto &metricsLibrary = metricSource.getMetricsLibrary();

    metricsLibrary.getSubDeviceClientOptions(subDevice, subDeviceIndex, subDeviceCount, workloadPartition);

    EXPECT_EQ(subDevice.Type, MetricsLibraryApi::ClientOptionsType::SubDevice);
    // Expect Sub Device Enabled
    EXPECT_EQ(subDevice.SubDevice.Enabled, true);

    EXPECT_EQ(subDeviceIndex.Type, MetricsLibraryApi::ClientOptionsType::SubDeviceIndex);
    // Enabled Sub Device index is used
    EXPECT_EQ(subDeviceIndex.SubDeviceIndex.Index, 1);
}

} // namespace ult
} // namespace L0
