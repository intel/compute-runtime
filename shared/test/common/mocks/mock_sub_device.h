/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/device/sub_device.h"
#include "shared/test/common/mocks/mock_device.h"

namespace NEO {
struct MockSubDevice : public SubDevice {
    using Device::allEngines;
    using Device::createEngines;
    using Device::lowPrioritySecondaryEngines;
    using Device::secondaryEngines;
    using Device::tryGetInternalSecondaryEngine;
    using SubDevice::getDeviceBitfield;
    using SubDevice::getGlobalMemorySize;
    using SubDevice::SubDevice;

    ~MockSubDevice() override;

    MockSubDevice(ExecutionEnvironment *executionEnvironment, uint32_t subDeviceIndex, Device &rootDevice) : SubDevice(executionEnvironment, subDeviceIndex, rootDevice) {
        this->deferredImmediateCmdListEnabled = false;
    }

    std::unique_ptr<CommandStreamReceiver> createCommandStreamReceiver() const override;
    static decltype(&createCommandStream) createCommandStreamReceiverFunc;

    bool failOnCreateEngine = false;
    bool pollForCompletionCalled = false;

    bool createEngine(EngineTypeUsage engineTypeUsage) override;
    void pollForCompletion() override {
        pollForCompletionCalled = true;
        Device::pollForCompletion();
    }

    bool queryPeerAccess(Device &peerDevice, GraphicsAllocation **probeAllocPtr, uint64_t *handle) override {
        return invokeMockQueryPeerAccess(*this, queryPeerAccessFunc, peerDevice, probeAllocPtr, handle);
    }
    bool isDeferredImmediateCmdListEnabled() const override;

    MockQueryPeerAccessFunc queryPeerAccessFunc;
};
} // namespace NEO
