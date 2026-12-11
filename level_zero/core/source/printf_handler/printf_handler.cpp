/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/printf_handler/printf_handler.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/device/device.h"
#include "shared/source/helpers/blit_helper.h"
#include "shared/source/helpers/blit_properties.h"
#include "shared/source/memory_manager/allocation_properties.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/program/print_formatter.h"

#include "level_zero/core/source/device/device.h"

namespace L0 {

NEO::GraphicsAllocation *PrintfHandler::createPrintfBuffer(Device *device) {
    NEO::AllocationProperties properties(
        device->getRootDeviceIndex(), PrintfHandler::printfBufferSize, NEO::AllocationType::printfSurface, device->getNEODevice()->getDeviceBitfield());
    properties.alignment = MemoryConstants::pageSize64k;

    DEBUG_BREAK_IF(device->getNEODevice()->getProductHelper().is2MBLocalMemAlignmentEnabled() &&
                   !isAligned(properties.size, MemoryConstants::pageSize2M));

    auto allocation = device->getNEODevice()->getMemoryManager()->allocateGraphicsMemoryWithProperties(properties);

    *reinterpret_cast<uint32_t *>(allocation->getUnderlyingBuffer()) =
        PrintfHandler::printfSurfaceInitialDataSize;
    return allocation;
}

void PrintfHandler::printOutput(NEO::GraphicsAllocation *printfBuffer, Device *device, bool useInternalBlitter,
                                uint32_t &alreadyPrintedSize) {
    auto printfOutputBuffer = static_cast<uint8_t *>(printfBuffer->getUnderlyingBuffer());
    auto printfOutputSize = static_cast<uint32_t>(printfBuffer->getUnderlyingBufferSize());
    std::unique_ptr<uint8_t[]> printfOutputTemporary;

    if (useInternalBlitter) {
        auto selectedDevice = device->getNEODevice()->getNearestGenericSubDevice(0);
        auto bcsEngine = selectedDevice->getInternalLinkCopyEngine();

        if (bcsEngine) {
            printfOutputTemporary = std::make_unique<uint8_t[]>(printfOutputSize);
            printfOutputBuffer = printfOutputTemporary.get();

            NEO::BlitPropertiesContainer blitPropertiesContainer;
            blitPropertiesContainer.push_back(
                NEO::BlitProperties::constructPropertiesForReadWrite(BlitterConstants::BlitDirection::bufferToHostPtr,
                                                                     *bcsEngine->commandStreamReceiver, printfBuffer, nullptr,
                                                                     printfOutputBuffer,
                                                                     printfBuffer->getGpuAddress(),
                                                                     0, 0, 0, Vec3<size_t>(printfOutputSize, 0, 0), 0, 0, 0, 0));
            blitPropertiesContainer.back().queueSwitchPointsRequired = NEO::BlitHelper::isQueueSwitchPointAfterBlitProgrammingRequired(selectedDevice->getRootDeviceEnvironment(), false, false);

            const auto newTaskCount = bcsEngine->commandStreamReceiver->flushBcsTask(blitPropertiesContainer, true, *selectedDevice);
            if (newTaskCount == NEO::CompletionStamp::gpuHang) {
                PRINT_STRING(NEO::debugManager.flags.PrintDebugMessages.get(), stderr, "Failed to copy printf buffer.\n", "");
                printfOutputBuffer = static_cast<uint8_t *>(printfBuffer->getUnderlyingBuffer());
            }
        }
    }

    uint32_t bytesWritten = *reinterpret_cast<const uint32_t *>(printfOutputBuffer); // NOLINT(clang-analyzer-core.uninitialized.Assign)
    bytesWritten = std::min(bytesWritten, printfOutputSize);
    if (bytesWritten <= alreadyPrintedSize) {
        return;
    }

    NEO::PrintFormatter printfFormatter{
        printfOutputBuffer,
        printfOutputSize};
    printfFormatter.setStartParsingOffset(alreadyPrintedSize);
    printfFormatter.printKernelOutput();

    alreadyPrintedSize = bytesWritten;

    // Rewind only when full: the GPU has stopped writing, so this cannot race a live launch.
    if (bytesWritten + sizeof(uint64_t) > printfOutputSize) {
        rewindPrintfBuffer(printfBuffer, device, useInternalBlitter);
        alreadyPrintedSize = 0;
    }
}

void PrintfHandler::rewindPrintfBuffer(NEO::GraphicsAllocation *printfBuffer, Device *device, bool useInternalBlitter) {
    uint32_t initialValue = PrintfHandler::printfSurfaceInitialDataSize;

    if (useInternalBlitter) {
        auto selectedDevice = device->getNEODevice()->getNearestGenericSubDevice(0);
        auto bcsEngine = selectedDevice->getInternalLinkCopyEngine();

        if (bcsEngine) {
            NEO::BlitPropertiesContainer blitPropertiesContainer;
            blitPropertiesContainer.push_back(
                NEO::BlitProperties::constructPropertiesForReadWrite(BlitterConstants::BlitDirection::hostPtrToBuffer,
                                                                     *bcsEngine->commandStreamReceiver, printfBuffer, nullptr,
                                                                     &initialValue,
                                                                     printfBuffer->getGpuAddress(),
                                                                     0, 0, 0, Vec3<size_t>(sizeof(initialValue), 0, 0), 0, 0, 0, 0));
            blitPropertiesContainer.back().queueSwitchPointsRequired = NEO::BlitHelper::isQueueSwitchPointAfterBlitProgrammingRequired(selectedDevice->getRootDeviceEnvironment(), false, false);

            auto newTaskCount = bcsEngine->commandStreamReceiver->flushBcsTask(blitPropertiesContainer, true, *selectedDevice);
            if (newTaskCount != NEO::CompletionStamp::gpuHang) {
                return;
            }
        }
    }

    *reinterpret_cast<uint32_t *>(printfBuffer->getUnderlyingBuffer()) = initialValue;
}

size_t PrintfHandler::getPrintBufferSize() {
    return PrintfHandler::printfBufferSize;
}

} // namespace L0
