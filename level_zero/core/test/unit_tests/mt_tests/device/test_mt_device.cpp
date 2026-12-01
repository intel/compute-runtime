/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/compiler_interface/spirv_extensions_yaml_igc_sample.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"
#include "shared/test/common/mocks/mock_compiler_interface.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/cmdqueue/cmdqueue_cmdlist_execution_internal_options.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/test/unit_tests/fixtures/device_fixture.h"
#include "level_zero/core/test/unit_tests/fixtures/in_order_cmd_list_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdlist.h"
#include "level_zero/core/test/unit_tests/mocks/mock_cmdqueue.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"

#include <array>

namespace L0 {
namespace ult {

using DeviceMtTest = Test<DeviceFixture>;
TEST_F(DeviceMtTest, givenConcurrentCompilerInfoQueriesWhenInitializingSpirvInfoThenCompilerIsQueriedOnceAndResultsAreConsistent) {
    auto compiler = std::make_unique<NEO::MockCompilerInterface>();
    auto *compilerPtr = compiler.get();
    compiler->spirvExtensionsYAMLOverride = NEO::spirvExtensionsYamlIgcSample;
    neoDevice->getRootDeviceEnvironmentRef().compilerInterface = std::move(compiler);
    std::atomic_bool started = false;
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < 8; ++i) {
        threads.emplace_back([&, i]() {
            while (!started.load()) {
                std::this_thread::yield();
            }
            const auto param = i % 2 ? ZE_DEVICE_COMPILER_INFO_SPIRV_CAPABILITIES : ZE_DEVICE_COMPILER_INFO_SPIRV_EXTENSIONS;
            size_t size = 0;
            EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetCompilerInfo(device->toHandle(), param, nullptr, &size, nullptr));
            EXPECT_GT(size, 0u);
            std::vector<uint8_t> first(size);
            std::vector<uint8_t> second(size);
            EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetCompilerInfo(device->toHandle(), param, nullptr, &size, first.data()));
            EXPECT_EQ(ZE_RESULT_SUCCESS, zeDeviceGetCompilerInfo(device->toHandle(), param, nullptr, &size, second.data()));
            EXPECT_EQ(first, second);
        });
    }
    started = true;
    for (auto &thread : threads) {
        thread.join();
    }
    EXPECT_EQ(1u, compilerPtr->getSpirvExtensionsYAMLCalled);
}

TEST(DeviceMtPageFaultTest, givenDualStorageSharedMemoryWhenMultipleThreadsGetPageFaultCmdListConcurrentlyThenSingleCmdListIsCreated) {
    DebugManagerStateRestore restorer;
    NEO::debugManager.flags.AllocateSharedAllocationsWithCpuAndGpuStorage.set(1);

    ze_result_t returnValue = ZE_RESULT_SUCCESS;
    std::unique_ptr<DriverHandle> driverHandle(new DriverHandle);
    auto hwInfo = *NEO::defaultHwInfo;
    hwInfo.featureTable.flags.ftrLocalMemory = true;
    auto neoDevice = std::unique_ptr<NEO::Device>(NEO::MockDevice::createWithNewExecutionEnvironment<NEO::MockDevice>(&hwInfo, 0));
    auto device = std::unique_ptr<L0::Device>(Device::create(driverHandle.get(), neoDevice.release(), false, &returnValue));
    ASSERT_NE(nullptr, device);
    ASSERT_EQ(nullptr, device->pageFaultCommandList);

    constexpr uint32_t numThreads = 8;
    std::array<L0::CommandList *, numThreads> results = {};
    std::atomic_bool started = false;
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < numThreads; ++i) {
        threads.emplace_back([&, i]() {
            while (!started.load()) {
                std::this_thread::yield();
            }
            results[i] = device->getPageFaultCommandList();
        });
    }
    started = true;
    for (auto &thread : threads) {
        thread.join();
    }

    ASSERT_NE(nullptr, device->pageFaultCommandList);
    for (auto result : results) {
        EXPECT_EQ(device->pageFaultCommandList, result);
    }
}

