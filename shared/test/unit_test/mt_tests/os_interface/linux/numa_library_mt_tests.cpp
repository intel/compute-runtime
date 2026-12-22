/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/linux/mock_numa_library.h"

#include "gtest/gtest.h"

#include <atomic>
#include <thread>
#include <vector>

using namespace NEO;

TEST(NumaLibraryMtTest, givenNumaLibraryNotLoadedWhenInitIfNotLoadedIsCalledConcurrentlyThenLibraryIsLoadedOnceAndAllThreadsGetPreferredNode) {
    constexpr uint32_t numThreads = 8;
    MockNumaLibrary numaLibrary(true);
    numaLibrary.setPolicy(MockNumaLibrary::mpolDefault, {});
    numaLibrary.setCurrentNode(1u);
    MockNumaLibrary::numaLoaded = false;
    MockOsLibrary::loadLibraryNewObject = MockNumaLibrary::createOsLibrary(true);
    VariableBackup<decltype(OsLibrary::loadFunc)> loadFuncBackup{&OsLibrary::loadFunc, MockOsLibraryCustom::load};

    std::atomic_bool started = false;
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < numThreads; ++i) {
        threads.emplace_back([&]() {
            while (!started.load()) {
                std::this_thread::yield();
            }
            EXPECT_TRUE(MockNumaLibrary::initIfNotLoaded());
            EXPECT_EQ(std::optional<uint32_t>(1u), MockNumaLibrary::getSinglePreferredNode(true));
        });
    }
    started = true;
    for (auto &thread : threads) {
        thread.join();
    }
    EXPECT_EQ(nullptr, MockOsLibrary::loadLibraryNewObject);
}
