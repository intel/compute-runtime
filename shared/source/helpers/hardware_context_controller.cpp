/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/hardware_context_controller.h"

#include "shared/source/aub/aub_helper.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/os_interface/os_context.h"
#include "shared/source/utilities/host_clock.h"

#include "aubstream/allocation_params.h"
#include "aubstream/aubstream.h"

#include <algorithm>
using namespace NEO;

HardwareContextController::HardwareContextController(OsContext &osContext, uint32_t flags) : osContext(osContext), flags(flags) {}

void HardwareContextController::createHardwareContexts(aub_stream::AubManager &aubManager) {
    auto deviceBitfield = osContext.getDeviceBitfield();
    for (uint32_t deviceIndex = 0; deviceIndex < deviceBitfield.size(); deviceIndex++) {
        if (deviceBitfield.test(deviceIndex)) {
            aub_stream::CreateHardwareContext3Params params = {};

            params.device = deviceIndex;
            params.engine = osContext.getEngineType();
            params.flags = flags;
            params.contextId = osContext.getContextId();
            params.primaryContextId = aub_stream::hardwareContextId::invalidContextId;
            params.priority = 0;
            if (osContext.hasHwPriority()) {
                params.priority = static_cast<uint32_t>(osContext.getHwPriority());

                // clear priority flags
                params.flags &= ~(aub_stream::hardwareContextFlags::highPriority | aub_stream::hardwareContextFlags::lowPriority);
            } else {
                params.priority = osContext.isHighPriority() ? 2 : 1;
            }

            if (osContext.getPrimaryContext()) {
                params.primaryContextId = osContext.getPrimaryContext()->getContextId();
            }
            hardwareContexts.emplace_back(aubManager.createHardwareContext3(&params.header));
        }
    }
}

void HardwareContextController::initialize() {
    for (auto &hardwareContext : hardwareContexts) {
        hardwareContext->initialize();
    }
    for (const auto &additionalMmio : AubHelper::getAdditionalMmioList()) {
        this->writeMMIO(additionalMmio.first, additionalMmio.second);
    }
}

void HardwareContextController::pollForCompletion() {
    for (auto &hardwareContext : hardwareContexts) {
        hardwareContext->pollForCompletion();
    }
}

bool HardwareContextController::pollForCompletionWithTimeout(uint32_t timeoutMs) {
    const auto pollStartTime = HostClock::getCurrentTimeInNs();
    auto remainingMs = timeoutMs;
    for (auto &hardwareContext : hardwareContexts) {
        if (!hardwareContext->pollForCompletionWithTimeout(remainingMs)) {
            return false;
        }
        const auto elapsedMs = HostClock::getElapsedTimeInMs(pollStartTime, HostClock::getCurrentTimeInNs());
        remainingMs = static_cast<uint32_t>(std::clamp<int64_t>(static_cast<int64_t>(timeoutMs) - elapsedMs, 0, timeoutMs));
    }
    return true;
}

void HardwareContextController::resubmitInactiveContexts() {
    for (auto &hardwareContext : hardwareContexts) {
        if (!hardwareContext->isActive()) {
            hardwareContext->resubmit();
        }
    }
}

void HardwareContextController::expectMemory(uint64_t gfxAddress, const void *srcAddress, size_t length, uint32_t compareOperation) {
    for (auto &hardwareContext : hardwareContexts) {
        hardwareContext->expectMemory(gfxAddress, srcAddress, length, compareOperation);
    }
}

void HardwareContextController::submit(uint64_t batchBufferGpuAddress, const void *batchBuffer, size_t batchBufferSize,
                                       uint32_t memoryBank, uint64_t entryBits, bool overrideRingHead) {
    for (auto &hardwareContext : hardwareContexts) {
        hardwareContext->submitBatchBuffer(batchBufferGpuAddress, overrideRingHead);
    }
}

void HardwareContextController::writeMemory(aub_stream::AllocationParams &allocationParams) {
    if (hardwareContexts.size() == 1u) {
        hardwareContexts.at(0)->writeMemory2(allocationParams);
        return;
    }

    aub_stream::AllocationParams clonedParams = allocationParams;

    for (auto bankId = 0u; bankId < hardwareContexts.size(); bankId++) {
        auto &hardwareContext = hardwareContexts.at(bankId);

        auto selectedBank = allocationParams.memoryBanks & (1 << bankId);
        UNRECOVERABLE_IF(selectedBank == 0);

        clonedParams.memoryBanks = selectedBank;
        hardwareContext->writeMemory2(clonedParams);
    }
}

void HardwareContextController::writeMMIO(uint32_t offset, uint32_t value) {
    hardwareContexts[0]->writeMMIO(offset, value);
}

void HardwareContextController::dumpBufferBIN(uint64_t gfxAddress, size_t size) {
    hardwareContexts[0]->dumpBufferBIN(gfxAddress, size);
}

void HardwareContextController::dumpSurface(const aub_stream::SurfaceInfo &surfaceInfo) {
    hardwareContexts[0]->dumpSurface(surfaceInfo);
}

void HardwareContextController::readMemory(uint64_t gfxAddress, void *memory, size_t size, uint32_t memoryBanks, size_t pageSize) {
    hardwareContexts[0]->readMemory(gfxAddress, memory, size, memoryBanks, pageSize);
}