HWTEST_F(DeviceMtTest, givenMultiThreadsExecutingCmdListAndSynchronizingDeviceWhenSynchronizeIsCalledThenTaskCountAndFlushStampAreTakenWithinSingleCriticalSection) {
    L0::Device *device = driverHandle->devices[0];

    auto csr = static_cast<UltCommandStreamReceiver<FamilyType> *>(device->getNEODevice()->getDefaultEngine().commandStreamReceiver);
    csr->latestSentTaskCount = 0u;
    csr->latestFlushedTaskCount = 0u;
    csr->taskCount = 0;
    csr->flushStamp->setStamp(0);
    csr->captureWaitForTaskCountWithKmdNotifyInputParams = true;
    csr->waitForTaskCountWithKmdNotifyFallbackReturnValue = WaitStatus::ready;
    csr->resourcesInitialized = true;
    csr->incrementFlushStampOnFlush = true;

    const ze_command_queue_desc_t desc = {};
    ze_result_t returnValue;
    auto commandQueue = whiteboxCast(CommandQueue::create(device,
                                                          csr,
                                                          &desc,
                                                          false,
                                                          false,
                                                          false,
                                                          returnValue));
    ASSERT_NE(nullptr, commandQueue);

    Mock<Module> module(device, nullptr, ModuleType::user);
    Mock<KernelImp> kernel(device->getNEODevice()->getGmmHelper());
    kernel.module = &module;
    kernel.immutableData.device = device;

    auto commandList = std::unique_ptr<CommandList>(CommandList::whiteboxCast(CommandList::create(device, NEO::EngineGroupType::renderCompute, 0u, returnValue, false)));
    ASSERT_NE(nullptr, commandList);

    ze_group_count_t dispatchKernelArguments{1, 1, 1};
    CmdListKernelLaunchParams launchParams = {};
    commandList->appendLaunchKernel(kernel.toHandle(), dispatchKernelArguments, nullptr, 0, nullptr, launchParams);

    commandList->close();

    std::atomic_bool started = false;
    constexpr int numThreads = 8;
    constexpr int iterationCount = 20;
    std::vector<std::thread> threads;

    auto threadBody = [&]() {
        ze_command_list_handle_t cmdList = commandList->toHandle();

        for (auto i = 0; i < iterationCount; i++) {
            CommandListExecutionInternalOptions internalOptions = {};
            commandQueue->executeCommandLists(1, &cmdList, nullptr, internalOptions);
            device->synchronize();
        }
    };

    for (int i = 0; i < numThreads; ++i) {
        threads.push_back(std::thread(threadBody));
    }

    started = true;

    for (auto &thread : threads) {
        thread.join();
    }

    auto expectedWaitCalls = numThreads * iterationCount;
    EXPECT_EQ(static_cast<size_t>(expectedWaitCalls), csr->waitForTaskCountWithKmdNotifyInputParams.size());

    for (auto i = 0; i < static_cast<int>(csr->waitForTaskCountWithKmdNotifyInputParams.size()); i++) {
        auto &inputParams = csr->waitForTaskCountWithKmdNotifyInputParams[i];
        EXPECT_NE(0u, inputParams.taskCountToWait);
        EXPECT_NE(0u, inputParams.flushStampToWait);
        EXPECT_EQ(inputParams.taskCountToWait, inputParams.flushStampToWait);
    }
    commandQueue->destroy();
}

using AggregatedBcsSplitMtTests = AggregatedBcsSplitTests;

