/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/kernel/kernel_arg_descriptor.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/test/common/test_macros/hw_test.h"

#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/context/context.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"
#include "level_zero/core/source/kernel/kernel_hw.h"
#include "level_zero/core/test/unit_tests/fixtures/module_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_module.h"

#include <array>
#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace L0 {
namespace ult {

template <GFXCORE_FAMILY gfxCoreFamily>
struct KernelHwSettingOnlyFirstArgument : ::L0::KernelHw<gfxCoreFamily> {
    using ::L0::KernelHw<gfxCoreFamily>::KernelHw;

    using ::L0::KernelImp::privateState;

    ze_result_t setArgumentValue(uint32_t argIndex, size_t argSize, const void *pArgValue) override {
        if (argIndex != 0u) {
            return ZE_RESULT_SUCCESS;
        }
        return ::L0::KernelImp::setArgumentValue(argIndex, argSize, pArgValue);
    }
};

using KernelSetStateMtTest = Test<ModuleFixture>;

HWTEST_F(KernelSetStateMtTest, givenKernelsSettingStateWithChangingUsmArgumentsConcurrentlyWithUsmAllocationsAndFreesThenAllArgumentsAreSet) {
    constexpr uint32_t launchingThreadCount = 4;
    constexpr uint32_t iterationCount = 500;

    auto svmAllocsManager = device->getDriverHandle()->getSvmAllocsManager();
    const auto allocationProperties = NEO::SVMAllocsManager::SvmAllocationProperties{};
    std::array<void *, 2> usmPointers = {};
    for (auto &usmPointer : usmPointers) {
        usmPointer = svmAllocsManager->createSVMAlloc(4096, allocationProperties, context->rootDeviceIndices, context->deviceBitfields);
        ASSERT_NE(nullptr, usmPointer);
    }

    std::vector<std::unique_ptr<KernelHwSettingOnlyFirstArgument<FamilyType::gfxCoreFamily>>> kernels;
    ze_kernel_desc_t desc = {};
    desc.pKernelName = kernelName.c_str();
    for (uint32_t i = 0; i < launchingThreadCount; i++) {
        auto kernel = std::make_unique<KernelHwSettingOnlyFirstArgument<FamilyType::gfxCoreFamily>>(module.get());
        ASSERT_EQ(ZE_RESULT_SUCCESS, kernel->initialize(&desc));
        ASSERT_TRUE(kernel->getImmutableData()->getDescriptor().payloadMappings.explicitArgs[0].template is<NEO::ArgDescriptor::argTPointer>());
        kernels.push_back(std::move(kernel));
    }
    const auto argCount = kernels[0]->getImmutableData()->getDescriptor().payloadMappings.explicitArgs.size();

    const ze_group_size_t groupSize = {1u, 1u, 1u};
    std::atomic_bool launchesDone = false;
    std::atomic<uint32_t> startedThreads = 0;
    const auto waitForAllThreads = [&]() {
        startedThreads++;
        while (startedThreads < launchingThreadCount + 1) {
            std::this_thread::yield();
        }
    };
    std::atomic<uint32_t> failedLaunches = 0;

    std::thread allocatingThread([&]() {
        waitForAllThreads();
        while (!launchesDone) {
            auto ptr = svmAllocsManager->createSVMAlloc(4096, allocationProperties, context->rootDeviceIndices, context->deviceBitfields);
            svmAllocsManager->freeSVMAlloc(ptr, true);
        }
    });

    std::vector<std::thread> launchingThreads;
    for (uint32_t threadIndex = 0; threadIndex < launchingThreadCount; threadIndex++) {
        launchingThreads.emplace_back([&, threadIndex]() {
            auto &kernel = *kernels[threadIndex];
            waitForAllThreads();
            for (uint32_t iteration = 0; iteration < iterationCount; iteration++) {
                std::vector<void *> arguments(argCount, &usmPointers[(iteration + threadIndex) % usmPointers.size()]);
                if (CommandList::setKernelState(&kernel, groupSize, arguments.data()) != ZE_RESULT_SUCCESS) {
                    failedLaunches++;
                }
            }
        });
    }
    for (auto &thread : launchingThreads) {
        thread.join();
    }
    launchesDone = true;
    allocatingThread.join();

    EXPECT_EQ(0u, failedLaunches);
    for (uint32_t threadIndex = 0; threadIndex < launchingThreadCount; threadIndex++) {
        auto lastPointer = usmPointers[(iterationCount - 1 + threadIndex) % usmPointers.size()];
        EXPECT_EQ(lastPointer, kernels[threadIndex]->privateState.kernelArgInfos[0].value);
        EXPECT_EQ(svmAllocsManager->getSVMAlloc(lastPointer)->getAllocId(), kernels[threadIndex]->privateState.kernelArgInfos[0].allocId);
    }

    kernels.clear();
    for (auto usmPointer : usmPointers) {
        svmAllocsManager->freeSVMAlloc(usmPointer, true);
    }
}

} // namespace ult
} // namespace L0
