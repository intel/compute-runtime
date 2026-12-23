/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/test.h"
#include "shared/test/common/test_macros/test_base.h"

#include "level_zero/api/extensions/public/ze_exp_ext.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture_extended.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/tools/source/metrics/metric_ip_sampling_source.h"
#include "level_zero/tools/source/metrics/metric_oa_enumeration_imp.inl"
#include "level_zero/tools/source/metrics/metric_oa_source.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_oa.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_oa_programmable.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_source.h"
#include "level_zero/zet_intel_gpu_metric.h"
#include <level_zero/zet_api.h>

#include "gtest/gtest.h"

#include <unordered_map>

namespace L0 {
namespace ult {
using MetricEnumerationTest = Test<MetricContextFixture>;
TEST_F(MetricEnumerationTest, givenIncorrectMetricsDiscoveryDeviceWhenZetGetMetricGroupIsCalledThenNoMetricGroupsAreReturned) {

    mockMetricEnumeration->openAdapterGroup = [](MetricsDiscovery::IAdapterGroupLatest **) -> TCompletionCode { return TCompletionCode::CC_ERROR_GENERAL; };

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricEnumerationTest, givenCorrectMetricDiscoveryWhenLoadMetricsDiscoveryIsCalledThenReturnsSuccess) {

    EXPECT_EQ(mockMetricEnumeration->loadMetricsDiscovery(), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenIncorrectMetricDiscoveryWhenLoadMetricsDiscoveryIsCalledThenReturnsFail) {

    mockMetricEnumeration->hMetricsDiscovery = nullptr;
    mockMetricEnumeration->openAdapterGroup = nullptr;

    EXPECT_EQ(mockMetricEnumeration->baseLoadMetricsDiscovery(), ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE);
}

TEST_F(MetricEnumerationTest, givenForcingValidAdapterGroupDependenciesAreMet) {

    EXPECT_EQ(mockMetricEnumeration->baseLoadMetricsDiscovery(), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenIncorrectMetricDiscoveryWhenMetricGroupGetIsCalledThenNoMetricGroupsAreReturned) {

    mockMetricEnumeration->hMetricsDiscovery = nullptr;
    mockMetricEnumeration->openAdapterGroup = nullptr;

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricEnumerationTest, givenIncorrectMetricsDiscoveryInterfaceVersionWhenZetGetMetricGroupIsCalledThenNoMetricGroupsAreReturned) {

    metricsDeviceParams.Version.MajorNumber = 0;
    metricsDeviceParams.Version.MinorNumber = 1;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricEnumerationTest, givenNoConcurrentMetricGroupsWhenZetGetMetricGroupIsCalledThenNoMetricGroupsAreReturned) {

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricEnumerationTest, givenTwoConcurrentMetricGroupsWhenZetGetMetricGroupIsCalledThenReturnsTwoMetricsGroups) {

    MockOaConcurrentGroup oaConcurrentGroup0;
    oaConcurrentGroup0.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    MockOaConcurrentGroup oaConcurrentGroup1;
    oaConcurrentGroup1.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup0);
    addConcurrentGroup(oaConcurrentGroup1);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);

    std::vector<zet_metric_group_handle_t> metricGroups;
    metricGroups.resize(metricGroupCount);
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroups.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);
    EXPECT_NE(metricGroups[0], nullptr);
    EXPECT_NE(metricGroups[1], nullptr);
}

struct MetricEnumerationWalkerPartitionOnSingleTileFixture : public MetricContextFixture {
    void setUp() {
        debugManager.flags.EnableWalkerPartition.set(1);
        MetricContextFixture::setUp();
    }
};
using MetricEnumerationWalkerPartitionOnSingleTileTest = Test<MetricEnumerationWalkerPartitionOnSingleTileFixture>;

TEST_F(MetricEnumerationWalkerPartitionOnSingleTileTest, givenWalkerPartitionForcedOnSingleTileRootWhenZetGetMetricGroupIsCalledThenMetricGroupsOfTheDeviceAreReturned) {
    ASSERT_TRUE(device->isImplicitScalingCapable());
    ASSERT_EQ(0u, device->numSubDevices);

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr));
    EXPECT_EQ(1u, metricGroupCount);
}

class MetricEnumerationTestOaMConcurrentGroups : public MetricEnumerationTest,
                                                 public ::testing::WithParamInterface<const char *> {
  public:
    const char *concurrentGroupSymbolName = nullptr;
    MetricEnumerationTestOaMConcurrentGroups() {
        concurrentGroupSymbolName = GetParam();
    }
    ~MetricEnumerationTestOaMConcurrentGroups() override {}
};

TEST_P(MetricEnumerationTestOaMConcurrentGroups, givenOaMConcurrentGroupWhenZetGetMetricGroupIsCalledThenOnlyTimeBasedMetricSetsAndTheirMetricsAreEnumerated) {

    // Names of the metric sets and their metrics are prefixed with the concurrent group symbol name.
    const std::string groupSymbolName = concurrentGroupSymbolName;
    const std::string groupDescription = groupSymbolName + " description";
    const std::string timeBasedMetricSetSymbolName = groupSymbolName + "TimeBasedMetricSet";
    const std::string timeBasedMetricSetShortName = groupSymbolName + " time based metric set";
    const std::string eventBasedMetricSetSymbolName = groupSymbolName + "EventBasedMetricSet";
    const std::string eventBasedMetricSetShortName = groupSymbolName + " event based metric set";
    const std::string timeBasedMetricSymbolName = groupSymbolName + "TimeBasedMetric";
    const std::string timeBasedMetricLongName = groupSymbolName + " time based metric";
    const std::string eventBasedMetricSymbolName = groupSymbolName + "EventBasedMetric";
    const std::string eventBasedMetricLongName = groupSymbolName + " event based metric";

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.concurrentGroupParams.MetricSetsCount = 2;
    oaConcurrentGroup.concurrentGroupParams.SymbolName = groupSymbolName.c_str();
    oaConcurrentGroup.concurrentGroupParams.Description = groupDescription.c_str();

    // Metrics Discovery:: metric sets - one time based and one event based.
    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSetTimeBased;
    MetricsDiscovery::TMetricSetParams_1_11 metricsSetTimeBasedParams = {};
    metricsSetTimeBasedParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    metricsSetTimeBasedParams.SymbolName = timeBasedMetricSetSymbolName.c_str();
    metricsSetTimeBasedParams.ShortName = timeBasedMetricSetShortName.c_str();
    metricsSetTimeBasedParams.MetricsCount = 1;

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSetEventBased;
    MetricsDiscovery::TMetricSetParams_1_11 metricsSetEventBasedParams = {};
    metricsSetEventBasedParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    metricsSetEventBasedParams.SymbolName = eventBasedMetricSetSymbolName.c_str();
    metricsSetEventBasedParams.ShortName = eventBasedMetricSetShortName.c_str();
    metricsSetEventBasedParams.MetricsCount = 1;

    // Metrics Discovery:: metrics - one per metric set.
    Mock<IMetric_1_13> timeBasedMetric;
    TMetricParams_1_13 timeBasedMetricParams = {};
    timeBasedMetricParams.SymbolName = timeBasedMetricSymbolName.c_str();
    timeBasedMetricParams.LongName = timeBasedMetricLongName.c_str();
    timeBasedMetricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_EVENT;
    timeBasedMetricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;

    Mock<IMetric_1_13> eventBasedMetric;
    TMetricParams_1_13 eventBasedMetricParams = {};
    eventBasedMetricParams.SymbolName = eventBasedMetricSymbolName.c_str();
    eventBasedMetricParams.LongName = eventBasedMetricLongName.c_str();
    eventBasedMetricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;
    eventBasedMetricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_FLOAT;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.concurrentGroup.getMetricSetResults.push_back(&metricsSetTimeBased);
    oaConcurrentGroup.concurrentGroup.getMetricSetResults.push_back(&metricsSetEventBased);

    metricsSetTimeBased.GetParamsResult = &metricsSetTimeBasedParams;
    metricsSetTimeBased.GetMetricResult = &timeBasedMetric;
    metricsSetEventBased.GetParamsResult = &metricsSetEventBasedParams;
    metricsSetEventBased.GetMetricResult = &eventBasedMetric;

    timeBasedMetric.GetParamsResult = &timeBasedMetricParams;
    eventBasedMetric.GetParamsResult = &eventBasedMetricParams;

    // Event based metric groups are created only for the OA concurrent group,
    // so only the time based metric set of the OAM* concurrent group is enumerated.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricGroupCount, 1u);

    zet_metric_group_handle_t metricGroupHandle = {};
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties are taken from the time based metric set.
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, 1u);
    EXPECT_STREQ(metricGroupProperties.name, metricsSetTimeBasedParams.SymbolName);
    EXPECT_STREQ(metricGroupProperties.description, metricsSetTimeBasedParams.ShortName);

    // Metrics of the time based metric set are enumerated.
    uint32_t metricCount = 0;
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricCount, 1u);

    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricHandle, nullptr);

    zet_metric_properties_t metricProperties = {};
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(strcmp(metricProperties.name, timeBasedMetricParams.SymbolName), 0);
    EXPECT_EQ(strcmp(metricProperties.description, timeBasedMetricParams.LongName), 0);
    EXPECT_EQ(metricProperties.metricType, ZET_METRIC_TYPE_EVENT);
    EXPECT_EQ(metricProperties.resultType, ZET_VALUE_TYPE_UINT64);
}

INSTANTIATE_TEST_SUITE_P(parameterizedMetricEnumerationTestOaMConcurrentGroups, MetricEnumerationTestOaMConcurrentGroups,
                         ::testing::Values("OAMERT", "OAM0", "OAM1", "OAMG"),
                         [](const ::testing::TestParamInfo<const char *> &info) { return std::string(info.param); });

