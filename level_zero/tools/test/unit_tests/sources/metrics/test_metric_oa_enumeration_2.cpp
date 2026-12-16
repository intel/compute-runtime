/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/extensions/public/ze_exp_ext.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/tools/source/metrics/metric_oa_source.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_oa.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_source.h"

#include "gtest/gtest.h"

namespace L0 {
namespace ult {
using MetricEnumerationTest = Test<MetricContextFixture>;

TEST_F(MetricEnumerationTest, givenErrorLogsEnabledAndOpenIoStreamReturnsErrorWhenMetricGroupOpenIoStreamIsCalledThenErrorWithStatusCodeIsPrintedAndErrorUnknownIsReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.PrintL0MetricLogs.set(METRICS_LOG_BITMASK::LOG_ERROR);

    Mock<MetricsDiscovery::IConcurrentGroup_1_13> concurrentGroup;
    MockMetricSource mockSource{};
    MetricGroupImpTest metricGroup(mockSource);

    metricGroup.pReferenceConcurrentGroup = &concurrentGroup;
    concurrentGroup.openIoStreamResult = TCompletionCode::CC_ERROR_GENERAL;

    uint32_t timerPeriodNs = 1;
    uint32_t oaBufferSize = 100;

    StreamCapture capture;
    capture.captureStderr();
    const ze_result_t result = metricGroup.openIoStream(timerPeriodNs, oaBufferSize);
    const std::string errorLog = capture.getCapturedStderr();

    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
    const std::string expectedMessage = "MDAPI OpenIoStream failed with status code: " + std::to_string(static_cast<int>(TCompletionCode::CC_ERROR_GENERAL));
    EXPECT_NE(errorLog.find(expectedMessage), std::string::npos);
}

TEST_F(MetricEnumerationTest, givenReportCountAndReportDataWhenReadIoStreamReturnsErrorThenMetrigGroupReadIoStreamReturnsError) {

    Mock<MetricsDiscovery::IConcurrentGroup_1_13> concurrentGroup;
    MockMetricSource mockSource{};
    MetricGroupImpTest metricGroup(mockSource);

    metricGroup.pReferenceConcurrentGroup = &concurrentGroup;
    concurrentGroup.readIoStreamResult = TCompletionCode::CC_ERROR_GENERAL;

    uint32_t reportCount = 1;
    uint8_t reportData = 0;

    EXPECT_EQ(metricGroup.readIoStream(reportCount, reportData), ZE_RESULT_ERROR_UNKNOWN);
}

TEST_F(MetricEnumerationTest, givenErrorLogsEnabledAndCloseIoStreamReturnsErrorWhenMetricGroupCloseIoStreamIsCalledThenErrorWithStatusCodeIsPrintedAndErrorUnknownIsReturned) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.PrintL0MetricLogs.set(METRICS_LOG_BITMASK::LOG_ERROR);

    Mock<MetricsDiscovery::IConcurrentGroup_1_13> concurrentGroup;
    MockMetricSource mockSource{};
    MetricGroupImpTest metricGroup(mockSource);

    metricGroup.pReferenceConcurrentGroup = &concurrentGroup;
    concurrentGroup.CloseIoStreamResult = TCompletionCode::CC_ERROR_GENERAL;

    StreamCapture capture;
    capture.captureStderr();
    const ze_result_t result = metricGroup.closeIoStream();
    const std::string errorLog = capture.getCapturedStderr();

