/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/test_macros/test_base.h"

#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_event.h"
#include "level_zero/tools/source/metrics/metric_oa_source.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_oa.h"

#include "gtest/gtest.h"

namespace L0 {
namespace ult {

using MetricStreamerTest = Test<MetricContextFixture>;

TEST_F(MetricStreamerTest, givenInvalidMetricGroupTypeWhenZetMetricStreamerOpenIsCalledThenReturnsFail) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    metricGroupProperties.samplingType = ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED;

    metricGroup.getPropertiesOutProperties = &metricGroupProperties;

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 0;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(streamerHandle, nullptr);
}

TEST_F(MetricStreamerTest, givenValidArgumentsWhenZetMetricStreamerOpenIsCalledThenReturnsSuccess) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    ze_event_handle_t eventHandle = {};

    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    EXPECT_TRUE(metricSource.loadDependencies());
    EXPECT_TRUE(metricSource.isInitialized());

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
}

TEST_F(MetricStreamerTest, givenRawReportSizeAsZeroWhenZetMetricStreamerOpenIsCalledThenReturnsSuccess) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    ze_event_handle_t eventHandle = {};

    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 0;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    EXPECT_TRUE(metricSource.loadDependencies());
    EXPECT_TRUE(metricSource.isInitialized());

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
}

TEST_F(MetricStreamerTest, givenValidArgumentsAndMetricGroupsIsNotActivatedWhenZetMetricStreamerOpenIsCalledThenReturnsNotReady) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    ze_event_handle_t eventHandle = {};

    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_NOT_READY);
    EXPECT_EQ(streamerHandle, nullptr);
}

TEST_F(MetricStreamerTest, givenInValidOaInformationSymbolNameWhenZetMetricGroupGetIsCalledThenCallFailsWithCountZero) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.ioEquationElement.ImmediateUInt64 = 1;
    oaConcurrentGroup.ioMeasurementParams.SymbolName = "Invalid";
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.concurrentGroup.readIoStreamResult = TCompletionCode::CC_READ_PENDING;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricStreamerTest, givenInValidInformationElementCountWhenZetMetricGroupGetIsCalledThenCallFailsWithCountZero) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.ioReadEquation.getEquationElementsCount = 0u;
    oaConcurrentGroup.ioEquationElement.ImmediateUInt64 = 1;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.concurrentGroup.readIoStreamResult = TCompletionCode::CC_READ_PENDING;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricStreamerTest, givenInValidInformationElementTypeWhenZetMetricGroupGetIsCalledThenCallSucceedsWithCountZero) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.ioEquationElement.Type = MetricsDiscovery::EQUATION_ELEM_LAST_1_0;
    oaConcurrentGroup.ioEquationElement.ImmediateUInt64 = 1;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.concurrentGroup.readIoStreamResult = TCompletionCode::CC_READ_PENDING;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricStreamerTest, givenValidArgumentsWhenZetMetricStreamerOpenIsCalledTwiceThenReturnsObjectInUse) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: streamer handle.
    zet_metric_streamer_handle_t firstStreamerHandle = {};
    zet_metric_streamer_handle_t secondStreamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &firstStreamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(firstStreamerHandle, nullptr);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &secondStreamerHandle), ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE);
    EXPECT_EQ(secondStreamerHandle, nullptr);

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(firstStreamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(firstStreamerHandle, nullptr);
}