TEST_F(MetricEnumerationTest, givenConcurrentGroupNotEnumeratedWhenGetOaBufferOverflowInformationIsCalledThenNullptrIsReturnedAndReadIoStreamReturnsErrorUnknown) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Only the enumerated concurrent group (mdapi index 0) has its overflow information stored.
    EXPECT_EQ(&oaConcurrentGroup.ioMeasurement, mockMetricEnumeration->getOaBufferOverflowInformation(0u));

    for (const auto notEnumeratedIndex : {1u, 2u, UINT32_MAX}) {
        EXPECT_EQ(nullptr, mockMetricEnumeration->getOaBufferOverflowInformation(notEnumeratedIndex));
    }

    // readIoStream() of a metric group looks up the overflow information of its own concurrent group.
    auto &oaMetricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    zet_metric_group_properties_t groupProperties = {};
    oaConcurrentGroup.concurrentGroup.readIoStreamResult = TCompletionCode::CC_OK;
    uint32_t reportCount = 1;
    uint8_t reportData = 0;

    OaMetricGroupImp enumeratedMetricGroup(groupProperties, oaConcurrentGroup.metricSet, oaConcurrentGroup.concurrentGroup, 0u, oaMetricSource, false);
    EXPECT_EQ(ZE_RESULT_SUCCESS, enumeratedMetricGroup.readIoStream(reportCount, reportData));

    OaMetricGroupImp notEnumeratedMetricGroup(groupProperties, oaConcurrentGroup.metricSet, oaConcurrentGroup.concurrentGroup, 1u, oaMetricSource, false);
    EXPECT_EQ(ZE_RESULT_ERROR_UNKNOWN, notEnumeratedMetricGroup.readIoStream(reportCount, reportData));
}

TEST(OaConcurrentGroupIndexTest, givenConcurrentGroupIndexWhenMetricGroupIsCreatedThenItsConcurrentGroupIndexIsStored) {

    Mock<IConcurrentGroup_1_13> concurrentGroup;
    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MockMetricSource mockSource{};
    zet_metric_group_properties_t groupProperties = {};

    for (const auto concurrentGroupIndex : {0u, 1u, 5u}) {
        OaMetricGroupImp oaMetricGroup(groupProperties, metricsSet, concurrentGroup, concurrentGroupIndex, mockSource, false);
        EXPECT_EQ(concurrentGroupIndex, oaMetricGroup.getConcurrentGroupIndex());
    }
}

TEST(OaConcurrentGroupIndexTest, givenMetricGroupCreatedWithoutConcurrentGroupThenItsConcurrentGroupIndexIsInvalid) {

    MockMetricSource mockSource{};

    OaMetricGroupImp oaMetricGroup(mockSource);

    EXPECT_EQ(UINT32_MAX, oaMetricGroup.getConcurrentGroupIndex());
}

TEST_F(MetricEnumerationTest, givenInvalidArgumentsWhenZetGetMetricGroupPropertiesIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);
    EXPECT_TRUE(static_cast<OaMetricGroupImp *>(metricGroupHandle)->isImmutable());
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenZetGetMetricGroupPropertiesIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);
}

TEST_F(MetricEnumerationTest, givenOaMetricSourceWhenQueryingSourceIdThenCorrectSourceIdIsReturned) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    zet_metric_source_id_exp_t metricGroupSourceId{};
    metricGroupSourceId.sourceId = 0xFFFFFFFF;
    metricGroupSourceId.pNext = nullptr;
    metricGroupSourceId.stype = ZET_STRUCTURE_TYPE_METRIC_SOURCE_ID_EXP;

    metricGroupProperties.pNext = &metricGroupSourceId;

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupSourceId.sourceId, MetricSource::metricSourceTypeOa);
}

TEST_F(MetricEnumerationTest, givenInvalidArgumentsWhenZetMetricGetIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenZetMetricGetIsCalledThenReturnsCorrectMetricCount) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Obtain metric count.
    uint32_t metricCount = 0;
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(1u, oaConcurrentGroup.metric.GetParamsCalled);
}

TEST_F(MetricEnumerationTest, GivenEnumerationIsSuccessfulWhenReadingMetricsFrequencyAndValidBitsThenConfirmExpectedValuesAreReturned) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_global_timestamps_resolution_exp_t metricTimestampProperties = {ZET_STRUCTURE_TYPE_METRIC_GLOBAL_TIMESTAMPS_RESOLUTION_EXP, nullptr};
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, &metricTimestampProperties};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    EXPECT_EQ(metricTimestampProperties.timerResolution, 25000000UL);

    auto &l0GfxCoreHelper = neoDevice->getRootDeviceEnvironment().getHelper<L0GfxCoreHelper>();
    uint64_t expectedValidBits = l0GfxCoreHelper.getOaTimestampValidBits();
    EXPECT_EQ(metricTimestampProperties.timestampValidBits, expectedValidBits);
}

TEST_F(MetricEnumerationTest, whenReadingMetricCroupCalculateParametersThenExpectedValuesAreReturned) {

    MockOaConcurrentGroup oaConcurrentGroup;

    // Set flags for Streamer and Query metric sets.
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL | MetricsDiscovery::API_TYPE_IOSTREAM;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);

    std::vector<zet_metric_group_handle_t> metricGroupsHandles(metricGroupCount);

    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupsHandles.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);

    zet_intel_metric_group_calculation_properties_exp_t metricGroupCalcProps{};
    metricGroupCalcProps.stype = ZET_INTEL_STRUCTURE_TYPE_METRIC_GROUP_CALCULATION_EXP_PROPERTIES;
    metricGroupCalcProps.pNext = nullptr;
    metricGroupCalcProps.isTimeFilterSupported = false;

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, &metricGroupCalcProps};

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupsHandles[0], &metricGroupProperties), ZE_RESULT_SUCCESS);
    // Streamer metric groups support time filtering.
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupCalcProps.isTimeFilterSupported, true);

    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupsHandles[1], &metricGroupProperties), ZE_RESULT_SUCCESS);
    // Query metric groups don't support time filtering.
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
    EXPECT_EQ(metricGroupCalcProps.isTimeFilterSupported, false);
}

TEST_F(MetricEnumerationTest, givenOaMetricGroupsWhenQueryingIpBitsThenZeroApiCountIsReturned) {
    metricsDeviceParams.ConcurrentGroupsCount = 1;

    Mock<IConcurrentGroup_1_13> metricsConcurrentGroup;
    TConcurrentGroupParams_1_13 metricsConcurrentGroupParams = {};
    metricsConcurrentGroupParams.MetricSetsCount = 1;
    metricsConcurrentGroupParams.SymbolName = "OA";
    metricsConcurrentGroupParams.Description = "OA description";
    metricsConcurrentGroupParams.IoMeasurementInformationCount = 1;

    Mock<MetricsDiscovery::IEquation_1_0> ioReadEquation;
    MetricsDiscovery::TEquationElement_1_0 ioEquationElement = {};
    ioEquationElement.Type = MetricsDiscovery::EQUATION_ELEM_IMM_UINT64;
    ioEquationElement.ImmediateUInt64 = 0;

    ioReadEquation.getEquationElement.push_back(&ioEquationElement);

    Mock<MetricsDiscovery::IInformation_1_0> ioMeasurement;
    MetricsDiscovery::TInformationParams_1_0 oaInformation = {};
    oaInformation.SymbolName = "BufferOverflow";
    oaInformation.IoReadEquation = &ioReadEquation;
    metricsConcurrentGroup.GetIoMeasurementInformationResult = &ioMeasurement;
    ioMeasurement.GetParamsResult = &oaInformation;

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 metricsSetParams = {};
    metricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL | MetricsDiscovery::API_TYPE_IOSTREAM;
    metricsSetParams.MetricsCount = 0;
    metricsSetParams.SymbolName = "Metric set name";
    metricsSetParams.ShortName = "Metric set description";

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    metricsDevice.getConcurrentGroupResults.push_back(&metricsConcurrentGroup);

    metricsConcurrentGroup.GetParamsResult = &metricsConcurrentGroupParams;
    metricsConcurrentGroup.getMetricSetResult = &metricsSet;

    metricsSet.GetParamsResult = &metricsSetParams;

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);

    std::vector<zet_metric_group_handle_t> metricGroupsHandles(metricGroupCount);
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupsHandles.data()), ZE_RESULT_SUCCESS);

    for (auto metricGroupHandle : metricGroupsHandles) {
        uint32_t apiCount = 0;
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandle, &apiCount, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 0u);

        zet_intel_metric_type_ip_bits_exp_t ipBits{};
        apiCount = 1;
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandle, &apiCount, &ipBits), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 0u);
    }
}

TEST_F(MetricEnumerationTest, GivenValidMetricGroupWhenReadingPropertiesAndIncorrectStructPassedThenFailsWithInvalidArgument) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_properties_t metricProperties = {ZET_STRUCTURE_TYPE_METRIC_PROPERTIES, nullptr};

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, &metricProperties};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_ERROR_INVALID_ARGUMENT);
}

TEST_F(MetricEnumerationTest, GivenValidMetricGroupWhenReadingPropertiesWithIncorrectStypeThenFailsWithInvalidArgumentAndStypeIsNotOverwritten) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    for (const auto stype : {static_cast<zet_structure_type_t>(0), ZET_STRUCTURE_TYPE_METRIC_PROPERTIES}) {
        zet_metric_group_properties_t metricGroupProperties = {stype, nullptr};
        EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_ERROR_INVALID_ARGUMENT);
        EXPECT_EQ(metricGroupProperties.stype, stype);
    }

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.stype, ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES);
}