    EXPECT_EQ(result, ZE_RESULT_ERROR_UNKNOWN);
    const std::string expectedMessage = "MDAPI CloseIoStream failed with status code: " + std::to_string(static_cast<int>(TCompletionCode::CC_ERROR_GENERAL));
    EXPECT_NE(errorLog.find(expectedMessage), std::string::npos);
}

TEST_F(MetricEnumerationTest, givenTTypedValueWhenCopyValueIsCalledReturnsFilledZetTypedValue) {

    MetricsDiscovery::TTypedValue_1_0 source = {};
    zet_typed_value_t destination = {};
    MockMetricSource mockSource{};
    MetricGroupImpTest metricGroup(mockSource);

    for (int vType = MetricsDiscovery::VALUE_TYPE_UINT32;
         vType < MetricsDiscovery::VALUE_TYPE_LAST; vType++) {
        source.ValueType = static_cast<MetricsDiscovery::TValueType>(vType);
        if (vType != MetricsDiscovery::VALUE_TYPE_BOOL) {
            source.ValueUInt64 = 0xFF;
        } else {
            source.ValueBool = true;
        }

        metricGroup.copyValue(const_cast<MetricsDiscovery::TTypedValue_1_0 &>(source), destination);
        switch (vType) {
        case MetricsDiscovery::VALUE_TYPE_UINT32:
            EXPECT_EQ(destination.type, ZET_VALUE_TYPE_UINT32);
            EXPECT_EQ(destination.value.ui32, source.ValueUInt32);
            break;

        case MetricsDiscovery::VALUE_TYPE_UINT64:
            EXPECT_EQ(destination.type, ZET_VALUE_TYPE_UINT64);
            EXPECT_EQ(destination.value.ui64, source.ValueUInt64);
            break;

        case MetricsDiscovery::VALUE_TYPE_FLOAT:
            EXPECT_EQ(destination.type, ZET_VALUE_TYPE_FLOAT32);
            EXPECT_EQ(destination.value.fp32, source.ValueFloat);
            break;

        case MetricsDiscovery::VALUE_TYPE_BOOL:
            EXPECT_EQ(destination.type, ZET_VALUE_TYPE_BOOL8);
            EXPECT_EQ(destination.value.b8, source.ValueBool);
            break;

        default:
            EXPECT_EQ(destination.type, ZET_VALUE_TYPE_UINT64);
            EXPECT_EQ(destination.value.ui64, static_cast<uint64_t>(0));
            break;
        }
    }
}

TEST_F(MetricEnumerationTest, GivenValidOASourceComputeMetricScopesAreEnumeratedOnce) {
    MetricDeviceContext &metricsDevContext = device->getMetricDeviceContext();
    EXPECT_EQ(ZE_RESULT_SUCCESS, metricsDevContext.enableMetricApi());

    metricsDevContext.setComputeMetricScopeInitialized();

    auto &metricSource = metricsDevContext.getMetricSource<OaMetricSourceImp>();
    EXPECT_EQ(metricSource.isAvailable(), true);

    uint32_t metricScopesCount = 0;
    metricsDevContext.metricScopesGet(context->toHandle(), &metricScopesCount, nullptr);
    EXPECT_EQ(metricScopesCount, 0u);
}

TEST_F(MetricEnumerationTest, givenMetricEnumerationWhenGetMetricSourceIsCalledThenOwningOaMetricSourceIsReturned) {
    auto &metricSource = device->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    EXPECT_EQ(&metricSource, &mockMetricEnumeration->getMetricSource());
}

using MetricEnumerationMultiDeviceTest = Test<MetricMultiDeviceFixture>;

TEST_F(MetricEnumerationMultiDeviceTest, givenRootDeviceWhenLoadDependenciesIsCalledThenOpenMetricsSubDeviceWillBeCalled) {

    // Use first root device.
    auto &metricSource = devices[0]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<IAdapterGroup_1_13> mockAdapterGroup;
    Mock<IAdapter_1_13> mockAdapter;
    Mock<IMetricsDevice_1_13> mockDevice;

    mockMetricEnumeration->globalMockApi->adapterGroup = reinterpret_cast<IAdapterGroupLatest *>(&mockAdapterGroup);
    mockMetricEnumeration->getMetricsAdapterResult = &mockAdapter;

    mockAdapter.openMetricsSubDeviceOutDevice = &mockDevice;
    mockAdapter.openMetricsDeviceOutDevice = &mockDevice;

    setupDefaultMocksForMetricDevice(mockDevice);

    // Use root device.
    devices[0]->getMetricDeviceContext().setSubDeviceIndex(0);
    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    EXPECT_EQ(metricSource.loadDependencies(), true);
    EXPECT_EQ(metricSource.isInitialized(), true);
    mockMetricEnumeration->isInitializedCallBase = true;
    EXPECT_EQ(mockMetricEnumeration->isInitialized(), true);
    EXPECT_EQ(mockMetricEnumeration->cleanupMetricsDiscovery(), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenSubDeviceWhenOpenMetricsDiscoveryIsCalledThenOpenMetricsSubDeviceWillBeCalled) {

    // Use sub device
    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());
    ASSERT_GE(subDeviceCount, 2u);
    Mock<IAdapterGroup_1_13> mockAdapterGroup;
    Mock<IAdapter_1_13> mockAdapter;
    Mock<IMetricsDevice_1_13> mockDevice;

    mockMetricEnumeration->globalMockApi->adapterGroup = reinterpret_cast<IAdapterGroupLatest *>(&mockAdapterGroup);

    mockMetricEnumerationSubDevices[1]->getMetricsAdapterResult = &mockAdapter;

    mockAdapter.openMetricsSubDeviceOutDevice = &mockDevice;

    setupDefaultMocksForMetricDevice(mockDevice);

    EXPECT_EQ(mockMetricEnumerationSubDevices[1]->openMetricsDiscovery(), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricEnumerationSubDevices[1]->cleanupMetricsDiscovery(), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenSubDeviceWhenOpenMetricsDiscoveryIsCalledAndReadingOABufferMaxSizeFailsThenZeroIsUsed) {

    // Use sub device
    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());
    ASSERT_GE(subDeviceCount, 2u);
    Mock<IAdapterGroup_1_13> mockAdapterGroup;
    Mock<IAdapter_1_13> mockAdapter;
    Mock<IMetricsDevice_1_13> mockDevice;
    mockMetricEnumeration->globalMockApi->adapterGroup = reinterpret_cast<IAdapterGroupLatest *>(&mockAdapterGroup);
    mockMetricEnumerationSubDevices[1]->getMetricsAdapterResult = &mockAdapter;

    mockAdapter.openMetricsSubDeviceOutDevice = &mockDevice;

    mockDevice.forceGetSymbolByNameFail = true;

    EXPECT_EQ(mockMetricEnumerationSubDevices[1]->openMetricsDiscovery(), ZE_RESULT_SUCCESS);
    EXPECT_EQ(mockMetricEnumerationSubDevices[1]->getMaxOaBufferSize(), 0u);
    EXPECT_EQ(mockMetricEnumerationSubDevices[1]->cleanupMetricsDiscovery(), ZE_RESULT_SUCCESS);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenRootDeviceWhenLoadDependenciesIsCalledThenOpenMetricsSubDeviceWillBeCalledWithoutSuccess) {

    // Use first root device.
    auto &metricSource = devices[0]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<IAdapterGroup_1_13> mockAdapterGroup;
    Mock<IAdapter_1_13> mockAdapter;
    Mock<IMetricsDevice_1_13> mockDevice;

    mockMetricEnumeration->globalMockApi->adapterGroup = reinterpret_cast<IAdapterGroupLatest *>(&mockAdapterGroup);
    mockMetricEnumeration->getMetricsAdapterResult = &mockAdapter;

    mockAdapter.openMetricsSubDeviceResult = TCompletionCode::CC_ERROR_GENERAL;

    // Use root device.
    devices[0]->getMetricDeviceContext().setSubDeviceIndex(0);
    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    EXPECT_EQ(metricSource.loadDependencies(), true);
    EXPECT_EQ(metricSource.isInitialized(), true);
    mockMetricEnumeration->isInitializedCallBase = true;
    EXPECT_EQ(mockMetricEnumeration->isInitialized(), false);
    EXPECT_EQ(0u, mockDevice.GetParamsCalled);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenRootDeviceWhenLoadDependenciesAndOpenAdapterOnRootDeviceFailsThenCLeanUpIsDone) {

    // Use first root device.
    auto &metricSource = devices[0]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();
    Mock<IAdapterGroup_1_13> mockAdapterGroup;
    Mock<IAdapter_1_13> mockAdapter;
    Mock<IMetricsDevice_1_13> mockDevice;

    mockMetricEnumeration->globalMockApi->adapterGroup = reinterpret_cast<IAdapterGroupLatest *>(&mockAdapterGroup);

    mockMetricEnumeration->getMetricsAdapterResult = &mockAdapter;

    mockAdapter.openMetricsSubDeviceOutDevice = &mockDevice;
    mockAdapter.openMetricsDeviceResult = TCompletionCode::CC_ERROR_GENERAL;

    setupDefaultMocksForMetricDevice(mockDevice);

    // Use root device.
    devices[0]->getMetricDeviceContext().setSubDeviceIndex(0);
    mockMetricsLibrary->initializationState = ZE_RESULT_SUCCESS;

    EXPECT_EQ(metricSource.loadDependencies(), true);
    EXPECT_EQ(mockMetricEnumeration->openMetricsDiscovery(), ZE_RESULT_ERROR_NOT_AVAILABLE);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenIncorrectMetricsDiscoveryInterfaceVersionWhenZetGetMetricGroupIsCalledThenReturnsFail) {

    metricsDeviceParams.Version.MajorNumber = 0;
    metricsDeviceParams.Version.MinorNumber = 1;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(metricGroupCount, 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenValidArgumentsWhenZetMetricGetPropertiesIsCalledThenReturnSuccess) {

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;
    zet_metric_properties_t metricProperties = {};

    // One api: metric group handle.
    zet_metric_group_handle_t metricGroupHandle = {};
    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};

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

    // Metric group properties.
    EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandle, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.domain, 0u);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);
    EXPECT_EQ(metricGroupProperties.metricCount, oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(strcmp(metricGroupProperties.description, oaConcurrentGroup.metricSetParams.ShortName), 0);
    EXPECT_EQ(strcmp(metricGroupProperties.name, oaConcurrentGroup.metricSetParams.SymbolName), 0);

    // Obtain metric.
    uint32_t metricCount = 0;
    zet_metric_handle_t metricHandle = {};
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, 1u);
    EXPECT_EQ(zetMetricGet(metricGroupHandle, &metricCount, &metricHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(metricHandle, nullptr);
    EXPECT_TRUE(static_cast<OaMetricImp *>(metricHandle)->isImmutable());
    EXPECT_TRUE(static_cast<OaMetricImp *>(metricHandle)->getMetricSource().isAvailable());

    // Obtain metric params.
    EXPECT_EQ(zetMetricGetProperties(metricHandle, &metricProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(strcmp(metricProperties.name, oaConcurrentGroup.metricParams.SymbolName), 0);
    EXPECT_EQ(strcmp(metricProperties.description, oaConcurrentGroup.metricParams.LongName), 0);
    EXPECT_EQ(metricProperties.metricType, ZET_METRIC_TYPE_RATIO);
    EXPECT_EQ(metricProperties.resultType, ZET_VALUE_TYPE_UINT64);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenRootDeviceIsEnumeratedAfterSubDeviceWhenZetMetricGetIsCalledThenMetricGroupCountIsSameForRootAndSubDevice) {

    auto &l0Device = *static_cast<Device *>(devices[0]);

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.MetricsCount = 1;
    oaConcurrentGroup.metricParams.ResultType = MetricsDiscovery::TMetricResultType::RESULT_UINT64;
    oaConcurrentGroup.metricParams.MetricType = MetricsDiscovery::TMetricType::METRIC_TYPE_RATIO;

    openMetricsAdapterDeviceAndSubDeviceNoCountVerify(0);

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    uint32_t subDeviceMetricGroupCount = 0;
    auto &subDevice = *static_cast<Device *>(l0Device.subDevices[0]);
    EXPECT_EQ(zetMetricGroupGet(subDevice.toHandle(), &subDeviceMetricGroupCount, nullptr), ZE_RESULT_SUCCESS);

    uint32_t rootDeviceMetricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &rootDeviceMetricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(rootDeviceMetricGroupCount, 1u);
    EXPECT_EQ(subDeviceMetricGroupCount, rootDeviceMetricGroupCount);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenCorrectRawDataHeaderWhenZetMetricGroupCalculateMetricValuesExpIsCalledTwiceThenReturnsSuccess) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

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
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 560;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[0] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, subDeviceCount);
    EXPECT_EQ(totalMetricCount, subDeviceCount * oaConcurrentGroup.metricSetParams.MetricsCount);

    // Copy calculated metrics.
    std::vector<uint32_t> metricCounts(dataCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCounts[0], oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(metricCounts[1], oaConcurrentGroup.metricSetParams.MetricsCount);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenInvalidDataCountAndTotalMetricCountWhenZetMetricGroupCalculateMetricValuesExpIsCalledThenReturnsCorrectDataCountAndTotalMetricCount) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 560;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[0] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;

    // Valid raw buffer. Invalid data count.
    uint32_t dataCount = 1000;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(subDeviceCount, dataCount);
    EXPECT_EQ(subDeviceCount * oaConcurrentGroup.metricSetParams.MetricsCount, totalMetricCount);

    // Valid raw buffer. Invalid total metric count.
    dataCount = 0;
    totalMetricCount = 1000;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(subDeviceCount, dataCount);
    EXPECT_EQ(subDeviceCount * oaConcurrentGroup.metricSetParams.MetricsCount, totalMetricCount);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenInvalidQueryReportSizeWhenZetMetricGroupCalculateMetricValuesExpIsCalledThenReturnsFail) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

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
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 560;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    const uint32_t subDeviceRawDataSize = 256;
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = subDeviceRawDataSize;
    pRawDataSizes[0] = subDeviceRawDataSize;
    pRawDataSizes[1] = subDeviceRawDataSize;

    // Valid raw buffer. Invalid query report size.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_SIZE);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenSubDeviceRawDataSizeNotMultipleOfReportSizeWhenZetMetricGroupCalculateMultipleMetricValuesExpIsCalledForCountThenErrorInvalidSizeIsReturnedAndCountsAreZero) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    openMetricsAdapter();
    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    zet_metric_group_handle_t metricGroupHandle = {};
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);

    const size_t rawResultsSize = 560;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataSizes[0] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[1] = oaConcurrentGroup.metricSetParams.QueryReportSize - 1;

    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_SIZE);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenErrorGeneralOnCalculateMetricsWhenZetMetricGroupCalculateMetricValuesExpIsCalledThenReturnsFail) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsResult = TCompletionCode::CC_ERROR_GENERAL;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 560;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[0] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, subDeviceCount);
    EXPECT_EQ(totalMetricCount, subDeviceCount * oaConcurrentGroup.metricSetParams.MetricsCount);

    // Copy calculated metrics. CalculateMetrics returns CC_ERROR_GENERAL for first sub device.
    std::vector<uint32_t> metricCounts(dataCount, totalMetricCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_ERROR_UNKNOWN);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
    EXPECT_EQ(metricCounts[0], 0u);
    EXPECT_EQ(metricCounts[1], 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenCorrectRawDataHeaderWhenZetMetricGroupCalculateMetricValuesIsCalledThenReturnsFail) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_OCL;
    oaConcurrentGroup.metricSetParams.QueryReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    const size_t rawResultsSize = 560;
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[0] = oaConcurrentGroup.metricSetParams.QueryReportSize;
    pRawDataSizes[1] = oaConcurrentGroup.metricSetParams.QueryReportSize;

    // Valid raw buffer for zetMetricGroupCalculateMultipleMetricValuesExp.
    uint32_t metricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.QueryReportSize, rawResultsSize);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &metricCount, nullptr), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(metricCount, 0u);

    metricCount = oaConcurrentGroup.metricSetParams.MetricsCount;
    std::vector<zet_typed_value_t> caculatedRawResults(metricCount);
    EXPECT_EQ(zetMetricGroupCalculateMetricValues(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &metricCount, caculatedRawResults.data()), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(metricCount, 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenCorrectRawDataHeaderWhenFirstSubDeviceHasNoReportsToCalculateThenZetMetricGroupCalculateMetricValuesExpReturnsPartialDataForSecondSubDeviceAndReturnsSuccess) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    uint32_t returnedMetricCount = 2;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    constexpr size_t rawResultsSize = 512; // metricsSetParams.RawReportSize * returnedMetricCount
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    // Sub device 0 has 0 reports to calculate.
    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = 0;
    pRawDataSizes[0] = 0;
    pRawDataSizes[1] = oaConcurrentGroup.metricSetParams.RawReportSize * returnedMetricCount;

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.RawReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, subDeviceCount);
    EXPECT_EQ(totalMetricCount, returnedMetricCount * oaConcurrentGroup.metricSetParams.MetricsCount);

    // Copy calculated metrics.
    std::vector<uint32_t> metricCounts(dataCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCounts[0], 0u);
    EXPECT_EQ(metricCounts[1], returnedMetricCount * oaConcurrentGroup.metricSetParams.MetricsCount);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenCorrectRawDataHeaderWhenSecondSubDeviceHasNoReportsToCalculateThenZetMetricGroupCalculateMetricValuesExpReturnsPartialDataForFirstSubDeviceAndReturnsSuccess) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    uint32_t returnedMetricCount = 2;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    constexpr size_t rawResultsSize = 512; // metricsSetParams.RawReportSize * returnedMetricCount
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    // Sub device 1 has 0 reports to calculate.
    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = oaConcurrentGroup.metricSetParams.RawReportSize * returnedMetricCount;
    pRawDataSizes[0] = oaConcurrentGroup.metricSetParams.RawReportSize * returnedMetricCount;
    pRawDataSizes[1] = 0;

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.RawReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(dataCount, subDeviceCount);
    EXPECT_EQ(totalMetricCount, returnedMetricCount * oaConcurrentGroup.metricSetParams.MetricsCount);

    // Copy calculated metrics.
    std::vector<uint32_t> metricCounts(dataCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCounts[0], returnedMetricCount * oaConcurrentGroup.metricSetParams.MetricsCount);
    EXPECT_EQ(metricCounts[1], 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenCorrectRawDataHeaderWhenBothSubDevicesHaveNoReportsToCalculateThenZetMetricGroupCalculateMetricValuesExpReturnsFail) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    constexpr size_t rawResultsSize = 512; // metricsSetParams.RawReportSize * returnedMetricCount
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    // Sub device 0 and 1 have 0 reports to calculate.
    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = 0;
    pRawDataSizes[0] = 0;
    pRawDataSizes[1] = 0;

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.RawReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenCorrectRawDataHeaderWhenBothSubDevicesHaveNoReportsToCalculateAndPassInvalidArgumentsThatOneSubDeviceHasDataToCalculateToZetMetricGroupCalculateMetricValuesExpOnSecondCallReturnsFail) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    constexpr size_t rawResultsSize = 512; // metricsSetParams.RawReportSize * returnedMetricCount
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    // Sub device 0 and 1 have 0 reports to calculate.
    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = 0;
    pRawDataSizes[0] = 0;
    pRawDataSizes[1] = 0;

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.RawReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);

    // Pass invalid dataCount and totalMetricCount params.
    dataCount = 1;
    totalMetricCount = oaConcurrentGroup.metricSetParams.MetricsCount;
    uint32_t metricCounts = 0;
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, &metricCounts, caculatedRawResults.data()), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
    EXPECT_EQ(metricCounts, 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenCorrectRawDataHeaderWhenBothSubDevicesHasNoReportsToCalculateAndPassInvalidArgumentsThatTwoSubDevicesHaveDataToCalculateToZetMetricGroupCalculateMetricValuesExpOnSecondCallReturnsFail) {

    auto &l0Device = *static_cast<Device *>(devices[0]);
    const uint32_t subDeviceCount = static_cast<uint32_t>(l0Device.subDevices.size());

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    // Raw results.
    constexpr size_t rawResultsSize = 512; // metricsSetParams.RawReportSize * returnedMetricCount
    uint8_t rawResults[rawResultsSize] = {};
    OaMetricGroupCalculateHeader *pRawHeader = reinterpret_cast<OaMetricGroupCalculateHeader *>(rawResults);

    pRawHeader->magic = OaMetricGroupCalculateHeader::magicValue;
    pRawHeader->dataCount = subDeviceCount;
    pRawHeader->rawDataOffsets = sizeof(OaMetricGroupCalculateHeader);
    pRawHeader->rawDataSizes = pRawHeader->rawDataOffsets + sizeof(uint32_t) * pRawHeader->dataCount;
    pRawHeader->rawDataOffset = pRawHeader->rawDataSizes + sizeof(uint32_t) * pRawHeader->dataCount;

    // Sub device 0 and 1 have 0 reports to calculate.
    uint32_t *pRawDataOffsets = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataOffsets);
    uint32_t *pRawDataSizes = reinterpret_cast<uint32_t *>(rawResults + pRawHeader->rawDataSizes);
    pRawDataOffsets[0] = 0;
    pRawDataOffsets[1] = 0;
    pRawDataSizes[0] = 0;
    pRawDataSizes[1] = 0;

    // Valid raw buffer.
    uint32_t dataCount = 0;
    uint32_t totalMetricCount = 0;
    EXPECT_NE(oaConcurrentGroup.metricSetParams.RawReportSize, rawResultsSize);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, nullptr, nullptr), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);

    // Pass invalid dataCount and totalMetricCount params.
    dataCount = 2;
    totalMetricCount = dataCount * oaConcurrentGroup.metricSetParams.MetricsCount;
    std::vector<uint32_t> metricCounts(dataCount);
    std::vector<zet_typed_value_t> caculatedRawResults(totalMetricCount);
    EXPECT_EQ(L0::zetMetricGroupCalculateMultipleMetricValuesExp(metricGroupHandle, ZET_METRIC_GROUP_CALCULATION_TYPE_METRIC_VALUES, rawResultsSize, rawResults, &dataCount, &totalMetricCount, metricCounts.data(), caculatedRawResults.data()), ZE_RESULT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(dataCount, 0u);
    EXPECT_EQ(totalMetricCount, 0u);
    EXPECT_EQ(metricCounts[0], 0u);
    EXPECT_EQ(metricCounts[1], 0u);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenOaMetricSourceWhenGetConcurrentMetricGroupsIsCalledThenCorrectConcurrentGroupsAreRetrieved) {
    auto &metricSource = devices[0]->getMetricDeviceContext().getMetricSource<OaMetricSourceImp>();

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    uint32_t returnedMetricCount = 2;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    std::vector<zet_metric_group_handle_t> metricGroupList{};
    metricGroupList.push_back(metricGroupHandle);

    uint32_t concurrentGroupCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, metricSource.getConcurrentMetricGroups(metricGroupList, &concurrentGroupCount, nullptr));
    EXPECT_EQ(concurrentGroupCount, 1u);

    std::vector<uint32_t> countPerConcurrentGroup(concurrentGroupCount);
    concurrentGroupCount += 1;
    EXPECT_EQ(ZE_RESULT_SUCCESS, metricSource.getConcurrentMetricGroups(metricGroupList, &concurrentGroupCount, countPerConcurrentGroup.data()));
    EXPECT_EQ(concurrentGroupCount, 1u);
}