TEST_F(MetricStreamerTest, givenMetricGroupsFromDifferentDomainsWhenZetMetricStreamerOpenIsCalledForEachThenBothStreamersAreOpenedConcurrently) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();
    ze_event_handle_t eventHandle = {};
    zet_metric_streamer_handle_t streamerHandles[2] = {};
    zet_metric_streamer_handle_t secondStreamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    metricsDeviceParams.ConcurrentGroupsCount = 2;

    Mock<IConcurrentGroup_1_13> metricsConcurrentGroup0;
    Mock<IConcurrentGroup_1_13> metricsConcurrentGroup1;
    TConcurrentGroupParams_1_13 metricsConcurrentGroupParams0 = {};
    TConcurrentGroupParams_1_13 metricsConcurrentGroupParams1 = {};
    metricsConcurrentGroupParams0.MetricSetsCount = 1;
    metricsConcurrentGroupParams1.MetricSetsCount = 1;
    metricsConcurrentGroupParams0.SymbolName = "OA";
    metricsConcurrentGroupParams1.SymbolName = "OA";
    metricsConcurrentGroupParams0.IoMeasurementInformationCount = 1;
    metricsConcurrentGroupParams1.IoMeasurementInformationCount = 1;

    Mock<MetricsDiscovery::IEquation_1_0> ioReadEquation;
    MetricsDiscovery::TEquationElement_1_0 ioEquationElement = {};
    ioEquationElement.Type = MetricsDiscovery::EQUATION_ELEM_IMM_UINT64;
    ioEquationElement.ImmediateUInt64 = 0;

    ioReadEquation.getEquationElement.push_back(&ioEquationElement);

    Mock<MetricsDiscovery::IInformation_1_0> ioMeasurement;
    MetricsDiscovery::TInformationParams_1_0 oaInformation = {};
    oaInformation.SymbolName = "BufferOverflow";
    oaInformation.IoReadEquation = &ioReadEquation;
    ioMeasurement.GetParamsResult = &oaInformation;

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 metricsSetParams = {};
    metricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    metricsSetParams.MetricsCount = 0;
    metricsSetParams.SymbolName = "Metric set name";
    metricsSetParams.ShortName = "Metric set description";
    metricsSetParams.RawReportSize = 256;
    metricsSet.GetParamsResult = &metricsSetParams;

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    ContextHandle_1_0 contextHandle = {&value};

    CommandBufferSize_1_0 commandBufferSize = {};
    commandBufferSize.GpuMemorySize = 100;

    uint32_t markerValue = 0x12345678;

    openMetricsAdapter();

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = contextHandle;
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize = commandBufferSize;

    setupDefaultMocksForMetricDevice(metricsDevice);

    metricsDevice.getConcurrentGroupResults.push_back(&metricsConcurrentGroup0);
    metricsDevice.getConcurrentGroupResults.push_back(&metricsConcurrentGroup1);

    for (auto concurrentGroup : {&metricsConcurrentGroup0, &metricsConcurrentGroup1}) {
        concurrentGroup->getMetricSetResult = &metricsSet;
        concurrentGroup->GetIoMeasurementInformationResult = &ioMeasurement;
    }
    metricsConcurrentGroup0.GetParamsResult = &metricsConcurrentGroupParams0;
    metricsConcurrentGroup1.GetParamsResult = &metricsConcurrentGroupParams1;

    zet_metric_group_handle_t metricGroupHandles[2] = {};
    uint32_t metricGroupCount = 2;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, metricGroupHandles), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);

    for (uint32_t i = 0; i < 2; i++) {
        zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
        EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandles[i], &metricGroupProperties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(metricGroupProperties.domain, i);
        EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    }

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 2, metricGroupHandles), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandles[0], &streamerDesc, eventHandle, &streamerHandles[0]), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandles[0], nullptr);
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandles[1], &streamerDesc, eventHandle, &streamerHandles[1]), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandles[1], nullptr);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandles[0], &streamerDesc, eventHandle, &secondStreamerHandle), ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE);
    EXPECT_EQ(secondStreamerHandle, nullptr);

    EXPECT_EQ(zetCommandListAppendMetricStreamerMarker(commandList->toHandle(), streamerHandles[1], markerValue), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandles[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandles[1], &streamerDesc, eventHandle, &secondStreamerHandle), ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandles[1]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_ERROR_UNINITIALIZED);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandles[0], &streamerDesc, eventHandle, &streamerHandles[0]), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandles[0], nullptr);
    EXPECT_EQ(zetMetricStreamerClose(streamerHandles[0]), ZE_RESULT_SUCCESS);
}

