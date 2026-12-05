/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/blit_helper.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/helpers/blit_properties.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/string.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/os_interface/product_helper.h"

namespace NEO {

namespace BlitHelperFunctions {
BlitMemoryToAllocationFunc blitMemoryToAllocation = BlitHelper::blitMemoryToAllocation;
BlitMemsetAllocationFunc blitMemsetAllocation = BlitHelper::blitMemsetAllocation;
} // namespace BlitHelperFunctions

namespace {
BlitOperationResult blitMemoryBanks(const Device &device, GraphicsAllocation *memory, size_t offset, const void *hostPtr,
                                    const Vec3<size_t> &size, DeviceBitfield memoryBanks, BlitterConstants::BlitDirection direction) {
    const auto &hwInfo = device.getHardwareInfo();
    if (!hwInfo.capabilityTable.blitterOperationsSupported) {
        return BlitOperationResult::unsupported;
    }

    UNRECOVERABLE_IF(memoryBanks.none());

    auto pRootDevice = device.getRootDevice();

    for (uint8_t tileId = 0u; tileId < 4u; tileId++) {
        if (!memoryBanks.test(tileId)) {
            continue;
        }

        UNRECOVERABLE_IF(!pRootDevice->getDeviceBitfield().test(tileId));
        auto pDeviceForBlit = pRootDevice->getNearestGenericSubDevice(tileId);
        auto bcsEngine = pDeviceForBlit->getInternalLinkCopyEngine();
        if (!bcsEngine) {
            return BlitOperationResult::unsupported;
        }

        bcsEngine->commandStreamReceiver->initializeResourcesAndDirectSubmission(device.getPreemptionMode());
        BlitPropertiesContainer blitPropertiesContainer;
        blitPropertiesContainer.push_back(
            BlitProperties::constructPropertiesForReadWrite(direction,
                                                            *bcsEngine->commandStreamReceiver, memory, nullptr,
                                                            hostPtr,
                                                            (memory->getGpuAddress() + offset),
                                                            0, 0, 0, size, 0, 0, 0, 0));
        BlitHelper::setupQueueSwitchPoints(blitPropertiesContainer.back(), pDeviceForBlit->getRootDeviceEnvironmentRef(), false);

        const auto newTaskCount = bcsEngine->commandStreamReceiver->flushBcsTask(blitPropertiesContainer, true, *pDeviceForBlit);
        if (newTaskCount == CompletionStamp::gpuHang) {
            return BlitOperationResult::gpuHang;
        }
        if (direction == BlitterConstants::BlitDirection::bufferToHostPtr) {
            break; // every bank holds the same content, reading one is enough
        }
    }

    return BlitOperationResult::success;
}
} // namespace

BlitOperationResult BlitHelper::blitMemoryToAllocation(const Device &device, GraphicsAllocation *memory, size_t offset, const void *hostPtr,
                                                       const Vec3<size_t> &size) {
    auto memoryBanks = memory->storageInfo.getMemoryBanks();
    return blitMemoryToAllocationBanks(device, memory, offset, hostPtr, size, memoryBanks);
}

BlitOperationResult BlitHelper::blitMemoryToAllocationBanks(const Device &device, GraphicsAllocation *memory, size_t offset, const void *hostPtr,
                                                            const Vec3<size_t> &size, DeviceBitfield memoryBanks) {
    return blitMemoryBanks(device, memory, offset, hostPtr, size, memoryBanks, BlitterConstants::BlitDirection::hostPtrToBuffer);
}

BlitOperationResult BlitHelper::blitMemoryFromAllocation(const Device &device, GraphicsAllocation *memory, size_t offset, void *hostPtr,
                                                         const Vec3<size_t> &size) {
    return blitMemoryBanks(device, memory, offset, hostPtr, size, memory->storageInfo.getMemoryBanks(), BlitterConstants::BlitDirection::bufferToHostPtr);
}

BlitOperationResult BlitHelper::blitMemsetAllocation(const Device &device, GraphicsAllocation *memory, size_t offset, int value, size_t size) {
    auto memoryBanks = memory->storageInfo.getMemoryBanks();
    return blitMemsetAllocationBanks(device, memory, offset, value, size, memoryBanks);
}

BlitOperationResult BlitHelper::blitMemsetAllocationBanks(const Device &device, GraphicsAllocation *memory, size_t offset, int value,
                                                          size_t size, DeviceBitfield memoryBanks) {
    const auto &hwInfo = device.getHardwareInfo();
    if (!hwInfo.capabilityTable.blitterOperationsSupported) {
        return BlitOperationResult::unsupported;
    }

    UNRECOVERABLE_IF(memoryBanks.none());

    auto pRootDevice = device.getRootDevice();

    uint8_t byteValue = static_cast<uint8_t>(value);
    uint32_t patternToCommand[4] = {};
    memcpy_s(patternToCommand, sizeof(patternToCommand), &byteValue, 1);

    for (uint8_t tileId = 0u; tileId < 4u; tileId++) {
        if (!memoryBanks.test(tileId)) {
            continue;
        }

        UNRECOVERABLE_IF(!pRootDevice->getDeviceBitfield().test(tileId));
        auto pDeviceForBlit = pRootDevice->getNearestGenericSubDevice(tileId);
        auto bcsEngine = pDeviceForBlit->getInternalLinkCopyEngine();
        if (!bcsEngine) {
            return BlitOperationResult::unsupported;
        }

        bcsEngine->commandStreamReceiver->initializeResourcesAndDirectSubmission(device.getPreemptionMode());
        BlitPropertiesContainer blitPropertiesContainer;
        blitPropertiesContainer.push_back(
            BlitProperties::constructPropertiesForMemoryFill(
                memory, 0, size, patternToCommand, 1, offset));
        BlitHelper::setupQueueSwitchPoints(blitPropertiesContainer.back(), pDeviceForBlit->getRootDeviceEnvironmentRef(), false);

        const auto newTaskCount = bcsEngine->commandStreamReceiver->flushBcsTask(blitPropertiesContainer, true, *pDeviceForBlit);
        if (newTaskCount == CompletionStamp::gpuHang) {
            return BlitOperationResult::gpuHang;
        }
    }

    return BlitOperationResult::success;
}

bool BlitHelper::isQueueSwitchPointAfterBlitRequired(const RootDeviceEnvironment &rootDeviceEnvironment) {
    if (debugManager.flags.ProgramQueueSwitchPointAfterBlit.get() != -1) {
        return debugManager.flags.ProgramQueueSwitchPointAfterBlit.get() == 1;
    }
    const auto &productHelper = rootDeviceEnvironment.getProductHelper();
    const auto &gfxCoreHelper = rootDeviceEnvironment.getHelper<GfxCoreHelper>();
    return gfxCoreHelper.areSecondaryContextsSupported() && !productHelper.isDedicatedHighPriorityCopyEngineSupported();
}

bool BlitHelper::isQueueSwitchPointAfterBlitProgrammingRequired(const RootDeviceEnvironment &rootDeviceEnvironment, bool highPriority, bool reusableCommandBuffer) {
    if (highPriority || !isQueueSwitchPointAfterBlitRequired(rootDeviceEnvironment)) {
        return false;
    }
    return debugManager.flags.ProgramQueueSwitchPointAfterBlit.get() == 1 || reusableCommandBuffer || rootDeviceEnvironment.isHighPriorityCopyContextInUse();
}

void BlitHelper::setupQueueSwitchPoints(BlitProperties &blitProperties, RootDeviceEnvironment &rootDeviceEnvironment, bool reusableCommandBuffer) {
    blitProperties.queueSwitchPointsRequired = isQueueSwitchPointAfterBlitProgrammingRequired(rootDeviceEnvironment, blitProperties.highPriority, reusableCommandBuffer);
    if (!blitProperties.queueSwitchPointsRequired) {
        return;
    }
    rootDeviceEnvironment.initDummyAllocation();
    blitProperties.queueSwitchPointPollAllocation = rootDeviceEnvironment.getDummyAllocation();
}

} // namespace NEO