TEST_F(MetricEnumerationTest, givenOaMetricGroupsWithRepeatedDomainsWhenGetConcurrentMetricGroupsIsCalledThenMetricGroupsWithDifferentDomainsAreGroupedTogether) {

    metricsDeviceParams.ConcurrentGroupsCount = 2;

    Mock<IConcurrentGroup_1_13> metricsConcurrentGroup0;
    Mock<IConcurrentGroup_1_13> metricsConcurrentGroup1;
    TConcurrentGroupParams_1_13 metricsConcurrentGroupParams0 = {};
    TConcurrentGroupParams_1_13 metricsConcurrentGroupParams1 = {};
    metricsConcurrentGroupParams0.MetricSetsCount = 3;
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
    metricsConcurrentGroup0.GetIoMeasurementInformationResult = &ioMeasurement;
    metricsConcurrentGroup1.GetIoMeasurementInformationResult = &ioMeasurement;

    Mock<IMetricSet_1_13> metricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 metricsSetParams = {};
    metricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    metricsDevice.getConcurrentGroupResults.push_back(&metricsConcurrentGroup0);
    metricsDevice.getConcurrentGroupResults.push_back(&metricsConcurrentGroup1);

    metricsConcurrentGroup0.GetParamsResult = &metricsConcurrentGroupParams0;
    metricsConcurrentGroup1.GetParamsResult = &metricsConcurrentGroupParams1;

    metricsConcurrentGroup0.getMetricSetResult = &metricsSet;
    metricsConcurrentGroup1.getMetricSetResult = &metricsSet;

    metricsSet.GetParamsResult = &metricsSetParams;

    uint32_t metricGroupCount = 4;
    std::vector<zet_metric_group_handle_t> metricGroupHandles(metricGroupCount);
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandles.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 4u);

    const auto domain0Group0 = metricGroupHandles[0];
    const auto domain0Group1 = metricGroupHandles[1];
    const auto domain0Group2 = metricGroupHandles[2];
    const auto domain1Group0 = metricGroupHandles[3];

    std::vector<zet_metric_group_handle_t> metricGroupList = {domain0Group0, domain0Group1, domain1Group0, domain0Group2};

    uint32_t concurrentGroupCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), nullptr, &concurrentGroupCount));
    EXPECT_EQ(concurrentGroupCount, 3u);

    std::vector<uint32_t> countPerConcurrentGroup(concurrentGroupCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), countPerConcurrentGroup.data(), &concurrentGroupCount));
    EXPECT_EQ(concurrentGroupCount, 3u);
    EXPECT_EQ(countPerConcurrentGroup[0], 2u);
    EXPECT_EQ(countPerConcurrentGroup[1], 1u);
    EXPECT_EQ(countPerConcurrentGroup[2], 1u);

    EXPECT_EQ(metricGroupList[0], domain0Group0);
    EXPECT_EQ(metricGroupList[1], domain1Group0);
    EXPECT_EQ(metricGroupList[2], domain0Group1);
    EXPECT_EQ(metricGroupList[3], domain0Group2);
}