class MetricStreamerAndQueryTest : public MetricStreamerTest,
                                   public ::testing::WithParamInterface<const char *> {
  public:
    // Enumerates an event based metric group from the OA concurrent group (used by query)
    // and a time based metric group from the concurrent group passed as test parameter (used by streamer).
    void enumerateMetricGroups() {
        metricsDeviceParams.ConcurrentGroupsCount = 2;

        queryConcurrentGroupParams.MetricSetsCount = 1;
        queryConcurrentGroupParams.SymbolName = "OA";
        queryConcurrentGroupParams.IoMeasurementInformationCount = 1;
        streamerConcurrentGroupParams.MetricSetsCount = 1;
        streamerConcurrentGroupParams.SymbolName = GetParam();
        streamerConcurrentGroupParams.IoMeasurementInformationCount = 1;

        ioEquationElement.Type = MetricsDiscovery::EQUATION_ELEM_IMM_UINT64;
        ioEquationElement.ImmediateUInt64 = 0;
        ioReadEquation.getEquationElement.push_back(&ioEquationElement);

        oaInformation.SymbolName = "BufferOverflow";
        oaInformation.IoReadEquation = &ioReadEquation;
        ioMeasurement.GetParamsResult = &oaInformation;

        queryMetricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
        queryMetricsSetParams.SymbolName = "Query metric set name";
        queryMetricsSetParams.ShortName = "Query metric set description";
        queryMetricsSetParams.QueryReportSize = 256;
        queryMetricsSet.GetParamsResult = &queryMetricsSetParams;

        streamerMetricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
        streamerMetricsSetParams.SymbolName = "Streamer metric set name";
        streamerMetricsSetParams.ShortName = "Streamer metric set description";
        streamerMetricsSetParams.RawReportSize = 256;
        streamerMetricsSet.GetParamsResult = &streamerMetricsSetParams;

        openMetricsAdapter();

        setupDefaultMocksForMetricDevice(metricsDevice);

        metricsDevice.getConcurrentGroupResults.push_back(&queryConcurrentGroup);
        metricsDevice.getConcurrentGroupResults.push_back(&streamerConcurrentGroup);

        queryConcurrentGroup.GetParamsResult = &queryConcurrentGroupParams;
        queryConcurrentGroup.getMetricSetResult = &queryMetricsSet;
        queryConcurrentGroup.GetIoMeasurementInformationResult = &ioMeasurement;
        streamerConcurrentGroup.GetParamsResult = &streamerConcurrentGroupParams;
        streamerConcurrentGroup.getMetricSetResult = &streamerMetricsSet;
        streamerConcurrentGroup.GetIoMeasurementInformationResult = &ioMeasurement;

        metricsLibraryValue.Type = ValueType::Uint32;
        metricsLibraryValue.ValueUInt32 = 64;

        mockMetricsLibrary->g_mockApi->contextCreateOutHandle = {&metricsLibraryValue};
        mockMetricsLibrary->g_mockApi->queryCreateOutHandle = {&metricsLibraryValue};
        mockMetricsLibrary->g_mockApi->getParameterOutValue = metricsLibraryValue;
        mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize.GpuMemorySize = 100;

        zet_metric_group_handle_t metricGroupHandles[2] = {};
        uint32_t metricGroupCount = 2;
        EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandles), ZE_RESULT_SUCCESS);
        EXPECT_EQ(metricGroupCount, 2u);

        queryMetricGroupHandle = metricGroupHandles[0];
        streamerMetricGroupHandle = metricGroupHandles[1];

        zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
        EXPECT_EQ(zetMetricGroupGetProperties(queryMetricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
        EXPECT_EQ(zetMetricGroupGetProperties(streamerMetricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);

        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &streamerMetricGroupHandle), ZE_RESULT_SUCCESS);
    }

    ze_result_t openStreamer() {
        zet_metric_streamer_desc_t streamerDesc = {ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC, nullptr};
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        return zetMetricStreamerOpen(context->toHandle(), device->toHandle(), streamerMetricGroupHandle, &streamerDesc, nullptr, &streamerHandle);
    }

    ze_result_t createQueryPool() {
        zet_metric_query_pool_desc_t poolDesc = {ZET_STRUCTURE_TYPE_METRIC_QUERY_POOL_DESC, nullptr};
        poolDesc.count = 1;
        poolDesc.type = ZET_METRIC_QUERY_POOL_TYPE_PERFORMANCE;
        return zetMetricQueryPoolCreate(context->toHandle(), device->toHandle(), queryMetricGroupHandle, &poolDesc, &poolHandle);
    }

    ze_result_t appendStreamerMarker() {
        ze_result_t returnValue = ZE_RESULT_SUCCESS;
        std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
        EXPECT_EQ(returnValue, ZE_RESULT_SUCCESS);
        return zetCommandListAppendMetricStreamerMarker(commandList->toHandle(), streamerHandle, 0x12345678);
    }

    Mock<IConcurrentGroup_1_13> queryConcurrentGroup;
    Mock<IConcurrentGroup_1_13> streamerConcurrentGroup;
    TConcurrentGroupParams_1_13 queryConcurrentGroupParams = {};
    TConcurrentGroupParams_1_13 streamerConcurrentGroupParams = {};
    Mock<MetricsDiscovery::IEquation_1_0> ioReadEquation;
    MetricsDiscovery::TEquationElement_1_0 ioEquationElement = {};
    Mock<MetricsDiscovery::IInformation_1_0> ioMeasurement;
    MetricsDiscovery::TInformationParams_1_0 oaInformation = {};
    Mock<MetricsDiscovery::IMetricSet_1_13> queryMetricsSet;
    Mock<MetricsDiscovery::IMetricSet_1_13> streamerMetricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 queryMetricsSetParams = {};
    MetricsDiscovery::TMetricSetParams_1_11 streamerMetricsSetParams = {};
    TypedValue_1_0 metricsLibraryValue = {};
    zet_metric_group_handle_t queryMetricGroupHandle = nullptr;
    zet_metric_group_handle_t streamerMetricGroupHandle = nullptr;
    zet_metric_streamer_handle_t streamerHandle = nullptr;
    zet_metric_query_pool_handle_t poolHandle = nullptr;
};

