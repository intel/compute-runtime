/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/event/event.h"
#include "level_zero/core/source/gfx_core_helpers/l0_gfx_core_helper.h"
#include "level_zero/tools/source/metrics/metric_ip_sampling_streamer.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/metric_ip_sampling_fixture.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_ip_sampling.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_ip_sampling_source.h"
#include "level_zero/tools/test/unit_tests/sources/metrics/mock_metric_source.h"

namespace L0 {
extern _ze_driver_handle_t *globalDriverHandle;

namespace ult {
using MetricIpSamplingStreamerTest = MetricIpSamplingMultiDevFixture;

HWTEST2_F(MetricIpSamplingStreamerTest, GivenAllInputsAreCorrectWhenStreamerOpenAndCloseAreCalledThenSuccessIsReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenAllInputsAreCorrectWhenStreamerOpenWithHwBufferSizeQueryIsCalledExpectedSizeIsReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;

        zet_intel_metric_hw_buffer_size_exp_desc_t hwBufferSizeDesc{};
        hwBufferSizeDesc.sizeInBytes = 128u;
        hwBufferSizeDesc.stype = ZET_INTEL_STRUCTURE_TYPE_METRIC_HW_BUFFER_SIZE_EXP_DESC;
        hwBufferSizeDesc.pNext = nullptr;

        streamerDesc.pNext = &hwBufferSizeDesc;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);

