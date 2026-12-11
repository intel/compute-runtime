/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/common/test_macros/test_base.h"

#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/tools/source/metrics/metric_oa_source.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/metric_query_pool_fixture.h"

#include "gtest/gtest.h"

#include <cstdint>
#include <vector>

namespace L0 {
namespace ult {

TEST_F(MetricQueryPoolTest, givenMetricQueryIsActiveWhenMetricQueryPoolDestroyIsCalledThenMetricLibraryIsNotReleased) {

    zet_device_handle_t metricDevice = device->toHandle();

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricSource);

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    metricGroupProperties.samplingType = ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED;

    zet_metric_query_handle_t queryHandle[2] = {};
    zet_metric_query_pool_handle_t poolHandle[2] = {};
    zet_metric_query_pool_desc_t poolDesc = {};
    poolDesc.stype = ZET_STRUCTURE_TYPE_METRIC_QUERY_POOL_DESC;
    poolDesc.count = 1;
    poolDesc.type = ZET_METRIC_QUERY_POOL_TYPE_PERFORMANCE;

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    QueryHandle_1_0 metricsLibraryQueryHandle = {&value};
    ContextHandle_1_0 metricsLibraryContextHandle = {&value};

    metricGroup.getPropertiesOutProperties = &metricGroupProperties;

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = metricsLibraryContextHandle;
    mockMetricsLibrary->g_mockApi->queryCreateOutHandle = metricsLibraryQueryHandle;
    mockMetricsLibrary->g_mockApi->getParameterOutValue = value;

    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroup.toHandle(), &poolDesc, &poolHandle[0]), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle[0], nullptr);

    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroup.toHandle(), &poolDesc, &poolHandle[1]), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle[1], nullptr);

    EXPECT_EQ(zetMetricQueryCreate(poolHandle[0], 0, &queryHandle[0]), ZE_RESULT_SUCCESS);
    EXPECT_NE(queryHandle[0], nullptr);

    EXPECT_EQ(zetMetricQueryCreate(poolHandle[1], 0, &queryHandle[1]), ZE_RESULT_SUCCESS);
    EXPECT_NE(queryHandle[1], nullptr);

    EXPECT_EQ(zetMetricQueryDestroy(queryHandle[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle[0]), ZE_RESULT_SUCCESS);

    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryDestroy(queryHandle[1]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle[1]), ZE_RESULT_SUCCESS);

    EXPECT_NE(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);
}

