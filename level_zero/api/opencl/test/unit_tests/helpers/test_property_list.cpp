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
    EXPECT_FALSE(PropertyList<cl_context_properties>{nullptr}.find<intptr_t>(CL_CONTEXT_PLATFORM).has_value());
    EXPECT_EQ(0u, PropertyList<cl_queue_properties>{nullptr}.getOrZero<cl_uint>(CL_QUEUE_FAMILY_INTEL));
}

TEST(PropertyListTests, givenEmptyPropertiesWhenFindingPropertyThenNothingIsFound) {
    const cl_context_properties props[] = {0};
    EXPECT_FALSE(PropertyList{props}.find<intptr_t>(CL_CONTEXT_PLATFORM).has_value());
}

TEST(PropertyListTests, givenPropertiesWithoutSearchedPropertyWhenFindingPropertyThenNothingIsFoundAndGetReturnsZero) {
    const cl_queue_properties props[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_PROFILING_ENABLE, 0};
    EXPECT_FALSE(PropertyList{props}.find<cl_uint>(CL_QUEUE_FAMILY_INTEL).has_value());
    EXPECT_EQ(0u, PropertyList{props}.getOrZero<cl_uint>(CL_QUEUE_FAMILY_INTEL));
}

TEST(PropertyListTests, givenPropertySetToZeroWhenFindingPropertyThenItIsFound) {
    const cl_queue_properties props[] = {CL_QUEUE_FAMILY_INTEL, 0, 0};
    const auto result = PropertyList{props}.find<cl_uint>(CL_QUEUE_FAMILY_INTEL);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(0u, *result);
}

TEST(PropertyListTests, givenMultiplePropertiesWhenGettingEachPropertyThenItsValueIsReturned) {
    const cl_context_properties props[] = {CL_CONTEXT_INTEROP_USER_SYNC, CL_TRUE, CL_CONTEXT_PLATFORM, 0xABCDEF, 0};
    EXPECT_EQ(static_cast<cl_bool>(CL_TRUE), PropertyList{props}.getOrZero<cl_bool>(CL_CONTEXT_INTEROP_USER_SYNC));
    EXPECT_EQ(static_cast<intptr_t>(0xABCDEF), PropertyList{props}.getOrZero<intptr_t>(CL_CONTEXT_PLATFORM));
}

TEST(PropertyListTests, givenNullPropertiesWhenCopyingPropertyListThenResultIsEmpty) {
    EXPECT_TRUE(PropertyList<cl_queue_properties>{nullptr}.copy().empty());
}

TEST(PropertyListTests, givenPropertiesWhenCopyingPropertyListThenPairsAndTerminatorAreCopied) {
    const cl_queue_properties props[] = {CL_QUEUE_FAMILY_INTEL, 2, CL_QUEUE_INDEX_INTEL, 0, 0};
    const auto copy = PropertyList{props}.copy();
    EXPECT_EQ(std::vector<cl_queue_properties>(std::begin(props), std::end(props)), copy);
}

TEST(PropertyListTests, givenEmptyPropertiesWhenCopyingPropertyListThenOnlyTerminatorIsCopied) {
    const cl_context_properties props[] = {0};
    EXPECT_EQ(std::vector<cl_context_properties>{0}, PropertyList{props}.copy());
}

TEST(PropertyListTests, givenPropertiesWhenIteratingThenEveryPairIsVisitedInOrder) {
    const cl_sampler_properties props[] = {CL_SAMPLER_NORMALIZED_COORDS, CL_TRUE, CL_SAMPLER_FILTER_MODE, CL_FILTER_LINEAR, 0};
    const PropertyList propertyList{props};
    ASSERT_EQ(2, std::ranges::distance(propertyList));
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_SAMPLER_NORMALIZED_COORDS), propertyList.begin()->name);
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_TRUE), propertyList.begin()->value());
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_SAMPLER_FILTER_MODE), std::next(propertyList.begin())->name);
    EXPECT_EQ(static_cast<cl_sampler_properties>(CL_FILTER_LINEAR), std::next(propertyList.begin())->value());
}

TEST(PropertyListTests, givenNullPropertiesWhenIteratingThenRangeIsEmpty) {
    const PropertyList<cl_context_properties> propertyList{nullptr};
    EXPECT_EQ(propertyList.begin(), propertyList.end());
}

TEST(PropertyListTests, givenRepeatedPropertyWhenCountingAndFindingValuesThenEveryOccurrenceIsReturned) {
    const cl_context_properties props[] = {CL_CONTEXT_PLATFORM, 0x10, CL_CONTEXT_INTEROP_USER_SYNC, CL_TRUE, CL_CONTEXT_PLATFORM, 0x20, 0};
    const PropertyList propertyList{props};
    EXPECT_EQ(2u, propertyList.count(CL_CONTEXT_PLATFORM));
    EXPECT_EQ(1u, propertyList.count(CL_CONTEXT_INTEROP_USER_SYNC));
    EXPECT_EQ((std::vector<intptr_t>{0x10, 0x20}), propertyList.findValues<intptr_t>(CL_CONTEXT_PLATFORM));
    EXPECT_EQ(static_cast<intptr_t>(0x10), propertyList.find<intptr_t>(CL_CONTEXT_PLATFORM));
}

} // namespace ult
} // namespace LEO
} // namespace NEO
