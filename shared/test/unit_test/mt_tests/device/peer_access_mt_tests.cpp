/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/ult_device_factory.h"

#include "gtest/gtest.h"

#include <atomic>
#include <thread>

using namespace NEO;

TEST(DeviceCanAccessPeerMtTests, givenTwoDevicesWhenCanAccessPeerIsCalledManyTimesFromMultiThreadsInBothWaysThenPeerAccessIsQueriedOnlyOnce) {
    UltDeviceFactory deviceFactory{2, 0};
    auto device0 = deviceFactory.rootDevices[0];
    auto device1 = deviceFactory.rootDevices[1];

    std::atomic<uint32_t> queryCalled = 0;

    auto queryPeerAccess = [&queryCalled](Device &device, Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) -> bool {
        queryCalled++;
        return true;
    };
    device0->queryPeerAccessFunc = queryPeerAccess;
    device1->queryPeerAccessFunc = queryPeerAccess;

    std::atomic_bool started = false;
    constexpr int numThreads = 8;
    constexpr int iterationCount = 20;
    std::vector<std::thread> threads;

    auto threadBody = [&](int threadId) {
        while (!started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }

        auto device = device0;
        auto peerDevice = device1;

        if (threadId & 1) {
            device = device1;
            peerDevice = device0;
        }
        for (auto i = 0; i < iterationCount; i++) {
            bool canAccess = device->canAccessPeer(peerDevice);
            EXPECT_TRUE(canAccess);
        }
    };

    for (int i = 0; i < numThreads; ++i) {
        threads.emplace_back(threadBody, i);
    }

    started = true;

    for (auto &thread : threads) {
        thread.join();
    }

    EXPECT_EQ(1u, queryCalled);
}

TEST(DevicePeerAccessDisabledMtTests, givenOverlappingPairsWhenPeerAccessIsDisabledAndEnabledFromMultipleThreadsThenMarksAreSymmetricAndSummaryMatchesMarks) {
    UltDeviceFactory deviceFactory{3, 0};
    auto device0 = deviceFactory.rootDevices[0];
    auto device1 = deviceFactory.rootDevices[1];
    auto device2 = deviceFactory.rootDevices[2];

    std::atomic_bool started = false;
    constexpr int iterationCount = 20;

    auto threadBody = [&](Device *device, Device *peerDevice, bool disabledOnEven) {
        while (!started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (auto i = 0; i < iterationCount; i++) {
            device->setPeerAccess(*peerDevice, ((i & 1) == 0) != disabledOnEven);
        }
    };

    std::thread thread1(threadBody, device0, device1, true);
    std::thread thread2(threadBody, device1, device0, false);
    std::thread thread3(threadBody, device0, device2, true);
    started = true;
    thread1.join();
    thread2.join();
    thread3.join();

    for (auto device : deviceFactory.rootDevices) {
        bool anyMarked = false;
        for (auto peer : deviceFactory.rootDevices) {
            EXPECT_EQ(device->isPeerAccessEnabled(peer->getRootDeviceIndex()), peer->isPeerAccessEnabled(device->getRootDeviceIndex()));
            anyMarked |= !device->isPeerAccessEnabled(peer->getRootDeviceIndex());
        }
        EXPECT_EQ(anyMarked, device->isAnyPeerAccessDisabled());
    }
}