HWTEST2_F(AggregatedBcsSplitMtTests, givenBcsSplitEnabledWhenMultipleThreadsAccessingThenInternalResourcesUsedCorrectly, IsAtLeastXeHpcCore) {
    constexpr uint32_t numThreads = 8;
    constexpr uint32_t iterationCount = 5;

    std::array<DestroyableZeUniquePtr<L0::CommandList>, numThreads> cmdLists = {};
    std::array<std::thread, numThreads> threads = {};
    std::array<void *, numThreads> hostPtrs = {};
    std::vector<TaskCountType> initialTaskCounts;

    for (uint32_t i = 0; i < numThreads; i++) {
        cmdLists[i] = createCmdList(true);
        hostPtrs[i] = allocHostMem();
        cmdLists[i]->appendMemoryCopy(hostPtrs[i], hostPtrs[i], copySize, nullptr, 0, nullptr, copyParams);
    }

    for (auto &cmdList : bcsSplit->cmdLists) {
        initialTaskCounts.push_back(cmdList->getCsr(false)->peekTaskCount());
    }

    std::atomic_bool started = false;

    auto threadBody = [&](uint32_t cmdListId) {
        while (!started.load()) {
            std::this_thread::yield();
        }

        auto localCopyParams = copyParams;

        for (uint32_t i = 1; i < iterationCount; i++) {
            cmdLists[cmdListId]->appendMemoryCopy(hostPtrs[cmdListId], hostPtrs[cmdListId], copySize, nullptr, 0, nullptr, localCopyParams);
        }
    };

    for (uint32_t i = 0; i < numThreads; ++i) {
        threads[i] = std::thread(threadBody, i);
    }

    started = true;

    for (auto &thread : threads) {
        thread.join();
    }

    for (size_t i = 0; i < bcsSplit->cmdLists.size(); i++) {
        EXPECT_TRUE(bcsSplit->cmdLists[i]->getCsr(false)->peekTaskCount() > initialTaskCounts[i]);
    }

    for (auto &ptr : hostPtrs) {
        context->freeMem(ptr);
    }
}

struct BcsSplitPoolModeMtTests : public AggregatedBcsSplitTests {
    bool useAggregatedEventsMode() const override { return false; }
};

HWTEST2_F(BcsSplitPoolModeMtTests, givenPoolModeBcsSplitWhenMultipleThreadsAppendCopiesConcurrentlyThenInternalEventPoolsAreAccessedSafely, IsAtLeastXeHpcCore) {
    constexpr uint32_t numThreads = 8;
    constexpr uint32_t iterationCount = 8;

    std::array<DestroyableZeUniquePtr<L0::CommandList>, numThreads> cmdLists = {};
    std::array<std::thread, numThreads> threads = {};
    std::array<void *, numThreads> hostPtrs = {};
    std::vector<TaskCountType> initialTaskCounts;

    ASSERT_FALSE(bcsSplit->events.isAggregatedEventMode());

    for (uint32_t i = 0; i < numThreads; i++) {
        cmdLists[i] = createCmdList(true);
        hostPtrs[i] = allocHostMem();
    }

    for (auto &splitCmdList : bcsSplit->cmdLists) {
        initialTaskCounts.push_back(splitCmdList->getCsr(false)->peekTaskCount());
    }

    std::atomic_bool started = false;

    auto threadBody = [&](uint32_t cmdListId) {
        while (!started.load()) {
            std::this_thread::yield();
        }

        auto localCopyParams = copyParams;

        for (uint32_t i = 0; i < iterationCount; i++) {
            EXPECT_EQ(ZE_RESULT_SUCCESS, cmdLists[cmdListId]->appendMemoryCopy(hostPtrs[cmdListId], hostPtrs[cmdListId], copySize, nullptr, 0, nullptr, localCopyParams));
        }
    };

    for (uint32_t i = 0; i < numThreads; ++i) {
        threads[i] = std::thread(threadBody, i);
    }

    started = true;

    for (auto &thread : threads) {
        thread.join();
    }

    EXPECT_FALSE(bcsSplit->events.getEventResources().packages.empty());

    for (size_t i = 0; i < bcsSplit->cmdLists.size(); i++) {
        EXPECT_TRUE(bcsSplit->cmdLists[i]->getCsr(false)->peekTaskCount() > initialTaskCounts[i]);
    }

    for (auto &ptr : hostPtrs) {
        context->freeMem(ptr);
    }
}