TEST_F(MetricEnumerationTest, GivenValidMetricGroupWhenReadingFrequencyAndInternalFailuresValuesReturnZero) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.

    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_global_timestamps_resolution_exp_t metricTimestampProperties = {ZET_STRUCTURE_TYPE_METRIC_GLOBAL_TIMESTAMPS_RESOLUTION_EXP, nullptr};
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, &metricTimestampProperties};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    EXPECT_NE(metricTimestampProperties.timerResolution, 0UL);
    EXPECT_NE(metricTimestampProperties.timestampValidBits, 0UL);

    metricsDevice.forceGetSymbolByNameFail = true;

    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_ERROR_NOT_AVAILABLE);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    EXPECT_EQ(metricTimestampProperties.timerResolution, 0UL);
    EXPECT_EQ(metricTimestampProperties.timestampValidBits, 0UL);
}

TEST_F(MetricEnumerationTest, GivenEnumerationIsSuccessfulWhenReadingMetricsFrequencyThenValuesAreUpdated) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    ze_bool_t synchronizedWithHost = true;
    uint64_t globalTimestamp = 0;
    uint64_t metricTimestamp = 0;

    EXPECT_EQ(L0::zetMetricGroupGetGlobalTimestampsExp(metricGroupHandle, synchronizedWithHost, &globalTimestamp, &metricTimestamp), ZE_RESULT_SUCCESS);
    EXPECT_NE(globalTimestamp, 0UL);
    EXPECT_NE(metricTimestamp, 0UL);

    synchronizedWithHost = false;
    globalTimestamp = 0;
    metricTimestamp = 0;

    EXPECT_EQ(L0::zetMetricGroupGetGlobalTimestampsExp(metricGroupHandle, synchronizedWithHost, &globalTimestamp, &metricTimestamp), ZE_RESULT_SUCCESS);
    EXPECT_NE(globalTimestamp, 0UL);
    EXPECT_NE(metricTimestamp, 0UL);
}

TEST_F(MetricEnumerationTest, GivenEnumerationIsSuccessfulWhenFailingToReadDeviceTimestampsOrMetricFrequencyThenValuesAreZero) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    ze_bool_t synchronizedWithHost = true;
    uint64_t globalTimestamp = 1;
    uint64_t metricTimestamp = 1;
    metricsDevice.forceGetSymbolByNameFail = true;

    EXPECT_EQ(L0::zetMetricGroupGetGlobalTimestampsExp(metricGroupHandle, synchronizedWithHost, &globalTimestamp, &metricTimestamp), ZE_RESULT_ERROR_NOT_AVAILABLE);
    EXPECT_EQ(globalTimestamp, 0UL);
    EXPECT_EQ(metricTimestamp, 0UL);
    metricsDevice.forceGetGpuCpuTimestampsFail = false;

    globalTimestamp = 1;
    metricTimestamp = 1;
    metricsDevice.forceGetGpuCpuTimestampsFail = true;
    neoDevice->setOSTime(new FalseGpuCpuTime());
    EXPECT_EQ(L0::zetMetricGroupGetGlobalTimestampsExp(metricGroupHandle, synchronizedWithHost, &globalTimestamp, &metricTimestamp), ZE_RESULT_ERROR_DEVICE_LOST);
    EXPECT_EQ(globalTimestamp, 0UL);
    EXPECT_EQ(metricTimestamp, 0UL);
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenZetMetricGetIsCalledThenReturnsCorrectMetric) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Obtain metric.
    uint32_t metricCount = 0;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricHandle, nullptr);
    EXPECT_EQ(1u, oaConcurrentGroup.metric.GetParamsCalled);
}

TEST_F(MetricEnumerationTest, givenInvalidArgumentsWhenZetMetricGetPropertiestIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Obtain metric.
    uint32_t metricCount = 0;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricHandle, nullptr);
    EXPECT_EQ(1u, oaConcurrentGroup.metric.GetParamsCalled);
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenZetMetricGetPropertiesIsCalledThenReturnSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;
    zet_metric_properties_t metricProperties = {};

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Obtain metric.
    uint32_t metricCount = 0;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricHandle, nullptr);

    // Obtain metric params.
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(strcmp(metricProperties.name, oaConcurrentGroup.metricParams.SymbolName), 0);
    EXPECT_EQ(strcmp(metricProperties.description, oaConcurrentGroup.metricParams.LongName), 0);
    EXPECT_EQ(metricProperties.metricType, ZET_METRIC_TYPE_RATIO);
    EXPECT_EQ(metricProperties.resultType, ZET_VALUE_TYPE_UINT64);
    EXPECT_EQ(1u, oaConcurrentGroup.metric.GetParamsCalled);
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenZetMetricGetPropertiesIsCalledThenReturnSuccessExt) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;
    zet_metric_properties_t metricProperties = {};

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Obtain metric.
    uint32_t metricCount = 0;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricHandle, nullptr);

    // Obtain metric params.
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(strcmp(metricProperties.name, oaConcurrentGroup.metricParams.SymbolName), 0);
    EXPECT_EQ(strcmp(metricProperties.description, oaConcurrentGroup.metricParams.LongName), 0);
    EXPECT_EQ(metricProperties.metricType, ZET_METRIC_TYPE_RATIO);
    EXPECT_EQ(metricProperties.resultType, ZET_VALUE_TYPE_UINT64);
}

TEST_F(MetricEnumerationTest, givenEuStallSamplingExpNotEnabledWhenGettingMetricGroupsThenEuStallSamplingMetricSetIsNotExposed) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    MockOaConcurrentGroup eussConcurrentGroup;
    eussConcurrentGroup.concurrentGroupParams.SymbolName = "EUSS";
    eussConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(oaConcurrentGroup);
    addConcurrentGroup(eussConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
}

TEST_F(MetricEnumerationTest, givenEuStallSamplingMetricSetWhenGettingPropertiesThenGroupNameHasExpSuffixAndMetricsAreRenamed) {
    NEO::debugManager.flags.EnableEuStallSamplingExp.set(true);

    MockOaConcurrentGroup eussConcurrentGroup;
    eussConcurrentGroup.concurrentGroupParams.SymbolName = "EUSS";
    eussConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    eussConcurrentGroup.metricSetParams.SymbolName = "EuStallSampling";
    eussConcurrentGroup.metricSetParams.MetricsCount = 1;
    eussConcurrentGroup.metricParams.SymbolName = "TDRCount";
    eussConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_EVENT;
    eussConcurrentGroup.metricParams.MetricResultUnits = "cycles";

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(eussConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricGroupCount, 1u);

    zet_metric_group_handle_t metricGroupHandle = {};
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    ASSERT_NE(metricGroupHandle, nullptr);

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(metricGroupProperties.name, "EuStallSamplingExp");
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.domain, 100u);

    uint32_t metricCount = 1;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_NE(metricHandle, nullptr);

    zet_metric_properties_t metricProperties = {ZET_STRUCTURE_TYPE_METRIC_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(metricProperties.name, "PSDepStall");
    EXPECT_STREQ(metricProperties.description, "Stall on Pixel Shader Order Dependency");
    EXPECT_EQ(metricProperties.metricType, ZET_METRIC_TYPE_EVENT);
    EXPECT_STREQ(metricProperties.resultUnits, "Events");
}

TEST_F(MetricEnumerationTest, givenEuStallSamplingMetricSetWithIpAddrMetricWhenGettingPropertiesThenMetricIsRenamedToIpWithIpMetricType) {
    NEO::debugManager.flags.EnableEuStallSamplingExp.set(true);

    MockOaConcurrentGroup eussConcurrentGroup;
    eussConcurrentGroup.concurrentGroupParams.SymbolName = "EUSS";
    eussConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    eussConcurrentGroup.metricSetParams.SymbolName = "EuStallSampling";
    eussConcurrentGroup.metricSetParams.MetricsCount = 1;
    eussConcurrentGroup.metricParams.SymbolName = "IPAddr";
    eussConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RAW;
    eussConcurrentGroup.metricParams.MetricResultUnits = "cycles";

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(eussConcurrentGroup);

    uint32_t metricGroupCount = 1;
    zet_metric_group_handle_t metricGroupHandle = {};
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricGroupCount, 1u);
    ASSERT_NE(metricGroupHandle, nullptr);

    uint32_t metricCount = 1;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_NE(metricHandle, nullptr);

    zet_metric_properties_t metricProperties = {ZET_STRUCTURE_TYPE_METRIC_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(metricProperties.name, "IP");
    EXPECT_STREQ(metricProperties.description, "IP address");
    EXPECT_EQ(metricProperties.metricType, ZET_METRIC_TYPE_IP);
    EXPECT_STREQ(metricProperties.resultUnits, "Address");
}

class MetricEnumerationTestEuStallNotCustomizedMetric : public MetricEnumerationTest,
                                                        public ::testing::WithParamInterface<const char *> {};

TEST_P(MetricEnumerationTestEuStallNotCustomizedMetric, givenEuStallSamplingMetricSetWithMetricNotInCustomizationListWhenGettingMetricsThenMetricIsNotExposed) {
    NEO::debugManager.flags.EnableEuStallSamplingExp.set(true);

    MockOaConcurrentGroup eussConcurrentGroup;
    eussConcurrentGroup.concurrentGroupParams.SymbolName = "EUSS";
    eussConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    eussConcurrentGroup.metricSetParams.SymbolName = "EuStallSampling";
    eussConcurrentGroup.metricSetParams.MetricsCount = 1;
    eussConcurrentGroup.metricParams.SymbolName = GetParam();
    eussConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RAW;
    eussConcurrentGroup.metricParams.MetricResultUnits = "cycles";

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(eussConcurrentGroup);

    uint32_t metricGroupCount = 1;
    zet_metric_group_handle_t metricGroupHandle = {};
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricGroupCount, 1u);
    ASSERT_NE(metricGroupHandle, nullptr);

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(metricGroupProperties.name, "EuStallSamplingExp");
    EXPECT_EQ(metricGroupProperties.metricCount, 0u);

    uint32_t metricCount = 0;
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 0u);
}

INSTANTIATE_TEST_SUITE_P(parameterizedMetricEnumerationTestEuStallNotCustomizedMetric, MetricEnumerationTestEuStallNotCustomizedMetric,
                         ::testing::Values("Flags", "SubsliceIndex", "EndFlag", "ExId", "UnknownCount"),
                         [](const ::testing::TestParamInfo<const char *> &info) { return std::string(info.param); });