TEST_F(MetricEnumerationTest, givenOaQueryMetricGroupAndOaOrOaMertStreamerMetricGroupsWhenGetConcurrentMetricGroupsIsCalledThenQueryMetricGroupIsNotGroupedWithThem) {

    metricsDeviceParams.ConcurrentGroupsCount = 3;

    Mock<IConcurrentGroup_1_13> oaConcurrentGroup;
    Mock<IConcurrentGroup_1_13> oaMertConcurrentGroup;
    Mock<IConcurrentGroup_1_13> oaM0ConcurrentGroup;
    TConcurrentGroupParams_1_13 oaConcurrentGroupParams = {};
    TConcurrentGroupParams_1_13 oaMertConcurrentGroupParams = {};
    TConcurrentGroupParams_1_13 oaM0ConcurrentGroupParams = {};
    oaConcurrentGroupParams.MetricSetsCount = 1;
    oaMertConcurrentGroupParams.MetricSetsCount = 1;
    oaM0ConcurrentGroupParams.MetricSetsCount = 1;
    oaConcurrentGroupParams.SymbolName = "OA";
    oaMertConcurrentGroupParams.SymbolName = "OAMERT";
    oaM0ConcurrentGroupParams.SymbolName = "OAM0";
    oaConcurrentGroupParams.IoMeasurementInformationCount = 1;
    oaMertConcurrentGroupParams.IoMeasurementInformationCount = 1;
    oaM0ConcurrentGroupParams.IoMeasurementInformationCount = 1;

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
    oaConcurrentGroup.GetIoMeasurementInformationResult = &ioMeasurement;
    oaMertConcurrentGroup.GetIoMeasurementInformationResult = &ioMeasurement;
    oaM0ConcurrentGroup.GetIoMeasurementInformationResult = &ioMeasurement;

    // OA metric set gives a time based and an event based metric group, OAM* metric sets only a time based one.
    Mock<IMetricSet_1_13> oaMetricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 oaMetricsSetParams = {};
    oaMetricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM | MetricsDiscovery::API_TYPE_OCL;
    oaMetricsSet.GetParamsResult = &oaMetricsSetParams;

    Mock<IMetricSet_1_13> oaMMetricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 oaMMetricsSetParams = {};
    oaMMetricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaMMetricsSet.GetParamsResult = &oaMMetricsSetParams;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    metricsDevice.getConcurrentGroupResults.push_back(&oaConcurrentGroup);
    metricsDevice.getConcurrentGroupResults.push_back(&oaMertConcurrentGroup);
    metricsDevice.getConcurrentGroupResults.push_back(&oaM0ConcurrentGroup);

    oaConcurrentGroup.GetParamsResult = &oaConcurrentGroupParams;
    oaMertConcurrentGroup.GetParamsResult = &oaMertConcurrentGroupParams;
    oaM0ConcurrentGroup.GetParamsResult = &oaM0ConcurrentGroupParams;

    oaConcurrentGroup.getMetricSetResult = &oaMetricsSet;
    oaMertConcurrentGroup.getMetricSetResult = &oaMMetricsSet;
    oaM0ConcurrentGroup.getMetricSetResult = &oaMMetricsSet;

    uint32_t metricGroupCount = 4;
    std::vector<zet_metric_group_handle_t> metricGroupHandles(metricGroupCount);
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandles.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 4u);

    const auto oaStreamerGroup = metricGroupHandles[0];
    const auto oaQueryGroup = metricGroupHandles[1];
    const auto oaMertStreamerGroup = metricGroupHandles[2];
    const auto oaM0StreamerGroup = metricGroupHandles[3];

    zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
    EXPECT_EQ(zetMetricGroupGetProperties(oaStreamerGroup, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_TIME_BASED);
    EXPECT_EQ(zetMetricGroupGetProperties(oaQueryGroup, &metricGroupProperties), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupProperties.samplingType, ZET_METRIC_GROUP_SAMPLING_TYPE_FLAG_EVENT_BASED);

    // Query metric group first: OA and OAMERT streamer metric groups go to another concurrent group, OAM0 one does not.
    {
        std::vector<zet_metric_group_handle_t> metricGroupList = {oaQueryGroup, oaMertStreamerGroup, oaM0StreamerGroup, oaStreamerGroup};

        uint32_t concurrentGroupCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), nullptr, &concurrentGroupCount));
        EXPECT_EQ(concurrentGroupCount, 2u);

        std::vector<uint32_t> countPerConcurrentGroup(concurrentGroupCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), countPerConcurrentGroup.data(), &concurrentGroupCount));
        EXPECT_EQ(concurrentGroupCount, 2u);
        EXPECT_EQ(countPerConcurrentGroup[0], 2u);
        EXPECT_EQ(countPerConcurrentGroup[1], 2u);

        EXPECT_EQ(metricGroupList[0], oaQueryGroup);
        EXPECT_EQ(metricGroupList[1], oaM0StreamerGroup);
        EXPECT_EQ(metricGroupList[2], oaMertStreamerGroup);
        EXPECT_EQ(metricGroupList[3], oaStreamerGroup);
    }

    // OAMERT streamer metric group first: query metric group goes to another concurrent group, OA streamer one does not.
    {
        std::vector<zet_metric_group_handle_t> metricGroupList = {oaMertStreamerGroup, oaQueryGroup, oaStreamerGroup};

        uint32_t concurrentGroupCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), nullptr, &concurrentGroupCount));
        EXPECT_EQ(concurrentGroupCount, 2u);

        std::vector<uint32_t> countPerConcurrentGroup(concurrentGroupCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(device->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), countPerConcurrentGroup.data(), &concurrentGroupCount));
        EXPECT_EQ(concurrentGroupCount, 2u);
        EXPECT_EQ(countPerConcurrentGroup[0], 2u);
        EXPECT_EQ(countPerConcurrentGroup[1], 1u);

        EXPECT_EQ(metricGroupList[0], oaMertStreamerGroup);
        EXPECT_EQ(metricGroupList[1], oaStreamerGroup);
        EXPECT_EQ(metricGroupList[2], oaQueryGroup);
    }
}