        const uint32_t reportSize = 64;
        Device *l0Device = static_cast<Device *>(device);
        size_t expectedSize = reportSize * UINT32_MAX;
        expectedSize *= (!l0Device->isSubdevice && l0Device->isImplicitScalingCapable()) ? l0Device->numSubDevices : 1u;
        EXPECT_EQ(hwBufferSizeDesc.sizeInBytes, expectedSize);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenEventHandleIsNullWhenStreamerOpenAndCloseAreCalledThenSuccessIsReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, nullptr, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenMetricGroupIsNotActivatedWhenStreamerOpenIsCalledThenErrorIsReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(
            zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle),
            ZE_RESULT_NOT_READY);
        EXPECT_EQ(streamerHandle, nullptr);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenStreamerIsAlreadyOpenWhenStreamerOpenIsCalledThenErrorIsReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle0 = {}, streamerHandle1 = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle0), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle0, nullptr);
        EXPECT_EQ(
            zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle1),
            ZE_RESULT_ERROR_HANDLE_OBJECT_IN_USE);
        EXPECT_EQ(streamerHandle1, nullptr);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle0), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenStartMeasurementFailsWhenStreamerOpenIsCalledThenErrorIsReturned, HasIPSamplingSupport) {

    for (std::size_t index = 0; index < testDevices.size(); index++) {

        auto device = testDevices[index];
        std::size_t subDeviceIndex = index;
        if (!device->getNEODevice()->isSubDevice()) {
            ASSERT_GE(testDevices.size(), 3u);
            subDeviceIndex = 2;
        }

        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;

        osInterfaceVector[subDeviceIndex]->startMeasurementReturn = ZE_RESULT_ERROR_UNSUPPORTED_FEATURE;
        EXPECT_EQ(
            zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle),
            osInterfaceVector[subDeviceIndex]->startMeasurementReturn);
        EXPECT_EQ(streamerHandle, nullptr);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenStopMeasurementFailsWhenStreamerCloseIsCalledThenErrorIsReturned, HasIPSamplingSupport) {

    for (std::size_t index = 0; index < testDevices.size(); index++) {
        auto device = testDevices[index];
        std::size_t subDeviceIndex = index;
        if (!device->getNEODevice()->isSubDevice()) {
            ASSERT_GE(testDevices.size(), 3u);
            subDeviceIndex = 2;
        }

        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;

        EXPECT_EQ(
            zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle),
            ZE_RESULT_SUCCESS);

        osInterfaceVector[subDeviceIndex]->stopMeasurementReturn = ZE_RESULT_ERROR_UNKNOWN;
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), osInterfaceVector[subDeviceIndex]->stopMeasurementReturn);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenAllInputsAreCorrectWhenReadDataIsCalledThenSuccessIsReturned, HasIPSamplingSupport) {

    for (std::size_t index = 0; index < testDevices.size(); index++) {

        auto device = testDevices[index];

        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);

        size_t rawSize = 0;
        EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 100, &rawSize, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_NE(rawSize, 0u);
        std::vector<uint8_t> rawData(rawSize);
        EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 50, &rawSize, rawData.data()), ZE_RESULT_SUCCESS);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenAllInputsAreCorrectWhenReadDataIsCalledWithMaxReportCountUint32MaxThenSuccessIsReturned, HasIPSamplingSupport) {

    for (std::size_t index = 0; index < testDevices.size(); index++) {

        auto device = testDevices[index];
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);

        size_t rawSize = 0;
        EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, UINT32_MAX, &rawSize, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_NE(rawSize, 0u);
        rawSize = 256;
        std::vector<uint8_t> rawData(rawSize);
        EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, UINT32_MAX, &rawSize, rawData.data()), ZE_RESULT_SUCCESS);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenReadDataFromKmdFailsWhenStreamerReadDataIsCalledThenErrorIsReturned, HasIPSamplingSupport) {

    for (std::size_t index = 0; index < testDevices.size(); index++) {

        auto device = testDevices[index];
        auto subDeviceIndex = index;

        if (!device->getNEODevice()->isSubDevice()) {
            ASSERT_GE(testDevices.size(), 2u);
            subDeviceIndex = 1;
        }
        osInterfaceVector[subDeviceIndex]->readDataReturn = ZE_RESULT_ERROR_UNKNOWN;

        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);

        size_t rawSize = 0;
        EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 100, &rawSize, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_NE(rawSize, 0u);
        std::vector<uint8_t> rawData(rawSize);
        EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 50, &rawSize, rawData.data()),
                  osInterfaceVector[subDeviceIndex]->readDataReturn);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenStreamerOpenIsSuccessfulWhenStreamerAppendMarkerIsCalledThenErrorIsReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {

        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);

        ze_result_t returnValue = ZE_RESULT_SUCCESS;
        std::unique_ptr<L0::CommandList> commandList(
            CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false));
        EXPECT_EQ(zetCommandListAppendMetricStreamerMarker(commandList->toHandle(), streamerHandle, 0),
                  ZE_RESULT_ERROR_UNSUPPORTED_FEATURE);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenStreamerIsOpenAndDataIsAvailableToReadWhenEventQueryStatusIsCalledThenEventIsSignalled, HasIPSamplingSupport) {

    for (std::size_t index = 0; index < testDevices.size(); index++) {

        auto device = testDevices[index];

        if (!device->getNEODevice()->isSubDevice()) {
            ASSERT_GE(testDevices.size(), 2u);
            osInterfaceVector[1]->isNReportsAvailableReturn = true;
        } else {
            osInterfaceVector[index]->isNReportsAvailableReturn = true;
        }
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        ze_event_pool_handle_t eventPoolHandle = {};
        ze_event_pool_desc_t eventPoolDesc = {};
        eventPoolDesc.count = 1;
        eventPoolDesc.flags = 0;
        eventPoolDesc.stype = ZE_STRUCTURE_TYPE_EVENT_POOL_DESC;

        ze_device_handle_t hDevice = device->toHandle();

        EXPECT_EQ(zeEventPoolCreate(context->toHandle(), &eventPoolDesc, 1, &hDevice, &eventPoolHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(eventPoolHandle, nullptr);

        ze_event_desc_t eventDesc = {};
        eventDesc.index = 0;
        eventDesc.stype = ZE_STRUCTURE_TYPE_EVENT_DESC;
        eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
        eventDesc.signal = ZE_EVENT_SCOPE_FLAG_DEVICE;
        EXPECT_EQ(zeEventCreate(eventPoolHandle, &eventDesc, &eventHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(eventHandle, nullptr);

        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);
        EXPECT_EQ(ZE_RESULT_SUCCESS, zeEventQueryStatus(eventHandle));
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);

        EXPECT_EQ(zeEventDestroy(eventHandle), ZE_RESULT_SUCCESS);
        EXPECT_EQ(zeEventPoolDestroy(eventPoolHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenCounterBasedNotificationEventWhenStreamerOpenIsCalledThenInvalidSynchronizationObjectIsReturned, HasIPSamplingSupport) {

    for (auto device : testDevices) {
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;

        ze_event_pool_counter_based_exp_desc_t counterBasedExtension = {ZE_STRUCTURE_TYPE_COUNTER_BASED_EVENT_POOL_EXP_DESC};
        counterBasedExtension.flags = ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE;
        ze_event_pool_handle_t eventPoolHandle = {};
        ze_event_pool_desc_t eventPoolDesc = {};
        eventPoolDesc.stype = ZE_STRUCTURE_TYPE_EVENT_POOL_DESC;
        eventPoolDesc.pNext = &counterBasedExtension;
        eventPoolDesc.count = 1;
        eventPoolDesc.flags = ZE_EVENT_POOL_FLAG_HOST_VISIBLE;

        ze_device_handle_t hDevice = device->toHandle();

        EXPECT_EQ(zeEventPoolCreate(context->toHandle(), &eventPoolDesc, 1, &hDevice, &eventPoolHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(eventPoolHandle, nullptr);

        ze_event_desc_t eventDesc = {};
        eventDesc.index = 0;
        eventDesc.stype = ZE_STRUCTURE_TYPE_EVENT_DESC;
        eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
        eventDesc.signal = ZE_EVENT_SCOPE_FLAG_DEVICE;
        EXPECT_EQ(zeEventCreate(eventPoolHandle, &eventDesc, &eventHandle), ZE_RESULT_SUCCESS);
        ASSERT_NE(eventHandle, nullptr);
        EXPECT_TRUE(Event::fromHandle(eventHandle)->isCounterBasedExplicitlyEnabled());

        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_ERROR_INVALID_SYNCHRONIZATION_OBJECT);
        EXPECT_EQ(streamerHandle, nullptr);
        if (streamerHandle != nullptr) {
            zetMetricStreamerClose(streamerHandle);
        }

        EXPECT_EQ(zeEventDestroy(eventHandle), ZE_RESULT_SUCCESS);
        EXPECT_EQ(zeEventPoolDestroy(eventPoolHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenRegularNotificationEventImplicitlyConvertedToCounterBasedWhenStreamerOpenIsCalledThenSuccessIsReturned, HasIPSamplingSupport) {

    for (auto device : testDevices) {
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;
        ze_event_pool_handle_t eventPoolHandle = {};
        ze_event_pool_desc_t eventPoolDesc = {};
        eventPoolDesc.count = 1;
        eventPoolDesc.flags = 0;
        eventPoolDesc.stype = ZE_STRUCTURE_TYPE_EVENT_POOL_DESC;

        ze_device_handle_t hDevice = device->toHandle();

        EXPECT_EQ(zeEventPoolCreate(context->toHandle(), &eventPoolDesc, 1, &hDevice, &eventPoolHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(eventPoolHandle, nullptr);

        ze_event_desc_t eventDesc = {};
        eventDesc.index = 0;
        eventDesc.stype = ZE_STRUCTURE_TYPE_EVENT_DESC;
        eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
        eventDesc.signal = ZE_EVENT_SCOPE_FLAG_DEVICE;
        EXPECT_EQ(zeEventCreate(eventPoolHandle, &eventDesc, &eventHandle), ZE_RESULT_SUCCESS);
        ASSERT_NE(eventHandle, nullptr);

        // Same conversion as an in-order immediate command list applies to a regular signal event.
        auto event = Event::fromHandle(eventHandle);
        event->enableCounterBasedMode(false, ZE_EVENT_POOL_COUNTER_BASED_EXP_FLAG_IMMEDIATE);
        EXPECT_TRUE(event->isCounterBased());
        EXPECT_FALSE(event->isCounterBasedExplicitlyEnabled());

        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);

        EXPECT_EQ(zeEventDestroy(eventHandle), ZE_RESULT_SUCCESS);
        EXPECT_EQ(zeEventPoolDestroy(eventPoolHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenStreamerIsOpenAndDataIsNotAvailableToReadWhenEventQueryStatusIsCalledThenEventIsNotSignalled, HasIPSamplingSupport) {

    for (std::size_t index = 0; index < testDevices.size(); index++) {

        auto device = testDevices[index];
        osInterfaceVector[index]->isNReportsAvailableReturn = false;

        if (!device->getNEODevice()->isSubDevice()) {
            ASSERT_GE(testDevices.size(), 3u);
            osInterfaceVector[1]->isNReportsAvailableReturn = false;
            osInterfaceVector[2]->isNReportsAvailableReturn = false;
        } else {
            osInterfaceVector[index]->isNReportsAvailableReturn = false;
        }
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
        EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

        ze_event_handle_t eventHandle = {};
        zet_metric_streamer_handle_t streamerHandle = {};
        zet_metric_streamer_desc_t streamerDesc = {};
        streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
        streamerDesc.notifyEveryNReports = 32768;
        streamerDesc.samplingPeriod = 1000;

        ze_event_pool_handle_t eventPoolHandle = {};
        ze_event_pool_desc_t eventPoolDesc = {};
        eventPoolDesc.count = 1;
        eventPoolDesc.flags = 0;
        eventPoolDesc.stype = ZE_STRUCTURE_TYPE_EVENT_POOL_DESC;

        ze_device_handle_t hDevice = device->toHandle();

        EXPECT_EQ(zeEventPoolCreate(context->toHandle(), &eventPoolDesc, 1, &hDevice, &eventPoolHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(eventPoolHandle, nullptr);

        ze_event_desc_t eventDesc = {};
        eventDesc.index = 0;
        eventDesc.stype = ZE_STRUCTURE_TYPE_EVENT_DESC;
        eventDesc.wait = ZE_EVENT_SCOPE_FLAG_HOST;
        eventDesc.signal = ZE_EVENT_SCOPE_FLAG_DEVICE;
        EXPECT_EQ(zeEventCreate(eventPoolHandle, &eventDesc, &eventHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(eventHandle, nullptr);

        EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
        EXPECT_NE(streamerHandle, nullptr);
        EXPECT_NE(ZE_RESULT_SUCCESS, zeEventQueryStatus(eventHandle));
        EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);

        EXPECT_EQ(zeEventDestroy(eventHandle), ZE_RESULT_SUCCESS);
        EXPECT_EQ(zeEventPoolDestroy(eventPoolHandle), ZE_RESULT_SUCCESS);
    }
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenAllInputsAreCorrectWhenReadDataIsCalledOnRootDeviceThenCorrectDataIsReturned, HasIPSamplingSupport) {

    auto device = testDevices[0];

    ASSERT_FALSE(device->getNEODevice()->isSubDevice());
    ASSERT_GE(testDevices.size(), 3u);

    zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    ze_event_handle_t eventHandle = {};
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};
    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Setup data for both subdevices
    osInterfaceVector[1]->isfillDataEnabled = true;
    osInterfaceVector[1]->fillData = 2;
    osInterfaceVector[1]->fillDataSize = 64 * 20;

    osInterfaceVector[2]->isfillDataEnabled = true;
    osInterfaceVector[2]->fillData = 4;
    osInterfaceVector[2]->fillDataSize = 64 * 30;

    size_t rawSize = 0;
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 100, &rawSize, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_NE(rawSize, 0u);
    std::vector<uint8_t> rawData = {};
    rawData.resize(rawSize);
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 75, &rawSize, rawData.data()), ZE_RESULT_SUCCESS);
    EXPECT_EQ(rawSize, osInterfaceVector[1]->fillDataSize + osInterfaceVector[2]->fillDataSize + sizeof(IpSamplingMultiDevDataHeader) * 2u);
    auto header = reinterpret_cast<IpSamplingMultiDevDataHeader *>(rawData.data());
    EXPECT_EQ(header->magic, IpSamplingMultiDevDataHeader::magicValue);
    EXPECT_EQ(header->rawDataSize, osInterfaceVector[1]->fillDataSize);
    EXPECT_EQ(header->setIndex, 0u);

    const auto subDeviceDataOffset = sizeof(IpSamplingMultiDevDataHeader) + osInterfaceVector[1]->fillDataSize;
    header = reinterpret_cast<IpSamplingMultiDevDataHeader *>(rawData.data() + subDeviceDataOffset);
    EXPECT_EQ(header->magic, IpSamplingMultiDevDataHeader::magicValue);
    EXPECT_EQ(header->rawDataSize, osInterfaceVector[2]->fillDataSize);
    EXPECT_EQ(header->setIndex, 1u);

    const auto rawDataStartOffset = sizeof(IpSamplingMultiDevDataHeader);
    EXPECT_EQ(rawData[rawDataStartOffset], 2u);
    EXPECT_EQ(rawData[rawDataStartOffset + osInterfaceVector[1]->fillDataSize - 1], 2u);
    EXPECT_EQ(rawData[subDeviceDataOffset + rawDataStartOffset], 4u);
    EXPECT_EQ(rawData[subDeviceDataOffset + rawDataStartOffset + osInterfaceVector[2]->fillDataSize - 1], 4u);
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenSubDeviceMetricHandleWhenCallingZetContextActivateMetricGroupsWithRootDeviceMetricGroupsThenCallFails, HasIPSamplingSupport) {

    auto device = testDevices[0];

    ASSERT_FALSE(device->getNEODevice()->isSubDevice());
    ASSERT_GE(testDevices.size(), 3u);

    auto subDevice = testDevices[1];
    ASSERT_TRUE(subDevice->getNEODevice()->isSubDevice());

    zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), subDevice, 1, &metricGroupHandle), ZE_RESULT_ERROR_INVALID_ARGUMENT);
}

HWTEST2_F(MetricIpSamplingStreamerTest, GivenNotEnoughMemoryWhileReadingWhenReadDataIsCalledOnRootDeviceThenCorrectDataIsReturned, HasIPSamplingSupport) {

    auto device = testDevices[0];
    ASSERT_FALSE(device->getNEODevice()->isSubDevice());
    ASSERT_GE(testDevices.size(), 3u);

    zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
    EXPECT_EQ(zetContextActivateMetricGroups(context->toHandle(), device, 1, &metricGroupHandle), ZE_RESULT_SUCCESS);

    ze_event_handle_t eventHandle = {};
    zet_metric_streamer_handle_t streamerHandle = {};
    zet_metric_streamer_desc_t streamerDesc = {};
    streamerDesc.stype = ZET_STRUCTURE_TYPE_METRIC_STREAMER_DESC;
    streamerDesc.notifyEveryNReports = 32768;
    streamerDesc.samplingPeriod = 1000;
    EXPECT_EQ(zetMetricStreamerOpen(context->toHandle(), device, metricGroupHandle, &streamerDesc, eventHandle, &streamerHandle), ZE_RESULT_SUCCESS);
    EXPECT_NE(streamerHandle, nullptr);

    // Setup data for both subdevices
    osInterfaceVector[1]->isfillDataEnabled = true;
    osInterfaceVector[1]->fillData = 2;
    osInterfaceVector[1]->fillDataSize = osInterfaceVector[1]->getUnitReportSize() * 20;

    osInterfaceVector[2]->isfillDataEnabled = true;
    osInterfaceVector[2]->fillData = 4;
    osInterfaceVector[2]->fillDataSize = osInterfaceVector[2]->getUnitReportSize() * 30;

    size_t rawSize = 0;
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 100, &rawSize, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_NE(rawSize, 0u);

    std::vector<uint8_t> rawData = {};
    // Setup memory for only the first sub-device's read to succeed
    rawSize = osInterfaceVector[1]->fillDataSize;
    rawData.resize(rawSize);
    EXPECT_EQ(zetMetricStreamerReadData(streamerHandle, 75, &rawSize, rawData.data()), ZE_RESULT_SUCCESS);
    // Expect less than the fillDataSize, since Header size needs to be accounted for
    EXPECT_LT(rawSize, osInterfaceVector[1]->fillDataSize);
    const auto rawDataStartOffset = sizeof(IpSamplingMultiDevDataHeader);
    EXPECT_EQ(rawData[rawDataStartOffset + 0], 2u);
    const auto maxReportCount = (osInterfaceVector[1]->fillDataSize -
                                 sizeof(IpSamplingMultiDevDataHeader) * 2) /
                                osInterfaceVector[1]->getUnitReportSize();
    const auto firstSubDevicelastUpdatedByteOffset = sizeof(IpSamplingMultiDevDataHeader) + maxReportCount * osInterfaceVector[1]->getUnitReportSize();
    EXPECT_EQ(rawData[firstSubDevicelastUpdatedByteOffset - 1], 2u);
    EXPECT_NE(rawData[firstSubDevicelastUpdatedByteOffset], 2u);
    EXPECT_EQ(zetMetricStreamerClose(streamerHandle), ZE_RESULT_SUCCESS);
}

HWTEST2_F(MetricIpSamplingStreamerTest, whenGetConcurrentMetricGroupsIsCalledThenCorrectConcurrentGroupsAreRetrieved, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        auto &metricSource = device->getMetricDeviceContext().getMetricSource<IpSamplingMetricSourceImp>();
        zet_metric_group_handle_t metricGroupHandle = MetricIpSamplingMultiDevFixture::getMetricGroupForDevice(device);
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
}

using MetricIpSamplingMultiDevCalcOpTest = MetricIpSamplingCalculateOperationFixture;

HWTEST2_PRODUCT_F(MetricIpSamplingMultiDevCalcOpTest, GivenMetricWhenGettingSupportedMetricScopesThenExpectedCountAndHandlesAreReturned, HasIPSamplingSupport) {

    for (auto device : testDevices) { // Test all sub-devices since metric scopes are expected to be different
        uint32_t expectedScopesCount = 1u;
        ze_device_properties_t props = {};
        device->getProperties(&props);
        if (!(props.flags & ZE_DEVICE_PROPERTY_FLAG_SUBDEVICE)) {
            ipSamplingTestProductHelper->getExpectedRootDeviceMetricScopeCount(productFamily, expectedScopesCount);
        }

        uint32_t metricCount = 0;
        EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[device], &metricCount, nullptr), ZE_RESULT_SUCCESS);
        std::vector<zet_metric_handle_t> hMetrics(metricCount);
        EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[device], &metricCount, hMetrics.data()), ZE_RESULT_SUCCESS);

        for (auto &metric : hMetrics) {
            uint32_t metricScopesCount = 0;
            EXPECT_EQ(zetIntelMetricSupportedScopesGetExp(metric, &metricScopesCount, nullptr), ZE_RESULT_SUCCESS);
            EXPECT_EQ(metricScopesCount, expectedScopesCount);
            std::vector<zet_intel_metric_scope_exp_handle_t> metricScopesHandle(metricScopesCount);
            EXPECT_EQ(zetIntelMetricSupportedScopesGetExp(metric, &metricScopesCount, metricScopesHandle.data()), ZE_RESULT_SUCCESS);
            EXPECT_EQ(metricScopesCount, expectedScopesCount);

            for (uint32_t i = 0; i < metricScopesCount; i++) {
                zet_intel_metric_scope_properties_exp_t scopeProperties{};
                scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
                scopeProperties.pNext = nullptr;
                EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricScopeGetPropertiesExp(metricScopesHandle[i],
                                                                                 &scopeProperties));
                if ((props.flags & ZE_DEVICE_PROPERTY_FLAG_SUBDEVICE)) {
                    EXPECT_EQ(scopeProperties.iD, 0u);
                    std::string scopeName = std::string(computeScopeNamePrefix) + std::to_string(props.subdeviceId);
                    EXPECT_STREQ(scopeProperties.name, scopeName.c_str());
                    std::string scopeDesc = std::string(computeScopeDescriptionPrefix) + std::to_string(props.subdeviceId);
                    EXPECT_STREQ(scopeProperties.description, scopeDesc.c_str());
                } else {
                    std::vector<zet_intel_metric_scope_properties_exp_t> rooDevMetricsScopesExpectedProperties{};
                    ipSamplingTestProductHelper->getExpectedRootDeviceMetricScopeProperties(productFamily, rooDevMetricsScopesExpectedProperties);
                    EXPECT_EQ(scopeProperties.iD, rooDevMetricsScopesExpectedProperties[i].iD);
                    EXPECT_STREQ(scopeProperties.name, rooDevMetricsScopesExpectedProperties[i].name);
                    EXPECT_STREQ(scopeProperties.description, rooDevMetricsScopesExpectedProperties[i].description);
                }
            }
        }
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenMetricGroupThenCreateAndDestroyCalcOpIsSuccessful, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                                 device->toHandle(), &calcDescPerDevice[device],
                                                                                 &hCalculationOperation));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));

        uint32_t metricCount = 0;
        EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[device], &metricCount, nullptr), ZE_RESULT_SUCCESS);
        zet_metric_handle_t phMetric{};
        metricCount = 1;
        EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[device], &metricCount, &phMetric), ZE_RESULT_SUCCESS);
        calcDescPerDevice[device].metricGroupCount = 0;
        calcDescPerDevice[device].phMetricGroups = nullptr;
        calcDescPerDevice[device].metricCount = 1;
        calcDescPerDevice[device].phMetrics = &phMetric;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                                 device->toHandle(), &calcDescPerDevice[device],
                                                                                 &hCalculationOperation));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenMetricGroupGetFailsWhenCreatingCalcOpThenErrorIsReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {

        ze_device_properties_t props = {};
        device->getProperties(&props);

        auto mockMetricSource = std::make_unique<MockMetricIpSamplingSource>(device->getMetricDeviceContext());

        zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation = nullptr;

        calcDescPerDevice[device].metricGroupCount = 1;
        calcDescPerDevice[device].phMetricGroups = nullptr;
        calcDescPerDevice[device].metricCount = 0;
        calcDescPerDevice[device].phMetrics = nullptr;

        bool isMultiDevice = !(props.flags & ZE_DEVICE_PROPERTY_FLAG_SUBDEVICE);
        ze_result_t result = IpSamplingMetricCalcOpImp::create(isMultiDevice, *mockMetricSource, &calcDescPerDevice[device], &hCalculationOperation);

        EXPECT_EQ(ZE_RESULT_ERROR_UNSUPPORTED_FEATURE, result);
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenMetricGroupCreatingCalcOpItIgnoresTimeFilters, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        calcDescPerDevice[device].timeAggregationWindow = 1000;
        calcDescPerDevice[device].timeWindowsCount = 1;

        zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation;
        EXPECT_EQ(ZE_INTEL_RESULT_WARNING_TIME_PARAMS_IGNORED_EXP,
                  zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                              device->toHandle(), &calcDescPerDevice[device],
                                                              &hCalculationOperation));
        EXPECT_EQ(calcDescPerDevice[device].timeWindowsCount, 0u);
        EXPECT_EQ(calcDescPerDevice[device].timeAggregationWindow, 0u);
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));

        calcDescPerDevice[device].timeWindowsCount = 1;
        EXPECT_EQ(ZE_INTEL_RESULT_WARNING_TIME_PARAMS_IGNORED_EXP,
                  zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                              device->toHandle(), &calcDescPerDevice[device],
                                                              &hCalculationOperation));
        EXPECT_EQ(calcDescPerDevice[device].timeWindowsCount, 0u);
        EXPECT_EQ(calcDescPerDevice[device].timeAggregationWindow, 0u);
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));

        calcDescPerDevice[device].timeAggregationWindow = 100;
        EXPECT_EQ(ZE_INTEL_RESULT_WARNING_TIME_PARAMS_IGNORED_EXP,
                  zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                              device->toHandle(), &calcDescPerDevice[device],
                                                              &hCalculationOperation));
        EXPECT_EQ(calcDescPerDevice[device].timeWindowsCount, 0u);
        EXPECT_EQ(calcDescPerDevice[device].timeAggregationWindow, 0u);
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));
    }
}