class MockEuStallMetricSet : public Mock<IMetricSet_1_13> {
  public:
    static constexpr uint32_t metricCount = 7;
    static constexpr uint32_t rawReportSize = 64;
    static constexpr uint64_t reportValueStride = 100;
    static constexpr uint64_t maxValueOffset = 1000;

    // MDAPI metric order.
    static constexpr const char *metricNames[metricCount] = {"TDRCount", "Flags", "IPAddr", "EndFlag", "ActiveCount", "SubsliceIndex", "ExId"};

    MockEuStallMetricSet() {
        for (uint32_t i = 0; i < metricCount; ++i) {
            metricParams[i].SymbolName = metricNames[i];
            metricParams[i].LongName = metricNames[i];
            metricParams[i].GroupName = "EU";
            metricParams[i].MetricResultUnits = "cycles";
            metricParams[i].MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RAW;
            metrics[i].GetParamsResult = &metricParams[i];
        }
    }

    IMetric_1_13 *GetMetric(uint32_t index) override {
        return index < metricCount ? &metrics[index] : nullptr;
    }

    // Value of each metric is its MDAPI index, offset by report index.
    TCompletionCode CalculateMetrics(const unsigned char *rawData, uint32_t rawDataSize, TTypedValue_1_0 *out, uint32_t outSize, uint32_t *outReportCount, TTypedValue_1_0 *outMaxValues, uint32_t outMaxValuesSize) override {
        const uint32_t reportCount = rawDataSize / rawReportSize;
        const uint32_t requiredOutSize = reportCount * metricCount * sizeof(TTypedValue_1_0);
        if (outSize < requiredOutSize || outMaxValuesSize < requiredOutSize) {
            return TCompletionCode::CC_ERROR_INVALID_PARAMETER;
        }
        for (uint32_t report = 0; report < reportCount; ++report) {
            for (uint32_t i = 0; i < metricCount; ++i) {
                const uint32_t valueIndex = report * metricCount + i;
                out[valueIndex].ValueType = MetricsDiscovery::VALUE_TYPE_UINT64;
                out[valueIndex].ValueUInt64 = report * reportValueStride + i;
                outMaxValues[valueIndex].ValueType = MetricsDiscovery::VALUE_TYPE_UINT64;
                outMaxValues[valueIndex].ValueUInt64 = report * reportValueStride + i + maxValueOffset;
            }
        }
        *outReportCount = reportCount;
        return TCompletionCode::CC_OK;
    }

    Mock<IMetric_1_13> metrics[metricCount];
    TMetricParams_1_13 metricParams[metricCount] = {};
};

TEST_F(MetricEnumerationTest, givenEuStallSamplingMetricSetWhenGettingMetricsAndCalculatingThenOnlyCustomizedMetricsAreExposedInEuStallSamplingOrderAndValuesFollowMetricOrder) {
    NEO::debugManager.flags.EnableEuStallSamplingExp.set(true);

    MockOaConcurrentGroup eussConcurrentGroup;
    MockEuStallMetricSet euStallMetricSet;
    eussConcurrentGroup.concurrentGroupParams.SymbolName = "EUSS";
    eussConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    eussConcurrentGroup.metricSetParams.SymbolName = "EuStallSampling";
    eussConcurrentGroup.metricSetParams.MetricsCount = MockEuStallMetricSet::metricCount;
    eussConcurrentGroup.metricSetParams.RawReportSize = MockEuStallMetricSet::rawReportSize;
    euStallMetricSet.GetParamsResult = &eussConcurrentGroup.metricSetParams;
    eussConcurrentGroup.concurrentGroup.getMetricSetResult = &euStallMetricSet;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(eussConcurrentGroup);

    uint32_t metricGroupCount = 1;
    zet_metric_group_handle_t metricGroupHandle = {};
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricGroupCount, 1u);
    ASSERT_NE(metricGroupHandle, nullptr);

    const char *expectedMetricNames[] = {"IP", "Active", "PSDepStall"};
    const uint64_t expectedMdapiIndices[] = {2, 4, 0};
    constexpr uint32_t expectedMetricCount = static_cast<uint32_t>(std::size(expectedMetricNames));

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.metricCount, expectedMetricCount);

    uint32_t metricCount = 0;
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricCount, expectedMetricCount);
    std::vector<zet_metric_handle_t> metricHandles(metricCount);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, metricHandles.data()), ZE_RESULT_SUCCESS);

    for (uint32_t i = 0; i < metricCount; ++i) {
        zet_metric_properties_t metricProperties = {ZET_STRUCTURE_TYPE_METRIC_PROPERTIES, nullptr};
        EXPECT_EQ(zetMetricGetProperties(metricHandles[i], &metricProperties), ZE_RESULT_SUCCESS);
        EXPECT_STREQ(metricProperties.name, expectedMetricNames[i]);
    }

    constexpr uint32_t reportCount = 2;
    const size_t rawDataSize = reportCount * MockEuStallMetricSet::rawReportSize;
    std::vector<uint8_t> rawData(rawDataSize);

    for (const auto &[calculationType, valueOffset] : {std::make_pair(ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, uint64_t{0}),
                                                       std::make_pair(ZET_METRIC_GROUP_CALCULATION_TYPE_MAX_METRIC_VALUES, MockEuStallMetricSet::maxValueOffset)}) {
        uint32_t valueCount = 0;
        EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, calculationType, rawDataSize, rawData.data(), &valueCount, nullptr), ZE_RESULT_SUCCESS);
        ASSERT_EQ(valueCount, reportCount * metricCount);

        std::vector<zet_typed_value_t> values(valueCount);
        EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, calculationType, rawDataSize, rawData.data(), &valueCount, values.data()), ZE_RESULT_SUCCESS);
        ASSERT_EQ(valueCount, reportCount * metricCount);
        for (uint32_t report = 0; report < reportCount; ++report) {
            for (uint32_t i = 0; i < metricCount; ++i) {
                const auto &value = values[report * metricCount + i];
                EXPECT_EQ(value.type, ZET_VALUE_TYPE_UINT64);
                EXPECT_EQ(value.value.ui64, report * MockEuStallMetricSet::reportValueStride + expectedMdapiIndices[i] + valueOffset);
            }
        }

        constexpr uint32_t partialValueCount = 2;
        valueCount = metricCount + partialValueCount;
        std::vector<zet_typed_value_t> partialValues(valueCount);
        EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, calculationType, rawDataSize, rawData.data(), &valueCount, partialValues.data()), ZE_RESULT_SUCCESS);
        ASSERT_EQ(valueCount, metricCount + partialValueCount);
        for (uint32_t i = 0; i < partialValueCount; ++i) {
            EXPECT_EQ(partialValues[metricCount + i].value.ui64, MockEuStallMetricSet::reportValueStride + expectedMdapiIndices[i] + valueOffset);
        }
    }
}

TEST_F(MetricEnumerationTest, givenEuStallSamplingExpAndIpSamplingEuStallSamplingMetricGroupsWhenGettingConcurrentMetricGroupsThenTheyAreInDifferentConcurrentGroups) {
    NEO::debugManager.flags.EnableEuStallSamplingExp.set(true);

    MockOaConcurrentGroup eussConcurrentGroup;
    eussConcurrentGroup.concurrentGroupParams.SymbolName = "EUSS";
    eussConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    eussConcurrentGroup.metricSetParams.SymbolName = "EuStallSampling";
    eussConcurrentGroup.metricSetParams.MetricsCount = 1;
    eussConcurrentGroup.metricParams.SymbolName = "IPAddr";
    eussConcurrentGroup.metricParams.MetricResultUnits = "cycles";

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(eussConcurrentGroup);

    uint32_t metricGroupCount = 1;
    zet_metric_group_handle_t euStallSamplingExpHandle = {};
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &euStallSamplingExpHandle), ZE_RESULT_SUCCESS);
    ASSERT_EQ(metricGroupCount, 1u);

    std::vector<IpSamplingMetricImp> ipSamplingMetrics{};
    auto ipSamplingMetricGroup = IpSamplingMetricGroupImp::create(device->getMetricDeviceContext().getMetricSource<IpSamplingMetricSourceImp>(), ipSamplingMetrics);
    std::vector<zet_metric_group_handle_t> metricGroupHandles = {euStallSamplingExpHandle, ipSamplingMetricGroup->toHandle()};

    zet_metric_group_properties_t euStallSamplingExpProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandles[0], &euStallSamplingExpProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(euStallSamplingExpProperties.name, "EuStallSamplingExp");
    zet_metric_group_properties_t ipSamplingProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandles[1], &ipSamplingProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(ipSamplingProperties.name, "EuStallSampling");
    EXPECT_EQ(euStallSamplingExpProperties.domain, ipSamplingProperties.domain);

    uint32_t concurrentGroupCount = 0;
    EXPECT_EQ(zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupHandles.size()), metricGroupHandles.data(), nullptr, &concurrentGroupCount), ZE_RESULT_SUCCESS);
    ASSERT_EQ(concurrentGroupCount, 2u);
    std::vector<uint32_t> countPerConcurrentGroup(concurrentGroupCount);
    EXPECT_EQ(zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupHandles.size()), metricGroupHandles.data(), countPerConcurrentGroup.data(), &concurrentGroupCount), ZE_RESULT_SUCCESS);
    EXPECT_EQ(countPerConcurrentGroup[0], 1u);
    EXPECT_EQ(countPerConcurrentGroup[1], 1u);
}

