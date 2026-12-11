/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/extensions/public/cl_ext_private.h"
#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/command_queue/leo_command_queue.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_capture_fixture.h"
#include "level_zero/api/opencl/test/common/fixtures/ocl_fixture.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

#include <limits>

namespace NEO {
namespace LEO {
namespace ult {

TEST(CreateCommandQueueTests, givenNullContextWhenCreateCommandQueueThenReturnsCLInvalidContext) {
    cl_int errcode = CL_SUCCESS;
    auto cmdQueue = clCreateCommandQueue(nullptr, nullptr, 0, &errcode);
    EXPECT_EQ(nullptr, cmdQueue);
    EXPECT_EQ(CL_INVALID_CONTEXT, errcode);
}

TEST(CreateCommandQueueTests, givenNullContextWhenCreateCommandQueueWithPropertiesThenReturnsCLInvalidContext) {
    cl_int errcode = CL_SUCCESS;
    auto cmdQueue = clCreateCommandQueueWithProperties(nullptr, nullptr, nullptr, &errcode);
    EXPECT_EQ(nullptr, cmdQueue);
    EXPECT_EQ(CL_INVALID_CONTEXT, errcode);
}

TEST(RetainReleaseCommandQueueTests, givenNullCommandQueueWhenRetainCommandQueueThenReturnsCLInvalidCommandQueue) {
    auto retVal = clRetainCommandQueue(nullptr);
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

TEST(RetainReleaseCommandQueueTests, givenNullCommandQueueWhenReleaseCommandQueueThenReturnsCLInvalidCommandQueue) {
    auto retVal = clReleaseCommandQueue(nullptr);
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

TEST(GetCommandQueueInfoTests, givenNullCommandQueueWhenGetCommandQueueInfoThenReturnsCLInvalidCommandQueue) {
    auto retVal = clGetCommandQueueInfo(nullptr, CL_QUEUE_CONTEXT, 0, nullptr, nullptr);
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

TEST(FlushTests, givenNullCommandQueueWhenFlushThenReturnsCLInvalidCommandQueue) {
    auto retVal = clFlush(nullptr);
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

TEST(FinishTests, givenNullCommandQueueWhenFinishThenReturnsCLInvalidCommandQueue) {
    auto retVal = clFinish(nullptr);
    EXPECT_EQ(CL_INVALID_COMMAND_QUEUE, retVal);
}

struct CreateCommandQueueWithPropertiesFixture : public Test<LeoCaptureFixture> {
    cl_command_queue createQueue(const cl_queue_properties *properties, cl_int &errcode) {
        return clCreateCommandQueueWithProperties(clContext, clDevice, properties, &errcode);
    }

    L0::CommandList *getL0CmdList(cl_command_queue queue) {
        return castToObject<CommandQueue>(queue)->getL0Object();
    }
};

TEST_F(CreateCommandQueueWithPropertiesFixture, givenQueuePriorityWhenCreatingCommandQueueThenL0CmdListGetsTheMatchingPriority) {
    struct {
        cl_queue_priority_khr clPriority;
        ze_command_queue_priority_t expectedL0Priority;
    } cases[] = {{CL_QUEUE_PRIORITY_HIGH_KHR, ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_HIGH},
                 {CL_QUEUE_PRIORITY_MED_KHR, ZE_COMMAND_QUEUE_PRIORITY_NORMAL},
                 {CL_QUEUE_PRIORITY_LOW_KHR, ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW}};
    for (const auto &testCase : cases) {
        const cl_queue_properties properties[] = {CL_QUEUE_PRIORITY_KHR, testCase.clPriority, 0};
        cl_int errcode = CL_INVALID_VALUE;
        auto queue = createQueue(properties, errcode);
        ASSERT_EQ(CL_SUCCESS, errcode);
        EXPECT_EQ(testCase.expectedL0Priority, getL0CmdList(queue)->getImmediateQueuePriority());
        clReleaseCommandQueue(queue);
    }
}

TEST_F(CreateCommandQueueWithPropertiesFixture, givenValidQueueFamilyAndIndexWhenCreatingCommandQueueThenL0CmdListUsesThatOrdinalAndIndex) {
    const auto &queueFamilies = clDevice->getDeviceInfo().queueFamilyProperties;
    ASSERT_FALSE(queueFamilies.empty());
    for (cl_uint family = 0u; family < queueFamilies.size(); family++) {
        const cl_uint lastIndex = queueFamilies[family].count - 1u;
        const cl_queue_properties properties[] = {CL_QUEUE_FAMILY_INTEL, family, CL_QUEUE_INDEX_INTEL, lastIndex, 0};
        cl_int errcode = CL_INVALID_VALUE;
        auto queue = createQueue(properties, errcode);
        ASSERT_EQ(CL_SUCCESS, errcode) << "family: " << family;
        auto l0CmdList = getL0CmdList(queue);
        ASSERT_NE(nullptr, l0CmdList);
        EXPECT_EQ(family, l0CmdList->getOrdinal());
        uint32_t index = std::numeric_limits<uint32_t>::max();
        EXPECT_EQ(ZE_RESULT_SUCCESS, l0CmdList->getImmediateIndex(&index));
        EXPECT_EQ(lastIndex, index);
        clReleaseCommandQueue(queue);
    }
}

TEST_F(CreateCommandQueueWithPropertiesFixture, givenQueueFamilyOrIndexOutOfRangeWhenCreatingCommandQueueThenInvalidValueIsReturned) {
    const auto &queueFamilies = clDevice->getDeviceInfo().queueFamilyProperties;
    const auto familyCount = static_cast<cl_uint>(queueFamilies.size());
    const cl_queue_properties familyOutOfRange[] = {CL_QUEUE_FAMILY_INTEL, familyCount, CL_QUEUE_INDEX_INTEL, 0, 0};
    const cl_queue_properties indexOutOfRange[] = {CL_QUEUE_FAMILY_INTEL, 0, CL_QUEUE_INDEX_INTEL, queueFamilies[0].count, 0};
    constexpr cl_queue_properties zeroInLow32Bits = 1ull << 32;
    const cl_queue_properties familyAbove32Bits[] = {CL_QUEUE_FAMILY_INTEL, zeroInLow32Bits, CL_QUEUE_INDEX_INTEL, 0, 0};
    const cl_queue_properties indexAbove32Bits[] = {CL_QUEUE_FAMILY_INTEL, 0, CL_QUEUE_INDEX_INTEL, zeroInLow32Bits, 0};
    for (auto properties : {familyOutOfRange, indexOutOfRange, familyAbove32Bits, indexAbove32Bits}) {
        cl_int errcode = CL_SUCCESS;
        EXPECT_EQ(nullptr, createQueue(properties, errcode));
        EXPECT_EQ(CL_INVALID_VALUE, errcode);
    }
}

TEST_F(CreateCommandQueueWithPropertiesFixture, givenQueueFamilyWithoutIndexOrIndexWithoutFamilyWhenCreatingCommandQueueThenInvalidValueIsReturned) {
    const cl_queue_properties familyOnly[] = {CL_QUEUE_FAMILY_INTEL, 0, 0};
    const cl_queue_properties indexOnly[] = {CL_QUEUE_INDEX_INTEL, 0, 0};
    for (auto properties : {familyOnly, indexOnly}) {
        cl_int errcode = CL_SUCCESS;
        EXPECT_EQ(nullptr, createQueue(properties, errcode));
        EXPECT_EQ(CL_INVALID_VALUE, errcode);
    }
}

TEST_F(CreateCommandQueueWithPropertiesFixture, givenL0ImmediateCommandListCreationFailureWhenCreatingCommandQueueThenNoQueueAndErrorAreReturned) {
    const auto renderCoreFamily = clDevice->getDevice().getRenderCoreFamily();
    VariableBackup<L0::CommandListAllocatorFn> allocatorBackup{&L0::commandListFactoryImmediate[renderCoreFamily], nullptr};

    cl_int errcode = CL_SUCCESS;
    EXPECT_EQ(nullptr, createQueue(nullptr, errcode));
    EXPECT_EQ(CL_INVALID_VALUE, errcode);
}

} // namespace ult
} // namespace LEO
} // namespace NEO