HWTEST2_PRODUCT_F(MetricIpSamplingMultiDevCalcOpTest, GivenSuccessfulCalcOpCreationExpectValidResultsReportFormat, HasIPSamplingSupport) {

    for (auto device : testDevices) { // Test all sub-devices since metric scopes are expected to be different
        uint32_t expectedMetricsInGroup = 0;
        // Sub-device report includes each metric from the metric group.
        ipSamplingTestProductHelper->getExpectedMetricCount(productFamily, expectedMetricsInGroup);

        uint32_t expectedScopesCount = 0;
        ipSamplingTestProductHelper->getExpectedRootDeviceMetricScopeCount(productFamily, expectedScopesCount);
        std::vector<zet_intel_metric_scope_properties_exp_t> rooDevMetricsScopesExpectedProperties{};

        uint32_t expectedMetricsInReportCount = expectedMetricsInGroup;
        ze_device_properties_t props = {};
        device->getProperties(&props);
        if (!(props.flags & ZE_DEVICE_PROPERTY_FLAG_SUBDEVICE)) {
            // Root device report will include one entry per metric for each scope
            expectedMetricsInReportCount = expectedMetricsInGroup * expectedScopesCount;
            ipSamplingTestProductHelper->getExpectedRootDeviceMetricScopeProperties(productFamily, rooDevMetricsScopesExpectedProperties);
        }

        zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                                 device->toHandle(), &calcDescPerDevice[device],
                                                                                 &hCalculationOperation));
        EXPECT_EQ(calcDescPerDevice[device].timeWindowsCount, 0u);
        EXPECT_EQ(calcDescPerDevice[device].timeAggregationWindow, 0u);
        uint32_t metricsInReportCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &metricsInReportCount, nullptr, nullptr));
        EXPECT_EQ(metricsInReportCount, expectedMetricsInReportCount);

        std::vector<zet_metric_handle_t> metricsInReport(metricsInReportCount);
        std::vector<zet_intel_metric_scope_exp_handle_t> metricScopesInReport(metricsInReportCount);
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation,
                                                                                          &metricsInReportCount,
                                                                                          metricsInReport.data(),
                                                                                          metricScopesInReport.data()));
        EXPECT_EQ(metricsInReportCount, expectedMetricsInReportCount);
        std::vector<IpSamplingTestProductHelper::MetricProperties> expectedMetricsProperties = {};
        ipSamplingTestProductHelper->getExpectedMetricsProperties(productFamily, expectedMetricsProperties);

        zet_metric_properties_t metricProperties = {};
        metricProperties.stype = ZET_STRUCTURE_TYPE_METRIC_PROPERTIES;
        metricProperties.pNext = nullptr;

        for (uint32_t i = 0; i < metricsInReportCount; i++) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, zetMetricGetProperties(metricsInReport[i], &metricProperties));
            EXPECT_STREQ(metricProperties.name, expectedMetricsProperties[i % expectedMetricsProperties.size()].name);

            zet_intel_metric_scope_properties_exp_t scopeProperties{};
            scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
            scopeProperties.pNext = nullptr;
            EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricScopeGetPropertiesExp(metricScopesInReport[i],
                                                                             &scopeProperties));
            if ((props.flags & ZE_DEVICE_PROPERTY_FLAG_SUBDEVICE)) {
                EXPECT_EQ(scopeProperties.iD, 0u);
                std::string scopeName = std::string(computeScopeNamePrefix) + std::to_string(props.subdeviceId);
                EXPECT_STREQ(scopeProperties.name, scopeName.c_str());
                std::string scopeDesc = std::string(computeScopeDescriptionPrefix) + std::to_string(props.subdeviceId);
                EXPECT_STREQ(scopeProperties.description, scopeDesc.c_str());
            } else {
                EXPECT_EQ(scopeProperties.iD, rooDevMetricsScopesExpectedProperties[i / static_cast<uint32_t>(expectedMetricsProperties.size())].iD);
                EXPECT_STREQ(scopeProperties.name, rooDevMetricsScopesExpectedProperties[i / static_cast<uint32_t>(expectedMetricsProperties.size())].name);
                EXPECT_STREQ(scopeProperties.description, rooDevMetricsScopesExpectedProperties[i / static_cast<uint32_t>(expectedMetricsProperties.size())].description);
            }
        }

        // Can't filter metrics in report
        metricsInReportCount = 1;
        EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation,
                                                                                                         &metricsInReportCount,
                                                                                                         metricsInReport.data(),
                                                                                                         metricScopesInReport.data()));

        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenRootDeviceCalcOpCalculationDoesNotAcceptSubDeviceData, HasIPSamplingSupport) {

    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                             rootDevice->toHandle(), &calcDescPerDevice[rootDevice],
                                                                             &hCalculationOperation));
    EXPECT_EQ(calcDescPerDevice[rootDevice].timeWindowsCount, 0u);
    EXPECT_EQ(calcDescPerDevice[rootDevice].timeAggregationWindow, 0u);
    uint32_t metricsInReportCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &metricsInReportCount, nullptr, nullptr));
    std::vector<zet_intel_metric_result_exp_t> metricResults(metricsInReportCount);

    uint32_t totalMetricReportCount = 1;
    bool lastCall = true;
    size_t usedSize = 0;
    // root device cal op does not accept sub device data
    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, zetIntelMetricCalculateValuesExp(rawReports.size(), reinterpret_cast<uint8_t *>(rawReports.data()),
                                                                                 hCalculationOperation,
                                                                                 lastCall, &usedSize,
                                                                                 &totalMetricReportCount, metricResults.data()));
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenAllIpSamplingMetricsInCalcOpCanGetExcludedMetricsAreZero, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                                 device->toHandle(), &calcDescPerDevice[device],
                                                                                 &hCalculationOperation));

        uint32_t excludedMetricsCount = 0;
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationGetExcludedMetricsExp(hCalculationOperation, &excludedMetricsCount, nullptr));
        EXPECT_EQ(excludedMetricsCount, 0u);

        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenMetricGroupThenConfirmTimeCalculationFilterIsNotSupported, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        zet_intel_metric_group_calculation_properties_exp_t metricGroupCalcProps{};
        metricGroupCalcProps.stype = ZET_INTEL_STRUCTURE_TYPE_METRIC_GROUP_CALCULATION_EXP_PROPERTIES;
        metricGroupCalcProps.pNext = nullptr;
        metricGroupCalcProps.isTimeFilterSupported = true;

        zet_metric_group_properties_t properties = {ZET_STRUCTURE_TYPE_METRIC_GROUP_PROPERTIES, nullptr};
        properties.pNext = &metricGroupCalcProps;

        EXPECT_EQ(zetMetricGroupGetProperties(metricGroupHandlePerDevice[device], &properties), ZE_RESULT_SUCCESS);
        EXPECT_EQ(strcmp(properties.description, "EU stall sampling"), 0);
        EXPECT_EQ(strcmp(properties.name, "EuStallSampling"), 0);
        EXPECT_EQ(metricGroupCalcProps.isTimeFilterSupported, false);
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenIpSamplingMetricGroupWhenQueryingIpBitsThenIpWidthAndShiftPerCalculationApiAreReturned, IsWithinXeHpcCoreAndXe3Core) {

    for (auto device : rootOneSubDev) {
        uint32_t apiCount = 0;
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandlePerDevice[device], &apiCount, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 2u);

        std::vector<zet_intel_metric_type_ip_bits_exp_t> ipBits(apiCount);
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandlePerDevice[device], &apiCount, ipBits.data()), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 2u);

        EXPECT_EQ(strcmp(ipBits[0].calculationApiName, "zetMetricGroupCalculateMetricValues"), 0);
        EXPECT_EQ(ipBits[0].ipValidBits, 29u);
        EXPECT_EQ(ipBits[0].ipShiftLeftBitCount, 3u);

        EXPECT_EQ(strcmp(ipBits[1].calculationApiName, "zetMetricGroupCalculateMultipleMetricValuesExp"), 0);
        EXPECT_EQ(ipBits[1].ipValidBits, 32u);
        EXPECT_EQ(ipBits[1].ipShiftLeftBitCount, 0u);
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenIpSamplingMetricGroupWhenQueryingIpBitsThenIpWidthAndShiftPerCalculationApiAreReturned, IsAtLeastXe3pCore) {

    for (auto device : rootOneSubDev) {
        uint32_t apiCount = 0;
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandlePerDevice[device], &apiCount, nullptr), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 2u);

        std::vector<zet_intel_metric_type_ip_bits_exp_t> ipBits(apiCount);
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandlePerDevice[device], &apiCount, ipBits.data()), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 2u);

        EXPECT_EQ(strcmp(ipBits[0].calculationApiName, "zetMetricGroupCalculateMetricValues"), 0);
        EXPECT_EQ(ipBits[0].ipValidBits, 61u);
        EXPECT_EQ(ipBits[0].ipShiftLeftBitCount, 3u);

        EXPECT_EQ(strcmp(ipBits[1].calculationApiName, "zetMetricGroupCalculateMultipleMetricValuesExp"), 0);
        EXPECT_EQ(ipBits[1].ipValidBits, 64u);
        EXPECT_EQ(ipBits[1].ipShiftLeftBitCount, 0u);
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenIpSamplingMetricGroupWhenQueryingIpBitsWithCountAboveAvailableThenCountIsCappedToAvailable, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        uint32_t apiCount = 5;
        std::vector<zet_intel_metric_type_ip_bits_exp_t> ipBits(apiCount);
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandlePerDevice[device], &apiCount, ipBits.data()), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 2u);
        EXPECT_EQ(strcmp(ipBits[0].calculationApiName, "zetMetricGroupCalculateMetricValues"), 0);
        EXPECT_EQ(strcmp(ipBits[1].calculationApiName, "zetMetricGroupCalculateMultipleMetricValuesExp"), 0);
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenIpSamplingMetricGroupWhenQueryingIpBitsWithCountBelowAvailableThenOnlyRequestedEntriesAreReturned, HasIPSamplingSupport) {

    for (auto device : rootOneSubDev) {
        uint32_t apiCount = 1;
        std::vector<zet_intel_metric_type_ip_bits_exp_t> ipBits(2);
        EXPECT_EQ(zetIntelMetricTypeIpBitsExp(metricGroupHandlePerDevice[device], &apiCount, ipBits.data()), ZE_RESULT_SUCCESS);
        EXPECT_EQ(apiCount, 1u);
        EXPECT_EQ(strcmp(ipBits[0].calculationApiName, "zetMetricGroupCalculateMetricValues"), 0);
        EXPECT_EQ(strcmp(ipBits[1].calculationApiName, ""), 0);
    }
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenNoMetricSupportsTheRequestedScopeWhenCreatingCalcOpThenInvalidArgumentIsReturned, HasIPSamplingSupport) {

    zet_intel_metric_scope_properties_exp_t scopeProperties{};
    scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
    scopeProperties.pNext = nullptr;
    scopeProperties.iD = 0;
    MockMetricScope *mockMetricScope = new MockMetricScope(scopeProperties, false, 0);
    std::vector<zet_intel_metric_scope_exp_handle_t> mockScopeHandles = {mockMetricScope->toHandle()};

    for (auto device : rootOneSubDev) {
        uint32_t metricCount = 0;
        EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[device], &metricCount, nullptr), ZE_RESULT_SUCCESS);

        // Request a Mock scope (no metrics support it - all should be excluded)
        calcDescPerDevice[device].metricScopesCount = static_cast<uint32_t>(mockScopeHandles.size());
        calcDescPerDevice[device].phMetricScopes = mockScopeHandles.data();

        zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation = nullptr;

        auto result = zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                  device->toHandle(), &calcDescPerDevice[device],
                                                                  &hCalculationOperation);

        // A metric scope reporting no metrics is dropped from the calculation operation. Here the
        // only requested scope is dropped, so the calculation operation would report nothing at all
        // and its creation fails instead.
        EXPECT_EQ(result, ZE_RESULT_ERROR_INVALID_ARGUMENT);
        EXPECT_EQ(hCalculationOperation, nullptr);
        EXPECT_NE(metricCount, 0u);
    }
    delete mockMetricScope;
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenScopeSupportedByNoMetricWhenCreatingCalcOpThenScopeIsDroppedFromTheReport, HasIPSamplingSupport) {

    // ***  Test is only for root device since sub-device calculate operation only supports one scope ***

    zet_intel_metric_scope_properties_exp_t scopeProperties{};
    scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
    scopeProperties.pNext = nullptr;
    scopeProperties.iD = 1;
    // The scopes are owned here so the ASSERTs below, which return from the test body, still free them.
    auto supportedScope = std::make_unique<MockMetricScope>(scopeProperties, false, 0);

    scopeProperties.iD = 2;
    auto unsupportedScope = std::make_unique<MockMetricScope>(scopeProperties, false, 0);

    uint32_t metricCount = 0;
    EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[rootDevice], &metricCount, nullptr), ZE_RESULT_SUCCESS);
    ASSERT_NE(metricCount, 0u);
    std::vector<zet_metric_handle_t> hMetrics(metricCount);
    EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[rootDevice], &metricCount, hMetrics.data()), ZE_RESULT_SUCCESS);

    // Every metric supports supportedScope and none of them supports unsupportedScope.
    std::vector<zet_intel_metric_scope_exp_handle_t> metricSupportedScopes = {supportedScope->toHandle()};
    for (uint32_t i = 0; i < metricCount; i++) {
        static_cast<MockMetric *>(Metric::fromHandle(hMetrics[i]))->setScopes(metricSupportedScopes);
    }

    std::vector<zet_intel_metric_scope_exp_handle_t> scopeHandles = {
        supportedScope->toHandle(),
        unsupportedScope->toHandle()};

    calcDescPerDevice[rootDevice].metricGroupCount = 1;
    calcDescPerDevice[rootDevice].phMetricGroups = &metricGroupHandlePerDevice[rootDevice];
    calcDescPerDevice[rootDevice].metricScopesCount = static_cast<uint32_t>(scopeHandles.size());
    calcDescPerDevice[rootDevice].phMetricScopes = scopeHandles.data();

    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                             rootDevice->toHandle(), &calcDescPerDevice[rootDevice],
                                                                             &hCalculationOperation));
    ASSERT_NE(hCalculationOperation, nullptr);

    // Every metric produces results for supportedScope, so none of them is excluded even though
    // unsupportedScope is supported by none of them.
    uint32_t excludedMetricCount = 0;
    EXPECT_EQ(zetIntelMetricCalculationOperationGetExcludedMetricsExp(hCalculationOperation, &excludedMetricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(excludedMetricCount, 0u);

    // unsupportedScope reports no metric, so it is dropped from the calculation operation and the
    // report holds only the metrics of supportedScope.
    uint32_t reportMetricCount = 0;
    EXPECT_EQ(zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &reportMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(reportMetricCount, metricCount);

    std::vector<zet_metric_handle_t> hMetricsInReport(reportMetricCount);
    std::vector<zet_intel_metric_scope_exp_handle_t> metricScopesInReport(reportMetricCount);
    EXPECT_EQ(zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &reportMetricCount, hMetricsInReport.data(), metricScopesInReport.data()), ZE_RESULT_SUCCESS);

    for (uint32_t i = 0; i < reportMetricCount; i++) {
        EXPECT_EQ(metricScopesInReport[i], supportedScope->toHandle());
        EXPECT_NE(metricScopesInReport[i], unsupportedScope->toHandle());
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));
}