TEST_F(MetricQueryPoolTest, givenMetricQueryIsActiveWhenMetricGroupDeactivateIsCalledThenMetricLibraryIsNotReleased) {

    zet_device_handle_t metricDevice = device->toHandle();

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
    EXPECT_EQ(zetMetricGroupGet(metricDevice, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDevice, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDevice, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroupHandle, &poolDesc, &poolHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);

    EXPECT_EQ(zetMetricQueryCreate(poolHandle, 0, &queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(queryHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDevice, 0, nullptr), ZE_RESULT_SUCCESS);

    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryDestroy(queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);

    EXPECT_NE(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);
}

TEST_F(MetricQueryPoolTest, givenMetricGroupIsActiveWhenQueryPoolDestroyIsCalledThenMetricLibraryIsNotReleased) {

    zet_device_handle_t metricDevice = device->toHandle();
    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();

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
    mockMetricsLibrary->g_mockApi->configurationCreateOutHandle = {&value};
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
    mockMetricsLibrary->g_mockApi->configurationDeactivationCounter = 1;

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDevice, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDevice, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDevice, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroupHandle, &poolDesc, &poolHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);

    EXPECT_EQ(zetMetricQueryCreate(poolHandle, 0, &queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(queryHandle, nullptr);

    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(ZE_RESULT_SUCCESS, metricSource.activateMetricGroupsAlreadyDeferred());

    EXPECT_EQ(zetMetricQueryDestroy(queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDevice, 0, nullptr), ZE_RESULT_SUCCESS);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenSubDeviceWhenGetSubDeviceClientOptionsIsCalledThenReturnSubDeviceProperties) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    auto subDevice = ClientOptionsData_1_0{};
    auto subDeviceIndex = ClientOptionsData_1_0{};
    auto subDeviceCount = ClientOptionsData_1_0{};
    auto workloadPartition = ClientOptionsData_1_0{};

    // Sub devices
    for (uint32_t i = 0, count = l0Device.numSubDevices; i < count; ++i) {

        auto &metricSource = l0Device.subDevices[i]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
        auto &metricsLibrary = metricSource.getMetricsLibrary();

        metricsLibrary.getSubDeviceClientOptions(subDevice, subDeviceIndex, subDeviceCount, workloadPartition);

        EXPECT_EQ(subDevice.Type, MetricsLibraryApi::ClientOptionsType::SubDevice);
        EXPECT_EQ(subDevice.SubDevice.Enabled, true);

        EXPECT_EQ(subDeviceIndex.Type, MetricsLibraryApi::ClientOptionsType::SubDeviceIndex);
        EXPECT_EQ(subDeviceIndex.SubDeviceIndex.Index, i);

        EXPECT_EQ(subDeviceCount.Type, MetricsLibraryApi::ClientOptionsType::SubDeviceCount);
        EXPECT_EQ(subDeviceCount.SubDeviceCount.Count, std::max(l0Device.numSubDevices, 1u));

        EXPECT_EQ(workloadPartition.Type, MetricsLibraryApi::ClientOptionsType::WorkloadPartition);
        EXPECT_EQ(workloadPartition.WorkloadPartition.Enabled, false);
    }
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenSubDeviceWithWorkloadPartitionWhenGetSubDeviceClientOptionsIsCalledThenReturnSubDeviceProperties) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    auto subDevice = ClientOptionsData_1_0{};
    auto subDeviceIndex = ClientOptionsData_1_0{};
    auto subDeviceCount = ClientOptionsData_1_0{};
    auto workloadPartition = ClientOptionsData_1_0{};

    // Sub devices
    for (uint32_t i = 0, count = l0Device.numSubDevices; i < count; ++i) {

        auto &metricSource = l0Device.subDevices[i]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
        auto &metricsLibrary = metricSource.getMetricsLibrary();

        metricsLibrary.enableWorkloadPartition();

        metricsLibrary.getSubDeviceClientOptions(subDevice, subDeviceIndex, subDeviceCount, workloadPartition);

        EXPECT_EQ(subDevice.Type, MetricsLibraryApi::ClientOptionsType::SubDevice);
        EXPECT_EQ(subDevice.SubDevice.Enabled, true);

        EXPECT_EQ(subDeviceIndex.Type, MetricsLibraryApi::ClientOptionsType::SubDeviceIndex);
        EXPECT_EQ(subDeviceIndex.SubDeviceIndex.Index, i);

        EXPECT_EQ(subDeviceCount.Type, MetricsLibraryApi::ClientOptionsType::SubDeviceCount);
        EXPECT_EQ(subDeviceCount.SubDeviceCount.Count, std::max(l0Device.numSubDevices, 1u));

        EXPECT_EQ(workloadPartition.Type, MetricsLibraryApi::ClientOptionsType::WorkloadPartition);
        EXPECT_EQ(workloadPartition.WorkloadPartition.Enabled, true);
    }
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenCorrectArgumentsWhenZetMetricQueryPoolCreateIsCalledThenReturnsSuccess) {

    zet_device_handle_t metricDevice = devices[0]->toHandle();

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

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Activate metric group.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Create metric query pool.
    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroupHandle, &poolDesc, &poolHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);

    // Create metric query.
    EXPECT_EQ(zetMetricQueryCreate(poolHandle, 0, &queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(queryHandle, nullptr);

    // Destroy query and its pool.
    EXPECT_EQ(zetMetricQueryDestroy(queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenImplicitScalingIsEnabledWhenMetricsAreEnumeratedThenWorkPartitionIsEnabledForSubdevices) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    auto subDeviceClientOptions = ClientOptionsData_1_0{};
    auto subDeviceIndexClientOptions = ClientOptionsData_1_0{};
    auto subDeviceCountClientOptions = ClientOptionsData_1_0{};
    auto workloadPartitionClientOptions = ClientOptionsData_1_0{};

    for (uint32_t i = 0, count = subDeviceCount; i < count; ++i) {

        auto &metricSource = l0Device.subDevices[i]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
        auto &metricsLibrary = metricSource.getMetricsLibrary();
        metricsLibrary.getSubDeviceClientOptions(subDeviceClientOptions, subDeviceIndexClientOptions,
                                                 subDeviceCountClientOptions, workloadPartitionClientOptions);
        EXPECT_EQ(workloadPartitionClientOptions.Type, MetricsLibraryApi::ClientOptionsType::WorkloadPartition);
        EXPECT_EQ(workloadPartitionClientOptions.WorkloadPartition.Enabled, false);
    }

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    for (uint32_t i = 0, count = l0Device.numSubDevices; i < count; ++i) {

        auto &metricSource = l0Device.subDevices[i]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
        auto &metricsLibrary = metricSource.getMetricsLibrary();
        metricsLibrary.getSubDeviceClientOptions(subDeviceClientOptions, subDeviceIndexClientOptions,
                                                 subDeviceCountClientOptions, workloadPartitionClientOptions);
        EXPECT_EQ(workloadPartitionClientOptions.Type, MetricsLibraryApi::ClientOptionsType::WorkloadPartition);
        EXPECT_EQ(workloadPartitionClientOptions.WorkloadPartition.Enabled, true);
    }
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenEnableWalkerPartitionIsOnWhenZetCommandListAppendMetricQueryBeginEndIsCalledForSubDeviceThenReturnsSuccess) {

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableWalkerPartition.set(1);

    auto &l0Device = *static_cast<Device *>(devices[0]);
    zet_device_handle_t metricDeviceHandle = l0Device.subDevices[0]->toHandle();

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

    openMetricsAdapterSubDevice(0);

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = metricsLibraryContextHandle;
    mockMetricsLibrary->g_mockApi->queryCreateOutHandle = metricsLibraryQueryHandle;
    mockMetricsLibrary->g_mockApi->getParameterOutValue = value;

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDeviceHandle, metricGroupHandle, &poolDesc, &poolHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);

    EXPECT_EQ(zetMetricQueryCreate(poolHandle, 0, &queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(queryHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 0, nullptr), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryDestroy(queryHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenEnableWalkerPartitionIsOnWhenZetCommandListAppendMetricMemoryBarrierIsCalledForSubDeviceThenReturnsSuccess) {

    DebugManagerStateRestore restorer;
    debugManager.flags.EnableWalkerPartition.set(1);

    auto &l0Device = *static_cast<Device *>(devices[0]);

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(l0Device.subDevices[0], NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
    zet_command_list_handle_t commandListHandle = commandList->toHandle();

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    ContextHandle_1_0 metricsLibraryContextHandle = {&value};

    CommandBufferSize_1_0 commandBufferSize = {};
    commandBufferSize.GpuMemorySize = 100;

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = metricsLibraryContextHandle;
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize = commandBufferSize;

    EXPECT_EQ(zetCommandListAppendMetricMemoryBarrier(commandListHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenFailedMetricsLibraryContextWhenZetMetricQueryPoolCreateIsCalledThenReturnFail) {

    zet_device_handle_t metricDevice = devices[0]->toHandle();

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    zet_metric_group_handle_t metricGroupHandle = {};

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
    mockMetricsLibrary->g_mockApi->queryCreateResults.push_back(StatusCode::Failed);
    mockMetricsLibrary->g_mockApi->queryCreateResults.push_back(StatusCode::Success);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Activate metric group.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Create metric query pool.
    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, metricGroupHandle, &poolDesc, &poolHandle), ZE_RESULT_ERROR_UNKNOWN);
}

TEST_F(MultiDeviceMetricQueryPoolTest, givenExecutionQueryTypeWhenZetMetricQueryPoolCreateIsCalledThenQueryPoolIsObtained) {
    zet_device_handle_t metricDevice = devices[0]->toHandle();

    zet_metric_query_pool_handle_t poolHandle = {};
    zet_metric_query_pool_desc_t poolDesc = {};
    poolDesc.stype = ZET_STRUCTURE_TYPE_METRIC_QUERY_POOL_DESC;
    poolDesc.count = 1;
    poolDesc.type = ZET_METRIC_QUERY_POOL_TYPE_EXECUTION;

    EXPECT_EQ(zetMetricQueryPoolCreate(context->toHandle(), metricDevice, nullptr, &poolDesc, &poolHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);
    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);
}

struct MetricGroupActivationErrorTest : public MetricQueryPoolTest {
    void SetUp() override {
        MetricQueryPoolTest::SetUp();

        oaConcurrentGroup.concurrentGroupParams.MetricSetsCount = 2;
        oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
        secondMetricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
        secondMetricSet.GetParamsResult = &secondMetricSetParams;
        oaConcurrentGroup.concurrentGroup.getMetricSetResults = {&oaConcurrentGroup.metricSet, &secondMetricSet};

        openMetricsAdapter();
        setupDefaultMocksForMetricDevice(metricsDevice);
        addConcurrentGroup(oaConcurrentGroup);

        mockMetricsLibrary->g_mockApi->contextCreateOutHandle = {&value};
        mockMetricsLibrary->g_mockApi->configurationCreateOutHandle = {&value};

        uint32_t metricGroupCount = 2;
        ASSERT_EQ(ZE_RESULT_SUCCESS, zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandles));
        ASSERT_EQ(2u, metricGroupCount);
    }

    void activateFirstMetricGroupInHw() {
        ASSERT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandles[0]));
        mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
        ASSERT_EQ(ZE_RESULT_SUCCESS, device->activateMetricGroups());
        ASSERT_TRUE(metricSource().isMetricGroupActivatedInHw());
    }

    OaMetricSourceImp &metricSource() {
        return device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    }

    MockOaConcurrentGroup oaConcurrentGroup;
    Mock<IMetricSet_1_13> secondMetricSet;
    MetricsDiscovery::TMetricSetParams_1_11 secondMetricSetParams = {};
    zet_metric_group_handle_t metricGroupHandles[2] = {};
    TypedValue_1_0 value = {};
};

TEST_F(MetricGroupActivationErrorTest, givenConfigurationActivationFailsWhenCommandListIsExecutedThenErrorIsReturnedAndActivationIsRetriedOnNextExecution) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandles[0]));

    ze_command_queue_desc_t queueDesc = {ZE_STRUCTURE_TYPE_COMMAND_QUEUE_DESC};
    ze_command_queue_handle_t queueHandle = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandQueueCreate(context->toHandle(), device->toHandle(), &queueDesc, &queueHandle));
    ze_command_list_desc_t listDesc = {ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC};
    ze_command_list_handle_t commandListHandle = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListCreate(context->toHandle(), device->toHandle(), &listDesc, &commandListHandle));
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeCommandListClose(commandListHandle));
    auto csr = CommandQueue::fromHandle(queueHandle)->getCsr();
    auto taskCountBeforeExecution = csr->peekTaskCount();

    mockMetricsLibrary->g_mockApi->configurationActivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zeCommandQueueExecuteCommandLists(queueHandle, 1, &commandListHandle, nullptr));
    EXPECT_EQ(taskCountBeforeExecution, csr->peekTaskCount());
    EXPECT_FALSE(metricSource().isMetricGroupActivatedInHw());

    mockMetricsLibrary->g_mockApi->configurationActivateResult = StatusCode::Success;
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandQueueExecuteCommandLists(queueHandle, 1, &commandListHandle, nullptr));
    EXPECT_TRUE(metricSource().isMetricGroupActivatedInHw());

    mockMetricsLibrary->g_mockApi->configurationDeactivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandListDestroy(commandListHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeCommandQueueDestroy(queueHandle));
}