TEST_F(MetricEnumerationTest, givenOaAndEussConcurrentGroupsWithMetricPrototypesWhenGettingMetricProgrammablesThenOnlyOaPrototypesAreExposed) {
    NEO::debugManager.flags.EnableEuStallSamplingExp.set(true);

    device->getMetricDeviceContext().isProgrammableMetricsEnabled = true;
    MockIMetricEnumerator1x13 metricEnumerator;

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.concurrentGroup.GetMetricEnumeratorResult = &metricEnumerator;
    MockOaConcurrentGroup eussConcurrentGroup;
    eussConcurrentGroup.concurrentGroupParams.SymbolName = "EUSS";
    eussConcurrentGroup.concurrentGroup.GetMetricEnumeratorResult = &metricEnumerator;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(oaConcurrentGroup);
    addConcurrentGroup(eussConcurrentGroup);

    uint32_t programmableCount = 0;
    EXPECT_EQ(zetMetricProgrammableGetExp(device->toHandle(), &programmableCount, nullptr), ZE_RESULT_SUCCESS);
    ASSERT_EQ(programmableCount, 1u);

    zet_metric_programmable_exp_handle_t programmableHandle = {};
    EXPECT_EQ(zetMetricProgrammableGetExp(device->toHandle(), &programmableCount, &programmableHandle), ZE_RESULT_SUCCESS);
    zet_metric_programmable_exp_properties_t programmableProperties = {};
    EXPECT_EQ(zetMetricProgrammableGetPropertiesExp(programmableHandle, &programmableProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(programmableProperties.domain, 0u);
}

TEST_F(MetricEnumerationTest, givenNonEuStallSamplingMetricSetWhenGettingPropertiesThenGroupAndMetricNamesAreNotChanged) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.SymbolName = "TDRCount";
    oaConcurrentGroup.metricParams.MetricResultUnits = "cycles";

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);
    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 1;
    zet_metric_group_handle_t metricGroupHandle = {};
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName);
    EXPECT_EQ(metricGroupProperties.domain, 0u);

    uint32_t metricCount = 1;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_NE(metricHandle, nullptr);

    zet_metric_properties_t metricProperties = {ZET_STRUCTURE_TYPE_METRIC_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_STREQ(metricProperties.name, "TDRCount");
    EXPECT_STREQ(metricProperties.description, oaConcurrentGroup.metricParams.LongName);
    EXPECT_STREQ(metricProperties.resultUnits, oaConcurrentGroup.metricParams.MetricResultUnits);
}

TEST_F(MetricEnumerationTest, givenInvalidArgumentsWhenzetContextActivateMetricGroupsIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);
}

TEST_F(MetricEnumerationTest, givenValidEventBasedMetricGroupWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Activate metric group.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);
}

using MultiDeviceMetricEnumerationTest = Test<MetricMultiDeviceFixture>;

TEST_F(MultiDeviceMetricEnumerationTest, givenMultipleDevicesAndValidEventBasedMetricGroupWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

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
}

TEST_F(MultiDeviceMetricEnumerationTest, givenMultipleDevicesAndTwoMetricGroupsWithTheSameDomainsWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.concurrentGroupParams.MetricSetsCount = 2;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    Mock<IMetricSet_1_13> streamerMetricSet;
    MetricsDiscovery::TMetricSetParams_1_11 streamerMetricSetParams = {};
    streamerMetricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    streamerMetricSetParams.SymbolName = "Streamer metric set name";
    streamerMetricSetParams.ShortName = "Streamer metric set description";
    streamerMetricSetParams.MetricsCount = 1;
    streamerMetricSet.GetParamsResult = &streamerMetricSetParams;

    Mock<IMetric_1_13> streamerMetric;
    TMetricParams_1_13 streamerMetricParams = {};
    streamerMetricParams.SymbolName = "Streamer metric symbol name";
    streamerMetricParams.ShortName = "Streamer metric short name";
    streamerMetricParams.LongName = "Streamer metric long name";
    streamerMetricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    streamerMetricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;
    streamerMetric.GetParamsResult = &streamerMetricParams;
    streamerMetricSet.GetMetricResult = &streamerMetric;

    oaConcurrentGroup.concurrentGroup.getMetricSetResults = {&oaConcurrentGroup.metricSet, &streamerMetricSet,
                                                             &oaConcurrentGroup.metricSet, &streamerMetricSet};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);

    // Metric group handle.
    std::vector<zet_metric_group_handle_t> metricGroupHandles;
    metricGroupHandles.resize(metricGroupCount);

    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, metricGroupHandles.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);
    EXPECT_NE(metricGroupHandles[0], nullptr);
    EXPECT_NE(metricGroupHandles[1], nullptr);

    zet_metric_group_properties_t properties0 = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetMetricGroupGetProperties(metricGroupHandles[0], &properties0));

    zet_metric_group_properties_t properties1 = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetMetricGroupGetProperties(metricGroupHandles[1], &properties1));

    // Activate metric groups.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 2, metricGroupHandles.data()), ZE_RESULT_SUCCESS);
}

TEST_F(MultiDeviceMetricEnumerationTest, givenMultipleDevicesAndMetricsIsDisabledThenZetContextActivateMetricGroupsReturnsFailure) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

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
    // Disable Metrics with an activated metric group returns error
    EXPECT_EQ(zetDeviceDisableMetricsExp(devices[0]->toHandle()), ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE);
    // De-Activate all metric groups.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 0, nullptr), ZE_RESULT_SUCCESS);
    // Disable Metrics with all groups deactivated should return success
    EXPECT_EQ(zetDeviceDisableMetricsExp(devices[0]->toHandle()), ZE_RESULT_SUCCESS);
    // Multiple Disables continue to return success
    EXPECT_EQ(zetDeviceDisableMetricsExp(devices[0]->toHandle()), ZE_RESULT_SUCCESS);
    // Activate metric group on a disabled device should be failure
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), devices[0]->toHandle(), 1, &metricGroupHandle), ZE_RESULT_ERROR_UNINITIALIZED);

    // Reset the disabled status
    devices[0]->getMetricDeviceContext().setMetricsCollectionAllowed(true);
    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());
    for (uint32_t i = 0; i < subDeviceCount; i++) {
        l0Device.subDevices[i]->getMetricDeviceContext().setMetricsCollectionAllowed(true);
    }
}

TEST_F(MetricEnumerationTest, givenValidTimeBasedMetricGroupWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Activate metric group.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenActivateTheSameMetricGroupTwiceWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Activate metric group.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenActivateTwoMetricGroupsWithDifferentDomainsWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup0;
    oaConcurrentGroup0.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    MockOaConcurrentGroup oaConcurrentGroup1;
    oaConcurrentGroup1.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle[2] = {};
    zet_metric_group_properties_t metricGroupProperties[2] = {};
    metricGroupProperties[0] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    metricGroupProperties[1] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup0);
    addConcurrentGroup(oaConcurrentGroup1);

    // Metric group handles.
    uint32_t metricGroupCount = 2;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);
    EXPECT_NE(metricGroupHandle[0], nullptr);
    EXPECT_NE(metricGroupHandle[1], nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[0], &metricGroupProperties[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[1], &metricGroupProperties[1]), ZE_RESULT_SUCCESS);

    // Activate two metric groups with a different domains.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[1]), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenActivateTwoMetricGroupsWithDifferentDomainsAtOnceWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup0;
    oaConcurrentGroup0.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    MockOaConcurrentGroup oaConcurrentGroup1;
    oaConcurrentGroup1.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle[2] = {};
    zet_metric_group_properties_t metricGroupProperties[2] = {};
    metricGroupProperties[0] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    metricGroupProperties[1] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup0);
    addConcurrentGroup(oaConcurrentGroup1);

    // Metric group handles.
    uint32_t metricGroupCount = 2;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);
    EXPECT_NE(metricGroupHandle[0], nullptr);
    EXPECT_NE(metricGroupHandle[1], nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[0], &metricGroupProperties[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[1], &metricGroupProperties[1]), ZE_RESULT_SUCCESS);

    // Activate two metric groups with a different domains.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 2, metricGroupHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenActivateTwoMetricGroupsWithTheSameDomainsWhenzetContextActivateMetricGroupsIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.concurrentGroupParams.MetricSetsCount = 2;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    Mock<IMetricSet_1_13> streamerMetricSet;
    MetricsDiscovery::TMetricSetParams_1_11 streamerMetricSetParams = {};
    streamerMetricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    streamerMetricSet.GetParamsResult = &streamerMetricSetParams;

    oaConcurrentGroup.concurrentGroup.getMetricSetResults = {&oaConcurrentGroup.metricSet, &streamerMetricSet};

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle[2] = {};
    zet_metric_group_properties_t metricGroupProperties[2] = {};
    metricGroupProperties[0] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    metricGroupProperties[1] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 2;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);
    EXPECT_NE(metricGroupHandle[0], nullptr);
    EXPECT_NE(metricGroupHandle[1], nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[0], &metricGroupProperties[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[1], &metricGroupProperties[1]), ZE_RESULT_SUCCESS);

    // Activate two metric groups with a different domains.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[1]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 2, metricGroupHandle), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenValidMetricGroupWhenDeactivateIsDoneThenDomainsAreCleared) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    zet_metric_group_handle_t metricGroupHandle[2] = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandle), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr), ZE_RESULT_SUCCESS);
    device->activateMetricGroups();
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, GivenAlreadyActivatedMetricGroupWhenzetContextActivateMetricGroupsIsCalledThenReturnSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.concurrentGroupParams.MetricSetsCount = 2;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle[2] = {};
    zet_metric_group_properties_t metricGroupProperties[2] = {};
    metricGroupProperties[0] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    metricGroupProperties[1] = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 2;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);
    EXPECT_NE(metricGroupHandle[0], nullptr);
    EXPECT_NE(metricGroupHandle[1], nullptr);

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[0], &metricGroupProperties[0]), ZE_RESULT_SUCCESS);
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle[1], &metricGroupProperties[1]), ZE_RESULT_SUCCESS);

    // Activate two metric groups with a different domains.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[0]), ZE_RESULT_SUCCESS);
    device->activateMetricGroups();
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, &metricGroupHandle[1]), ZE_RESULT_SUCCESS);

    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 2, metricGroupHandle), ZE_RESULT_SUCCESS);

    // Deactivate all.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr), ZE_RESULT_SUCCESS);

    // Activate two metric groups at once.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 2, metricGroupHandle), ZE_RESULT_SUCCESS);

    // Deactivate all.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr), ZE_RESULT_SUCCESS);

    // Activate one domain.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 1, metricGroupHandle), ZE_RESULT_SUCCESS);

    // Deactivate all.
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device->toHandle(), 0, nullptr), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenInvalidArgumentsWhenZetMetricGroupCalculateMetricValuesIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);
}

