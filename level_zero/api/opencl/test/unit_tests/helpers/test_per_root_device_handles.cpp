/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/helpers/leo_per_root_device_handles.h"
#include <level_zero/ze_api.h>

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace NEO {
namespace LEO {
namespace ult {

using RootDeviceEntry = std::pair<uint32_t, uintptr_t>;

TEST(CreatePerRootDeviceTests, givenEntriesWithRepeatedRootDeviceIndexWhenAllCreationsSucceedThenOneHandlePerRootDeviceIsCreatedFromItsFirstEntry) {
    const std::vector<RootDeviceEntry> entries{{0u, 0x10u}, {1u, 0x20u}, {0u, 0x30u}, {2u, 0x40u}};
    std::vector<uintptr_t> createdFrom{};
    std::vector<uintptr_t> destroyed{};
    std::map<uint32_t, uintptr_t> handles{};

    const auto result = createPerRootDevice(
        entries,
        [](const RootDeviceEntry &entry) { return entry.first; },
        [&createdFrom](const RootDeviceEntry &entry, uintptr_t &handle) {
            createdFrom.push_back(entry.second);
            handle = entry.second + 1u;
            return ZE_RESULT_SUCCESS;
        },
        [&destroyed](uintptr_t handle) { destroyed.push_back(handle); },
        handles);

    EXPECT_EQ(ZE_RESULT_SUCCESS, result);
    EXPECT_EQ((std::vector<uintptr_t>{0x10u, 0x20u, 0x40u}), createdFrom);
    EXPECT_EQ((std::map<uint32_t, uintptr_t>{{0u, 0x11u}, {1u, 0x21u}, {2u, 0x41u}}), handles);
    EXPECT_TRUE(destroyed.empty());
}

TEST(CreatePerRootDeviceTests, givenCreationFailingForLaterRootDeviceWhenCreatingThenFailureIsReturnedAndAlreadyCreatedHandlesAreDestroyed) {
    const std::vector<RootDeviceEntry> entries{{0u, 0x10u}, {1u, 0x20u}, {2u, 0x30u}, {3u, 0x40u}};
    uint32_t createCalls = 0u;
    std::vector<uintptr_t> destroyed{};
    std::map<uint32_t, uintptr_t> handles{};

    const auto result = createPerRootDevice(
        entries,
        [](const RootDeviceEntry &entry) { return entry.first; },
        [&createCalls](const RootDeviceEntry &entry, uintptr_t &handle) {
            ++createCalls;
            if (entry.first == 2u) {
                return ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY;
            }
            handle = entry.second;
            return ZE_RESULT_SUCCESS;
        },
        [&destroyed](uintptr_t handle) { destroyed.push_back(handle); },
        handles);

    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, result);
    EXPECT_EQ(3u, createCalls);
    EXPECT_EQ((std::vector<uintptr_t>{0x10u, 0x20u}), destroyed);
    EXPECT_TRUE(handles.empty());
}

TEST(CreatePerRootDeviceTests, givenCreationFailingForFirstRootDeviceWhenCreatingThenFailureIsReturnedAndNothingIsDestroyed) {
    const std::vector<RootDeviceEntry> entries{{0u, 0x10u}, {1u, 0x20u}};
    std::vector<uintptr_t> destroyed{};
    std::map<uint32_t, uintptr_t> handles{};

    const auto result = createPerRootDevice(
        entries,
        [](const RootDeviceEntry &entry) { return entry.first; },
        [](const RootDeviceEntry &entry, uintptr_t &handle) { return ZE_RESULT_ERROR_INVALID_ARGUMENT; },
        [&destroyed](uintptr_t handle) { destroyed.push_back(handle); },
        handles);

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_ARGUMENT, result);
    EXPECT_TRUE(destroyed.empty());
    EXPECT_TRUE(handles.empty());
}

} // namespace ult
} // namespace LEO
} // namespace NEO