TEST_F(MetricGroupActivationErrorTest, givenConfigurationActivationFailsWhenImmediateCommandListAppendsCommandListThenErrorIsReturnedAndNoCommandsAreLeftInImmediateCommandList) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandles[0]));

    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    commandList->close();
    auto commandListHandle = commandList->toHandle();

    ze_command_queue_desc_t queueDesc = {};
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    std::unique_ptr<L0::CommandList> immediateCommandList(CommandList::createImmediate(device, &queueDesc, false, NEO::EngineGroupType::renderCompute, returnValue));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediateCommandList->ensureImmediateResourcesInitialized());
    auto whiteBoxCmdList = CommandList::whiteboxCast(immediateCommandList.get());
    auto commandStream = whiteBoxCmdList->commandContainer.getCommandStream();
    auto usedBeforeAppend = commandStream->getUsed();

    ze_event_pool_desc_t eventPoolDesc = {ZE_STRUCTURE_TYPE_EVENT_POOL_DESC, nullptr, ZE_EVENT_POOL_FLAG_HOST_VISIBLE, 1};
    ze_event_pool_handle_t eventPoolHandle = nullptr;
    auto deviceHandle = device->toHandle();
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventPoolCreate(context->toHandle(), &eventPoolDesc, 1, &deviceHandle, &eventPoolHandle));
    ze_event_desc_t eventDesc = {ZE_STRUCTURE_TYPE_EVENT_DESC, nullptr, 0, ZE_EVENT_SCOPE_FLAG_HOST, ZE_EVENT_SCOPE_FLAG_HOST};
    ze_event_handle_t waitEventHandle = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zeEventCreate(eventPoolHandle, &eventDesc, &waitEventHandle));

    mockMetricsLibrary->g_mockApi->configurationActivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
    CommandListExecutionInternalOptions internalOptions = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, immediateCommandList->appendCommandLists(1, &commandListHandle, nullptr, 1, &waitEventHandle, internalOptions));
    EXPECT_EQ(usedBeforeAppend, commandStream->getUsed());
    EXPECT_FALSE(metricSource().isMetricGroupActivatedInHw());

    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventDestroy(waitEventHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventPoolDestroy(eventPoolHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr));
}

