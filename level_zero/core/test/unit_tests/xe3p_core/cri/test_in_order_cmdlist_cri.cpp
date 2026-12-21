/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/xe3p_core/hw_cmds_base.h"
#include "shared/test/common/libult/ult_command_stream_receiver.h"

#include "level_zero/core/test/unit_tests/fixtures/in_order_cmd_list_fixture.h"
#include "level_zero/core/test/unit_tests/mocks/mock_image.h"
#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"

#include "per_product_test_definitions.h"

namespace L0 {
namespace ult {

using CriCopyOffloadInOrderTests = CopyOffloadInOrderFixture;
using CriCopyOffloadWriteEngineInOrderTests = CopyOffloadWriteEngineInOrderFixture;

CRITEST_F(CriCopyOffloadInOrderTests, givenFailedDeferredStateInitOfCopyOffloadCsrWhenAppendingToLowPriorityInOrderImmCmdListThenErrorIsReturnedBeforeCounterIsAdvanced) {
    auto immCmdList = createImmCmdListWithOffloadHint<FamilyType::gfxCoreFamily>(ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW);
    ASSERT_NE(nullptr, immCmdList);
    auto copyQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    ASSERT_NE(nullptr, copyQueue);
    ASSERT_TRUE(copyQueue->getCsr()->isStateInitSubmissionDeferred());
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(copyQueue->getCsr());
    auto copyPrimaryCsr = copyCsr->primaryCsr ? static_cast<UltCommandStreamReceiver<FamilyType> *>(copyCsr->primaryCsr) : copyCsr;

    copyPrimaryCsr->initializeDeviceWithFirstSubmissionResult = NEO::SubmissionStatus::outOfMemory;
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    copyPrimaryCsr->initializeDeviceWithFirstSubmissionResult.reset();
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    ze_copy_region_t region = {0, 0, 0, sizeof(copyData1), 1, 1};
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendMemoryCopyRegion(&copyData1, &region, sizeof(copyData1), 0, &copyData2, &region, sizeof(copyData2), 0, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendMemoryFill(&copyData1, &copyData2, 1, sizeof(copyData1), nullptr, 0, nullptr, copyParams));

    auto image = std::make_unique<WhiteBox<::L0::ImageCoreFamily<FamilyType::gfxCoreFamily>>>();
    ze_image_desc_t desc = {ZE_STRUCTURE_TYPE_IMAGE_DESC};
    desc.type = ZE_IMAGE_TYPE_2D;
    desc.width = 1;
    desc.height = 1;
    desc.depth = 1;
    ASSERT_EQ(ZE_RESULT_SUCCESS, image->initialize(device, &desc));
    static_cast<MemoryAllocation *>(image->getAllocation())->overrideMemoryPool(NEO::MemoryPool::system64KBPages);
    ze_image_region_t imageRegion = {0, 0, 0, 1, 1, 1};
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendImageCopyToMemoryExt(&copyData1, image->toHandle(), &imageRegion, 0, 0, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendImageCopyFromMemoryExt(image->toHandle(), &copyData2, &imageRegion, 0, 0, nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendImageCopyRegion(image->toHandle(), image->toHandle(), &imageRegion, &imageRegion, nullptr, 0, nullptr, copyParams));

    EXPECT_EQ(1u, copyPrimaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, copyCsr->peekTaskCount());
    EXPECT_EQ(0u, immCmdList->getInOrderExecInfo()->getCounterValue());
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->hostSynchronize(0));
}

CRITEST_F(CriCopyOffloadInOrderTests, givenFailedCopyOffloadInitWhenSynchronizingBothQueuesWithBarrierThenNoWorkIsSubmitted) {
    auto immCmdList = createImmCmdListWithOffloadHint<FamilyType::gfxCoreFamily>(ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW);
    ASSERT_NE(nullptr, immCmdList);
    auto copyQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    ASSERT_NE(nullptr, copyQueue);
    ASSERT_TRUE(copyQueue->getCsr()->isStateInitSubmissionDeferred());
    immCmdList->inOrderExecInfo.reset();
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(copyQueue->getCsr());
    auto primary = copyCsr->primaryCsr ? static_cast<UltCommandStreamReceiver<FamilyType> *>(copyCsr->primaryCsr) : copyCsr;
    primary->initializeDeviceWithFirstSubmissionResult = NEO::SubmissionStatus::outOfMemory;
    CmdListWaitEventParameters waitEventsParameters{};
    CmdListSignalEventParameters signalEventParameters{};
    auto eventPool = createEvents<FamilyType>(1, false);
    auto waitEvent = events[0]->toHandle();
    EXPECT_EQ(ZE_RESULT_ERROR_OUT_OF_DEVICE_MEMORY, immCmdList->appendBarrier(nullptr, 1, &waitEvent, waitEventsParameters, signalEventParameters));
    EXPECT_EQ(0u, copyCsr->peekTaskCount());
    EXPECT_EQ(0u, immCmdList->cmdQImmediate->getTaskCount());
}

CRITEST_F(CriCopyOffloadInOrderTests, givenLowPriorityInOrderImmCmdListWithCopyOffloadWhenAppendingKernelThenCopyOffloadStateInitIsDeferredUntilFirstCopy) {
    auto immCmdList = createImmCmdListWithOffloadHint<FamilyType::gfxCoreFamily>(ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW);
    ASSERT_NE(nullptr, immCmdList);
    auto copyQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    ASSERT_NE(nullptr, copyQueue);
    ASSERT_TRUE(copyQueue->getCsr()->isStateInitSubmissionDeferred());
    auto copyCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(copyQueue->getCsr());
    auto copyPrimaryCsr = copyCsr->primaryCsr ? static_cast<UltCommandStreamReceiver<FamilyType> *>(copyCsr->primaryCsr) : copyCsr;

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendLaunchKernel(kernel->toHandle(), groupCount, nullptr, 0, nullptr, launchParams));
    EXPECT_EQ(0u, copyPrimaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, copyCsr->peekTaskCount());