TEST_F(MetricEnumerationTest, givenMetricGroupsWithSameNameInOaAndOam0WhenParentPropertiesAreRequestedThenEachReturnsItsOwnParentGroup) {

    // OA metric set gives a time based and an event based metric group, OAM0 one with the same name only a time based one.
    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM | MetricsDiscovery::API_TYPE_OCL;

    MockOaConcurrentGroup oaM0ConcurrentGroup;
    oaM0ConcurrentGroup.concurrentGroupParams.SymbolName = "OAM0";
    oaM0ConcurrentGroup.concurrentGroupParams.Description = "OAM0 description";
    oaM0ConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);
    addConcurrentGroup(oaM0ConcurrentGroup);

    uint32_t metricGroupCount = 0;
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 3u);
    std::vector<zet_metric_group_handle_t> metricGroupHandles(metricGroupCount);
    EXPECT_EQ(zetMetricGroupGet(device->toHandle(), &metricGroupCount, metricGroupHandles.data()), ZE_RESULT_SUCCESS);

    const std::vector<std::pair<const char *, const char *>> expectedParents = {{"OA", "OA description"},
                                                                                {"OA", "OA description"},
                                                                                {"OAM0", "OAM0 description"}};
    std::vector<uint32_t> parentIds(metricGroupCount, UINT32_MAX);
    for (uint32_t i = 0; i < metricGroupCount; i++) {
        zet_intel_metric_group_parent_properties_exp_t parentProperties{};
        parentProperties.stype = ZET_INTEL_STRUCTURE_TYPE_METRIC_GROUP_PARENT_EXP_PROPERTIES;
        parentProperties.pNext = nullptr;
        parentProperties.id = UINT32_MAX;
        zet_metric_group_type_exp_t metricGroupType{};
        metricGroupType.stype = ZET_STRUCTURE_TYPE_METRIC_GROUP_TYPE_EXP;
        metricGroupType.pNext = &parentProperties;
        metricGroupType.type = ZET_METRIC_GROUP_TYPE_EXP_FLAG_FORCE_UINT32;
        zet_metric_group_properties_t metricGroupProperties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, &metricGroupType};

        EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandles[i], &metricGroupProperties), ZE_RESULT_SUCCESS);
        EXPECT_STREQ(metricGroupProperties.name, "Metric set name");
        EXPECT_NE(metricGroupType.type, ZET_METRIC_GROUP_TYPE_EXP_FLAG_FORCE_UINT32);
        EXPECT_STREQ(parentProperties.name, expectedParents[i].first);
        EXPECT_STREQ(parentProperties.description, expectedParents[i].second);
        parentIds[i] = parentProperties.id;
    }
    EXPECT_NE(parentIds[0], UINT32_MAX);
    EXPECT_EQ(parentIds[0], parentIds[1]);
    EXPECT_NE(parentIds[0], parentIds[2]);
    EXPECT_NE(parentIds[2], UINT32_MAX);
}