HWTEST2_F(MetricIpSamplingMultiDevCalcOpTest, GivenMultipleMetricsWithDifferentScopeSupportWhenValidatingThenOnlyUnsupportedAreExcluded, HasIPSamplingSupport) {

    // ***  Test is only for root device since sub-device calculate operation only supports one scope ***

    zet_intel_metric_scope_properties_exp_t scopeProperties{};
    scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
    scopeProperties.pNext = nullptr;
    scopeProperties.iD = 1;
    MockMetricScope *mockMetricScope1 = new MockMetricScope(scopeProperties, false, 0);

    scopeProperties.iD = 2;
    MockMetricScope *mockMetricScope2 = new MockMetricScope(scopeProperties, false, 0);

    // Scope not requested for the calculation operation
    scopeProperties.iD = 3;
    MockMetricScope *mockMetricScope3 = new MockMetricScope(scopeProperties, false, 0);

    uint32_t metricCount = 0;
    EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[rootDevice], &metricCount, nullptr), ZE_RESULT_SUCCESS);
    std::vector<zet_metric_handle_t> hMetrics(metricCount);
    EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[rootDevice], &metricCount, hMetrics.data()), ZE_RESULT_SUCCESS);

    // Metric 0 supports both requested scopes
    std::vector<zet_intel_metric_scope_exp_handle_t> supportedScopes1 = {mockMetricScope1->toHandle(), mockMetricScope2->toHandle()};
    auto metric0 = static_cast<MockMetric *>(Metric::fromHandle(hMetrics[0]));
    metric0->setScopes(supportedScopes1);

    // Metric 1 supports only scope1, which is one of the requested scopes
    std::vector<zet_intel_metric_scope_exp_handle_t> supportedScopes2 = {mockMetricScope1->toHandle()};
    auto metric1 = static_cast<MockMetric *>(Metric::fromHandle(hMetrics[1]));
    metric1->setScopes(supportedScopes2);

    // Metric 2 supports only scope3, which is none of the requested scopes
    std::vector<zet_intel_metric_scope_exp_handle_t> supportedScopes3 = {mockMetricScope3->toHandle()};
    auto metric2 = static_cast<MockMetric *>(Metric::fromHandle(hMetrics[2]));
    metric2->setScopes(supportedScopes3);

    // Set remaining metrics to support both requested scopes
    for (uint32_t i = 3; i < metricCount; i++) {
        auto metric = static_cast<MockMetric *>(Metric::fromHandle(hMetrics[i]));
        metric->setScopes(supportedScopes1);
    }

    // Request scope1 and scope2 - only metric 2 supports neither of them, so only it is excluded
    std::vector<zet_intel_metric_scope_exp_handle_t> scopeHandles = {
        mockMetricScope1->toHandle(),
        mockMetricScope2->toHandle()};

    calcDescPerDevice[rootDevice].metricGroupCount = 1;
    calcDescPerDevice[rootDevice].phMetricGroups = &metricGroupHandlePerDevice[rootDevice];
    calcDescPerDevice[rootDevice].metricScopesCount = static_cast<uint32_t>(scopeHandles.size());
    calcDescPerDevice[rootDevice].phMetricScopes = scopeHandles.data();

    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation = nullptr;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                             rootDevice->toHandle(), &calcDescPerDevice[rootDevice],
                                                                             &hCalculationOperation));

    EXPECT_NE(hCalculationOperation, nullptr);

    uint32_t excludedMetricCount = 0;
    EXPECT_EQ(zetIntelMetricCalculationOperationGetExcludedMetricsExp(hCalculationOperation, &excludedMetricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(excludedMetricCount, 1u); // Only metric 2 should be excluded

    std::vector<zet_metric_handle_t> hExcludedMetrics(excludedMetricCount);
    EXPECT_EQ(zetIntelMetricCalculationOperationGetExcludedMetricsExp(hCalculationOperation, &excludedMetricCount, hExcludedMetrics.data()), ZE_RESULT_SUCCESS);
    for (auto &excludedMetric : hExcludedMetrics) {
        EXPECT_EQ(excludedMetric, hMetrics[2]);
    }

    // Each scope reports only the metrics supporting it, so scope1 reports every metric but metric 2,
    // and scope2 reports every metric but metrics 1 and 2.
    const uint32_t scope1MetricCount = metricCount - 1;
    const uint32_t scope2MetricCount = metricCount - 2;

    uint32_t reportMetricCount = 0;
    EXPECT_EQ(zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &reportMetricCount, nullptr, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(reportMetricCount, scope1MetricCount + scope2MetricCount);

    std::vector<zet_metric_handle_t> hMetricsInreport(reportMetricCount);
    std::vector<zet_intel_metric_scope_exp_handle_t> metricScopesInReport(reportMetricCount);
    EXPECT_EQ(zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &reportMetricCount, hMetricsInreport.data(), metricScopesInReport.data()), ZE_RESULT_SUCCESS);

    // The metrics of scope1 come first, since the report format follows ascending metric scope ID order.
    for (uint32_t i = 0; i < reportMetricCount; i++) {
        EXPECT_NE(hMetricsInreport[i], hMetrics[2]);
        if (i < scope1MetricCount) {
            EXPECT_EQ(metricScopesInReport[i], mockMetricScope1->toHandle());
        } else {
            EXPECT_EQ(metricScopesInReport[i], mockMetricScope2->toHandle());
            EXPECT_NE(hMetricsInreport[i], hMetrics[1]);
        }
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));

    delete mockMetricScope1;
    delete mockMetricScope2;
    delete mockMetricScope3;
}