class MetricStreamerAndQueryOaOrOaMertConcurrentGroupTest : public MetricStreamerAndQueryTest {};

TEST_P(MetricStreamerAndQueryOaOrOaMertConcurrentGroupTest, givenOpenStreamerForOaOrOaMertConcurrentGroupWhenZetMetricQueryPoolCreateIsCalledThenInvalidArgumentIsReturned) {
    enumerateMetricGroups();

    EXPECT_EQ(openStreamer(), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    EXPECT_EQ(createQueryPool(), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(poolHandle, nullptr);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_P(MetricStreamerAndQueryOaOrOaMertConcurrentGroupTest, givenActiveQueryWhenZetMetricStreamerOpenIsCalledForOaOrOaMertConcurrentGroupThenInvalidArgumentIsReturned) {
    enumerateMetricGroups();

    EXPECT_EQ(createQueryPool(), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);

    EXPECT_EQ(openStreamer(), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(streamerHandle, nullptr);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);
}

TEST_P(MetricStreamerAndQueryOaOrOaMertConcurrentGroupTest, givenOpenStreamerForOaOrOaMertConcurrentGroupWhenStreamerMarkerIsAppendedThenMetricsLibraryContextIsCreatedWithTbsEnabled) {
    enumerateMetricGroups();

    EXPECT_EQ(openStreamer(), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
    EXPECT_FALSE(mockMetricsLibrary->g_mockApi->contextCreateTbsEnabled.has_value());

    EXPECT_EQ(appendStreamerMarker(), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->g_mockApi->contextCreateTbsEnabled, std::optional<bool>{true});

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

INSTANTIATE_TEST_SUITE_P(parameterizedMetricStreamerAndQueryOaOrOaMertConcurrentGroupTest, MetricStreamerAndQueryOaOrOaMertConcurrentGroupTest,
                         ::testing::Values("OA", "OAMERT"),
                         [](const ::testing::TestParamInfo<const char *> &info) { return std::string(info.param); });

class MetricStreamerAndQueryOtherOaMConcurrentGroupTest : public MetricStreamerAndQueryTest {};

TEST_P(MetricStreamerAndQueryOtherOaMConcurrentGroupTest, givenOpenStreamerForOtherOaMConcurrentGroupWhenZetMetricQueryPoolCreateIsCalledThenQueryPoolIsCreatedAndClosingStreamerKeepsMetricsLibrary) {
    enumerateMetricGroups();

    EXPECT_EQ(openStreamer(), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    EXPECT_EQ(createQueryPool(), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);
    EXPECT_EQ(mockMetricsLibrary->g_mockApi->contextCreateTbsEnabled, std::optional<bool>{false});

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);
}

TEST_P(MetricStreamerAndQueryOtherOaMConcurrentGroupTest, givenActiveQueryWhenStreamerForOtherOaMConcurrentGroupIsOpenedAndClosedThenMetricsLibraryIsKept) {
    enumerateMetricGroups();

    EXPECT_EQ(createQueryPool(), ZE_RESULT_SUCCESS);
    EXPECT_NE(poolHandle, nullptr);
    EXPECT_EQ(mockMetricsLibrary->g_mockApi->contextCreateTbsEnabled, std::optional<bool>{false});

    EXPECT_EQ(openStreamer(), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricQueryPoolDestroy(poolHandle), ZE_RESULT_SUCCESS);
}

TEST_P(MetricStreamerAndQueryOtherOaMConcurrentGroupTest, givenOpenStreamerForOtherOaMConcurrentGroupWhenStreamerMarkerIsAppendedThenMetricsLibraryContextIsCreatedWithTbsDisabled) {
    enumerateMetricGroups();

    EXPECT_EQ(openStreamer(), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
    EXPECT_FALSE(mockMetricsLibrary->g_mockApi->contextCreateTbsEnabled.has_value());

    EXPECT_EQ(appendStreamerMarker(), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->g_mockApi->contextCreateTbsEnabled, std::optional<bool>{false});

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

INSTANTIATE_TEST_SUITE_P(parameterizedMetricStreamerAndQueryOtherOaMConcurrentGroupTest, MetricStreamerAndQueryOtherOaMConcurrentGroupTest,
                         ::testing::Values("OAM0", "OAM1", "OAMG"),
                         [](const ::testing::TestParamInfo<const char *> &info) { return std::string(info.param); });

class MetricStreamerOaOrOaMertAndOtherOaMConcurrentGroupsTest : public MetricStreamerTest,
                                                                public ::testing::WithParamInterface<std::tuple<const char *, const char *>> {};

TEST_P(MetricStreamerOaOrOaMertAndOtherOaMConcurrentGroupsTest, givenOpenStreamersForOaOrOaMertAndOtherOaMConcurrentGroupsWhenOaOrOaMertStreamerIsClosedThenMetricsLibraryIsReleased) {
    metricsDeviceParams.ConcurrentGroupsCount = 2;

    Mock<IConcurrentGroup_1_13> oaConcurrentGroup;
    Mock<IConcurrentGroup_1_13> otherOaMConcurrentGroup;
    TConcurrentGroupParams_1_13 oaConcurrentGroupParams = {};
    TConcurrentGroupParams_1_13 otherOaMConcurrentGroupParams = {};
    oaConcurrentGroupParams.MetricSetsCount = 1;
    oaConcurrentGroupParams.SymbolName = std::get<0>(GetParam());
    oaConcurrentGroupParams.IoMeasurementInformationCount = 1;
    otherOaMConcurrentGroupParams.MetricSetsCount = 1;
    otherOaMConcurrentGroupParams.SymbolName = std::get<1>(GetParam());
    otherOaMConcurrentGroupParams.IoMeasurementInformationCount = 1;

    Mock<MetricsDiscovery::IEquation_1_0> ioReadEquation;
    MetricsDiscovery::TEquationElement_1_0 ioEquationElement = {};
    ioEquationElement.Type = MetricsDiscovery::EQUATION_ELEM_IMM_UINT64;
    ioEquationElement.ImmediateUInt64 = 0;
    ioReadEquation.getEquationElement.push_back(&ioEquationElement);

    Mock<MetricsDiscovery::IInformation_1_0> ioMeasurement;
    MetricsDiscovery::TInformationParams_1_0 oaInformation = {};
    oaInformation.SymbolName = "BufferOverflow";
    oaInformation.IoReadEquation = &ioReadEquation;
    ioMeasurement.GetParamsResult = &oaInformation;

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 metricsSetParams = {};
    metricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    metricsSetParams.SymbolName = "Metric set name";
    metricsSetParams.ShortName = "Metric set description";
    metricsSetParams.RawReportSize = 256;
    metricsSet.GetParamsResult = &metricsSetParams;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    metricsDevice.getConcurrentGroupResults.push_back(&oaConcurrentGroup);
    metricsDevice.getConcurrentGroupResults.push_back(&otherOaMConcurrentGroup);

    for (auto concurrentGroup : {&oaConcurrentGroup, &otherOaMConcurrentGroup}) {
        concurrentGroup->getMetricSetResult = &metricsSet;
        concurrentGroup->GetIoMeasurementInformationResult = &ioMeasurement;
    }
    oaConcurrentGroup.GetParamsResult = &oaConcurrentGroupParams;
    otherOaMConcurrentGroup.GetParamsResult = &otherOaMConcurrentGroupParams;

    TypedValue_1_0 metricsLibraryValue = {};
    metricsLibraryValue.Type = ValueType::Uint32;
    metricsLibraryValue.ValueUInt32 = 64;
    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = {&metricsLibraryValue};
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize.GpuMemorySize = 100;

    zet_metric_group_handle_t metricGroupHandles[2] = {};
    uint32_t metricGroupCount = 2;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandles), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);
    zet_metric_group_handle_t oaMetricGroupHandle = metricGroupHandles[0];
    zet_metric_group_handle_t otherOaMMetricGroupHandle = metricGroupHandles[1];

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 2, metricGroupHandles), ZE_RESULT_SUCCESS);

    zet_metric_streamer_desc_t streamerDesc = {ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC, nullptr};
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    zet_metric_streamer_handle_t oaStreamerHandle = nullptr;
    zet_metric_streamer_handle_t otherOaMStreamerHandle = nullptr;
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device->toHandle(), oaMetricGroupHandle, &streamerDesc, nullptr, &oaStreamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(oaStreamerHandle, nullptr);
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device->toHandle(), otherOaMMetricGroupHandle, &streamerDesc, nullptr, &otherOaMStreamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(otherOaMStreamerHandle, nullptr);

    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
    EXPECT_EQ(returnValue, ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetCommandListAppendMetricStreamerMarker(commandList->toHandle(), oaStreamerHandle, 0x12345678), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerClose(oaStreamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_ERROR_UNINITIALIZED);

    EXPECT_EQ(zetMetricStreamerClose(otherOaMStreamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricsLibrary->getInitializationState(), ZE_RESULT_ERROR_UNINITIALIZED);
}

INSTANTIATE_TEST_SUITE_P(parameterizedMetricStreamerOaOrOaMertAndOtherOaMConcurrentGroupsTest, MetricStreamerOaOrOaMertAndOtherOaMConcurrentGroupsTest,
                         ::testing::Combine(::testing::Values("OA", "OAMERT"), ::testing::Values("OAM0", "OAM1", "OAMG")),
                         [](const ::testing::TestParamInfo<std::tuple<const char *, const char *>> &info) {
                             return std::string(std::get<0>(info.param)) + "And" + std::get<1>(info.param);
                         });

TEST_F(MetricStreamerTest, givenInvalidArgumentsWhenZetMetricStreamerReadDataIsCalledThenReturnsFail) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenValidArgumentsWhenZetMetricStreamerReadDataIsCalledThenReturnsSuccess) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Metric streamer: get desired raw data size.
    size_t rawSize = 0;
    uint32_t reportCount = 256;
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, nullptr), ZE_RESULT_SUCCESS);

    // Metric streamer: read the data.
    std::vector<uint8_t> rawData;
    rawData.resize(rawSize);
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, rawData.data()), ZE_RESULT_SUCCESS);

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenValidArgumentsWhenZetMetricStreamerReadDataIsCalledAndOaBufferOverflowHappensThenDroppedDataIsReturned) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.ioEquationElement.ImmediateUInt64 = 1;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.concurrentGroup.readIoStreamResult = TCompletionCode::CC_READ_PENDING;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Metric streamer: get desired raw data size.
    size_t rawSize = 0;
    uint32_t reportCount = 256;
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, nullptr), ZE_RESULT_SUCCESS);

    // Metric streamer: read the data.
    std::vector<uint8_t> rawData;
    rawData.resize(rawSize);
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, rawData.data()), ZE_RESULT_WARNING_DROPPED_DATA);

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenValidArgumentsWhenZetMetricStreamerReadDataIsCalledAndReadIoStreamFailsThenErrorUnknownIsReturnedAndRawDataSizeIsZero) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.ioEquationElement.ImmediateUInt64 = 1;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.concurrentGroup.readIoStreamResult = TCompletionCode::CC_ERROR_GENERAL;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Metric streamer: get desired raw data size.
    size_t rawSize = 0;
    uint32_t reportCount = 256;
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, nullptr), ZE_RESULT_SUCCESS);

    // Metric streamer: read the data.
    std::vector<uint8_t> rawData;
    rawData.resize(rawSize);
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, rawData.data()), ZE_RESULT_ERROR_UNKNOWN);
    const size_t expectedZeroSize = 0;
    EXPECT_EQ(rawSize, expectedZeroSize);

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenValidArgumentsWhenZetMetricStreamerReadDataIsCalledWithMaxReportCountOverTheSupportedThenReturnsSuccess) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();
    ze_event_handle_t eventHandle = {};
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 16;
    streamerDesc.samplingPeriod = 1000;
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    size_t rawSize = 0;
    uint32_t reportCount = 2 * streamerDesc.notifyEveryNReports + 1;
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(rawSize, 2 * streamerDesc.notifyEveryNReports * oaConcurrentGroup.metricSetParams.RawReportSize);

    std::vector<uint8_t> rawData;
    rawData.resize(rawSize);
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, reportCount, &rawSize, rawData.data()), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 0, nullptr), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenInvalidArgumentsWhenZetCommandListAppendMetricStreamerMarkerIsCalledThenReturnsFail) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenValidArgumentsWhenZetCommandListAppendMetricStreamerMarkerIsCalledThenReturnsSuccess) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: command list handle.
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    ContextHandle_1_0 contextHandle = {&value};

    CommandBufferSize_1_0 commandBufferSize = {};
    commandBufferSize.GpuMemorySize = 100;

    uint32_t markerValue = 0x12345678;

    openMetricsAdapter();

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = contextHandle;
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize = commandBufferSize;

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Metric streamer marker.
    EXPECT_EQ(zetCommandListAppendMetricStreamerMarker(commandList->toHandle(), streamerHandle, markerValue), ZE_RESULT_SUCCESS);

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenImmediateCommandListWithLowAvailableSpaceWhenZetCommandListAppendMetricStreamerMarkerIsCalledThenMarkerCommandsAreWrittenToNewCommandBufferAndSubmitted) {
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    ze_event_handle_t eventHandle = {};

    ze_result_t returnValue;
    ze_command_queue_desc_t queueDesc = {};
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &queueDesc, false, NEO::EngineGroupType::renderCompute, returnValue));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->ensureImmediateResourcesInitialized());
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    zet_metric_group_handle_t metricGroupHandle = {};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    ContextHandle_1_0 contextHandle = {&value};

    CommandBufferSize_1_0 commandBufferSize = {};
    commandBufferSize.GpuMemorySize = 100;

    uint32_t markerValue = 0x12345678;

    openMetricsAdapter();

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = contextHandle;
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize = commandBufferSize;

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 1;
    ASSERT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    ASSERT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    auto commandStream = whiteBoxCmdList->commandContainer.getCommandStream();
    commandStream->getSpace(commandStream->getAvailableSpace() - (commonImmediateCommandSize - 1));
    whiteBoxCmdList->cmdListCurrentStartOffset = commandStream->getUsed();
    auto oldCommandBuffer = commandStream->getGraphicsAllocation();

    auto csr = whiteBoxCmdList->cmdQImmediate->getCsr();
    auto taskCountBefore = csr->peekTaskCount();

    EXPECT_EQ(zetCommandListAppendMetricStreamerMarker(commandList->toHandle(), streamerHandle, markerValue), ZE_RESULT_SUCCESS);
    EXPECT_NE(oldCommandBuffer, commandStream->getGraphicsAllocation());
    EXPECT_GE(whiteBoxCmdList->cmdListCurrentStartOffset, commandBufferSize.GpuMemorySize);
    EXPECT_EQ(commandStream->getUsed(), whiteBoxCmdList->cmdListCurrentStartOffset);
    EXPECT_GT(csr->peekTaskCount(), taskCountBefore);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, givenMultipleMarkerInsertionsWhenZetCommandListAppendMetricStreamerMarkerIsCalledThenReturnsSuccess) {

    // One api: device handle.
    zet_device_handle_t metricDeviceHandle = device->toHandle();

    // One api: event handle.
    ze_event_handle_t eventHandle = {};

    // One api: command list handle.
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));

    // One api: streamer handle.
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;

    // One api: metric group handle.
    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    TypedValue_1_0 value = {};
    value.Type = ValueType::Uint32;
    value.ValueUInt32 = 64;

    ContextHandle_1_0 contextHandle = {&value};

    CommandBufferSize_1_0 commandBufferSize = {};
    commandBufferSize.GpuMemorySize = 100;

    openMetricsAdapter();

    mockMetricsLibrary->g_mockApi->contextCreateOutHandle = contextHandle;
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize = commandBufferSize;

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Metric group activation.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    // Metric streamer open.
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Metric streamer marker.
    std::array<uint32_t, 10> markerValues = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0};
    for (auto &markerValue : markerValues) {
        EXPECT_EQ(zetCommandListAppendMetricStreamerMarker(commandList->toHandle(), streamerHandle, markerValue), ZE_RESULT_SUCCESS);
    }

    // Metric streamer close.
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricStreamerTest, WhenStreamerOpenIsCalledWithNotificationEventThenNotifyReportsParameterIsUsedForHwBufferSize) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    zet_metric_streamer_handle_t streamerHandle = {};

    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    EXPECT_TRUE(metricSource.loadDependencies());
    EXPECT_TRUE(metricSource.isInitialized());

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    zet_intel_metric_hw_buffer_size_exp_desc_t hwBufferSizeDesc{};
    const uint32_t rawReportSize = 256;
    hwBufferSizeDesc.sizeInBytes = 100 * rawReportSize;
    hwBufferSizeDesc.stype = ZET_INTEL_STRUCTURE_TYPE_METRIC_HW_BUFFER_SIZE_EXP_DESC;
    hwBufferSizeDesc.pNext = nullptr;

    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;
    streamerDesc.pNext = &hwBufferSizeDesc;

    const uint32_t expectedOaHWBufferSize = streamerDesc.notifyEveryNReports * 2;

    MockEvent event{};

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, event.toHandle(), &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
    EXPECT_EQ(hwBufferSizeDesc.sizeInBytes, static_cast<size_t>(expectedOaHWBufferSize * rawReportSize));

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
}

