/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/fence/fence.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/utilities/host_wait_timer.h"

#include "level_zero/core/source/cmdqueue/cmdqueue.h"

namespace L0 {
namespace FenceDefinition {
static constexpr TaskCountType fenceNotReady = NEO::CompletionStamp::notReady;
} // namespace FenceDefinition

Fence *Fence::create(CommandQueue *cmdQueue, const ze_fence_desc_t *desc) {
    auto fence = new Fence(cmdQueue);
    fence->reset(!!(desc->flags & ZE_FENCE_FLAG_SIGNALED));
    return fence;
}

ze_result_t Fence::queryStatus(bool blockOnMiss) {
    auto csr = cmdQueue->getCsr();
    cmdQueue->downloadAllocations();

    auto *hostAddr = csr->getTagAddress();

    return csr->testTaskCountReady(hostAddr, taskCount, blockOnMiss) ? ZE_RESULT_SUCCESS : ZE_RESULT_NOT_READY;
}

ze_result_t Fence::assignTaskCountFromCsr() {
    auto csr = cmdQueue->getCsr();
    taskCount = csr->peekTaskCount() + 1;
    return ZE_RESULT_SUCCESS;
}

ze_result_t Fence::reset(bool signaled) {
    if (signaled) {
        taskCount = 0;
    } else {
        taskCount = FenceDefinition::fenceNotReady;
    }
    return ZE_RESULT_SUCCESS;
}

ze_result_t Fence::hostSynchronize(uint64_t timeout) {
    const auto csr = cmdQueue->getCsr();

    if (csr->getType() == NEO::CommandStreamReceiverType::aub) {
        return ZE_RESULT_SUCCESS;
    }

    if (FenceDefinition::fenceNotReady == taskCount) {
        return ZE_RESULT_NOT_READY;
    }

    NEO::HostWaitTimer waitTimer(timeout);
    auto lastHangCheckTime = waitTimer.getStartTime();
    do {
        if (queryStatus(waitTimer.blockOnMiss()) == ZE_RESULT_SUCCESS) {
            cmdQueue->printKernelsPrintfOutput(false);
            cmdQueue->checkAssert();
            return ZE_RESULT_SUCCESS;
        }

        if (csr->checkGpuHangDetected(waitTimer.update(), lastHangCheckTime)) {
            cmdQueue->printKernelsPrintfOutput(true);
            cmdQueue->checkAssert();
            return ZE_RESULT_ERROR_DEVICE_LOST;
        }
    } while (!waitTimer.isExpired());

    return ZE_RESULT_NOT_READY;
}

} // namespace L0