    EXPECT_EQ(ZE_RESULT_ERROR_INVALID_SIZE, immCmdList->appendMemoryFill(&copyData1, &copyData2, 0, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(0u, copyPrimaryCsr->initializeDeviceWithFirstSubmissionCalled);

    constexpr auto copySize = BlitterConstants::maxD2DBcsCopySize + 1;
    auto src = allocDeviceMem(copySize);
    auto dst = allocDeviceMem(copySize);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(dst, src, copySize, nullptr, 0, nullptr, copyParams));
    EXPECT_FALSE(copyParams.copyOffloadAllowed);
    EXPECT_EQ(0u, copyPrimaryCsr->initializeDeviceWithFirstSubmissionCalled);

    const size_t patternSizeKeptOnCompute = immCmdList->maxFillPatternSizeForCopyEngine + 1;
    auto fillData = allocHostMem(patternSizeKeptOnCompute * 2);
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryFill(fillData, fillData, patternSizeKeptOnCompute, patternSizeKeptOnCompute, nullptr, 0, nullptr, copyParams));
    EXPECT_FALSE(copyParams.copyOffloadAllowed);
    EXPECT_EQ(0u, copyPrimaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, copyCsr->peekTaskCount());

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(&copyData1, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(1u, copyPrimaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_NE(0u, copyCsr->peekTaskCount());

    context->freeMem(src);
    context->freeMem(dst);
    context->freeMem(fillData);
}

CRITEST_F(CriCopyOffloadWriteEngineInOrderTests, givenLowPriorityInOrderImmCmdListWithCopyOffloadWriteQueueWhenCopyingToDeviceMemoryThenOnlyReadQueueStateInitIsSubmitted) {
    auto immCmdList = createImmCmdListWithOffloadHint<FamilyType::gfxCoreFamily>(ZE_COMMAND_QUEUE_PRIORITY_PRIORITY_LOW);
    ASSERT_NE(nullptr, immCmdList);
    auto readQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadReadIndex];
    auto writeQueue = immCmdList->cmdQImmediateCopyOffload[DualStreamCopyOffload::copyOffloadWriteIndex];
    ASSERT_NE(nullptr, readQueue);
    ASSERT_NE(nullptr, writeQueue);
    ASSERT_TRUE(readQueue->getCsr()->isStateInitSubmissionDeferred());
    ASSERT_TRUE(writeQueue->getCsr()->isStateInitSubmissionDeferred());
    auto readCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(readQueue->getCsr());
    auto writeCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(writeQueue->getCsr());
    auto writePrimaryCsr = writeCsr->primaryCsr ? static_cast<UltCommandStreamReceiver<FamilyType> *>(writeCsr->primaryCsr) : writeCsr;

    auto mainCsr = static_cast<UltCommandStreamReceiver<FamilyType> *>(immCmdList->getCsr(false));
    auto mainPrimaryCsr = mainCsr->primaryCsr ? static_cast<UltCommandStreamReceiver<FamilyType> *>(mainCsr->primaryCsr) : mainCsr;
    auto deviceMem = allocDeviceMem(sizeof(copyData1));
    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(deviceMem, &copyData2, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(0u, mainPrimaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_NE(0u, readCsr->peekTaskCount());
    EXPECT_EQ(0u, writePrimaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_EQ(0u, writeCsr->peekTaskCount());

    EXPECT_EQ(ZE_RESULT_SUCCESS, immCmdList->appendMemoryCopy(&copyData1, deviceMem, sizeof(copyData1), nullptr, 0, nullptr, copyParams));
    EXPECT_EQ(1u, writePrimaryCsr->initializeDeviceWithFirstSubmissionCalled);
    EXPECT_NE(0u, writeCsr->peekTaskCount());

    context->freeMem(deviceMem);
}

} // namespace ult
} // namespace L0