TEST_F(MetricEnumerationTest, givenIncorrectRawReportSizeWhenZetMetricGroupCalculateMetricValuesIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 300;
    uint8_t rawResults[rawResultsSize] = {};

    // Invalid raw buffer size provided by the user.
    uint32_t calculatedResults = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &calculatedResults, nullptr), ZE_RESULT_ERROR_INVALID_SIZE);

    // Invalid raw buffer size provided by the driver.
    oaConcurrentGroup.metricSetParams.QueryReportSize = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &calculatedResults, nullptr), ZE_RESULT_ERROR_INVALID_SIZE);
}

TEST_F(MetricEnumerationTest, givenIncorrectRawReportSizeWhenZetMetricGroupCalculateMetricValuesExpIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 0;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 300;
    uint8_t rawResults[rawResultsSize] = {};

    // Invalid raw buffer size provided by the user.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_SIZE);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);

    // Invalid raw buffer size provided by the driver.
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_SIZE);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
}

TEST_F(MetricEnumerationTest, givenCorrectRawReportSizeWhenZetMetricGroupCalculateMetricValuesExpIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    uint32_t returnedMetricCount = 1;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 256;
    uint8_t rawResults[rawResultsSize] = {};

    // Valid raw buffer size provided by the user.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_EQ(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, 1u);
    EXPECT_EQ(totalMetricCount, oaConcurrentGroup.metricSetParams.MetricsCount);

    // Copy calculated metrics.
    std::vector<uint32_t> metricCounts(dataCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCounts[0], totalMetricCount);
}

TEST_F(MetricEnumerationTest, givenFailedCalculateMetricsWhenZetMetricGroupCalculateMetricValuesExpIsCalledThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsResult = TCompletionCode::CC_ERROR_GENERAL;

    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 256;
    uint8_t rawResults[rawResultsSize] = {};

    // Valid raw buffer size provided by the user.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_EQ(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, 1u);
    EXPECT_EQ(totalMetricCount, oaConcurrentGroup.metricSetParams.MetricsCount);

    // Copy calculated metrics.
    std::vector<uint32_t> metricCounts(dataCount, totalMetricCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
    EXPECT_EQ(metricCounts[0], 0u);
}

TEST_F(MetricEnumerationTest, givenInvalidQueryReportSizeWhenZetMetricGroupCalculateMultipleMetricValuesExpIsCalledTwiceThenReturnsFail) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 0;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 284;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);
    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = 1;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataSizes[0] = static_cast<uint32_t>(rawResultsSize - pRawHeader->rawDataOffset);

    // Invalid raw buffer size provided by the driver.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_SIZE);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
}

TEST_F(MetricEnumerationTest, givenCorrectRawDataHeaderWhenZetMetricGroupCalculateMultipleMetricValuesExpIsCalledTwiceThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    uint32_t returnedMetricCount = 1;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 284;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);
    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = 1;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataSizes[0] = static_cast<uint32_t>(rawResultsSize - pRawHeader->rawDataOffset);

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, 1u);
    EXPECT_EQ(totalMetricCount, oaConcurrentGroup.metricSetParams.MetricsCount);

    // Copy calculated metrics.
    std::vector<uint32_t> metricCounts(dataCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCounts[0], totalMetricCount);
}

TEST_F(MetricEnumerationTest, givenCorrectRawReportSizeWhenZetMetricGroupCalculateMetricValuesIsCalledThenReturnsCorrectCalculatedReportCount) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Return correct calculated report count for single raw report.
    {
        size_t rawResultsSize = oaConcurrentGroup.metricSetParams.QueryReportSize;
        std::vector<uint8_t> rawResults(rawResultsSize);
        uint32_t calculatedResults = 0;

        EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResults, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_EQ(calculatedResults, oaConcurrentGroup.metricSetParams.MetricsCount);
    }

    // Return correct calculated report count for two raw report.
    {
        size_t rawResultsSize = 2 * oaConcurrentGroup.metricSetParams.QueryReportSize;
        std::vector<uint8_t> rawResults(rawResultsSize);
        uint32_t calculatedResults = 0;

        EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResults, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_EQ(calculatedResults, 2 * oaConcurrentGroup.metricSetParams.MetricsCount);
    }
}

TEST_F(MetricEnumerationTest, givenEmptyRawDataWhenZetMetricGroupCalculateMetricValuesIsCalledThenErrorInvalidArgumentIsReturnedAndCountIsZero) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    uint32_t calculatedResults = 0;
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, 0, nullptr, &calculatedResults, nullptr), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(calculatedResults, 0u);

    calculatedResults = oaConcurrentGroup.metricSetParams.MetricsCount;
    std::vector<zet_typed_value_t> calculatedRawResults(calculatedResults);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, 0, nullptr, &calculatedResults, calculatedRawResults.data()), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(calculatedResults, 0u);
}

TEST_F(MetricEnumerationTest, givenEmptyRawDataWhenZetMetricGroupCalculateMultipleMetricValuesExpIsCalledThenErrorInvalidArgumentIsReturnedAndCountsAreZero) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, 0, nullptr, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);

    dataCount = 1;
    totalMetricCount = oaConcurrentGroup.metricSetParams.MetricsCount;
    std::vector<uint32_t> metricCounts(dataCount, totalMetricCount);
    std::vector<zet_typed_value_t> calculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, 0, nullptr, &dataCount, &totalMetricCount, metricCounts.data(), calculatedRawResults.data()), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
    EXPECT_EQ(metricCounts[0], 0u);
}

TEST_F(MetricEnumerationTest, givenRawDataHeaderWithEmptyRawDataWhenZetMetricGroupCalculateMultipleMetricValuesExpIsCalledThenErrorInvalidArgumentIsReturnedAndCountsAreZero) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    constexpr size_t rawResultsSize = sizeof(OaMetricGroupCalculateHeader) + 2 * sizeof(uint32_t);
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);
    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = 1;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);

    dataCount = 1;
    totalMetricCount = oaConcurrentGroup.metricSetParams.MetricsCount;
    std::vector<uint32_t> metricCounts(dataCount, totalMetricCount);
    std::vector<zet_typed_value_t> calculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), calculatedRawResults.data()), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
    EXPECT_EQ(metricCounts[0], 0u);
}

TEST_F(MetricEnumerationTest, givenCorrectRawReportSizeAndLowerProvidedCalculatedReportCountThanObtainedFromApiWhenZetMetricGroupCalculateMetricValuesIsCalledThenReturnsCorrectCalculatedReportCount) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t returnedMetricCount = 2;
    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Return correct calculated report count for single raw report.
    size_t rawResultsSize = oaConcurrentGroup.metricSetParams.QueryReportSize;
    std::vector<uint8_t> rawResults(rawResultsSize);
    uint32_t calculatedResultsCount = 0;

    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResultsCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(calculatedResultsCount, oaConcurrentGroup.metricSetParams.MetricsCount);

    // Provide lower calculated report count than returned earlier from api.
    calculatedResultsCount = 2;
    std::vector<zet_typed_value_t> caculatedrawResults(calculatedResultsCount);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResultsCount, caculatedrawResults.data()), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenCorrectRawReportSizeAndCorrectCalculatedReportCountWhenZetMetricGroupCalculateMetricValuesIsCalledThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Return correct calculated report count for single raw report.
    size_t rawResultsSize = oaConcurrentGroup.metricSetParams.QueryReportSize;
    std::vector<uint8_t> rawResults(rawResultsSize);
    uint32_t calculatedResultsCount = 0;

    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResultsCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(calculatedResultsCount, oaConcurrentGroup.metricSetParams.MetricsCount);

    // Provide incorrect calculated report buffer.
    std::vector<zet_typed_value_t> caculatedrawResults(calculatedResultsCount);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResultsCount, caculatedrawResults.data()), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenUnsupportedCalculationTypeWhenZetMetricGroupCalculateMetricValuesIsCalledThenErrorUnknownIsReturnedAndCountIsZero) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t calculatedReportCount = 1;
    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &calculatedReportCount;

    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    size_t rawResultsSize = oaConcurrentGroup.metricSetParams.QueryReportSize;
    std::vector<uint8_t> rawResults(rawResultsSize);
    uint32_t calculatedResultsCount = oaConcurrentGroup.metricSetParams.MetricsCount;
    std::vector<zet_typed_value_t> calculatedResults(calculatedResultsCount);

    const auto unsupportedCalculationType = static_cast<zet_metric_group_calculation_type_t>(0xff);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, unsupportedCalculationType, rawResultsSize, rawResults.data(), &calculatedResultsCount, calculatedResults.data()), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(calculatedResultsCount, 0u);
}