HWTEST_F(MetricGroupActivationErrorTest, givenConfigurationActivationFailsWhenMetricQueryBeginIsAppendedToInOrderImmediateCommandListThenErrorIsReturnedAndNoCommandsAreLeftAndPendingImplicitDependencyIsKept) {
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandles[0]));

    zet_metric_query_pool_desc_t poolDesc = {ZET_STRUCTURE_TYPE_METRIC_QUERY_POOL_DESC};
    poolDesc.count = 1;
    poolDesc.type = ZET_METRIC_QUERY_POOL_TYPE_EXECUTION;
    zet_metric_query_pool_handle_t poolHandle = nullptr;
    zet_metric_query_handle_t queryHandle = nullptr;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zetMetricQueryPoolCreate(context->toHandle(), device->toHandle(), nullptr, &poolDesc, &poolHandle));
    ASSERT_EQ(ZE_RESULT_SUCCESS, zetMetricQueryCreate(poolHandle, 0, &queryHandle));

    ze_command_queue_desc_t queueDesc = {};
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    queueDesc.flags = ZE_COMMAND_QUEUE_FLAG_IN_ORDER;
    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> immediateCommandList(CommandList::createImmediate(device, &queueDesc, false, NEO::EngineGroupType::renderCompute, returnValue));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_EQ(ZE_RESULT_SUCCESS, immediateCommandList->ensureImmediateResourcesInitialized());
    auto whiteBoxCmdList = static_cast<WhiteBox<L0::CommandListCoreFamilyImmediate<FamilyType::gfxCoreFamily>> *>(immediateCommandList.get());
    whiteBoxCmdList->implicitDependencyOnPreviousCsrPending = true;
    auto commandStream = whiteBoxCmdList->commandContainer.getCommandStream();
    auto usedBeforeAppend = commandStream->getUsed();

    mockMetricsLibrary->g_mockApi->configurationActivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zetCommandListAppendMetricQueryBegin(immediateCommandList->toHandle(), queryHandle));
    EXPECT_EQ(usedBeforeAppend, commandStream->getUsed());
    EXPECT_TRUE(whiteBoxCmdList->implicitDependencyOnPreviousCsrPending);
    EXPECT_FALSE(metricSource().isMetricGroupActivatedInHw());

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetMetricQueryDestroy(queryHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetMetricQueryPoolDestroy(poolHandle));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr));
}