TEST_F(MetricEnumerationMultiDeviceTest, givenRootDeviceOaMetricGroupsFromDifferentDomainsWhenGetConcurrentMetricGroupsIsCalledThenMetricGroupsAreGroupedTogether) {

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
    metricsConcurrentGroup0.GetIoMeasurementInformationResult = &ioMeasurement;
    metricsConcurrentGroup1.GetIoMeasurementInformationResult = &ioMeasurement;

    Mock<IMetricSet_1_13> metricsSet;
    MetricsDiscovery::TMetricSetParams_1_11 metricsSetParams = {};
    metricsSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    metricsDevice.getConcurrentGroupResults.push_back(&metricsConcurrentGroup0);
    metricsDevice.getConcurrentGroupResults.push_back(&metricsConcurrentGroup1);

    metricsConcurrentGroup0.GetParamsResult = &metricsConcurrentGroupParams0;
    metricsConcurrentGroup1.GetParamsResult = &metricsConcurrentGroupParams1;

    metricsConcurrentGroup0.getMetricSetResult = &metricsSet;
    metricsConcurrentGroup1.getMetricSetResult = &metricsSet;

    metricsSet.GetParamsResult = &metricsSetParams;

    uint32_t metricGroupCount = 2;
    std::vector<zet_metric_group_handle_t> metricGroupHandles(metricGroupCount);
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, metricGroupHandles.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 2u);

    const auto domain0Group0 = metricGroupHandles[0];
    const auto domain1Group0 = metricGroupHandles[1];

    std::vector<zet_metric_group_handle_t> metricGroupList = {domain0Group0, domain1Group0};

    uint32_t concurrentGroupCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(devices[0]->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), nullptr, &concurrentGroupCount));
    EXPECT_EQ(concurrentGroupCount, 1u);

    std::vector<uint32_t> countPerConcurrentGroup(concurrentGroupCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetDeviceGetConcurrentMetricGroupsExp(devices[0]->toHandle(), static_cast<uint32_t>(metricGroupList.size()), metricGroupList.data(), countPerConcurrentGroup.data(), &concurrentGroupCount));
    EXPECT_EQ(concurrentGroupCount, 1u);
    EXPECT_EQ(countPerConcurrentGroup[0], 2u);

    EXPECT_EQ(metricGroupList[0], domain0Group0);
    EXPECT_EQ(metricGroupList[1], domain1Group0);
}