TEST_F(MetricEnumerationTest, givenCorrectRawReportSizeAndCorrectCalculatedReportCountWhenZetMetricGroupCalculateMetricValuesIsCalledThenMaxValuesAreReturned) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &oaConcurrentGroup.metricSetParams.MetricsCount;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Return correct calculated report count for single raw report.
    size_t rawResultsSize = oaConcurrentGroup.metricSetParams.QueryReportSize;
    std::vector<uint8_t> rawResults(rawResultsSize);
    uint32_t calculatedResultsCount = 0;

    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_MAX_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResultsCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(calculatedResultsCount, oaConcurrentGroup.metricSetParams.MetricsCount);

    // Provide incorrect calculated report buffer.
    std::vector<zet_typed_value_t> caculatedrawResults(calculatedResultsCount);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_MAX_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResultsCount, caculatedrawResults.data()), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenIncorrectCalculationTypeWhenZetMetricGroupCalculateMetricValuesIsCalledThenMaxValuesAreReturned) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    // One api: metric group.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Return correct calculated report count for single raw report.
    size_t rawResultsSize = oaConcurrentGroup.metricSetParams.QueryReportSize;
    std::vector<uint8_t> rawResults(rawResultsSize);
    uint32_t calculatedResultsCount = 0;

    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults.data(), &calculatedResultsCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(calculatedResultsCount, oaConcurrentGroup.metricSetParams.MetricsCount);
}

TEST_F(MetricEnumerationTest, givenInitializedMetricEnumerationWhenIsInitializedIsCalledThenMetricEnumerationWillNotBeInitializedAgain) {

    mockMetricEnumeration->initializationState = ZE_RESULT_SUCCESS;
    mockMetricEnumeration->isInitializedCallBase = true;
    EXPECT_EQ(mockMetricEnumeration->isInitialized(), true);
}

TEST_F(MetricEnumerationTest, givenNotInitializedMetricEnumerationWhenIsInitializedIsCalledThenMetricEnumerationWillBeInitialized) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    mockMetricEnumeration->initializationState = ZE_RESULT_ERROR_UNINITIALIZED;
    mockMetricEnumeration->isInitializedCallBase = true;
    EXPECT_EQ(mockMetricEnumeration->isInitialized(), true);
}

TEST_F(MetricEnumerationTest, givenLoadedMetricsLibraryAndDiscoveryAndMetricsLibraryInitializedWhenLoadDependenciesThenReturnSuccess) {

    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    EXPECT_EQ(metricSource.loadDependencies(), true);
    EXPECT_EQ(metricSource.isInitialized(), true);
}

TEST_F(MetricEnumerationTest, givenNotLoadedMetricsLibraryAndDiscoveryWhenLoadDependenciesThenReturnFail) {

    mockMetricEnumeration->loadMetricsDiscoveryResult = ZE_RESULT_ERROR_DEPENDENCY_UNAVAILABLE;

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    EXPECT_EQ(metricSource.loadDependencies(), false);
    EXPECT_EQ(metricSource.isInitialized(), false);
}

TEST_F(MetricEnumerationTest, givenRootDeviceWhenLoadDependenciesIsCalledThenLegacyOpenMetricsDeviceWillBeCalled) {

    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<IAdapterGroup_1_13> mockAdapterGroup;
    Mock<IAdapter_1_13> mockAdapter;
    Mock<IMetricsDevice_1_13> mockDevice;

    mockMetricEnumeration->globalMockApi->adapterGroup = reinterpret_cast<IAdapterGroupLatest *>(&mockAdapterGroup);
    mockMetricEnumeration->getMetricsAdapterResult = &mockAdapter;

    mockAdapter.openMetricsDeviceOutDevice = &mockDevice;

    setupDefaultMocksForMetricDevice(mockDevice);

    // Use first sub device.
    device->getMetricDeviceContext().setSubDeviceIndex(0);
    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    EXPECT_EQ(metricSource.loadDependencies(), true);
    EXPECT_EQ(metricSource.isInitialized(), true);
    mockMetricEnumeration->isInitializedCallBase = true;
    EXPECT_EQ(mockMetricEnumeration->isInitialized(), true);
    EXPECT_EQ(mockMetricEnumeration->cleanupMetricsDiscovery(), ZE_RESULT_SUCCESS);
}

class MetricEnumerationTestMetricTypes : public MetricEnumerationTest,
                                         public ::testing::WithParamInterface<MetricsDiscovery::TMetricType> {
  public:
    MetricsDiscovery::TMetricType metricType;
    MetricEnumerationTestMetricTypes() {
        metricType = GetParam();
    }
    ~MetricEnumerationTestMetricTypes() override {}
};

TEST_P(MetricEnumerationTestMetricTypes, givenValidMetricTypesWhenSetAndGetIsSameThenReturnSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = metricType;
    zet_metric_properties_t metricProperties = {};

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Obtain metric.
    uint32_t metricCount = 0;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricHandle, nullptr);

    // Obtain metric params.
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(strcmp(metricProperties.name, oaConcurrentGroup.metricParams.SymbolName), 0);
    EXPECT_EQ(strcmp(metricProperties.description, oaConcurrentGroup.metricParams.LongName), 0);
    EXPECT_EQ(metricProperties.metricType, static_cast<zet_metric_type_t>(metricType));
    EXPECT_EQ(metricProperties.resultType, ZET_VALUE_TYPE_UINT64);

    OaMetricImp *oaMetric = static_cast<OaMetricImp *>(Metric::fromHandle(metricHandle));
    EXPECT_EQ(oaMetric->getMdapiMetric(), &oaConcurrentGroup.metric);
    EXPECT_EQ(oaMetric->getMdapiInformation(), nullptr);
    EXPECT_EQ(oaMetric->getMetricGroup(), static_cast<OaMetricGroupImp *>(MetricGroup::fromHandle(metricGroupHandle)));
}

std::vector<MetricsDiscovery::TMetricType>
getListOfMetricTypes() {
    std::vector<MetricsDiscovery::TMetricType> metricTypes = {};
    for (int type = MetricsDiscovery::TMetricType::METRIC_TYPE_DURATION;
         type < MetricsDiscovery::TMetricType::METRIC_TYPE_LAST;
         type++) {
        metricTypes.push_back(static_cast<MetricsDiscovery::TMetricType>(type));
    }
    return metricTypes;
}

INSTANTIATE_TEST_SUITE_P(parameterizedMetricEnumerationTestMetricTypes, MetricEnumerationTestMetricTypes,
                         ::testing::ValuesIn(getListOfMetricTypes()));

class MetricEnumerationTestInformationTypes : public MetricEnumerationTest,
                                              public ::testing::WithParamInterface<MetricsDiscovery::TInformationType> {
  public:
    MetricsDiscovery::TInformationType infoType;
    std::unordered_map<MetricsDiscovery::TInformationType, zet_metric_type_t> validate;
    MetricEnumerationTestInformationTypes() {
        infoType = GetParam();
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_REPORT_REASON] = ZET_METRIC_TYPE_EVENT;
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_VALUE] = ZET_METRIC_TYPE_RAW;
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_FLAG] = ZET_METRIC_TYPE_FLAG;
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_TIMESTAMP] = ZET_METRIC_TYPE_TIMESTAMP;
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_CONTEXT_ID_TAG] = ZET_METRIC_TYPE_RAW;
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_SAMPLE_PHASE] = ZET_METRIC_TYPE_RAW;
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_GPU_NODE] = ZET_METRIC_TYPE_RAW;
        validate[MetricsDiscovery::TInformationType::INFORMATION_TYPE_LAST] = ZET_METRIC_TYPE_RAW;
    }
    ~MetricEnumerationTestInformationTypes() override {}
};

