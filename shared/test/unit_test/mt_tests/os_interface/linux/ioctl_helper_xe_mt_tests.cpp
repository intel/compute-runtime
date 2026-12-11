/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/os_interface/linux/engine_info.h"
#include "shared/source/os_interface/linux/os_context_linux.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/os_interface/linux/xe/mock_drm_xe.h"
#include "shared/test/common/os_interface/linux/xe/mock_ioctl_helper_xe.h"

#include "gtest/gtest.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

using namespace NEO;

TEST(IoctlHelperXeMtTest, givenIoctlHelperXeWhenGemCloseIsCalledThenBindInfoIsProperlyHandled) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    auto drm = DrmMockXe::create(*executionEnvironment.rootDeviceEnvironments[0]);
    auto xeIoctlHelper = static_cast<MockIoctlHelperXe *>(drm->getIoctlHelper());
    ASSERT_NE(nullptr, xeIoctlHelper);
    constexpr uint32_t maxThreads = 10;
    std::thread threads[maxThreads];
    constexpr uint32_t numHandlesPerThread = 10;

    auto totalNumHandles = maxThreads * numHandlesPerThread;

    for (auto i = 0u; i < totalNumHandles; i++) {
        xeIoctlHelper->updateBindInfo(i + 1);
        xeIoctlHelper->updateBindInfo(2 * totalNumHandles + i + 1);
    }
    EXPECT_EQ(2 * totalNumHandles, xeIoctlHelper->bindInfo.size());

    auto closeFunction = [&](uint32_t threadId) {
        for (auto i = 0u; i < numHandlesPerThread; i++) {
            GemClose close = {};
            close.userptr = threadId * numHandlesPerThread + i + 1;
            auto ret = xeIoctlHelper->ioctl(DrmIoctl::gemClose, &close);
            EXPECT_EQ(0, ret);
        }
    };
    for (uint32_t i = 0; i < maxThreads; i++) {
        threads[i] = std::thread(closeFunction, i);
    }
    for (size_t i = 0; i < maxThreads; i++) {
        threads[i].join();
    }
    EXPECT_EQ(totalNumHandles, xeIoctlHelper->bindInfo.size());
    for (auto i = 0u; i < totalNumHandles; i++) {
        EXPECT_EQ(2 * totalNumHandles + i + 1, xeIoctlHelper->bindInfo[i].userptr);
    }
}

struct DrmMockXeExecQueueClassRecorder : public DrmMockXe {
    static auto create(RootDeviceEnvironment &rootDeviceEnvironment) {
        auto drm = std::unique_ptr<DrmMockXeExecQueueClassRecorder>(new DrmMockXeExecQueueClassRecorder{rootDeviceEnvironment});
        drm->initInstance();
        return drm;
    }

    int ioctl(DrmIoctl request, void *arg) override {
        if (request == DrmIoctl::gemContextCreateExt) {
            auto queueCreate = static_cast<drm_xe_exec_queue_create *>(arg);
            auto instances = reinterpret_cast<drm_xe_engine_class_instance *>(queueCreate->instances);
            std::lock_guard<std::mutex> lock(execQueueClassesLock);
            execQueueClasses.emplace_back(std::this_thread::get_id(), instances[0].engine_class);
            return 0;
        }
        return DrmMockXe::ioctl(request, arg);
    }

    std::mutex execQueueClassesLock;
    std::vector<std::pair<std::thread::id, uint16_t>> execQueueClasses;

  protected:
    DrmMockXeExecQueueClassRecorder(RootDeviceEnvironment &rootDeviceEnvironment) : DrmMockXe(rootDeviceEnvironment) {}
};

TEST(IoctlHelperXeMtTest, givenContextsForDifferentEnginesCreatedConcurrentlyWhenCreatingDrmContextsThenEachExecQueueUsesEngineOfItsContext) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get());
    auto &rootDeviceEnvironment = *executionEnvironment.rootDeviceEnvironments[0];
    auto drm = DrmMockXeExecQueueClassRecorder::create(rootDeviceEnvironment);
    auto xeIoctlHelper = static_cast<MockIoctlHelperXe *>(drm->getIoctlHelper());
    xeIoctlHelper->initialize();
    drm->memoryInfoQueried = true;
    drm->queryEngineInfo();

    auto renderEngineType = EngineHelpers::remapEngineTypeToHwSpecific(aub_stream::ENGINE_RCS, rootDeviceEnvironment);
    auto copyEngineType = rootDeviceEnvironment.getProductHelper().getDefaultCopyEngine();
    auto renderEngine = drm->getEngineInfo()->getEngineInstance(0, renderEngineType);
    auto copyEngine = drm->getEngineInfo()->getEngineInstance(0, copyEngineType);
    ASSERT_NE(nullptr, renderEngine);
    ASSERT_NE(nullptr, copyEngine);
    const auto renderEngineClass = renderEngine->engineClass;
    const auto copyEngineClass = copyEngine->engineClass;

    constexpr uint32_t numThreads = 4;
    constexpr uint32_t numContextsPerThread = 25;
    OsContextLinux renderOsContext(*drm, 0, 0u, EngineDescriptorHelper::getDefaultDescriptor({renderEngineType, EngineUsage::regular}));
    OsContextLinux copyOsContext(*drm, 0, 1u, EngineDescriptorHelper::getDefaultDescriptor({copyEngineType, EngineUsage::regular}));

    std::atomic<bool> startCreating = false;
    auto createContexts = [&](OsContextLinux *osContext) {
        while (!startCreating) {
            std::this_thread::yield();
        }
        for (uint32_t i = 0; i < numContextsPerThread; i++) {
            xeIoctlHelper->createDrmContext(*drm, *osContext, 0, 0);
        }
    };

    std::vector<std::thread> threads;
    std::map<std::thread::id, uint16_t> expectedEngineClassPerThread;
    for (uint32_t i = 0; i < numThreads; i++) {
        const bool useRenderContext = (i % 2 == 0);
        threads.emplace_back(createContexts, useRenderContext ? &renderOsContext : &copyOsContext);
        expectedEngineClassPerThread[threads.back().get_id()] = useRenderContext ? renderEngineClass : copyEngineClass;
    }
    startCreating = true;
    for (auto &thread : threads) {
        thread.join();
    }

    ASSERT_EQ(numThreads * numContextsPerThread, drm->execQueueClasses.size());
    for (const auto &[threadId, engineClass] : drm->execQueueClasses) {
        EXPECT_EQ(expectedEngineClassPerThread.at(threadId), engineClass);
    }
}