HWTEST2_PRODUCT_F(MetricIpSamplingMultiDevCalcOpTest, GivenRootDeviceCreatingCalcOpWithOnlyOddMetricsHandlesThenExpectToFindOnlyThoseInResults, HasIPSamplingSupport) {

    uint32_t expectedMetricsInGroup = 0;
    ipSamplingTestProductHelper->getExpectedMetricCount(productFamily, expectedMetricsInGroup);
    uint32_t expectedScopesCount = 0;
    ipSamplingTestProductHelper->getExpectedRootDeviceMetricScopeCount(productFamily, expectedScopesCount);
    std::vector<IpSamplingTestProductHelper::MetricProperties> expectedMetricsProperties = {};
    ipSamplingTestProductHelper->getExpectedMetricsProperties(productFamily, expectedMetricsProperties);
    std::vector<zet_intel_metric_scope_properties_exp_t> rooDevMetricsScopesExpectedProperties{};
    ipSamplingTestProductHelper->getExpectedRootDeviceMetricScopeProperties(productFamily, rooDevMetricsScopesExpectedProperties);

    uint32_t metricCount = 0;
    EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[rootDevice], &metricCount, nullptr), ZE_RESULT_SUCCESS);
    EXPECT_EQ(metricCount, expectedMetricsInGroup);
    std::vector<zet_metric_handle_t> phMetrics(metricCount);
    EXPECT_EQ(zetMetricGet(metricGroupHandlePerDevice[rootDevice], &metricCount, phMetrics.data()), ZE_RESULT_SUCCESS);

    std::vector<zet_metric_handle_t> metricsToCalculate;

    // Select only odd index metrics.
    for (uint32_t i = 0; i < metricCount; i++) {
        if (i % 2) {
            metricsToCalculate.push_back(phMetrics[i]);
        }
    }

    uint32_t expectedMetricsInReportCount = (expectedMetricsInGroup / 2) * expectedScopesCount; // only odd metrics, but all scopes since root device

    uint32_t metricsToCalculateCount = static_cast<uint32_t>(metricsToCalculate.size());

    calcDescPerDevice[rootDevice].metricGroupCount = 0;
    calcDescPerDevice[rootDevice].phMetricGroups = nullptr;
    calcDescPerDevice[rootDevice].metricCount = metricsToCalculateCount;
    calcDescPerDevice[rootDevice].phMetrics = metricsToCalculate.data();

    zet_intel_metric_calculation_operation_exp_handle_t hCalculationOperation;

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationCreateExp(context->toHandle(),
                                                                             rootDevice->toHandle(), &calcDescPerDevice[rootDevice],
                                                                             &hCalculationOperation));
    uint32_t metricsInReportCount = 0;
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &metricsInReportCount, nullptr, nullptr));
    EXPECT_EQ(metricsInReportCount, expectedMetricsInReportCount);
    std::vector<zet_metric_handle_t> metricsInReport(metricsInReportCount);
    std::vector<zet_intel_metric_scope_exp_handle_t> metricScopesInReport(metricsInReportCount);

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationGetReportFormatExp(hCalculationOperation, &metricsInReportCount,
                                                                                      metricsInReport.data(), metricScopesInReport.data()));

    EXPECT_EQ(metricsInReportCount, expectedMetricsInReportCount);
    // Expect only odd index metrics in the result report.
    // NOTE: IP Sampling implementation respects the order of the group.
    zet_metric_properties_t metricProperties = {};
    metricProperties.stype = ZET_STRUCTURE_TYPE_METRIC_PROPERTIES;
    metricProperties.pNext = nullptr;
    zet_intel_metric_scope_properties_exp_t scopeProperties{};
    scopeProperties.stype = ZET_STRUCTURE_TYPE_INTEL_METRIC_SCOPE_PROPERTIES_EXP;
    scopeProperties.pNext = nullptr;

    for (uint32_t i = 0; i < metricsInReportCount; i++) {
        // i goes from 0 to expectedMetricsInReportCount-1, want odd indexes: 1, 3, 5, 7, 9, etc. Then repeat for second scope
        uint32_t metricIndex = (i % (expectedMetricsInGroup / 2)) * 2 + 1;

        EXPECT_EQ(ZE_RESULT_SUCCESS, zetMetricGetProperties(metricsInReport[i], &metricProperties));
        EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricScopeGetPropertiesExp(metricScopesInReport[i],
                                                                         &scopeProperties));

        EXPECT_STREQ(metricProperties.name, expectedMetricsProperties[metricIndex].name);
        EXPECT_EQ(scopeProperties.iD, rooDevMetricsScopesExpectedProperties[i / (expectedMetricsInGroup / 2)].iD);
    }

    // Raw data for a single read with different data for sub-device 0 and 1
    size_t rawDataSize = sizeof(IpSamplingMultiDevDataHeader) + rawReportsBytesSize + sizeof(IpSamplingMultiDevDataHeader) + rawReportsBytesSize;
    std::vector<uint8_t> rawDataWithHeader(rawDataSize);
    // sub device index 0
    MockRawDataHelper::addMultiSubDevHeader(rawDataWithHeader.data(), rawDataWithHeader.size(), reinterpret_cast<uint8_t *>(rawReports.data()), rawReportsBytesSize, 0);
    // sub device index 1
    MockRawDataHelper::addMultiSubDevHeader(rawDataWithHeader.data() + rawReportsBytesSize + sizeof(IpSamplingMultiDevDataHeader),
                                            rawDataWithHeader.size() - (rawReportsBytesSize + sizeof(IpSamplingMultiDevDataHeader)),
                                            reinterpret_cast<uint8_t *>(rawReports.data()), rawReportsBytesSize, 1);

    // Both sub-devices carry the same raw data, so the number of reports is the number of unique IPs in it
    uint32_t totalMetricReportCount = IpSamplingTestProductHelper::numberOfIpsInRawData;
    bool final = true;
    size_t usedSize = 0;

    std::vector<zet_intel_metric_result_exp_t> metricResults(totalMetricReportCount * metricsInReportCount);
    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculateValuesExp(rawDataSize, reinterpret_cast<uint8_t *>(rawDataWithHeader.data()),
                                                                  hCalculationOperation,
                                                                  final, &usedSize,
                                                                  &totalMetricReportCount, metricResults.data()));
    EXPECT_EQ(totalMetricReportCount, IpSamplingTestProductHelper::numberOfIpsInRawData);
    EXPECT_EQ(usedSize, rawDataSize);

    std::vector<uint64_t> expectedMetricCalculateValues = {};
    ipSamplingTestProductHelper->getExpectedCalculateResults(productFamily, IpSamplingTestProductHelper::CalculationResultType::AllScopesOddMetrics, expectedMetricCalculateValues);

    for (uint32_t i = 0; i < totalMetricReportCount; i++) {
        for (uint32_t j = 0; j < metricsInReportCount; j++) {
            uint32_t resultIndex = i * metricsInReportCount + j;
            EXPECT_EQ(metricResults[resultIndex].value.ui64, expectedMetricCalculateValues[resultIndex]);
            EXPECT_TRUE(metricResults[resultIndex].resultStatus == ZET_INTEL_METRIC_CALCULATION_EXP_RESULT_VALID);
        }
    }

    EXPECT_EQ(ZE_RESULT_SUCCESS, zetIntelMetricCalculationOperationDestroyExp(hCalculationOperation));
}

} // namespace ult
} // namespace L0