TEST_P(MetricEnumerationTestInformationTypes, givenValidInformationTypesWhenSetAndGetIsSameThenReturnSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.InformationCount = 1;

    // Metrics Discovery:: information.
    Mock<MetricsDiscovery::IInformation_1_0> information;
    MetricsDiscovery::TInformationParams_1_0 sourceInformationParams = {};
    sourceInformationParams.SymbolName = "Info symbol name";
    sourceInformationParams.LongName = "Info long name";
    sourceInformationParams.GroupName = "Info group name";
    sourceInformationParams.InfoUnits = "Info Units";
    sourceInformationParams.InfoType = infoType;

    zet_metric_properties_t metricProperties = {};
    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.GetInformationResult = &information;

    information.GetParamsResult = &sourceInformationParams;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Obtain information.
    uint32_t metricCount = 0;
    zet_metric_handle_t infoHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &infoHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(infoHandle, nullptr);

    // Obtain information params.
    EXPECT_EQ(zetMetricGetProperties(infoHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(strcmp(metricProperties.name, sourceInformationParams.SymbolName), 0);
    EXPECT_EQ(strcmp(metricProperties.description, sourceInformationParams.LongName), 0);
    EXPECT_EQ(strcmp(metricProperties.component, sourceInformationParams.GroupName), 0);
    EXPECT_EQ(strcmp(metricProperties.resultUnits, sourceInformationParams.InfoUnits), 0);
    EXPECT_EQ(metricProperties.metricType, validate[infoType]);

    OaMetricImp *oaMetric = static_cast<OaMetricImp *>(Metric::fromHandle(infoHandle));
    EXPECT_EQ(oaMetric->getMdapiMetric(), nullptr);
    EXPECT_EQ(oaMetric->getMdapiInformation(), &information);
    EXPECT_EQ(oaMetric->getMetricGroup(), static_cast<OaMetricGroupImp *>(MetricGroup::fromHandle(metricGroupHandle)));
}

std::vector<MetricsDiscovery::TInformationType>
getListOfInfoTypes() {
    std::vector<MetricsDiscovery::TInformationType> infoTypes = {};
    for (int type = MetricsDiscovery::TInformationType::INFORMATION_TYPE_REPORT_REASON;
         type <= MetricsDiscovery::TInformationType::INFORMATION_TYPE_LAST;
         type++) {
        infoTypes.push_back(static_cast<MetricsDiscovery::TInformationType>(type));
    }
    return infoTypes;
}

INSTANTIATE_TEST_SUITE_P(parameterizedMetricEnumerationTestInformationTypes,
                         MetricEnumerationTestInformationTypes,
                         ::testing::ValuesIn(getListOfInfoTypes()));

TEST_F(MetricEnumerationTest, givenNonExistingMdapiEntryTypeWhenCreatingMetricThenMdapiObjectIsNotSet) {
    MockMetricSource mockMetricSource{};
    zet_metric_properties_t properties = {};
    uint32_t mdapiMetricType = 0xFFFFFFFF;
    zet_intel_metric_scope_properties_exp_t scopeProperties{};
    scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
    scopeProperties.pNext = nullptr;
    scopeProperties.iD = 1;
    MockMetricScope *mockMetricScope1 = new MockMetricScope(scopeProperties, false, 0);
    std::vector<MetricScopeImp *> mockMetricScopes = {mockMetricScope1};
    auto oaMetric = static_cast<OaMetricImp *>(OaMetricImp::create(mockMetricSource, mockMetricScopes, &mdapiMetricType, properties, true));
    EXPECT_EQ(oaMetric->getMdapiMetric(), nullptr);
    EXPECT_EQ(oaMetric->getMdapiInformation(), nullptr);
    delete oaMetric;
    delete mockMetricScope1;
}

TEST_F(MetricEnumerationTest, givenMetricSetWhenActivateIsCalledActivateReturnsTrue) {

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MockMetricSource mockMetricSource{};
    MetricGroupImpTest metricGroup(mockMetricSource);

    metricGroup.pReferenceMetricSet = &metricsSet;

    EXPECT_EQ(metricGroup.activateMetricSet(), true);
}

TEST_F(MetricEnumerationTest, givenMetricSetWhenActivateIsCalledActivateReturnsFalse) {

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MockMetricSource mockMetricSource{};
    MetricGroupImpTest metricGroup(mockMetricSource);

    metricGroup.pReferenceMetricSet = &metricsSet;
    metricsSet.ActivateResult = TCompletionCode::CC_ERROR_GENERAL;

    EXPECT_EQ(metricGroup.activateMetricSet(), false);
}

TEST_F(MetricEnumerationTest, givenMetricSetWhenDeactivateIsCalledDeactivateReturnsTrue) {

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MockMetricSource mockMetricSource{};
    MetricGroupImpTest metricGroup(mockMetricSource);

    metricGroup.pReferenceMetricSet = &metricsSet;

    EXPECT_EQ(metricGroup.deactivateMetricSet(), true);
}

TEST_F(MetricEnumerationTest, givenMetricSetWhenDeactivateIsCalledDeactivateReturnsFalse) {

    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    MockMetricSource mockMetricSource{};
    MetricGroupImpTest metricGroup(mockMetricSource);

    metricGroup.pReferenceMetricSet = &metricsSet;
    metricsSet.DeactivateResult = TCompletionCode::CC_ERROR_GENERAL;

    EXPECT_EQ(metricGroup.deactivateMetricSet(), false);
}

TEST_F(MetricEnumerationTest, givenMetricSetWhenWaitForReportsIsCalledWaitForReportsReturnsSuccess) {

    Mock<MetricsDiscovery::IConcurrentGroup_1_13> concurrentGroup;
    MockMetricSource mockMetricSource{};
    MetricGroupImpTest metricGroup(mockMetricSource);

    metricGroup.pReferenceConcurrentGroup = &concurrentGroup;

    uint32_t timeout = 1;
    EXPECT_EQ(metricGroup.waitForReports(timeout), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenMetricSetWhenWaitForReportsIsCalledWaitForReportsReturnsNotReady) {

    Mock<MetricsDiscovery::IConcurrentGroup_1_13> concurrentGroup;
    MockMetricSource mockMetricSource{};
    MetricGroupImpTest metricGroup(mockMetricSource);

    metricGroup.pReferenceConcurrentGroup = &concurrentGroup;
    concurrentGroup.WaitForReportsResult = TCompletionCode::CC_ERROR_GENERAL;

    uint32_t timeout = 1;
    EXPECT_EQ(metricGroup.waitForReports(timeout), ZE_RESULT_NOT_READY);
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenZetGetMetricGroupPropertiesIsCalledToQueryGroupTypeThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    zet_metric_group_type_exp_t metricGroupType{};
    metricGroupType.stype = ZET_STRUCTURE_TYPE_METRIC_GROUP_TYPE_EXP;
    metricGroupType.pNext = nullptr;
    metricGroupType.type = ZET_METRIC_GROUP_TYPE_EXP_FLAG_FORCE_UINT32;

    metricGroupProperties.pNext = &metricGroupType;

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    auto isFlagTypeOtherSet = metricGroupType.type & ZET_METRIC_GROUP_TYPE_EXP_FLAG_OTHER;
    auto isFlagTypeMarkerSet = metricGroupType.type & ZET_METRIC_GROUP_TYPE_EXP_FLAG_MARKER;
    EXPECT_TRUE(isFlagTypeOtherSet);
    EXPECT_FALSE(isFlagTypeMarkerSet);
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenZetGetMetricGroupPropertiesIsCalledToStreamerGroupTypeThenReturnsSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    zet_metric_group_type_exp_t metricGroupType{};
    metricGroupType.stype = ZET_STRUCTURE_TYPE_METRIC_GROUP_TYPE_EXP;
    metricGroupType.pNext = nullptr;
    metricGroupType.type = ZET_METRIC_GROUP_TYPE_EXP_FLAG_FORCE_UINT32;

    metricGroupProperties.pNext = &metricGroupType;

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    auto isFlagTypeOtherSet = metricGroupType.type & ZET_METRIC_GROUP_TYPE_EXP_FLAG_OTHER;
    auto isFlagTypeMarkerSet = metricGroupType.type & ZET_METRIC_GROUP_TYPE_EXP_FLAG_MARKER;
    EXPECT_TRUE(isFlagTypeOtherSet);
    EXPECT_TRUE(isFlagTypeMarkerSet);
}

TEST_F(MetricEnumerationTest, givenValidArgumentsWhenAppendMarkerIsCalledThenReturnSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    CommandBufferSize_1_0 commandBufferSize = {};
    commandBufferSize.GpuMemorySize = 100;
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize = commandBufferSize;

    // Metric group count.
    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    // Metric group handle.
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));

    EXPECT_EQ(zetCommandListAppendMarkerExp(commandList->toHandle(), metricGroupHandle, 0), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationTest, givenImmediateCommandListWithLowAvailableSpaceWhenAppendMarkerIsCalledThenMarkerCommandsAreWrittenToNewCommandBufferAndSubmitted) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    CommandBufferSize_1_0 commandBufferSize = {};
    commandBufferSize.GpuMemorySize = 100;
    mockMetricsLibrary->g_mockApi->commandBufferGetSizeOutSize = commandBufferSize;

    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricGroupHandle, nullptr);

    ze_command_queue_desc_t queueDesc = {};
    queueDesc.mode = ZE_COMMAND_QUEUE_MODE_ASYNCHRONOUS;
    ze_result_t returnValue;
    std::unique_ptr<L0::CommandList> commandList(CommandList::createImmediate(device, &queueDesc, false, NEO::EngineGroupType::renderCompute, returnValue));
    ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
    ASSERT_EQ(ZE_RESULT_SUCCESS, commandList->ensureImmediateResourcesInitialized());
    auto whiteBoxCmdList = CommandList::whiteboxCast(commandList.get());

    auto commandStream = whiteBoxCmdList->commandContainer.getCommandStream();
    commandStream->getSpace(commandStream->getAvailableSpace() - (commonImmediateCommandSize - 1));
    whiteBoxCmdList->cmdListCurrentStartOffset = commandStream->getUsed();
    auto oldCommandBuffer = commandStream->getGraphicsAllocation();

    auto csr = whiteBoxCmdList->cmdQImmediate->getCsr();
    auto taskCountBefore = csr->peekTaskCount();

    EXPECT_EQ(zetCommandListAppendMarkerExp(commandList->toHandle(), metricGroupHandle, 0), ZE_RESULT_SUCCESS);
    EXPECT_NE(oldCommandBuffer, commandStream->getGraphicsAllocation());
    EXPECT_GE(whiteBoxCmdList->cmdListCurrentStartOffset, commandBufferSize.GpuMemorySize);
    EXPECT_EQ(commandStream->getUsed(), whiteBoxCmdList->cmdListCurrentStartOffset);
    EXPECT_GT(csr->peekTaskCount(), taskCountBefore);
}

TEST_F(MetricEnumerationTest, givenOAMetricSourceThenOASourceCalcOperationIsUnsupported) {

    auto oaMetricSource = OaMetricSourceImp::create(device->getMetricDeviceContext());

    zet_intel_metric_scope_properties_exp_t scopeProperties{};
    scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
    scopeProperties.pNext = nullptr;

    MockMetricScope mockMetricScope(scopeProperties, false, 0);
    auto hMockScope = mockMetricScope.toHandle();

    // metric groups from different source
    zet_intel_metric_calculation_exp_desc_t calculationDesc{
        ZET_INTEL_STRUCTURE_TYPE_METRIC_CALCULATION_DESC_EXP,
        nullptr,     // pNext
        0,           // metricGroupCount
        nullptr,     // phMetricGroups
        0,           // metricCount
        nullptr,     // phMetrics
        0,           // timeWindowsCount
        nullptr,     // pCalculationTimeWindows
        1000,        // timeAggregationWindow
        1,           // metricScopesCount
        &hMockScope, // phMetricScopes
    };

    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation = {};
    EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, oaMetricSource->calcOperationCreate(device->getMetricDeviceContext(),
                                                                                       &calculationDesc,
                                                                                       &hCalculationOperation));
}

TEST_F(MetricEnumerationTest, givenOAMetricGroupCanSetAndRetrieveTheMDAPIMetricSet) {
    zet_metric_group_properties_t groupProperties = {};
    Mock<MetricsDiscovery::IMetricSet_1_13> metricsSet;
    Mock<MetricsDiscovery::IConcurrentGroup_1_13> concurrentGroup;
    MockMetricSource mockSource{};

    OaMetricGroupImp oaMetricGroup(groupProperties, metricsSet, concurrentGroup, 0u, mockSource, false);
    EXPECT_EQ(oaMetricGroup.getReferenceMetricSet(), &metricsSet);
}

} // namespace ult
} // namespace L0