TEST_F(MetricGroupActivationErrorTest, givenConfigurationDeactivationFailsWhenMetricGroupsAreDeactivatedThenErrorIsReturnedAndMetricGroupIsNoLongerActivated) {
    activateFirstMetricGroupInHw();

    mockMetricsLibrary->g_mockApi->configurationDeactivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationDeactivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr));
    EXPECT_FALSE(metricSource().isMetricGroupActivated(metricGroupHandles[0]));
    EXPECT_FALSE(metricSource().isMetricGroupActivatedInHw());
}

TEST_F(MetricGroupActivationErrorTest, givenDeactivationOfReplacedMetricGroupFailsWhenAnotherMetricGroupIsActivatedThenErrorIsReturnedAndNeitherMetricGroupIsActivated) {
    activateFirstMetricGroupInHw();

    mockMetricsLibrary->g_mockApi->configurationDeactivateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationDeactivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandles[1]));
    EXPECT_FALSE(metricSource().isMetricGroupActivated(metricGroupHandles[0]));
    EXPECT_FALSE(metricSource().isMetricGroupActivated(metricGroupHandles[1]));
}

TEST_F(MetricGroupActivationErrorTest, givenMetricsLibraryWasReleasedWhenActivatedMetricGroupIsDeactivatedThenConfigurationIsNotCreatedAgainAndSuccessIsReturned) {
    activateFirstMetricGroupInHw();

    mockMetricsLibrary->release();
    mockMetricsLibrary->g_mockApi->contextCreateResult = StatusCode::Failed;
    mockMetricsLibrary->g_mockApi->configurationCreateResult = StatusCode::Failed;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr));
    EXPECT_FALSE(metricSource().isMetricGroupActivated(metricGroupHandles[0]));
}

TEST_F(MetricGroupActivationErrorTest, givenMetricsLibraryInitializationFailsWhenMetricGroupIsActivatedThenErrorIsReturnedAndNextActivationInitializesMetricsLibraryAgain) {
    mockMetricsLibrary->g_mockApi->contextCreateResult = StatusCode::Failed;
    ASSERT_EQ(ZE_RESULT_SUCCESS, zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandles[0]));
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, device->activateMetricGroups());
    EXPECT_FALSE(metricSource().isMetricGroupActivatedInHw());

    mockMetricsLibrary->g_mockApi->contextCreateResult = StatusCode::Success;
    mockMetricsLibrary->setMockedApi(&mockMetricsLibraryApi);
    mockMetricsLibrary->g_mockApi->configurationActivationCounter = 1;
    EXPECT_EQ(ZE_RESULT_SUCCESS, device->activateMetricGroups());
    EXPECT_TRUE(metricSource().isMetricGroupActivatedInHw());
}

} // namespace ult
} // namespace L0