TEST_F(MetricStreamerTest, WhenStreamerOpenIsCalledWithoutNotificationEventThenMaximumhwBufferSizeDescriptorIsUsedForHwBufferSize) {

    zet_device_handle_t metricDeviceHandle = device->toHandle();

    zet_metric_streamer_handle_t streamerHandle = {};

    auto &metricOaSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<OaMetricGroupImp> metricGroup(metricOaSource);
    zet_metric_group_handle_t metricGroupHandle = metricGroup.toHandle();

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    EXPECT_TRUE(metricSource.loadDependencies());
    EXPECT_TRUE(metricSource.isInitialized());

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(metricDeviceHandle, &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), metricDeviceHandle, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    const uint32_t expectedMaxReportCount = 100;
    const uint32_t rawReportSize = 256;

    // Create a chain of descriptors using pNext
    // streamerDesc -> dummyhwBufferSizeDesc -> hwBufferSizeDesc -> nullptr

    zet_intel_metric_hw_buffer_size_exp_desc_t hwBufferSizeDesc{};
    hwBufferSizeDesc.sizeInBytes = expectedMaxReportCount * rawReportSize + (rawReportSize - 1);
    hwBufferSizeDesc.stype = ZET_INTEL_STRUCTURE_TYPE_METRIC_HW_BUFFER_SIZE_EXP_DESC;
    hwBufferSizeDesc.pNext = nullptr;

    zet_intel_metric_hw_buffer_size_exp_desc_t dummyhwBufferSizeDesc{};
    dummyhwBufferSizeDesc.sizeInBytes = 0;
    auto dummyStructureType = ZET_INTEL_STRUCTURE_TYPE_METRIC_HW_BUFFER_SIZE_EXP_DESC + 1;
    dummyhwBufferSizeDesc.stype = static_cast<zet_structure_type_ext_t>(dummyStructureType);
    dummyhwBufferSizeDesc.pNext = &hwBufferSizeDesc;

    zet_metric_streamer_desc_t streamerDesc = {};

    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;
    streamerDesc.pNext = &dummyhwBufferSizeDesc;

    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), metricDeviceHandle, metricGroupHandle, &streamerDesc, nullptr, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
    EXPECT_EQ(hwBufferSizeDesc.sizeInBytes, expectedMaxReportCount * rawReportSize);

    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);
}

using DriverVersionTest = Test<DeviceFixture>;

TEST_F(DriverVersionTest, givenSupportedExtensionsWhenCheckIfSizeInBytesIsSupportedThenCorrectResultsAreReturned) {
    uint32_t count = 0;
    ze_result_t res = driverHandle->getExtensionProperties(&count, nullptr);
    EXPECT_NE(0u, count);
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    std::vector<ze_driver_extension_properties_t> extensionProperties;
    extensionProperties.resize(count);

    res = driverHandle->getExtensionProperties(&count, extensionProperties.data());
    EXPECT_EQ(ZE_RESULT_SUCCESS, res);

    auto it = std::find_if(extensionProperties.begin(), extensionProperties.end(), [](const auto &extension) { return (strcmp(extension.name, ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_NAME) == 0); });
    EXPECT_NE(it, extensionProperties.end());
    EXPECT_EQ((*it).version, ZET_INTEL_METRIC_HW_BUFFER_SIZE_EXP_VERSION_CURRENT);
}

} // namespace ult
} // namespace L0