TEST_F(MetricEnumerationMultiDeviceTest, GivenOaMetricSourceWhenGetConcurrentMetricGroupsIsCalledWithSubDeviceMetricHandleAndRootDeviceMetricGroupsThenCorrectConcurrentGroupsThenCallFails) {
    auto &l0Device = *static_cast<Device *>(devices[0]);
    zet_device_handle_t metricSubDeviceDeviceHandle = l0Device.subDevices[0]->toHandle();

    MockOaConcurrentGroup oaConcurrentGroup;
    oaConcurrentGroup.metricSetParams.ApiMask = MetricsDiscovery::API_TYPE_IOSTREAM;
    oaConcurrentGroup.metricSetParams.RawReportSize = 256;
    oaConcurrentGroup.metricSetParams.MetricsCount = 11;

    zet_metric_group_handle_t metricGroupHandle = {};

    uint32_t returnedMetricCount = 2;

    openMetricsAdapter();

    setupDefaultMocksForMetricDevice(metricsDevice);

    addConcurrentGroup(oaConcurrentGroup);

    oaConcurrentGroup.metricSet.calculateMetricsOutReportCount = &returnedMetricCount;

    // Metric group handles.
    uint32_t metricGroupCount = 1;
    EXPECT_EQ(zetMetricGroupGet(devices[0]->toHandle(), &metricGroupCount, &metricGroupHandle), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricGroupCount, 1u);
    EXPECT_NE(metricGroupHandle, nullptr);

    std::vector<zet_metric_group_handle_t> metricGroupList{};
    metricGroupList.push_back(metricGroupHandle);

    uint32_t concurrentGroupCount = 0;
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zetDeviceGetConcurrentMetricGroupsExp(metricSubDeviceDeviceHandle, 1, metricGroupList.data(), nullptr, &concurrentGroupCount));
    EXPECT_EQ(concurrentGroupCount, 0u);
}

} // namespace ult
} // namespace L0