HWTEST2_F(AggregatedBcsSplitMtTests, givenAggregatedModeOutOfOrderCopyWithPendingBarrierWhenLargeCopyAppendedConcurrentlyThenNoCrash, IsAtLeastXeHpcCore) {
    ASSERT_TRUE(bcsSplit->events.isAggregatedEventMode());

    constexpr uint32_t numThreads = 4;
    constexpr uint32_t iterationCount = 4;

    std::array<DestroyableZeUniquePtr<L0::CommandList>, numThreads> cmdLists = {};
    std::array<std::thread, numThreads> threads = {};
    std::array<void *, numThreads> hostPtrs = {};

    for (uint32_t i = 0; i < numThreads; i++) {
        ze_command_queue_desc_t desc = {};
        desc.ordinal = queryCopyOrdinal();
        ze_result_t returnValue = ZE_RESULT_SUCCESS;
        cmdLists[i] = DestroyableZeUniquePtr<L0::CommandList>(CommandList::createImmediate(device, &desc, false, NEO::EngineGroupType::copy, returnValue));
        ASSERT_EQ(ZE_RESULT_SUCCESS, returnValue);
        ASSERT_FALSE(cmdLists[i]->isInOrderExecutionEnabled());
        hostPtrs[i] = allocHostMem();
    }

    std::atomic_bool started = false;

    auto threadBody = [&](uint32_t cmdListId) {
        auto csr = cmdLists[cmdListId]->getCsr(false);
        auto localCopyParams = copyParams;

        while (!started.load()) {
            std::this_thread::yield();
        }

        for (uint32_t i = 0; i < iterationCount; i++) {
            *csr->getBarrierCountTagAddress() = 0u;
            csr->getNextBarrierCount();
            EXPECT_EQ(ZE_RESULT_SUCCESS, cmdLists[cmdListId]->appendMemoryCopy(hostPtrs[cmdListId], hostPtrs[cmdListId], copySize, nullptr, 0, nullptr, localCopyParams));
        }
    };

    for (uint32_t i = 0; i < numThreads; ++i) {
        threads[i] = std::thread(threadBody, i);
    }

    started = true;

    for (auto &thread : threads) {
        thread.join();
    }

    for (auto &ptr : hostPtrs) {
        context->freeMem(ptr);
    }
}

HWTEST2_F(AggregatedBcsSplitMtTests, givenConcurrentRecordedSplitObtainWhenPackagesGrowThenStoredPackagePointersRemainValid, IsAtLeastXeHpcCore) {
    ASSERT_TRUE(bcsSplit->events.isAggregatedEventMode());

    constexpr uint32_t numThreads = 8;
    constexpr uint32_t iterationsPerThread = 32;

    std::array<std::thread, numThreads> threads = {};
    std::array<std::vector<std::pair<BcsSplitParams::SplitEventPackage *, L0::Event *>>, numThreads> obtainedPackages = {};
    std::atomic_bool started = false;

    auto threadBody = [&](uint32_t threadId) {
        while (!started.load()) {
            std::this_thread::yield();
        }

        for (uint32_t i = 0; i < iterationsPerThread; i++) {
            auto package = bcsSplit->events.obtainForRecordedSplit(context);
            obtainedPackages[threadId].emplace_back(package, package->marker);
        }
    };

    for (uint32_t i = 0; i < numThreads; ++i) {
        threads[i] = std::thread(threadBody, i);
    }

    started = true;

    for (auto &thread : threads) {
        thread.join();
    }

    EXPECT_GE(bcsSplit->events.getEventResources().packages.size(), static_cast<size_t>(numThreads * iterationsPerThread));

    for (auto &threadObtainedPackages : obtainedPackages) {
        for (auto &obtainedPackage : threadObtainedPackages) {
            ASSERT_NE(nullptr, obtainedPackage.first);
            EXPECT_EQ(obtainedPackage.second, obtainedPackage.first->marker);
            EXPECT_TRUE(obtainedPackage.first->reservedForRecordedCmdList);
        }
    }
}
} // namespace ult
} // namespace L0
