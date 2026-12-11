/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/helpers/leo_property_list.h"

#include "CL/cl.h"
#include "CL/cl_ext.h"

namespace NEO {
namespace LEO {
namespace ult {

TEST(PropertyListTests, givenNullPropertiesWhenFindingPropertyThenNothingIsFoundAndGetReturnsZero) {
    EXPECT_FALSE(findProperty<intptr_t>(static_cast<const cl_context_properties *>(nullptr), CL_CONTEXT_PLATFORM).has_value());
    EXPECT_EQ(0u, getPropertyOrZero<cl_uint>(static_cast<const cl_queue_properties *>(nullptr), CL_QUEUE_FAMILY_INTEL));
}

TEST(PropertyListTests, givenEmptyPropertiesWhenFindingPropertyThenNothingIsFound) {
    const cl_context_properties props[] = {0};
    EXPECT_FALSE(findProperty<intptr_t>(props, CL_CONTEXT_PLATFORM).has_value());
}

TEST(PropertyListTests, givenPropertiesWithoutSearchedPropertyWhenFindingPropertyThenNothingIsFoundAndGetReturnsZero) {
    const cl_queue_properties props[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_PROFILING_ENABLE, 0};
    EXPECT_FALSE(findProperty<cl_uint>(props, CL_QUEUE_FAMILY_INTEL).has_value());
    EXPECT_EQ(0u, getPropertyOrZero<cl_uint>(props, CL_QUEUE_FAMILY_INTEL));
}

TEST(PropertyListTests, givenPropertySetToZeroWhenFindingPropertyThenItIsFound) {
    const cl_queue_properties props[] = {CL_QUEUE_FAMILY_INTEL, 0, 0};
    const auto result = findProperty<cl_uint>(props, CL_QUEUE_FAMILY_INTEL);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(0u, *result);
}

TEST(PropertyListTests, givenMultiplePropertiesWhenGettingEachPropertyThenItsValueIsReturned) {
    const cl_context_properties props[] = {CL_CONTEXT_INTEROP_USER_SYNC, CL_TRUE, CL_CONTEXT_PLATFORM, 0xABCDEF, 0};
    EXPECT_EQ(static_cast<cl_bool>(CL_TRUE), getPropertyOrZero<cl_bool>(props, CL_CONTEXT_INTEROP_USER_SYNC));
    EXPECT_EQ(static_cast<intptr_t>(0xABCDEF), getPropertyOrZero<intptr_t>(props, CL_CONTEXT_PLATFORM));
}

TEST(PropertyListTests, givenNullPropertiesWhenCopyingPropertyListThenResultIsEmpty) {
    EXPECT_TRUE(copyPropertyList(static_cast<const cl_queue_properties *>(nullptr)).empty());
}

TEST(PropertyListTests, givenPropertiesWhenCopyingPropertyListThenPairsAndTerminatorAreCopied) {
    const cl_queue_properties props[] = {CL_QUEUE_FAMILY_INTEL, 2, CL_QUEUE_INDEX_INTEL, 0, 0};
    const auto copy = copyPropertyList(props);
    EXPECT_EQ(std::vector<cl_queue_properties>(std::begin(props), std::end(props)), copy);
}

TEST(PropertyListTests, givenEmptyPropertiesWhenCopyingPropertyListThenOnlyTerminatorIsCopied) {
    const cl_context_properties props[] = {0};
    EXPECT_EQ(std::vector<cl_context_properties>{0}, copyPropertyList(props));
}

} // namespace ult
} // namespace LEO
} // namespace NEO
