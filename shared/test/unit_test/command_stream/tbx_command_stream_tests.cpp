/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/aub_mem_dump/aub_alloc_dump.h"
#include "shared/source/command_stream/aub_command_stream_receiver.h"
#include "shared/source/command_stream/command_stream_receiver_with_aub_dump.h"
#include "shared/source/command_stream/command_stream_receiver_with_aub_dump.inl"
#include "shared/source/command_stream/tbx_command_stream_receiver_hw.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/gmm_helper/gmm_helper.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/helpers/engine_node_helper.h"
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/helpers/hardware_context_controller.h"
#include "shared/source/helpers/options.h"
#include "shared/source/helpers/ptr_math.h"
#include "shared/source/memory_manager/memory_banks.h"
#include "shared/source/memory_manager/os_agnostic_memory_manager.h"
#include "shared/source/memory_manager/unified_memory_properties.h"
#include "shared/source/os_interface/os_thread.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/page_fault_manager/cpu_page_fault_manager.h"
#include "shared/source/utilities/shared_pool_allocation.h"
#include "shared/test/common/fixtures/cpu_page_fault_manager_tests_fixture.h"
#include "shared/test/common/fixtures/device_fixture.h"
#include "shared/test/common/fixtures/mock_aub_center_fixture.h"
#include "shared/test/common/fixtures/tbx_command_stream_fixture.h"
#include "shared/test/common/helpers/batch_buffer_helper.h"
#include "shared/test/common/helpers/debug_manager_state_restore.h"
#include "shared/test/common/helpers/engine_descriptor_helper.h"
#include "shared/test/common/helpers/stream_capture.h"
#include "shared/test/common/helpers/variable_backup.h"
#include "shared/test/common/mocks/mock_allocation_properties.h"
#include "shared/test/common/mocks/mock_aub_center.h"
#include "shared/test/common/mocks/mock_aub_manager.h"
#include "shared/test/common/mocks/mock_aub_memory_operations_handler.h"
#include "shared/test/common/mocks/mock_aub_subcapture_manager.h"
#include "shared/test/common/mocks/mock_device.h"
#include "shared/test/common/mocks/mock_execution_environment.h"
#include "shared/test/common/mocks/mock_gmm.h"
#include "shared/test/common/mocks/mock_graphics_allocation.h"
#include "shared/test/common/mocks/mock_os_context.h"
#include "shared/test/common/mocks/mock_tbx_csr.h"
#include "shared/test/common/test_macros/hw_test.h"
#include "shared/test/unit_test/direct_submission/direct_submission_controller_mock.h"

#include <cstdint>
#include <span>

using namespace NEO;

namespace NEO {
extern TbxCommandStreamReceiverCreateFunc tbxCommandStreamReceiverFactory[NEO::maxCoreEnumValue];
} // namespace NEO

struct TbxFixture : public TbxCommandStreamFixture,
                    public DeviceFixture,
                    public MockAubCenterFixture {

    using TbxCommandStreamFixture::setUp;

    TbxFixture() : MockAubCenterFixture(CommandStreamReceiverType::tbx) {}

    void setUp() {
        DeviceFixture::setUp();
        setMockAubCenter(*pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]);
        TbxCommandStreamFixture::setUp(pDevice);
        MockAubCenterFixture::setUp();
    }

    void tearDown() {
        MockAubCenterFixture::tearDown();
        TbxCommandStreamFixture::tearDown();
        DeviceFixture::tearDown();
    }
};

using TbxCommandStreamTests = Test<TbxFixture>;
using TbxCommandSteamSimpleTest = TbxCommandStreamTests;

template <typename GfxFamily>
struct MockTbxCsrToTestDumpTbxNonWritable : public TbxCommandStreamReceiverHw<GfxFamily> {
    using TbxCommandStreamReceiverHw<GfxFamily>::TbxCommandStreamReceiverHw;
    using TbxCommandStreamReceiverHw<GfxFamily>::dumpTbxNonWritable;

    bool writeMemory(GraphicsAllocation &gfxAllocation, bool isChunkCopy, uint64_t gpuVaChunkOffset, size_t chunkSize) override {
        return true;
    }
};

TEST(TbxCommandStreamReceiverTest, givenNullFactoryEntryWhenTbxCsrIsCreatedThenNullptrIsReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    GFXCORE_FAMILY family = executionEnvironment->rootDeviceEnvironments[0]->getHardwareInfo()->platform.eRenderCoreFamily;
    VariableBackup<TbxCommandStreamReceiverCreateFunc> tbxCsrFactoryBackup(&tbxCommandStreamReceiverFactory[family]);

    tbxCommandStreamReceiverFactory[family] = nullptr;

    CommandStreamReceiver *csr = TbxCommandStreamReceiver::create("", false, *executionEnvironment, 0, 1);
    EXPECT_EQ(nullptr, csr);
}

TEST(TbxCommandStreamReceiverTest, givenTbxCommandStreamReceiverWhenItIsCreatedWithWrongGfxCoreFamilyThenNullPointerShouldBeReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    auto hwInfo = executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo();

    hwInfo->platform.eRenderCoreFamily = GFXCORE_FAMILY_FORCE_ULONG; // wrong gfx core family

    CommandStreamReceiver *csr = TbxCommandStreamReceiver::create("", false, *executionEnvironment, 0, 1);
    EXPECT_EQ(nullptr, csr);
}

TEST(TbxCommandStreamReceiverTest, givenTbxCommandStreamReceiverWhenTypeIsCheckedThenTbxCsrIsReturned) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->initializeMemoryManager();
    std::unique_ptr<CommandStreamReceiver> csr(TbxCommandStreamReceiver::create("", false, *executionEnvironment, 0, 1));
    EXPECT_NE(nullptr, csr);
    EXPECT_EQ(CommandStreamReceiverType::tbx, csr->getType());
}

using TbxCommandStreamReceiverHwTest = ::testing::Test;

HWTEST_F(TbxCommandStreamReceiverHwTest, givenTbxCsrWhenHardwareContextIsCreatedThenTbxStreamInCsrIsNotInitialized) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->initializeMemoryManager();
    std::unique_ptr<CommandStreamReceiver> tbxCsr(TbxCommandStreamReceiver::create("", false, *executionEnvironment, 0, 1));
    EXPECT_NE(nullptr, tbxCsr);

    EXPECT_FALSE(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(tbxCsr.get())->streamInitialized);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenMakeResidentIsCalledForGraphicsAllocationThenItShouldPushAllocationForResidencyToCsr) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, graphicsAllocation);

    auto currResidencyAllocationsSize = tbxCsr->getResidencyAllocations().size();

    tbxCsr->makeResident(*graphicsAllocation);

    EXPECT_EQ(currResidencyAllocationsSize + 1, tbxCsr->getResidencyAllocations().size());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

TEST(TbxCommandStreamReceiverTest, givenTbxCommandStreamReceiverWhenAskingForSkipResourceCleanupThenReturnTrue) {
    auto executionEnvironment = std::make_unique<MockExecutionEnvironment>();
    executionEnvironment->initializeMemoryManager();
    std::unique_ptr<CommandStreamReceiver> csr(TbxCommandStreamReceiver::create("", false, *executionEnvironment, 0, 1));
    EXPECT_NE(nullptr, csr);
    EXPECT_TRUE(csr->skipResourceCleanup());
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenItIsCreatedWithAubDumpAndAubCaptureFileNameHasBeenSpecifiedThenItShouldBeUsedToOpenTheFileWithAubCapture) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.AUBDumpCaptureFileName.set("aubcapture_file_name.aub");

    using TbxCsrWithAubDump = CommandStreamReceiverWithAUBDump<TbxCommandStreamReceiverHw<FamilyType>>;
    std::unique_ptr<TbxCsrWithAubDump> tbxCsrWithAubDump(static_cast<TbxCsrWithAubDump *>(
        TbxCommandStreamReceiverHw<FamilyType>::create("aubfile", true, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield())));

    EXPECT_TRUE(tbxCsrWithAubDump->aubManager->isOpen());
    EXPECT_STREQ("aubcapture_file_name.aub", tbxCsrWithAubDump->aubManager->getFileName().c_str());
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenMakeResidentHasAlreadyBeenCalledForGraphicsAllocationThenItShouldNotPushAllocationForResidencyAgainToCsr) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, graphicsAllocation);
    auto currResidencyAllocationsSize = tbxCsr->getResidencyAllocations().size();

    tbxCsr->makeResident(*graphicsAllocation);

    EXPECT_EQ(currResidencyAllocationsSize + 1, tbxCsr->getResidencyAllocations().size());

    tbxCsr->makeResident(*graphicsAllocation);

    EXPECT_EQ(currResidencyAllocationsSize + 1, tbxCsr->getResidencyAllocations().size());

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenWriteMemoryIsCalledForGraphicsAllocationWithNonZeroSizeThenItShouldReturnTrue) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    tbxCsr->initializeEngine();
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, graphicsAllocation);

    EXPECT_TRUE(tbxCsr->writeMemory(*graphicsAllocation));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenWriteMemoryIsCalledWithGraphicsAllocationThatIsOnlyOneTimeWriteableThenGraphicsAllocationIsUpdated) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    tbxCsr->initializeEngine();
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});
    ASSERT_NE(nullptr, graphicsAllocation);

    EXPECT_TRUE(tbxCsr->isTbxWritable(*graphicsAllocation));
    EXPECT_TRUE(tbxCsr->writeMemory(*graphicsAllocation));
    EXPECT_FALSE(tbxCsr->isTbxWritable(*graphicsAllocation));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenWriteMemoryIsCalledWithGraphicsAllocationThatIsOnlyOneTimeWriteableButAlreadyWrittenThenGraphicsAllocationIsNotUpdated) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    tbxCsr->initializeEngine();
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});
    ASSERT_NE(nullptr, graphicsAllocation);

    tbxCsr->setTbxWritable(false, *graphicsAllocation);
    EXPECT_FALSE(tbxCsr->writeMemory(*graphicsAllocation));
    EXPECT_FALSE(tbxCsr->isTbxWritable(*graphicsAllocation));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenOneTimeWritableAllocationAlreadyWrittenWhenWriteMemoryIsCalledForChunkThenChunkIsWrittenAndAllocationStaysNonWritable) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    tbxCsr->initializeEngine();
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});
    ASSERT_NE(nullptr, graphicsAllocation);

    tbxCsr->setTbxWritable(false, *graphicsAllocation);
    EXPECT_TRUE(tbxCsr->writeMemory(*graphicsAllocation, true, MemoryConstants::cacheLineSize, MemoryConstants::cacheLineSize));
    EXPECT_FALSE(tbxCsr->isTbxWritable(*graphicsAllocation));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenSetWritableForSimulationIsCalledThenTbxWritableFlagIsUpdated) {
    auto tbxCsr = static_cast<TbxCommandStreamReceiverHw<FamilyType> *>(pCommandStreamReceiver);
    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1000), 0x1000);

    tbxCsr->setWritableForSimulation(false, allocation);
    EXPECT_FALSE(tbxCsr->isTbxWritable(allocation));

    tbxCsr->setWritableForSimulation(true, allocation);
    EXPECT_TRUE(tbxCsr->isTbxWritable(allocation));
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenWriteMemoryIsCalledForGraphicsAllocationWithZeroSizeThenItShouldReturnFalse) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    tbxCsr->initializeEngine();
    MockGraphicsAllocation graphicsAllocation((void *)0x1234, 0);

    EXPECT_FALSE(tbxCsr->writeMemory(graphicsAllocation));
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenProcessResidencyIsCalledWithAllocationsForResidencyThenItShouldProcessGivenAllocations) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    tbxCsr->initializeEngine();
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, graphicsAllocation);

    EXPECT_FALSE(graphicsAllocation->isResident(tbxCsr->getOsContext().getContextId()));

    ResidencyContainer allocationsForResidency = {graphicsAllocation};
    tbxCsr->processResidency(allocationsForResidency, 0u);

    EXPECT_TRUE(graphicsAllocation->isResident(tbxCsr->getOsContext().getContextId()));
    EXPECT_EQ(tbxCsr->peekTaskCount() + 1, graphicsAllocation->getResidencyTaskCount(tbxCsr->getOsContext().getContextId()));

    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenFlushIsCalledThenItShouldProcessAllocationsForResidency) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto graphicsAllocation = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, graphicsAllocation);

    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);

    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    ResidencyContainer allocationsForResidency = {graphicsAllocation};

    EXPECT_FALSE(graphicsAllocation->isResident(tbxCsr->getOsContext().getContextId()));

    tbxCsr->flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(graphicsAllocation->isResident(tbxCsr->getOsContext().getContextId()));
    EXPECT_EQ(tbxCsr->peekTaskCount() + 1, graphicsAllocation->getResidencyTaskCount(tbxCsr->getOsContext().getContextId()));

    memoryManager->freeGraphicsMemory(commandBuffer);
    memoryManager->freeGraphicsMemory(graphicsAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenFlushIsCalledThenItMakesCommandBufferAllocationsProperlyResident) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);

    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());

    ResidencyContainer allocationsForResidency = {};

    EXPECT_FALSE(commandBuffer->isResident(tbxCsr->getOsContext().getContextId()));

    tbxCsr->flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(commandBuffer->isResident(tbxCsr->getOsContext().getContextId()));
    EXPECT_EQ(tbxCsr->peekTaskCount() + 1, commandBuffer->getTaskCount(tbxCsr->getOsContext().getContextId()));
    EXPECT_EQ(tbxCsr->peekTaskCount() + 1, commandBuffer->getResidencyTaskCount(tbxCsr->getOsContext().getContextId()));
    ASSERT_EQ(1u, allocationsForResidency.size());
    EXPECT_EQ(commandBuffer, allocationsForResidency[0]);

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenFlushIsCalledThenItWritesWholeCommandBufferOnFirstUploadAndUsedChunkAfterwards) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    auto mockManager = reinterpret_cast<MockAubManager *>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->aubCenter->getAubManager());

    GraphicsAllocation *commandBuffer = memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pCommandStreamReceiver->getRootDeviceIndex(), AllocationType::commandBuffer, MemoryConstants::pageSize});
    ASSERT_NE(nullptr, commandBuffer);

    LinearStream cs(commandBuffer);
    constexpr auto offset = 16u;
    constexpr auto usedChunkSize = 32u;
    cs.getSpace(offset);
    cs.getSpace(usedChunkSize);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.startOffset = offset;
    ResidencyContainer allocationsForResidency = {};

    EXPECT_FALSE(commandBuffer->isResident(tbxCsr->getOsContext().getContextId()));

    mockManager->storeAllocationParams = true;
    tbxCsr->flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(commandBuffer->isResident(tbxCsr->getOsContext().getContextId()));

    EXPECT_TRUE(mockManager->writeMemory2Called);
    ASSERT_EQ(mockManager->storedAllocationParams.size(), 1u);
    EXPECT_EQ(commandBuffer->getGpuAddress(), mockManager->storedAllocationParams[0].gfxAddress);
    EXPECT_EQ(commandBuffer->getUnderlyingBufferSize(), mockManager->storedAllocationParams[0].size);
    EXPECT_TRUE(commandBuffer->isSimulationInitialUploadDone());
    EXPECT_FALSE(commandBuffer->isTbxWritable(GraphicsAllocation::defaultBank));

    mockManager->storedAllocationParams.clear();
    tbxCsr->flush(batchBuffer, allocationsForResidency);

    ASSERT_EQ(mockManager->storedAllocationParams.size(), 1u);
    EXPECT_EQ(commandBuffer->getGpuAddress() + offset, mockManager->storedAllocationParams[0].gfxAddress);
    EXPECT_EQ(usedChunkSize, mockManager->storedAllocationParams[0].size);
    EXPECT_FALSE(commandBuffer->isTbxWritable(GraphicsAllocation::defaultBank));

    memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenDirectSubmissionEnabledAndDirectSubmissionInSimulationModeSetToTbxOnlyWhenTbxCommandStreamReceiverIsCreatedThenPollForCompletionIsDisabledOnlyInTbxModeWithoutAllocationDump) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.EnableDirectSubmission.set(1);
    debugManager.flags.EnableDirectSubmissionInSimulationMode.set(-1);
    auto hwInfo = pDevice->executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_CCS].engineSupported = true;

    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    {
        MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        EXPECT_FALSE(tbxCsr.pollForCompletionEnabled);
    }

    debugManager.flags.AUBDumpBufferFormat.set("BIN");
    {
        MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        EXPECT_TRUE(tbxCsr.pollForCompletionEnabled);
    }

    debugManager.flags.AUBDumpBufferFormat.set("unk");
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbxWithAub));
    {
        MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        EXPECT_TRUE(tbxCsr.pollForCompletionEnabled);
    }
}

HWTEST_F(TbxCommandSteamSimpleTest, givenDirectSubmissionEngineSupportedWhenTbxCommandStreamReceiverIsCreatedThenPollForCompletionIsDisabledOnlyWhenDirectSubmissionIsEnabledInSimulationMode) {
    DebugManagerStateRestore dbgRestore;
    auto hwInfo = pDevice->executionEnvironment->rootDeviceEnvironments[0]->getMutableHardwareInfo();
    hwInfo->capabilityTable.directSubmissionEngines.data[aub_stream::ENGINE_CCS].engineSupported = true;
    const bool directSubmissionSupported = pDevice->getProductHelper().isDirectSubmissionSupported();

    debugManager.flags.EnableDirectSubmissionInSimulationMode.set(1);
    {
        MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        EXPECT_EQ(!directSubmissionSupported, tbxCsr.pollForCompletionEnabled);
    }

    debugManager.flags.EnableDirectSubmission.set(1);
    {
        MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        EXPECT_FALSE(tbxCsr.pollForCompletionEnabled);
    }

    debugManager.flags.EnableDirectSubmission.set(0);
    {
        MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        EXPECT_TRUE(tbxCsr.pollForCompletionEnabled);
    }

    debugManager.flags.EnableDirectSubmission.set(1);
    debugManager.flags.EnableDirectSubmissionInSimulationMode.set(0);
    {
        MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        EXPECT_TRUE(tbxCsr.pollForCompletionEnabled);
    }
}

HWTEST_F(TbxCommandSteamSimpleTest, givenTbxCsrWhenCallingMakeSurfacePackNonResidentThenOnlyResidentAllocationsAddedAllocationsForDownload) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    EXPECT_EQ(0u, tbxCsr.allocationsForDownload.size());

    MockGraphicsAllocation allocation1, allocation2, allocation3;
    allocation1.usageInfos[0].residencyTaskCount = 1;
    allocation3.usageInfos[0].residencyTaskCount = 1;
    ASSERT_TRUE(allocation1.isResident(0u));
    ASSERT_FALSE(allocation2.isResident(0u));
    ASSERT_TRUE(allocation3.isResident(0u));

    ResidencyContainer allocationsForResidency{&allocation1, &allocation2, &allocation3};

    tbxCsr.makeSurfacePackNonResident(allocationsForResidency, true);
    std::set<GraphicsAllocation *> expectedAllocationsForDownload = {&allocation1, &allocation3};
    EXPECT_EQ(expectedAllocationsForDownload, tbxCsr.allocationsForDownload);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenResidentAllocationMemorySharedWithSimulatorWhenMakeNonResidentIsCalledThenAllocationIsNotAddedToAllocationsForDownload) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    MockGraphicsAllocation sharedAllocation, notSharedAllocation;
    sharedAllocation.usageInfos[0].residencyTaskCount = 1;
    notSharedAllocation.usageInfos[0].residencyTaskCount = 1;
    sharedAllocation.setSimulationMemoryShared(true);

    tbxCsr.makeNonResident(sharedAllocation);
    tbxCsr.makeNonResident(notSharedAllocation);

    EXPECT_EQ(std::set<GraphicsAllocation *>({&notSharedAllocation}), tbxCsr.allocationsForDownload);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenResidentAllocationNotSuitableForDownloadWhenMakeNonResidentIsCalledThenAllocationIsNotAddedToAllocationsForDownload) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    EXPECT_EQ(0u, tbxCsr.allocationsForDownload.size());

    MockGraphicsAllocation allocation;

    for (auto i = 0u; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocType = static_cast<AllocationType>(i);
        if (GraphicsAllocation::isSuitableForDownload(allocType)) {
            continue;
        }
        allocation.allocationType = allocType;
        allocation.usageInfos[0].residencyTaskCount = 1;
        ASSERT_TRUE(allocation.isResident(0u));
        tbxCsr.allocationsForDownload.clear();

        tbxCsr.makeNonResident(allocation);

        EXPECT_TRUE(tbxCsr.allocationsForDownload.empty()) << "Expected no download for type " << static_cast<uint32_t>(allocType);
    }
}

HWTEST_F(TbxCommandSteamSimpleTest, givenResidentAllocationSuitableForDownloadWhenMakeNonResidentIsCalledThenAllocationIsAddedToAllocationsForDownload) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    EXPECT_EQ(0u, tbxCsr.allocationsForDownload.size());

    MockGraphicsAllocation allocation;

    for (auto i = 0u; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocType = static_cast<AllocationType>(i);
        if (!GraphicsAllocation::isSuitableForDownload(allocType)) {
            continue;
        }
        allocation.allocationType = allocType;
        allocation.usageInfos[0].residencyTaskCount = 1;
        ASSERT_TRUE(allocation.isResident(0u));
        tbxCsr.allocationsForDownload.clear();

        tbxCsr.makeNonResident(allocation);

        EXPECT_EQ(std::set<GraphicsAllocation *>({&allocation}), tbxCsr.allocationsForDownload) << "Expected download for type " << static_cast<uint32_t>(allocType);
    }
}

HWTEST_F(TbxCommandSteamSimpleTest, givenResidentAllocationNotSuitableForDownloadAndTbxDownloadAllAllocationsWhenMakeNonResidentIsCalledThenAllocationIsAddedToAllocationsForDownload) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.TbxDownloadAllAllocations.set(true);

    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    EXPECT_EQ(0u, tbxCsr.allocationsForDownload.size());

    MockGraphicsAllocation allocation;

    for (auto i = 0u; i < static_cast<uint32_t>(AllocationType::count); i++) {
        auto allocType = static_cast<AllocationType>(i);
        if (GraphicsAllocation::isSuitableForDownload(allocType)) {
            continue;
        }
        allocation.allocationType = allocType;
        allocation.usageInfos[0].residencyTaskCount = 1;
        ASSERT_TRUE(allocation.isResident(0u));
        tbxCsr.allocationsForDownload.clear();

        tbxCsr.makeNonResident(allocation);

        EXPECT_EQ(std::set<GraphicsAllocation *>({&allocation}), tbxCsr.allocationsForDownload) << "Expected download for type " << static_cast<uint32_t>(allocType);
    }
}

HWTEST_F(TbxCommandSteamSimpleTest, givenTbxCsrRegisteredInDirectSubmissionControllerWhenCsrIsDestroyedThenItIsUnregistered) {
    DebugManagerStateRestore restorer;
    debugManager.flags.EnableDirectSubmissionController.set(1);
    VariableBackup<decltype(NEO::Thread::createFunc)> funcBackup{&NEO::Thread::createFunc, [](void *(*func)(void *), void *arg) -> std::unique_ptr<Thread> { return nullptr; }};

    auto executionEnvironment = pDevice->getExecutionEnvironment();
    auto controller = static_cast<DirectSubmissionControllerMock *>(executionEnvironment->initializeDirectSubmissionController());
    ASSERT_NE(nullptr, controller);
    controller->stopThread();
    const auto registeredBefore = controller->directSubmissions.size();

    auto mockAubManager = static_cast<MockAubManager *>(executionEnvironment->rootDeviceEnvironments[0]->aubCenter->getAubManager());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    auto tbxCsr = std::make_unique<MockTbxCsr<FamilyType>>(*executionEnvironment, pDevice->getDeviceBitfield());
    tbxCsr->setupContext(osContext);
    executionEnvironment->registerDirectSubmission(*tbxCsr);
    EXPECT_EQ(registeredBefore + 1, controller->directSubmissions.size());

    auto destroyedCsr = tbxCsr.get();
    bool hardwareContextReleased = false;
    bool registeredWhenHardwareContextReleased = false;
    VariableBackup<std::function<void()>> releaseCallbackBackup{&mockAubManager->releaseHardwareContextCallback, [&]() {
                                                                    hardwareContextReleased = true;
                                                                    registeredWhenHardwareContextReleased |= controller->directSubmissions.contains(destroyedCsr);
                                                                }};
    tbxCsr.reset();
    EXPECT_TRUE(hardwareContextReleased);
    EXPECT_FALSE(registeredWhenHardwareContextReleased);
    EXPECT_EQ(registeredBefore, controller->directSubmissions.size());
}

HWTEST_F(TbxCommandSteamSimpleTest, givenTbxCsrAndResidentAllocationWhenProcessResidencyIsCalledThenWriteMemoryIsCalledOnResidentAllocations) {
    auto mockManager = reinterpret_cast<MockAubManager *>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->aubCenter->getAubManager());

    auto memoryOperationsHandler = new NEO::MockAubMemoryOperationsHandler(mockManager);
    pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->memoryOperationsInterface.reset(memoryOperationsHandler);

    auto commandStreamReceiver = std::make_unique<MockTbxCsr<FamilyType>>(*pDevice->getExecutionEnvironment(), pDevice->getDeviceBitfield());

    pDevice->getExecutionEnvironment()->memoryManager->reInitLatestContextId();
    auto osContext = pDevice->getExecutionEnvironment()->memoryManager->createAndRegisterOsContext(commandStreamReceiver.get(),
                                                                                                   EngineDescriptorHelper::getDefaultDescriptor({getChosenEngineType(*defaultHwInfo), EngineUsage::regular},
                                                                                                                                                PreemptionHelper::getDefaultPreemptionMode(*defaultHwInfo)));
    commandStreamReceiver->setupContext(*osContext);
    commandStreamReceiver->initializeTagAllocation();
    commandStreamReceiver->createGlobalFenceAllocation();

    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1000), 0x1000);
    ResidencyContainer allocationsForResidency = {&allocation};

    MockGraphicsAllocation allocation2(reinterpret_cast<void *>(0x5000), 0x5000, 0x1000);
    GraphicsAllocation *allocPtr = &allocation2;
    memoryOperationsHandler->makeResident(pDevice, std::span<GraphicsAllocation *>(&allocPtr, 1), false, false);
    EXPECT_TRUE(mockManager->writeMemory2Called);

    mockManager->storeAllocationParams = true;
    commandStreamReceiver->writeMemoryGfxAllocCalled = false;
    mockManager->writeMemory2Called = false;

    commandStreamReceiver->processResidency(allocationsForResidency, 0u);
    EXPECT_TRUE(mockManager->writeMemory2Called);
    EXPECT_TRUE(commandStreamReceiver->writeMemoryGfxAllocCalled);
    ASSERT_EQ(2u, mockManager->storedAllocationParams.size());
    EXPECT_EQ(allocation2.getGpuAddress(), mockManager->storedAllocationParams[1].gfxAddress);
    ASSERT_EQ(1u, memoryOperationsHandler->residentAllocations.size());
    EXPECT_EQ(&allocation2, memoryOperationsHandler->residentAllocations[0]);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenTbxCsrWhenCallingWaitForTaskCountWithKmdNotifyFallbackThenTagAllocationAndScheduledAllocationsAreDownloaded) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 0u;
    tbxCsr.latestFlushedTaskCount = 1u;

    MockGraphicsAllocation allocation1, allocation2, allocation3;
    allocation1.usageInfos[0].residencyTaskCount = 1;
    allocation2.usageInfos[0].residencyTaskCount = 1;
    allocation3.usageInfos[0].residencyTaskCount = 1;
    ASSERT_TRUE(allocation1.isResident(0u));
    ASSERT_TRUE(allocation2.isResident(0u));
    ASSERT_TRUE(allocation3.isResident(0u));

    tbxCsr.allocationsForDownload = {&allocation1, &allocation2, &allocation3};

    tbxCsr.waitForTaskCountWithKmdNotifyFallback(0u, 0u, false, QueueThrottle::MEDIUM);

    std::set<GraphicsAllocation *> expectedDownloadedAllocations = {tbxCsr.getTagAllocation(), &allocation1, &allocation2, &allocation3};
    EXPECT_EQ(expectedDownloadedAllocations, tbxCsr.downloadedAllocations);
    EXPECT_EQ(0u, tbxCsr.allocationsForDownload.size());
}

HWTEST_F(TbxCommandSteamSimpleTest, givenTbxCsrWhenCallingWaitForCompletionWithTimeoutThenFlushIsCalledAndTagAllocationAndScheduledAllocationsAreDownloaded) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 0u;
    tbxCsr.latestFlushedTaskCount = 1u;

    MockGraphicsAllocation allocation1, allocation2, allocation3;
    allocation1.usageInfos[0].residencyTaskCount = 1;
    allocation2.usageInfos[0].residencyTaskCount = 1;
    allocation3.usageInfos[0].residencyTaskCount = 1;
    ASSERT_TRUE(allocation1.isResident(0u));
    ASSERT_TRUE(allocation2.isResident(0u));
    ASSERT_TRUE(allocation3.isResident(0u));

    tbxCsr.allocationsForDownload = {&allocation1, &allocation2, &allocation3};

    tbxCsr.waitForCompletionWithTimeout(WaitParams{false, true, false, 0}, 0);

    std::set<GraphicsAllocation *> expectedDownloadedAllocations = {tbxCsr.getTagAllocation(), &allocation1, &allocation2, &allocation3};
    EXPECT_EQ(expectedDownloadedAllocations, tbxCsr.downloadedAllocations);
    EXPECT_EQ(0u, tbxCsr.allocationsForDownload.size());
    EXPECT_TRUE(tbxCsr.flushBatchedSubmissionsCalled);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenPendingAllocationsWhenFlushingTbxCsrThenOnlyCompletedAllocationsAreDownloaded) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 0u;
    tbxCsr.latestFlushedTaskCount = 1u;

    MockGraphicsAllocation completedAllocation;
    MockGraphicsAllocation pendingAllocation;
    MockGraphicsAllocation unusedAllocation;
    const auto contextId = tbxCsr.getOsContext().getContextId();
    completedAllocation.updateTaskCount(1u, contextId);
    pendingAllocation.updateTaskCount(2u, contextId);

    tbxCsr.allocationsForDownload = {&completedAllocation, &pendingAllocation, &unusedAllocation};

    tbxCsr.flushSubmissionsAndDownloadAllocations(1u, false);

    std::set<GraphicsAllocation *> expectedDownloadedAllocations = {tbxCsr.getTagAllocation(), &completedAllocation, &unusedAllocation};
    EXPECT_EQ(expectedDownloadedAllocations, tbxCsr.downloadedAllocations);
    EXPECT_EQ(std::set<GraphicsAllocation *>({&pendingAllocation}), tbxCsr.allocationsForDownload);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenLatestFlushedTaskCountLowerThanTagWhenFlushSubmissionsAndDownloadAllocationsThenFlushTagUpdate) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 1u;
    tbxCsr.latestFlushedTaskCount = 0u;
    EXPECT_FALSE(tbxCsr.flushTagCalled);

    EXPECT_EQ(0u, tbxCsr.obtainUniqueOwnershipCalled);
    tbxCsr.flushSubmissionsAndDownloadAllocations(1u, false);
    EXPECT_EQ(1u, tbxCsr.obtainUniqueOwnershipCalled);

    EXPECT_TRUE(tbxCsr.flushTagCalled);
}

struct TbxDriverUnloadWaitTimeoutTest : public TbxCommandSteamSimpleTest {
    template <typename FamilyType>
    void prepareCsrWithNotReachedTag(MockTbxCsrRegisterDownloadedAllocations<FamilyType> &tbxCsr) {
        tbxCsr.setupContext(osContext);
        tbxCsr.initializeTagAllocation();
        *tbxCsr.getTagAddress() = 0u;
        tbxCsr.latestFlushedTaskCount = 1u;
        tbxCsr.downloadAllocationImpl = [this](GraphicsAllocation &, uint64_t, size_t) { downloadCount++; };
        tbxCsr.allocationsForDownload = {&pendingAllocation};
        debugManager.flags.DriverUnloadWaitTimeoutMs.set(0);
        pDevice->executionEnvironment->prepareForCleanup();
    }

    DebugManagerStateRestore restorer;
    MockOsContext osContext{0, EngineDescriptorHelper::getDefaultDescriptor()};
    MockGraphicsAllocation pendingAllocation;
    StreamCapture capture;
    uint32_t downloadCount = 0;
};

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutExceededDuringCleanupWhenFlushingSubmissionsAndDownloadingAllocationsThenTagPollingStopsAndAllocationsAreNotDownloaded) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);

    capture.captureStderr();
    tbxCsr.flushSubmissionsAndDownloadAllocations(1u, false);
    const auto output = capture.getCapturedStderr();

    EXPECT_EQ(0u, downloadCount);
    EXPECT_EQ(std::set<GraphicsAllocation *>({&pendingAllocation}), tbxCsr.allocationsForDownload);
    EXPECT_NE(std::string::npos, output.find("driver unload"));
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutExceededDuringCleanupWhenDownloadingAllocationsWithBlockingWaitThenTagPollingStopsAndAllocationsAreNotDownloaded) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);

    capture.captureStderr();
    tbxCsr.downloadAllocations(true, 1u);
    capture.getCapturedStderr();

    EXPECT_EQ(1u, downloadCount);
    EXPECT_EQ(std::set<GraphicsAllocation *>({&pendingAllocation}), tbxCsr.allocationsForDownload);
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutExceededDuringCleanupWhenPollingForCompletionThenHardwareContextIsNotPolled) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    capture.captureStderr();
    tbxCsr.flushSubmissionsAndDownloadAllocations(1u, false);
    capture.getCapturedStderr();
    tbxCsr.pollForCompletion(false);

    EXPECT_FALSE(mockHardwareContext->pollForCompletionCalled);
    EXPECT_EQ(0u, mockHardwareContext->pollForCompletionWithTimeoutCalled);
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutSetDuringCleanupWhenPollingForCompletionThenHardwareContextIsPolledWithTimeout) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);
    debugManager.flags.DriverUnloadWaitTimeoutMs.set(25);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    capture.captureStderr();
    tbxCsr.pollForCompletion(false);
    tbxCsr.pollForCompletion(false);
    const auto output = capture.getCapturedStderr();

    EXPECT_FALSE(mockHardwareContext->pollForCompletionCalled);
    EXPECT_EQ(2u, mockHardwareContext->pollForCompletionWithTimeoutCalled);
    EXPECT_EQ(25u, mockHardwareContext->pollForCompletionTimeoutMsPassed);
    EXPECT_TRUE(output.empty());
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenPollWithTimeoutExpiresDuringCleanupWhenPollingForCompletionThenMessageIsPrintedOnceAndNextPollsAreSkipped) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());
    mockHardwareContext->pollForCompletionWithTimeoutResult = false;

    capture.captureStderr();
    tbxCsr.pollForCompletion(false);
    tbxCsr.pollForCompletion(false);
    const auto output = capture.getCapturedStderr();

    EXPECT_EQ(1u, mockHardwareContext->pollForCompletionWithTimeoutCalled);
    EXPECT_FALSE(mockHardwareContext->pollForCompletionCalled);
    EXPECT_NE(std::string::npos, output.find("driver unload"));
    EXPECT_EQ(output.find("driver unload"), output.rfind("driver unload"));
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutAboveUint32RangeDuringCleanupWhenPollingForCompletionThenPollTimeoutIsClamped) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);
    debugManager.flags.DriverUnloadWaitTimeoutMs.set(static_cast<int64_t>(std::numeric_limits<uint32_t>::max()) + 1);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    tbxCsr.pollForCompletion(false);

    EXPECT_EQ(std::numeric_limits<uint32_t>::max() - 1, mockHardwareContext->pollForCompletionTimeoutMsPassed);
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutNotSetDuringCleanupWhenPollingForCompletionThenHardwareContextIsPolledWithoutTimeout) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);
    debugManager.flags.DriverUnloadWaitTimeoutMs.set(-1);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    tbxCsr.pollForCompletion(false);

    EXPECT_TRUE(mockHardwareContext->pollForCompletionCalled);
    EXPECT_EQ(0u, mockHardwareContext->pollForCompletionWithTimeoutCalled);
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutSetWithoutCleanupWhenPollingForCompletionThenHardwareContextIsPolledWithoutTimeout) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    tbxCsr.setupContext(osContext);
    debugManager.flags.DriverUnloadWaitTimeoutMs.set(0);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    tbxCsr.pollForCompletion(false);

    EXPECT_TRUE(mockHardwareContext->pollForCompletionCalled);
    EXPECT_EQ(0u, mockHardwareContext->pollForCompletionWithTimeoutCalled);
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutExceededDuringCleanupWhenWaitingForTaskCountWithKmdNotifyFallbackThenNotReadyIsReturned) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);

    capture.captureStderr();
    const auto waitStatus = tbxCsr.waitForTaskCountWithKmdNotifyFallback(1u, 0u, false, QueueThrottle::MEDIUM);
    capture.getCapturedStderr();

    EXPECT_EQ(WaitStatus::notReady, waitStatus);
}

HWTEST_F(TbxDriverUnloadWaitTimeoutTest, givenTimeoutExceededDuringCleanupWhenWaitingForPendingAllocationTaskCountThenTagPollingStopsAndAllocationIsNotDownloaded) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    prepareCsrWithNotReachedTag(tbxCsr);
    *tbxCsr.getTagAddress() = 1u;
    pendingAllocation.updateTaskCount(2u, osContext.getContextId());

    capture.captureStderr();
    tbxCsr.downloadAllocations(true, 1u);
    const auto output = capture.getCapturedStderr();

    EXPECT_EQ(0u, downloadCount);
    EXPECT_EQ(std::set<GraphicsAllocation *>({&pendingAllocation}), tbxCsr.allocationsForDownload);
    EXPECT_NE(std::string::npos, output.find("driver unload"));
}

HWTEST_F(TbxCommandSteamSimpleTest, givenTbxCsrWhenDownloadAllocatoinsCalledThenTagAndScheduledAllocationsAreDownloadedAndRemovedFromContainer) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 0u;

    MockGraphicsAllocation allocation1, allocation2, allocation3;
    tbxCsr.allocationsForDownload = {&allocation1, &allocation2, &allocation3};

    EXPECT_EQ(0u, tbxCsr.obtainUniqueOwnershipCalled);
    tbxCsr.downloadAllocations(true);
    EXPECT_EQ(1u, tbxCsr.obtainUniqueOwnershipCalled);

    std::set<GraphicsAllocation *> expectedDownloadedAllocations = {tbxCsr.getTagAllocation(), &allocation1, &allocation2, &allocation3};
    EXPECT_EQ(0u, tbxCsr.allocationsForDownload.size());
}

HWTEST_F(TbxCommandSteamSimpleTest, givenPendingAllocationsWhenDownloadingAllocationsThenOnlyCompletedAllocationsAreDownloaded) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 1u;
    tbxCsr.latestFlushedTaskCount = 1u;

    MockGraphicsAllocation completedAllocation;
    MockGraphicsAllocation pendingAllocation;
    MockGraphicsAllocation unusedAllocation;
    const auto contextId = tbxCsr.getOsContext().getContextId();
    completedAllocation.updateTaskCount(1u, contextId);
    pendingAllocation.updateTaskCount(2u, contextId);

    tbxCsr.allocationsForDownload = {&completedAllocation, &pendingAllocation, &unusedAllocation};

    tbxCsr.downloadAllocations(false, 1u);

    // the tag allocation is repeatedly (re-)downloaded while polling for pendingAllocation's task
    // to catch up, even though that poll ultimately times out without succeeding
    std::set<GraphicsAllocation *> expectedDownloadedAllocations = {tbxCsr.getTagAllocation(), &completedAllocation, &unusedAllocation};
    EXPECT_EQ(expectedDownloadedAllocations, tbxCsr.downloadedAllocations);
    EXPECT_EQ(std::set<GraphicsAllocation *>({&pendingAllocation}), tbxCsr.allocationsForDownload);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenTbxCsrWhenUpdatingTaskCountDuringWaitThenDontRemoveFromContainer) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.downloadAllocationImpl = nullptr;

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();

    auto tagAddress = tbxCsr.getTagAddress();

    *tagAddress = 0u;
    tbxCsr.latestFlushedTaskCount = 1;

    MockGraphicsAllocation allocation1, allocation2, allocation3;
    tbxCsr.allocationsForDownload = {&allocation1, &allocation2, &allocation3};

    tbxCsr.makeResident(allocation1);
    tbxCsr.makeResident(allocation2);
    tbxCsr.makeResident(allocation3);

    allocation2.updateTaskCount(2u, tbxCsr.getOsContext().getContextId());

    tbxCsr.downloadAllocations(false);
    EXPECT_EQ(1u, tbxCsr.obtainUniqueOwnershipCalled);
    EXPECT_EQ(3u, tbxCsr.allocationsForDownload.size());

    *tagAddress = 1u;

    tbxCsr.downloadAllocations(false);
    // one lock for downloadAllocations itself, one for the forced tag update it triggers when
    // trying to catch up on allocation2's task, which was never actually flushed
    EXPECT_EQ(3u, tbxCsr.obtainUniqueOwnershipCalled);
    EXPECT_EQ(1u, tbxCsr.allocationsForDownload.size());
    EXPECT_TRUE(tbxCsr.allocationsForDownload.contains(&allocation2));
}

HWTEST_F(TbxCommandSteamSimpleTest, givenAllocationWithBiggerTaskCountThanWaitingTaskCountThenDontRemoveFromContainer) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 0u;
    tbxCsr.latestFlushedTaskCount = 1;

    MockGraphicsAllocation allocation1, allocation2, allocation3;
    tbxCsr.allocationsForDownload = {&allocation1, &allocation2, &allocation3};

    const auto contextId = tbxCsr.getOsContext().getContextId();
    allocation1.updateTaskCount(2, contextId);
    allocation2.updateTaskCount(1, contextId);
    allocation3.updateTaskCount(2, contextId);

    *tbxCsr.getTagAddress() = 1u;
    tbxCsr.downloadAllocations(false, 1);
    // one lock for downloadAllocations itself, one for the forced tag update it triggers when
    // trying to catch up on allocation1/allocation3's task, which was never actually flushed
    EXPECT_EQ(2u, tbxCsr.obtainUniqueOwnershipCalled);
    EXPECT_EQ(2u, tbxCsr.allocationsForDownload.size());

    EXPECT_TRUE(tbxCsr.allocationsForDownload.contains(&allocation1));
    EXPECT_TRUE(tbxCsr.allocationsForDownload.contains(&allocation3));
}

HWTEST_F(TbxCommandSteamSimpleTest, givenDifferentTaskCountThanLatestFlushedWhenDownloadingThenPickSmallest) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.downloadAllocationImpl = nullptr;

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();
    *tbxCsr.getTagAddress() = 0;
    tbxCsr.latestFlushedTaskCount = 1;

    tbxCsr.downloadAllocations(false, 2);
    EXPECT_EQ(1u, tbxCsr.obtainUniqueOwnershipCalled);

    *tbxCsr.getTagAddress() = 1;

    tbxCsr.downloadAllocations(false, 2);
    EXPECT_EQ(2u, tbxCsr.obtainUniqueOwnershipCalled);

    tbxCsr.latestFlushedTaskCount = 3;
    tbxCsr.downloadAllocations(false, 2);
    EXPECT_EQ(3u, tbxCsr.obtainUniqueOwnershipCalled);

    *tbxCsr.getTagAddress() = 3;
    tbxCsr.downloadAllocations(false, 2);
    EXPECT_EQ(4u, tbxCsr.obtainUniqueOwnershipCalled);
}

HWTEST_F(TbxCommandSteamSimpleTest, givenSubmissionNotCompletedWithinTimeoutWhenDownloadingAllocationsWithoutBlockingThenSubmittedAllocationsAreDownloadedAndKeptForDownload) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));

    tbxCsr.setupContext(osContext);
    tbxCsr.initializeTagAllocation();

    std::set<GraphicsAllocation *> downloadedAllocations;
    tbxCsr.downloadAllocationImpl = [&downloadedAllocations](GraphicsAllocation &gfxAllocation, uint64_t, size_t) {
        downloadedAllocations.insert(&gfxAllocation);
    };

    *tbxCsr.getTagAddress() = 1u;
    tbxCsr.latestFlushedTaskCount = 3u;

    MockGraphicsAllocation completedAllocation, submittedAllocation, laterSubmittedAllocation, unusedAllocation;
    const auto contextId = tbxCsr.getOsContext().getContextId();
    completedAllocation.updateTaskCount(1u, contextId);
    submittedAllocation.updateTaskCount(2u, contextId);
    laterSubmittedAllocation.updateTaskCount(3u, contextId);

    tbxCsr.allocationsForDownload = {&completedAllocation, &submittedAllocation, &laterSubmittedAllocation, &unusedAllocation};

    tbxCsr.downloadAllocations(false, 2u);

    EXPECT_EQ(1u, tbxCsr.obtainUniqueOwnershipCalled);
    std::set<GraphicsAllocation *> expectedDownloadedAllocations = {tbxCsr.getTagAllocation(), &completedAllocation, &submittedAllocation, &unusedAllocation};
    EXPECT_EQ(expectedDownloadedAllocations, downloadedAllocations);
    std::set<GraphicsAllocation *> expectedAllocationsForDownload = {&completedAllocation, &submittedAllocation, &laterSubmittedAllocation, &unusedAllocation};
    EXPECT_EQ(expectedAllocationsForDownload, tbxCsr.allocationsForDownload);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenFlushIsCalledThenItShouldCallTheExpectedHwContextFunctions) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, pDevice->getDeviceBitfield()});

    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.startOffset = 1;

    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1000), 0x1000);
    ResidencyContainer allocationsForResidency = {&allocation};

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(mockHardwareContext->initializeCalled);
    EXPECT_FALSE(mockHardwareContext->writeAndSubmitCalled);
    EXPECT_TRUE(mockHardwareContext->submitCalled);
    EXPECT_FALSE(mockHardwareContext->pollForCompletionCalled);

    EXPECT_TRUE(*tbxCsr.writeMemoryWithAubManagerCalled);
    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, whenPollForAubCompletionCalledThenDontInsertPoll) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    tbxCsr.pollForAubCompletion();
    EXPECT_FALSE(tbxCsr.pollForCompletionCalled);
    EXPECT_FALSE(mockHardwareContext->pollForCompletionCalled);
}

HWTEST_F(TbxCommandStreamTests, givenTbxWithAubCsrWhenPollForAubCompletionCalledThenInsertPoll) {
    auto csr = new CommandStreamReceiverWithAUBDump<MockTbxCsr<FamilyType>>("",
                                                                            *pDevice->executionEnvironment,
                                                                            0,
                                                                            pDevice->getDeviceBitfield());

    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    csr->setupContext(osContext);
    csr->initializeEngine();

    auto mockHardwareContext = static_cast<MockHardwareContext *>(csr->hardwareContextController->hardwareContexts[0].get());

    csr->pollForAubCompletion();
    EXPECT_TRUE(mockHardwareContext->pollForCompletionCalled);
    delete csr;
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverInBatchedModeWhenFlushIsCalledThenItShouldMakeCommandBufferResident) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.CsrDispatchMode.set(static_cast<uint32_t>(DispatchMode::batchedDispatch));

    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, pDevice->getDeviceBitfield()});

    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    batchBuffer.startOffset = 1;
    ResidencyContainer allocationsForResidency;

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(*tbxCsr.writeMemoryWithAubManagerCalled);
    EXPECT_EQ(1u, batchBuffer.commandBufferAllocation->getResidencyTaskCount(tbxCsr.getOsContext().getContextId()));
    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenFlushIsCalledWithZeroSizedBufferThenSubmitIsNotCalledOnHwContext) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, pDevice->getDeviceBitfield()});

    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    ResidencyContainer allocationsForResidency;

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    EXPECT_FALSE(mockHardwareContext->submitCalled);
    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenMakeResidentIsCalledThenItShouldCallTheExpectedHwContextFunctions) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);
    tbxCsr.initializeEngine();

    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1000), 0x1000);
    ResidencyContainer allocationsForResidency = {&allocation};
    tbxCsr.processResidency(allocationsForResidency, 0u);

    EXPECT_TRUE(*tbxCsr.writeMemoryWithAubManagerCalled);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenDownloadAllocationIsCalledThenItShouldCallTheExpectedHwContextFunctions) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1000), 0x1000);
    tbxCsr.downloadAllocation(allocation);

    EXPECT_TRUE(mockHardwareContext->readMemoryCalled);
}

HWTEST_F(TbxCommandStreamTests, givenAllocationMemorySharedWithSimulatorWhenDownloadAllocationIsCalledThenMemoryIsNotReadFromSimulator) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1000), 0x1000);
    allocation.setSimulationMemoryShared(true);
    tbxCsr.downloadAllocation(allocation);

    EXPECT_FALSE(mockHardwareContext->readMemoryCalled);
}

HWTEST_F(TbxCommandStreamTests, whenCallDownloadAllocationThenDownloadAllocationImplIsCalled) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};

    bool downloadImplCalled = false;
    tbxCsr.downloadAllocationImpl = [&downloadImplCalled](GraphicsAllocation &, uint64_t, size_t) {
        downloadImplCalled = true;
    };

    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1000), 0x1000);

    downloadImplCalled = false;
    tbxCsr.downloadAllocation(allocation);
    EXPECT_TRUE(downloadImplCalled);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCommandStreamReceiverWhenDownloadAllocationIsCalledThenDecanonizeGpuVa) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);
    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    uint64_t gpuVa = pDevice->getHardwareInfo().capabilityTable.gpuAddressSpace;
    uint64_t canonizedGpuVa = pDevice->getExecutionEnvironment()->rootDeviceEnvironments[0]->getGmmHelper()->canonize(gpuVa);

    MockGraphicsAllocation allocation(reinterpret_cast<void *>(0x1230000), canonizedGpuVa, 0x10000);
    tbxCsr.downloadAllocation(allocation);

    EXPECT_TRUE(mockHardwareContext->readMemoryCalled);
    EXPECT_EQ(gpuVa, mockHardwareContext->latestGpuVaForMemoryRead);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenOsContextIsSetThenCreateHardwareContext) {
    auto &gfxCoreHelper = pDevice->getGfxCoreHelper();
    std::string fileName = "";

    EngineUsage engineUsageModes[] = {EngineUsage::lowPriority, EngineUsage::regular, EngineUsage::highPriority};

    for (auto mode : engineUsageModes) {
        auto engineDescriptor = EngineDescriptorHelper::getDefaultDescriptor(gfxCoreHelper.getGpgpuEngineInstances(pDevice->getRootDeviceEnvironment())[0], pDevice->getDeviceBitfield());
        engineDescriptor.engineTypeUsage.second = mode;
        MockOsContext osContext(0, engineDescriptor);

        std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>> tbxCsr(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(TbxCommandStreamReceiver::create(fileName, false, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield())));
        EXPECT_EQ(nullptr, tbxCsr->hardwareContextController.get());

        tbxCsr->setupContext(osContext);
        EXPECT_NE(nullptr, tbxCsr->hardwareContextController.get());
    }
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenPollForCompletionImplIsCalledThenSimulatedCsrMethodIsCalled) {
    std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>> tbxCsr(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(TbxCommandStreamReceiver::create("", false, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield())));
    tbxCsr->pollForCompletionImpl();
}
HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenItIsQueriedForPreferredTagPoolSizeThenDefaultValueIsReturned) {
    std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>> tbxCsr(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(TbxCommandStreamReceiver::create("", false, *pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield())));
    EXPECT_EQ(2048u, tbxCsr->getPreferredTagPoolSize());
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenCreatedWithAubDumpThenFileNameIsExtendedWithSystemInfo) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment.initializeMemoryManager();
    executionEnvironment.initGmm();

    auto rootDeviceEnvironment = static_cast<MockRootDeviceEnvironment *>(executionEnvironment.rootDeviceEnvironments[0].get());
    setMockAubCenter(*rootDeviceEnvironment, CommandStreamReceiverType::tbx, true);

    auto fullName = AUBCommandStreamReceiver::createFullFilePath(*defaultHwInfo, rootDeviceEnvironment->getReleaseHelper(), "aubfile", mockRootDeviceIndex);

    std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>> tbxCsr(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(TbxCommandStreamReceiver::create("aubfile", true, executionEnvironment, 0, 1)));
    EXPECT_STREQ(fullName.c_str(), rootDeviceEnvironment->aubFileNameReceived.c_str());
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenCreatedWithAubDumpThenOpenIsCalledOnAubManagerToOpenFileStream) {
    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment.initializeMemoryManager();

    std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>> tbxCsrWithAubDump(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(
        TbxCommandStreamReceiver::create("aubfile", true, executionEnvironment, 0, 1)));
    EXPECT_TRUE(tbxCsrWithAubDump->aubManager->isOpen());
}

using SimulatedCsrTest = ::testing::Test;
HWTEST_F(SimulatedCsrTest, givenTbxCsrTypeWhenCreateCommandStreamReceiverThenProperAubCenterIsInitialized) {
    uint32_t expectedRootDeviceIndex = 10;
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, expectedRootDeviceIndex + 2);
    executionEnvironment.initializeMemoryManager();

    auto rootDeviceEnvironment = new MockRootDeviceEnvironment(executionEnvironment);
    executionEnvironment.rootDeviceEnvironments[expectedRootDeviceIndex].reset(rootDeviceEnvironment);
    rootDeviceEnvironment->setHwInfoAndInitHelpers(defaultHwInfo.get());

    EXPECT_EQ(nullptr, executionEnvironment.rootDeviceEnvironments[expectedRootDeviceIndex]->aubCenter.get());
    EXPECT_FALSE(rootDeviceEnvironment->initAubCenterCalled);

    auto csr = std::make_unique<TbxCommandStreamReceiverHw<FamilyType>>(executionEnvironment, expectedRootDeviceIndex, 1);
    EXPECT_NE(nullptr, executionEnvironment.rootDeviceEnvironments[expectedRootDeviceIndex]->aubCenter.get());
    EXPECT_TRUE(rootDeviceEnvironment->initAubCenterCalled);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenCreatedWithAubDumpInSubCaptureModeThenCreateSubCaptureManagerAndGenerateSubCaptureFileName) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.AUBDumpSubCaptureMode.set(static_cast<int32_t>(AubSubCaptureManager::SubCaptureMode::filter));

    MockExecutionEnvironment executionEnvironment;
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment.initializeMemoryManager();

    std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>> tbxCsrWithAubDump(static_cast<TbxCommandStreamReceiverHw<FamilyType> *>(
        TbxCommandStreamReceiver::create("aubfile", true, executionEnvironment, 0, 1)));
    EXPECT_TRUE(tbxCsrWithAubDump->aubManager->isOpen());

    auto subCaptureManager = tbxCsrWithAubDump->subCaptureManager.get();
    EXPECT_NE(nullptr, subCaptureManager);

    EXPECT_STREQ(subCaptureManager->getSubCaptureFileName("kernelName").c_str(), tbxCsrWithAubDump->aubManager->getFileName().c_str());
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenCreatedWithAubDumpSeveralTimesThenOpenIsCalledOnAubManagerOnceOnly) {
    MockExecutionEnvironment executionEnvironment(defaultHwInfo.get(), true, 1);
    executionEnvironment.rootDeviceEnvironments[0]->setHwInfoAndInitHelpers(defaultHwInfo.get());
    executionEnvironment.initializeMemoryManager();

    auto tbxCsrWithAubDump1 = std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>>(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(
        TbxCommandStreamReceiverHw<FamilyType>::create("aubfile", true, executionEnvironment, 0, 1)));

    auto tbxCsrWithAubDump2 = std::unique_ptr<TbxCommandStreamReceiverHw<FamilyType>>(reinterpret_cast<TbxCommandStreamReceiverHw<FamilyType> *>(
        TbxCommandStreamReceiverHw<FamilyType>::create("aubfile", true, executionEnvironment, 0, 1)));

    auto mockManager = reinterpret_cast<MockAubManager *>(executionEnvironment.rootDeviceEnvironments[0]->aubCenter->getAubManager());
    EXPECT_EQ(1u, mockManager->openCalledCnt);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenFlushIsCalledAndSubCaptureIsDisabledThenPauseShouldBeTurnedOn) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);
    EXPECT_FALSE(tbxCsr.subCaptureManager->isSubCaptureEnabled());

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize});
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    ResidencyContainer allocationsForResidency = {};

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    auto mockAubManager = reinterpret_cast<MockAubManager *>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->aubCenter->getAubManager());
    EXPECT_TRUE(mockAubManager->isPaused);

    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenFlushIsCalledAndSubCaptureIsEnabledThenPauseShouldBeTurnedOff) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    aubSubCaptureManagerMock->setSubCaptureIsActive(true);
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);
    EXPECT_TRUE(tbxCsr.subCaptureManager->isSubCaptureEnabled());

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize});
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    ResidencyContainer allocationsForResidency = {};

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    auto mockAubManager = reinterpret_cast<MockAubManager *>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->aubCenter->getAubManager());
    EXPECT_FALSE(mockAubManager->isPaused);

    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenFlushIsCalledAndSubCaptureIsEnabledThenCallPollForCompletionAndDisableSubCapture) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    aubSubCaptureManagerMock->setSubCaptureIsActive(true);
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);
    EXPECT_TRUE(tbxCsr.subCaptureManager->isSubCaptureEnabled());

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize});
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    ResidencyContainer allocationsForResidency = {};

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(tbxCsr.pollForCompletionCalled);
    EXPECT_FALSE(tbxCsr.subCaptureManager->isSubCaptureEnabled());

    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenFlushIsCalledAndSubCaptureGetsActivatedThenCallSubmitBatchBufferWithOverrideRingBufferSetToTrue) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    aubSubCaptureManagerMock->setSubCaptureIsActive(true);
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);
    EXPECT_FALSE(aubSubCaptureManagerMock->wasSubCaptureActiveInPreviousEnqueue());
    EXPECT_TRUE(aubSubCaptureManagerMock->isSubCaptureActive());

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize});
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    ResidencyContainer allocationsForResidency = {};

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(tbxCsr.submitBatchBufferCalled);
    EXPECT_TRUE(tbxCsr.overrideRingHeadPassed);

    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenFlushIsCalledAndSubCaptureRemainsActiveThenCallSubmitBatchBufferWithOverrideRingBufferSetToTrue) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    aubSubCaptureManagerMock->setSubCaptureWasActiveInPreviousEnqueue(true);
    aubSubCaptureManagerMock->setSubCaptureIsActive(true);
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);
    EXPECT_TRUE(aubSubCaptureManagerMock->wasSubCaptureActiveInPreviousEnqueue());
    EXPECT_TRUE(aubSubCaptureManagerMock->isSubCaptureActive());

    auto commandBuffer = pDevice->executionEnvironment->memoryManager->allocateGraphicsMemoryWithProperties(MockAllocationProperties{pDevice->getRootDeviceIndex(), MemoryConstants::pageSize});
    LinearStream cs(commandBuffer);
    BatchBuffer batchBuffer = BatchBufferHelper::createDefaultBatchBuffer(cs.getGraphicsAllocation(), &cs, cs.getUsed());
    ResidencyContainer allocationsForResidency = {};

    tbxCsr.flush(batchBuffer, allocationsForResidency);

    EXPECT_TRUE(tbxCsr.submitBatchBufferCalled);
    EXPECT_FALSE(tbxCsr.overrideRingHeadPassed);

    pDevice->executionEnvironment->memoryManager->freeGraphicsMemory(commandBuffer);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenProcessResidencyIsCalledWithDumpTbxNonWritableFlagThenAllocationsForResidencyShouldBeMadeTbxWritable) {
    std::unique_ptr<MemoryManager> memoryManager(nullptr);
    std::unique_ptr<MockTbxCsrToTestDumpTbxNonWritable<FamilyType>> tbxCsr(new MockTbxCsrToTestDumpTbxNonWritable<FamilyType>(*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()));
    memoryManager.reset(new OsAgnosticMemoryManager(*pDevice->executionEnvironment));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});
    tbxCsr->setTbxWritable(false, *gfxAllocation);

    tbxCsr->dumpTbxNonWritable = true;

    ResidencyContainer allocationsForResidency = {gfxAllocation};
    tbxCsr->processResidency(allocationsForResidency, 0u);

    EXPECT_TRUE(tbxCsr->isTbxWritable(*gfxAllocation));
    EXPECT_FALSE(tbxCsr->dumpTbxNonWritable);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrWhenProcessResidencyIsCalledWithoutDumpTbxWritableFlagThenAllocationsForResidencyShouldBeKeptNonTbxWritable) {
    std::unique_ptr<MemoryManager> memoryManager(nullptr);
    std::unique_ptr<MockTbxCsrToTestDumpTbxNonWritable<FamilyType>> tbxCsr(new MockTbxCsrToTestDumpTbxNonWritable<FamilyType>(*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()));
    memoryManager.reset(new OsAgnosticMemoryManager(*pDevice->executionEnvironment));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});
    tbxCsr->setTbxWritable(false, *gfxAllocation);

    EXPECT_FALSE(tbxCsr->dumpTbxNonWritable);

    ResidencyContainer allocationsForResidency = {gfxAllocation};
    tbxCsr->processResidency(allocationsForResidency, 0u);

    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAllocation));
    EXPECT_FALSE(tbxCsr->dumpTbxNonWritable);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenCheckAndActivateAubSubCaptureIsCalledAndSubCaptureIsInactiveThenDontForceDumpingAllocationsTbxNonWritable) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    aubSubCaptureCommon.subCaptureMode = AubSubCaptureManager::SubCaptureMode::toggle;
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);

    EXPECT_FALSE(tbxCsr.dumpTbxNonWritable);

    auto status = tbxCsr.checkAndActivateAubSubCapture("");
    EXPECT_FALSE(status.isActive);
    EXPECT_FALSE(status.wasActiveInPreviousEnqueue);

    EXPECT_FALSE(tbxCsr.dumpTbxNonWritable);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenCheckAndActivateAubSubCaptureIsCalledAndSubCaptureGetsActivatedThenForceDumpingAllocationsTbxNonWritable) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    aubSubCaptureCommon.subCaptureMode = AubSubCaptureManager::SubCaptureMode::toggle;
    aubSubCaptureManagerMock->setSubCaptureIsActive(false);
    aubSubCaptureManagerMock->setSubCaptureToggleActive(true);
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);

    EXPECT_FALSE(tbxCsr.dumpTbxNonWritable);

    auto status = tbxCsr.checkAndActivateAubSubCapture("kernelName");
    EXPECT_TRUE(status.isActive);
    EXPECT_FALSE(status.wasActiveInPreviousEnqueue);

    EXPECT_TRUE(tbxCsr.dumpTbxNonWritable);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInSubCaptureModeWhenCheckAndActivateAubSubCaptureIsCalledAndSubCaptureRemainsActivatedThenDontForceDumpingAllocationsTbxNonWritable) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    AubSubCaptureCommon aubSubCaptureCommon;
    auto aubSubCaptureManagerMock = new AubSubCaptureManagerMock("", aubSubCaptureCommon);
    aubSubCaptureCommon.subCaptureMode = AubSubCaptureManager::SubCaptureMode::toggle;
    aubSubCaptureManagerMock->setSubCaptureIsActive(true);
    aubSubCaptureManagerMock->setSubCaptureToggleActive(true);
    tbxCsr.subCaptureManager = std::unique_ptr<AubSubCaptureManagerMock>(aubSubCaptureManagerMock);

    EXPECT_FALSE(tbxCsr.dumpTbxNonWritable);

    auto status = tbxCsr.checkAndActivateAubSubCapture("kernelName");
    EXPECT_TRUE(status.isActive);
    EXPECT_TRUE(status.wasActiveInPreviousEnqueue);

    EXPECT_FALSE(tbxCsr.dumpTbxNonWritable);
}

HWTEST_F(TbxCommandStreamTests, givenTbxCsrInNonSubCaptureModeWhenCheckAndActivateAubSubCaptureIsCalledThenReturnStatusInactive) {
    MockTbxCsr<FamilyType> tbxCsr{*pDevice->executionEnvironment, pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    auto status = tbxCsr.checkAndActivateAubSubCapture("");
    EXPECT_FALSE(status.isActive);
    EXPECT_FALSE(status.wasActiveInPreviousEnqueue);
}

HWTEST_F(TbxCommandStreamTests, givenGraphicsAllocationWhenDumpAllocationIsCalledButBcsIsUsedThenGraphicsAllocationShouldNotBeDumped) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::regular}, pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    auto memoryManager = pDevice->getMemoryManager();
    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});

    tbxCsr.dumpAllocation(*gfxAllocation);
    EXPECT_FALSE(mockHardwareContext->dumpSurfaceCalled);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenGraphicsAllocationWritableWhenDumpAllocationIsCalledButDumpFormatIsNotSpecifiedThenGraphicsAllocationShouldNotBeDumped) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    auto memoryManager = pDevice->getMemoryManager();
    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});

    gfxAllocation->setMemObjectsAllocationWithWritableFlags(true);
    EXPECT_TRUE(AubAllocDump::isWritableBuffer(*gfxAllocation));

    tbxCsr.dumpAllocation(*gfxAllocation);
    EXPECT_FALSE(mockHardwareContext->dumpSurfaceCalled);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenGraphicsAllocationWritableWhenDumpAllocationIsCalledAndDumpFormatIsSpecifiedThenGraphicsAllocationShouldBeDumped) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.AUBDumpBufferFormat.set("BIN");

    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    auto memoryManager = pDevice->getMemoryManager();
    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});

    gfxAllocation->setMemObjectsAllocationWithWritableFlags(true);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    gfxAllocation->setDefaultGmm(std::make_unique<Gmm>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements));

    EXPECT_TRUE(AubAllocDump::isWritableBuffer(*gfxAllocation));

    tbxCsr.dumpAllocation(*gfxAllocation);
    EXPECT_TRUE(mockHardwareContext->dumpSurfaceCalled);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenGraphicsAllocationWhenDumpAllocationIsCalledAndAUBDumpAllocsOnEnqueueReadOnlyIsSetThenDumpableFlagShouldBeRespected) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.AUBDumpAllocsOnEnqueueReadOnly.set(true);
    debugManager.flags.AUBDumpBufferFormat.set("BIN");

    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    auto memoryManager = pDevice->getMemoryManager();
    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});

    gfxAllocation->setMemObjectsAllocationWithWritableFlags(true);
    gfxAllocation->setAllocDumpable(false, false);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    gfxAllocation->setDefaultGmm(std::make_unique<Gmm>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements));

    tbxCsr.dumpAllocation(*gfxAllocation);
    EXPECT_FALSE(mockHardwareContext->dumpSurfaceCalled);
    EXPECT_FALSE(gfxAllocation->isAllocDumpable());

    auto &csrOsContext = static_cast<MockOsContext &>(tbxCsr.getOsContext());
    {
        // Non-BCS engine, BCS dump
        EXPECT_FALSE(EngineHelpers::isBcs(csrOsContext.getEngineType()));
        gfxAllocation->setAllocDumpable(true, true);

        tbxCsr.dumpAllocation(*gfxAllocation);

        EXPECT_TRUE(gfxAllocation->isAllocDumpable());
        EXPECT_FALSE(mockHardwareContext->dumpSurfaceCalled);
    }

    {
        // Non-BCS engine, Non-BCS dump
        EXPECT_FALSE(EngineHelpers::isBcs(csrOsContext.getEngineType()));
        gfxAllocation->setAllocDumpable(true, false);

        tbxCsr.dumpAllocation(*gfxAllocation);

        EXPECT_FALSE(gfxAllocation->isAllocDumpable());
        EXPECT_TRUE(mockHardwareContext->dumpSurfaceCalled);
        mockHardwareContext->dumpSurfaceCalled = false;
    }

    {
        // BCS engine, Non-BCS dump
        csrOsContext.engineType = aub_stream::EngineType::ENGINE_BCS;
        EXPECT_TRUE(EngineHelpers::isBcs(csrOsContext.getEngineType()));
        gfxAllocation->setAllocDumpable(true, false);

        tbxCsr.dumpAllocation(*gfxAllocation);

        EXPECT_TRUE(gfxAllocation->isAllocDumpable());
        EXPECT_FALSE(mockHardwareContext->dumpSurfaceCalled);
    }

    {
        // BCS engine, BCS dump
        csrOsContext.engineType = aub_stream::EngineType::ENGINE_BCS;
        EXPECT_TRUE(EngineHelpers::isBcs(csrOsContext.getEngineType()));
        gfxAllocation->setAllocDumpable(true, true);

        tbxCsr.dumpAllocation(*gfxAllocation);

        EXPECT_FALSE(gfxAllocation->isAllocDumpable());
        EXPECT_TRUE(mockHardwareContext->dumpSurfaceCalled);
    }

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenGraphicsAllocationWhenDumpAllocationIsCalledAndAUBDumpAllocsOnEnqueueSVMMemcpyOnlyIsSetThenDumpableFlagShouldBeRespected) {
    DebugManagerStateRestore dbgRestore;
    debugManager.flags.AUBDumpAllocsOnEnqueueSVMMemcpyOnly.set(true);
    debugManager.flags.AUBDumpBufferFormat.set("BIN");

    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    tbxCsr.setupContext(osContext);

    auto mockHardwareContext = static_cast<MockHardwareContext *>(tbxCsr.hardwareContextController->hardwareContexts[0].get());

    auto memoryManager = pDevice->getMemoryManager();
    auto gfxAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::buffer, pDevice->getDeviceBitfield()});

    gfxAllocation->setMemObjectsAllocationWithWritableFlags(true);
    gfxAllocation->setAllocDumpable(false, false);
    GmmRequirements gmmRequirements{};
    gmmRequirements.allowLargePages = true;
    gmmRequirements.preferCompressed = false;
    gfxAllocation->setDefaultGmm(std::make_unique<Gmm>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->getGmmHelper(), nullptr, 1, 0, GmmResourceUsageType::oclBuffer, StorageInfo{}, gmmRequirements));

    tbxCsr.dumpAllocation(*gfxAllocation);
    EXPECT_FALSE(mockHardwareContext->dumpSurfaceCalled);
    EXPECT_FALSE(gfxAllocation->isAllocDumpable());

    gfxAllocation->setAllocDumpable(true, false);
    tbxCsr.dumpAllocation(*gfxAllocation);
    EXPECT_FALSE(gfxAllocation->isAllocDumpable());
    EXPECT_TRUE(mockHardwareContext->dumpSurfaceCalled);

    memoryManager->freeGraphicsMemory(gfxAllocation);
}

HWTEST_F(TbxCommandStreamTests, givenTimestampBufferAllocationWhenTbxWriteMemoryIsCalledForAllocationThenItIsOneTimeWriteable) {
    TbxCommandStreamReceiverHw<FamilyType> *tbxCsr = (TbxCommandStreamReceiverHw<FamilyType> *)pCommandStreamReceiver;
    tbxCsr->initializeEngine();
    MemoryManager *memoryManager = tbxCsr->getMemoryManager();
    ASSERT_NE(nullptr, memoryManager);

    size_t alignedSize = MemoryConstants::pageSize64k;
    AllocationType allocationType = NEO::AllocationType::gpuTimestampDeviceBuffer;

    AllocationProperties allocationProperties{pDevice->getRootDeviceIndex(),
                                              true,
                                              alignedSize,
                                              allocationType,
                                              false,
                                              false,
                                              pDevice->getDeviceBitfield()};

    auto timestampAllocation = memoryManager->allocateGraphicsMemoryWithProperties(allocationProperties);
    ASSERT_NE(nullptr, timestampAllocation);

    timestampAllocation->setTbxWritable(true, GraphicsAllocation::defaultBank);

    EXPECT_TRUE(tbxCsr->writeMemory(*timestampAllocation));
    EXPECT_FALSE(timestampAllocation->isTbxWritable(GraphicsAllocation::defaultBank));

    memoryManager->freeGraphicsMemory(timestampAllocation);
}

template <typename FamilyType>
class MockTbxCsrForPageFaultTests : public MockTbxCsr<FamilyType> {
  public:
    using MockTbxCsr<FamilyType>::MockTbxCsr;

    CpuPageFaultManager *getTbxPageFaultManager() override {
        return this->tbxFaultManager.get();
    }

    bool writeMemory(GraphicsAllocation &graphicsAllocation) override {
        writeCalled = true;
        latestWrittenAllocation = &graphicsAllocation;
        if (skipBaseClassWrite) {
            return true;
        }
        return MockTbxCsr<FamilyType>::writeMemory(graphicsAllocation);
    }

    using MockTbxCsr<FamilyType>::isAllocTbxFaultable;

    std::unique_ptr<TbxPageFaultManager> tbxFaultManager = TbxPageFaultManager::create();
    GraphicsAllocation *latestWrittenAllocation = nullptr;
    bool writeCalled = false;
    bool skipBaseClassWrite = false;
};

HWTEST_F(TbxCommandStreamTests, givenTbxModeWhenHostWritesHostAllocThenAllocShouldBeDownloadedAndWritable) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    EXPECT_TRUE(tbxCsr->tbxFaultManager->checkFaultHandlerFromPageFaultManager());

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    uint64_t gpuAddress;
    void *cpuAddress;
    size_t size;

    EXPECT_TRUE(tbxCsr->getParametersForMemory(*gfxAlloc1, gpuAddress, cpuAddress, size));

    tbxCsr->writeMemory(*gfxAlloc1);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));

    // accessing outside address range does not affect inserted host allocs
    auto ptrBelow = (void *)0x0;
    EXPECT_FALSE(tbxCsr->tbxFaultManager->verifyAndHandlePageFault(ptrBelow, true));
    auto ptrAbove = ptrOffset(cpuAddress, size + 1);
    EXPECT_FALSE(tbxCsr->tbxFaultManager->verifyAndHandlePageFault(ptrAbove, true));
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));

    *reinterpret_cast<char *>(cpuAddress) = 1;
    EXPECT_TRUE(tbxCsr->isTbxWritable(*gfxAlloc1));
    EXPECT_TRUE(tbxCsr->makeCoherentCalled);
    tbxCsr->makeCoherentCalled = false;

    tbxCsr->writeMemory(*gfxAlloc1);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));

    // accessing address with offset that is still in alloc range should
    // also make writable and download
    reinterpret_cast<char *>(cpuAddress)[1] = 1;
    EXPECT_TRUE(tbxCsr->isTbxWritable(*gfxAlloc1));
    EXPECT_TRUE(tbxCsr->makeCoherentCalled);
    tbxCsr->makeCoherentCalled = false;

    // for coverage
    tbxCsr->tbxFaultManager->removeAllocation(static_cast<GraphicsAllocation *>(nullptr));
    tbxCsr->tbxFaultManager->removeAllocation(gfxAlloc1);

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

template <typename FamilyType>
class MockTbxCsrWithShortDownloadTimeout : public MockTbxCsrForPageFaultTests<FamilyType> {
  public:
    using MockTbxCsrForPageFaultTests<FamilyType>::MockTbxCsrForPageFaultTests;
    using CommandStreamReceiver::downloadAllocationImpl;

    uint64_t getNonBlockingDownloadTimeoutMs() const override {
        return 1;
    }
};

HWTEST_F(TbxCommandStreamTests, givenHostAllocWrittenByHostAfterDownloadWhenDownloadingAllocationsThenItIsRemovedFromDownloadListWithoutDownload) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);

    std::set<GraphicsAllocation *> downloadedAllocations;
    auto tbxCsr = std::make_unique<MockTbxCsrWithShortDownloadTimeout<FamilyType>>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);
    tbxCsr->initializeTagAllocation();

    auto memoryManager = pDevice->getMemoryManager();
    auto hostAllocation = memoryManager->allocateGraphicsMemoryWithProperties({pDevice->getRootDeviceIndex(), MemoryConstants::pageSize, AllocationType::bufferHostMemory, pDevice->getDeviceBitfield()});
    ASSERT_NE(nullptr, hostAllocation);

    uint64_t gpuAddress = 0;
    void *cpuAddress = nullptr;
    size_t size = 0;
    EXPECT_TRUE(tbxCsr->getParametersForMemory(*hostAllocation, gpuAddress, cpuAddress, size));

    tbxCsr->writeMemory(*hostAllocation);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*hostAllocation));
    *reinterpret_cast<char *>(cpuAddress) = 1;
    EXPECT_TRUE(tbxCsr->isTbxWritable(*hostAllocation));

    tbxCsr->downloadAllocationImpl = [&downloadedAllocations](GraphicsAllocation &gfxAllocation, uint64_t, size_t) {
        downloadedAllocations.insert(&gfxAllocation);
    };

    const auto contextId = tbxCsr->getOsContext().getContextId();
    MockGraphicsAllocation deviceAllocation;
    hostAllocation->updateTaskCount(1u, contextId);
    deviceAllocation.updateTaskCount(1u, contextId);
    *tbxCsr->getTagAddress() = 0u;
    tbxCsr->latestFlushedTaskCount = 1u;

    tbxCsr->allocationsForDownload = {hostAllocation, &deviceAllocation};
    tbxCsr->downloadAllocations(false, 1u);

    EXPECT_EQ(std::set<GraphicsAllocation *>({tbxCsr->getTagAllocation(), &deviceAllocation}), downloadedAllocations);
    EXPECT_EQ(std::set<GraphicsAllocation *>({&deviceAllocation}), tbxCsr->allocationsForDownload);

    downloadedAllocations.clear();
    *tbxCsr->getTagAddress() = 1u;
    tbxCsr->allocationsForDownload = {hostAllocation, &deviceAllocation};
    tbxCsr->downloadAllocations(true, 1u);

    EXPECT_EQ(std::set<GraphicsAllocation *>({&deviceAllocation}), downloadedAllocations);
    EXPECT_TRUE(tbxCsr->allocationsForDownload.empty());

    tbxCsr->downloadAllocationImpl = nullptr;
    tbxCsr->tbxFaultManager->removeAllocation(hostAllocation);
    memoryManager->freeGraphicsMemory(hostAllocation);
}

class MockTbxPageFaultManager : public TbxPageFaultManager {
  public:
    using TbxPageFaultManager::memoryDataTbx;
    using TbxPageFaultManager::TbxPageFaultManager;
};

HWTEST_F(TbxCommandStreamTests, givenTbxPageFaultManagerWithHostBufferWhenEndHostFunctionScopeIsCalledWithDownloadedAllocationThenWriteMemoryIsCalledCorrectly) {

    DebugManagerStateRestore restorer{};
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    EXPECT_TRUE(tbxCsr->tbxFaultManager->checkFaultHandlerFromPageFaultManager());

    auto memoryManager = pDevice->getMemoryManager();

    auto pageFaultManager = std::make_unique<MockPageFaultManagerImpl<MockTbxPageFaultManager>>();

    NEO::GraphicsAllocation *alloc = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    pageFaultManager->uploadTbxAllocationsDuringHostFunction();

    void *ptr = alloc->getDriverAllocatedCpuPtr();

    tbxCsr->skipBaseClassWrite = true;

    constexpr uint32_t allBanks = std::numeric_limits<uint32_t>::max();

    pageFaultManager->insertAllocation(tbxCsr.get(), alloc, allBanks, ptr, alloc->getUnderlyingBufferSize());

    pageFaultManager->uploadTbxAllocationsDuringHostFunction();
    EXPECT_FALSE(tbxCsr->writeCalled);
    EXPECT_NE(tbxCsr->latestWrittenAllocation, alloc);

    pageFaultManager->memoryDataTbx[ptr].hasBeenDownloaded = true;
    pageFaultManager->uploadTbxAllocationsDuringHostFunction();

    EXPECT_TRUE(tbxCsr->writeCalled);
    EXPECT_EQ(tbxCsr->latestWrittenAllocation, alloc);

    pageFaultManager->removeAllocation(alloc);

    memoryManager->freeGraphicsMemory(alloc);
}

HWTEST_F(TbxCommandStreamTests, givenTbxWithModeWhenHostBufferNotWritableAndProtectedThenDownloadShouldNotCrash) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    EXPECT_TRUE(tbxCsr->tbxFaultManager->checkFaultHandlerFromPageFaultManager());

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    uint64_t gpuAddress;
    void *cpuAddress;
    size_t size;

    EXPECT_TRUE(tbxCsr->getParametersForMemory(*gfxAlloc1, gpuAddress, cpuAddress, size));

    tbxCsr->writeMemory(*gfxAlloc1);
    tbxCsr->downloadAllocationChunkTbx(*gfxAlloc1, 0, gfxAlloc1->getUnderlyingBufferSize());
    EXPECT_TRUE(!tbxCsr->isTbxWritable(*gfxAlloc1));

    static_cast<float *>(cpuAddress)[0] = 1.0f;

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

HWTEST_F(TbxCommandStreamTests, givenAllocationWithNoDriverAllocatedCpuPtrThenIsAllocTbxFaultableShouldReturnFalse) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    EXPECT_TRUE(tbxCsr->tbxFaultManager->checkFaultHandlerFromPageFaultManager());

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    auto cpuPtr = gfxAlloc1->getDriverAllocatedCpuPtr();

    gfxAlloc1->setDriverAllocatedCpuPtr(nullptr);
    EXPECT_FALSE(tbxCsr->isAllocTbxFaultable(gfxAlloc1));

    gfxAlloc1->setDriverAllocatedCpuPtr(cpuPtr);

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

HWTEST_F(TbxCommandStreamTests, givenTbxModeWhenHostReadsHostAllocThenAllocShouldBeDownloadedButNotWritable) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    EXPECT_TRUE(tbxCsr->tbxFaultManager->checkFaultHandlerFromPageFaultManager());

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    uint64_t gpuAddress;
    void *cpuAddress;
    size_t size;

    EXPECT_TRUE(tbxCsr->getParametersForMemory(*gfxAlloc1, gpuAddress, cpuAddress, size));
    *reinterpret_cast<char *>(cpuAddress) = 1;

    tbxCsr->writeMemory(*gfxAlloc1);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));

    auto readVal = *reinterpret_cast<char *>(cpuAddress);
    EXPECT_EQ(1, readVal);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));
    EXPECT_TRUE(tbxCsr->makeCoherentCalled);
    tbxCsr->makeCoherentCalled = false;

    tbxCsr->writeMemory(*gfxAlloc1);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));

    readVal = *reinterpret_cast<char *>(cpuAddress);
    EXPECT_EQ(1, readVal);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));
    EXPECT_TRUE(tbxCsr->makeCoherentCalled);
    tbxCsr->makeCoherentCalled = false;

    // for coverage
    tbxCsr->tbxFaultManager->removeAllocation(static_cast<GraphicsAllocation *>(nullptr));
    tbxCsr->tbxFaultManager->removeAllocation(gfxAlloc1);

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

HWTEST_F(TbxCommandStreamTests, givenTbxModeWhenHandleFaultFalseThenTbxFaultableTypesShouldNotBeHandled) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    EXPECT_TRUE(tbxCsr->tbxFaultManager->checkFaultHandlerFromPageFaultManager());

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    uint64_t gpuAddress;
    void *cpuAddress;
    size_t size;

    EXPECT_TRUE(tbxCsr->getParametersForMemory(*gfxAlloc1, gpuAddress, cpuAddress, size));
    *reinterpret_cast<char *>(cpuAddress) = 1;

    tbxCsr->writeMemory(*gfxAlloc1);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));

    auto readVal = *reinterpret_cast<char *>(cpuAddress);
    EXPECT_EQ(1, readVal);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));
    EXPECT_TRUE(tbxCsr->makeCoherentCalled);
    tbxCsr->makeCoherentCalled = false;

    tbxCsr->writeMemory(*gfxAlloc1);
    EXPECT_FALSE(tbxCsr->isTbxWritable(*gfxAlloc1));

    EXPECT_TRUE(tbxCsr->tbxFaultManager->verifyAndHandlePageFault(cpuAddress, false));
    EXPECT_FALSE(tbxCsr->makeCoherentCalled);

    tbxCsr->tbxFaultManager->removeAllocation(gfxAlloc1);

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

HWTEST_F(TbxCommandStreamTests, givenTbxModeWhenPageFaultManagerIsDisabledThenIsAllocTbxFaultableShouldReturnFalse) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(0);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    EXPECT_TRUE(tbxCsr->tbxFaultManager->checkFaultHandlerFromPageFaultManager());

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});
    EXPECT_FALSE(tbxCsr->isAllocTbxFaultable(gfxAlloc1));

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

HWTEST_F(TbxCommandStreamTests, givenTbxModeWhenPageFaultManagerIsNotAvailableThenIsAllocTbxFaultableShouldReturnFalse) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(0);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);
    tbxCsr->tbxFaultManager.reset(nullptr);

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    EXPECT_FALSE(tbxCsr->isAllocTbxFaultable(gfxAlloc1));

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

static constexpr std::array onceWritableAllocTypesForTbx{
    AllocationType::constantSurface,
    AllocationType::globalSurface,
    AllocationType::kernelIsa,
    AllocationType::kernelIsaInternal,
    AllocationType::privateSurface,
    AllocationType::scratchSurface,
    AllocationType::workPartitionSurface,
    AllocationType::buffer,
    AllocationType::image,
    AllocationType::timestampPacketTagBuffer,
    AllocationType::externalHostPtr,
    AllocationType::mapAllocation,
    AllocationType::svmGpu,
    AllocationType::gpuTimestampDeviceBuffer,
    AllocationType::assertBuffer,
    AllocationType::tagBuffer,
    AllocationType::syncDispatchToken,
    AllocationType::bufferHostMemory,
    AllocationType::hostFunction,
};

HWTEST_F(TbxCommandStreamTests, givenAubOneTimeWritableAllocWhenTbxFaultManagerIsAvailableAndAllocIsTbxFaultableThenTbxFaultableTypesShouldReturnTrue) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    auto backupAllocType = gfxAlloc1->getAllocationType();

    for (const auto &allocType : onceWritableAllocTypesForTbx) {
        gfxAlloc1->setAllocationType(allocType);
        if (allocType == AllocationType::bufferHostMemory) {
            EXPECT_TRUE(tbxCsr->isAllocTbxFaultable(gfxAlloc1));
        }
    }

    gfxAlloc1->setAllocationType(backupAllocType);

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

HWTEST_F(TbxCommandStreamTests, givenAubOneTimeWritableAllocWhenTbxFaultManagerIsAvailableAndAllocIsNotTbxFaultableThenTbxFaultableTypesShouldReturnFalse) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    std::unique_ptr<MockTbxCsrForPageFaultTests<FamilyType>> tbxCsr(new MockTbxCsrForPageFaultTests<FamilyType>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield()));
    tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);

    auto memoryManager = pDevice->getMemoryManager();

    NEO::GraphicsAllocation *gfxAlloc1 = memoryManager->allocateGraphicsMemoryWithProperties(
        {pDevice->getRootDeviceIndex(),
         MemoryConstants::pageSize,
         AllocationType::bufferHostMemory,
         pDevice->getDeviceBitfield()});

    auto backupAllocType = gfxAlloc1->getAllocationType();

    for (const auto &allocType : onceWritableAllocTypesForTbx) {
        gfxAlloc1->setAllocationType(allocType);
        if (allocType != AllocationType::bufferHostMemory && allocType != AllocationType::timestampPacketTagBuffer) {
            EXPECT_FALSE(tbxCsr->isAllocTbxFaultable(gfxAlloc1));
        }
    }

    gfxAlloc1->setAllocationType(backupAllocType);

    memoryManager->freeGraphicsMemory(gfxAlloc1);
}

HWTEST_F(TbxCommandStreamTests, givenPooledAllocationWhenWritePooledMemoryCalledThenWriteMemoryIsInvokedOncePerCall) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());

    uint64_t initGlobalSurfaceData[3];
    NEO::MockGraphicsAllocation globalSurfaceMockGA{initGlobalSurfaceData, sizeof(initGlobalSurfaceData)};

    constexpr size_t chunkOffset = 0;
    constexpr size_t chunkSize = 3 * sizeof(uint64_t);
    std::mutex mtx;

    {
        auto globalSurface = std::make_unique<NEO::SharedPoolAllocation>(&globalSurfaceMockGA, chunkOffset, chunkSize, nullptr, true);
        tbxCsr.writePooledMemory(*globalSurface, false);
    }

    EXPECT_EQ(1u, tbxCsr.writeMemoryChunkCallCount);

    {
        auto globalSurface = std::make_unique<NEO::SharedPoolAllocation>(&globalSurfaceMockGA, chunkOffset, chunkSize, &mtx, true);
        tbxCsr.writePooledMemory(*globalSurface, false);
    }

    EXPECT_EQ(2u, tbxCsr.writeMemoryChunkCallCount);
}

HWTEST_F(TbxCommandStreamTests, givenInitFullPageTablesWhenWritePooledMemoryCalledThenFullAndChunkWritesArePerformed) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());

    uint64_t initGlobalSurfaceData[3];
    NEO::MockGraphicsAllocation globalSurfaceMockGA{initGlobalSurfaceData, sizeof(initGlobalSurfaceData)};

    constexpr size_t chunkOffset = 0;
    constexpr size_t chunkSize = 3 * sizeof(uint64_t);

    auto globalSurface = std::make_unique<NEO::SharedPoolAllocation>(&globalSurfaceMockGA, chunkOffset, chunkSize, nullptr, true);
    tbxCsr.writePooledMemory(*globalSurface, true);

    // 1 write for full page tables
    // 1 write for allocation chunk
    EXPECT_EQ(2u, tbxCsr.writeMemoryChunkCallCount);
}

struct TbxAllocationMemorySharingTests : public TbxCommandStreamTests {
    void SetUp() override {
        TbxCommandStreamTests::SetUp();
        cpuMemory = alignedMalloc(cpuMemorySize, MemoryConstants::pageSize64k);
        aubManager = static_cast<MockAubManager *>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->aubCenter->getAubManager());
    }

    void TearDown() override {
        alignedFree(cpuMemory);
        TbxCommandStreamTests::TearDown();
    }

    std::unique_ptr<MockGraphicsAllocation> createAllocation(void *driverAllocatedCpuPointer, void *cpuPointer, uint64_t allocationGpuAddress, size_t size, MemoryPool pool) {
        return std::make_unique<MockGraphicsAllocation>(0u, 1u, AllocationType::buffer, driverAllocatedCpuPointer, cpuPointer, allocationGpuAddress, size, 0u, pool, false, MemoryManager::maxOsContextCount);
    }

    template <typename FamilyType>
    std::unique_ptr<MockTbxCsr<FamilyType>> createCsrSharingAllocationMemory() {
        auto tbxCsr = std::make_unique<MockTbxCsr<FamilyType>>(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
        tbxCsr->setupContext(*pDevice->getDefaultEngine().osContext);
        tbxCsr->allocationMemorySharedWithSimulator = true;
        return tbxCsr;
    }

    static constexpr size_t cpuMemorySize = 4 * MemoryConstants::pageSize64k;
    static constexpr uint64_t gpuAddress = 0x10000000u;
    static constexpr uint64_t physicalAddress = 0x400000u;
    void *cpuMemory = nullptr;
    MockAubManager *aubManager = nullptr;
};

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationWith4KBPagesWhenSharingAllocationMemoryThenPhysicalSpaceIsReservedIn64KBPagesAndGpuVaIsMappedWith4KBPages) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_TRUE(allocation->isSimulationMemoryShared());
    EXPECT_FALSE(aubManager->writeMemory2Called);
    EXPECT_EQ(1u, aubManager->reserveOnlyPhysicalSpaceCalled);
    ASSERT_EQ(1u, aubManager->reservedPhysicalSpaceParams.size());
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->reservedPhysicalSpaceParams[0].pageSize);
    ASSERT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_EQ(physicalAddress, aubManager->mappedSystemMemoryRanges[0].physicalAddress);
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->mappedSystemMemoryRanges[0].size);
    EXPECT_FALSE(aubManager->mappedSystemMemoryRanges[0].isLocalMemory);
    EXPECT_EQ(cpuMemory, aubManager->mappedSystemMemoryRanges[0].systemMemory);
    ASSERT_EQ(1u, aubManager->mappedGpuVaPhysicalAddresses.size());
    EXPECT_EQ(physicalAddress, aubManager->mappedGpuVaPhysicalAddresses[0]);
    EXPECT_EQ(gpuAddress, aubManager->mappedGpuVaParams[0].gfxAddress);
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->mappedGpuVaParams[0].size);
    EXPECT_EQ(MemoryConstants::pageSize, aubManager->mappedGpuVaParams[0].pageSize);

    tbxCsr->setTbxWritable(true, *allocation);
    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_FALSE(aubManager->writeMemory2Called);
    EXPECT_EQ(1u, aubManager->reserveOnlyPhysicalSpaceCalled);
    EXPECT_EQ(1u, aubManager->mappedGpuVaPhysicalAddresses.size());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationSizeAlignedToPhysicalPageSizeWhenSharingAllocationMemoryThenWholeRangeIsBackedByCpuMemory) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system64KBPages);

    EXPECT_TRUE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));

    ASSERT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->mappedSystemMemoryRanges[0].size);
    EXPECT_FALSE(aubManager->mappedSystemMemoryRanges[0].isLocalMemory);
    EXPECT_EQ(cpuMemory, aubManager->mappedSystemMemoryRanges[0].systemMemory);
    ASSERT_EQ(1u, aubManager->reservedPhysicalSpaceParams.size());
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->reservedPhysicalSpaceParams[0].pageSize);
    ASSERT_EQ(1u, aubManager->mappedGpuVaParams.size());
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->mappedGpuVaParams[0].pageSize);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenPhysicalPageSizeSmallerThanAllocationPageSizeWhenSharingAllocationMemoryThenGpuVaIsMappedWithPhysicalPageSize) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    aubManager->physicalAllocationInfoToReturn.pageSize = MemoryConstants::pageSize;
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system64KBPages);

    EXPECT_TRUE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));

    ASSERT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->mappedSystemMemoryRanges[0].size);
    ASSERT_EQ(1u, aubManager->mappedGpuVaParams.size());
    EXPECT_EQ(MemoryConstants::pageSize, aubManager->mappedGpuVaParams[0].pageSize);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenSingleBankLocalMemoryAllocationWhenWritingAllocationThenCpuMemoryBacksReservedLocalMemoryPages) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::localMemory);
    allocation->storageInfo.memoryBanks = 0b1;

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_TRUE(allocation->isSimulationMemoryShared());
    EXPECT_FALSE(aubManager->writeMemory2Called);
    ASSERT_EQ(1u, aubManager->reservedPhysicalSpaceParams.size());
    EXPECT_EQ(0b1u, aubManager->reservedPhysicalSpaceParams[0].memoryBanks);
    ASSERT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_TRUE(aubManager->mappedSystemMemoryRanges[0].isLocalMemory);
    EXPECT_EQ(cpuMemory, aubManager->mappedSystemMemoryRanges[0].systemMemory);
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->mappedSystemMemoryRanges[0].size);
    ASSERT_EQ(1u, aubManager->mappedGpuVaParams.size());
    EXPECT_EQ(0b1u, aubManager->mappedGpuVaParams[0].memoryBanks);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenMultiBankLocalMemoryAllocationWhenWritingAllocationThenMemoryIsCopiedInsteadOfShared) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::localMemory);
    allocation->storageInfo.memoryBanks = 0b11;

    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));
    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_FALSE(allocation->isSimulationMemoryShared());
    EXPECT_EQ(0u, aubManager->reserveOnlyPhysicalSpaceCalled);
    EXPECT_TRUE(aubManager->mappedSystemMemoryRanges.empty());
    EXPECT_TRUE(aubManager->mappedGpuVaPhysicalAddresses.empty());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenLocalMemoryAllocationWithoutClonedPageTablesNotWrittenByRootCsrWhenSharingAllocationMemoryThenNothingIsMapped) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::localMemory);
    allocation->storageInfo.cloningOfPageTables = false;
    allocation->storageInfo.memoryBanks = 0b1;
    allocation->storageInfo.pageTablesVisibility = 0b11;

    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));

    EXPECT_FALSE(allocation->isSimulationMemorySharingAttempted());
    EXPECT_EQ(0u, aubManager->reserveOnlyPhysicalSpaceCalled);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenCompressedLocalMemoryAllocationWhenSharingAllocationMemoryThenNothingIsMapped) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::localMemory);
    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    allocation->setDefaultGmm(std::move(gmm));

    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));

    EXPECT_EQ(0u, aubManager->reserveOnlyPhysicalSpaceCalled);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationMemoryNotSharedWithSimulatorWhenWritingAllocationThenMemoryIsCopied) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    tbxCsr.setupContext(*pDevice->getDefaultEngine().osContext);
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_FALSE(tbxCsr.allocationMemorySharedWithSimulator);
    EXPECT_TRUE(tbxCsr.writeMemory(*allocation));

    EXPECT_TRUE(aubManager->writeMemory2Called);
    EXPECT_FALSE(allocation->isSimulationMemoryShared());
    EXPECT_EQ(0u, aubManager->reserveOnlyPhysicalSpaceCalled);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenPhysicalSpaceReservationFailureWhenWritingAllocationThenMemoryIsCopied) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    aubManager->reserveOnlyPhysicalSpaceResult = false;
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_EQ(1u, aubManager->reserveOnlyPhysicalSpaceCalled);
    EXPECT_TRUE(aubManager->mappedSystemMemoryRanges.empty());
    EXPECT_TRUE(aubManager->mappedGpuVaPhysicalAddresses.empty());
    EXPECT_TRUE(aubManager->writeMemory2Called);
    EXPECT_FALSE(allocation->isSimulationMemoryShared());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationMemorySharedWithSimulatorWhenSharingAllocationMemoryThenPageTablesLockIsObtainedEachTime) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto mockAubCenter = static_cast<MockAubCenter *>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->aubCenter.get());
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);
    const auto lockCallsBefore = mockAubCenter->obtainPageTablesLockCalled;

    EXPECT_TRUE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));
    EXPECT_EQ(lockCallsBefore + 1, mockAubCenter->obtainPageTablesLockCalled);

    EXPECT_TRUE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));
    EXPECT_EQ(lockCallsBefore + 2, mockAubCenter->obtainPageTablesLockCalled);
    EXPECT_EQ(1u, aubManager->reserveOnlyPhysicalSpaceCalled);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationMemoryNotSharedWithSimulatorWhenSharingAllocationMemoryThenPageTablesLockIsNotObtained) {
    MockTbxCsr<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    tbxCsr.setupContext(*pDevice->getDefaultEngine().osContext);
    auto mockAubCenter = static_cast<MockAubCenter *>(pDevice->executionEnvironment->rootDeviceEnvironments[0]->aubCenter.get());
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);
    const auto lockCallsBefore = mockAubCenter->obtainPageTablesLockCalled;

    EXPECT_FALSE(tbxCsr.shareAllocationMemoryWithSimulator(*allocation));
    EXPECT_EQ(lockCallsBefore, mockAubCenter->obtainPageTablesLockCalled);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenCpuMemoryMappingFailureWhenWritingAllocationThenMemoryIsCopied) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    aubManager->failingMapSystemMemoryToPhysicalAddressCall = 1;
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_TRUE(aubManager->mappedGpuVaPhysicalAddresses.empty());
    EXPECT_TRUE(aubManager->writeMemory2Called);
    EXPECT_FALSE(allocation->isSimulationMemoryShared());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenSharingFailedWhenWritingAllocationAgainThenSharingIsNotRetriedAndMemoryIsCopied) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    aubManager->failingMapSystemMemoryToPhysicalAddressCall = 1;
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));
    EXPECT_TRUE(allocation->isSimulationMemorySharingAttempted());

    aubManager->writeMemory2Called = false;
    tbxCsr->setTbxWritable(true, *allocation);
    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_EQ(1u, aubManager->reserveOnlyPhysicalSpaceCalled);
    EXPECT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_TRUE(aubManager->writeMemory2Called);
    EXPECT_FALSE(allocation->isSimulationMemoryShared());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationSizeNotAlignedToPhysicalPageSizeWhenWritingAllocationThenNothingIsMappedAndMemoryIsCopied) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, 0x1800u, MemoryPool::system4KBPages);

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_EQ(0u, aubManager->reserveOnlyPhysicalSpaceCalled);
    EXPECT_TRUE(aubManager->mappedSystemMemoryRanges.empty());
    EXPECT_TRUE(aubManager->mappedGpuVaPhysicalAddresses.empty());
    EXPECT_TRUE(aubManager->writeMemory2Called);
    EXPECT_FALSE(allocation->isSimulationMemoryShared());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationMemorySharedWithSimulatorWhenSharingAllocationMemoryThenTlbFlushIsRequiredOnRegisteredOsContexts) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto &osContext = *pDevice->getDefaultEngine().osContext;
    osContext.setTlbFlushed(osContext.peekTlbFlushCounter());
    ASSERT_FALSE(osContext.isTlbFlushRequired());
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_TRUE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));

    EXPECT_TRUE(osContext.isTlbFlushRequired());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenSharingFailureWhenSharingAllocationMemoryThenTlbFlushIsNotRequired) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    aubManager->mapGpuVa2Result = false;
    auto &osContext = *pDevice->getDefaultEngine().osContext;
    osContext.setTlbFlushed(osContext.peekTlbFlushCounter());
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));

    EXPECT_FALSE(osContext.isTlbFlushRequired());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenGpuVaMappingFailureWhenWritingAllocationThenMemoryIsCopied) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    aubManager->mapGpuVa2Result = false;
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_EQ(1u, aubManager->mappedGpuVaPhysicalAddresses.size());
    EXPECT_TRUE(aubManager->writeMemory2Called);
    EXPECT_FALSE(allocation->isSimulationMemoryShared());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationWhichCannotShareMemoryWhenSharingAllocationMemoryThenNothingIsMapped) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();

    auto allocationWithoutDriverMemory = createAllocation(nullptr, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);
    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocationWithoutDriverMemory));

    auto allocationWithMisalignedGpuAddress = createAllocation(cpuMemory, cpuMemory, gpuAddress + MemoryConstants::pageSize, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);
    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocationWithMisalignedGpuAddress));

    auto allocationWithMisalignedCpuAddress = createAllocation(cpuMemory, ptrOffset(cpuMemory, 0x100), gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);
    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocationWithMisalignedCpuAddress));

    auto emptyAllocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, 0u, MemoryPool::system4KBPages);
    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*emptyAllocation));

    auto compressedAllocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);
    auto gmm = std::make_unique<MockGmm>(pDevice->getGmmHelper());
    gmm->setCompressionEnabled(true);
    compressedAllocation->setDefaultGmm(std::move(gmm));
    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*compressedAllocation));

    EXPECT_EQ(0u, aubManager->reserveOnlyPhysicalSpaceCalled);
    EXPECT_TRUE(aubManager->mappedGpuVaPhysicalAddresses.empty());
}

HWTEST_F(TbxAllocationMemorySharingTests, givenNonSvmHostPtrAllocationWithOffsetInPageWhenSharingAllocationMemoryThenPageAlignedHostRangeIsMappedAtPrivateGpuVa) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    constexpr size_t offsetInPage = 0x100;
    constexpr size_t hostPtrSize = MemoryConstants::pageSize + 0x200;
    auto allocation = createAllocation(nullptr, ptrOffset(cpuMemory, offsetInPage), gpuAddress, hostPtrSize, MemoryPool::system4KBPages);
    allocation->setAllocationType(AllocationType::externalHostPtr);
    allocation->setAllocationOffset(offsetInPage);

    EXPECT_TRUE(tbxCsr->writeMemory(*allocation));

    EXPECT_TRUE(allocation->isSimulationMemoryShared());
    EXPECT_FALSE(aubManager->writeMemory2Called);
    ASSERT_EQ(1u, aubManager->reservedPhysicalSpaceParams.size());
    EXPECT_EQ(gpuAddress, aubManager->reservedPhysicalSpaceParams[0].gfxAddress);
    EXPECT_EQ(MemoryConstants::pageSize64k, aubManager->reservedPhysicalSpaceParams[0].size);
    ASSERT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_EQ(cpuMemory, aubManager->mappedSystemMemoryRanges[0].systemMemory);
    EXPECT_EQ(2 * MemoryConstants::pageSize, aubManager->mappedSystemMemoryRanges[0].size);
    ASSERT_EQ(1u, aubManager->mappedGpuVaParams.size());
    EXPECT_EQ(gpuAddress, aubManager->mappedGpuVaParams[0].gfxAddress);
    EXPECT_EQ(2 * MemoryConstants::pageSize, aubManager->mappedGpuVaParams[0].size);
    EXPECT_EQ(MemoryConstants::pageSize, aubManager->mappedGpuVaParams[0].pageSize);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenTwoNonSvmHostPtrAllocationsOfSameHostRangeAtDifferentGpuVasWhenWritingAllocationsThenBothGpuVasAreBackedBySameHostMemory) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto firstAllocation = createAllocation(nullptr, cpuMemory, gpuAddress, MemoryConstants::pageSize, MemoryPool::system4KBPages);
    firstAllocation->setAllocationType(AllocationType::externalHostPtr);
    auto secondAllocation = createAllocation(nullptr, cpuMemory, gpuAddress + MemoryConstants::pageSize64k, MemoryConstants::pageSize, MemoryPool::system4KBPages);
    secondAllocation->setAllocationType(AllocationType::externalHostPtr);

    EXPECT_TRUE(tbxCsr->writeMemory(*firstAllocation));
    EXPECT_TRUE(tbxCsr->writeMemory(*secondAllocation));

    EXPECT_TRUE(firstAllocation->isSimulationMemoryShared());
    EXPECT_TRUE(secondAllocation->isSimulationMemoryShared());
    EXPECT_FALSE(aubManager->writeMemory2Called);
    ASSERT_EQ(2u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_EQ(cpuMemory, aubManager->mappedSystemMemoryRanges[0].systemMemory);
    EXPECT_EQ(cpuMemory, aubManager->mappedSystemMemoryRanges[1].systemMemory);
    ASSERT_EQ(2u, aubManager->mappedGpuVaParams.size());
    EXPECT_EQ(gpuAddress, aubManager->mappedGpuVaParams[0].gfxAddress);
    EXPECT_EQ(gpuAddress + MemoryConstants::pageSize64k, aubManager->mappedGpuVaParams[1].gfxAddress);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenHostPtrAllocationTypesWithoutDriverMemoryWhenSharingAllocationMemoryThenOnlyNonSvmHostPtrAllocationsAreShared) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();

    for (auto allocationType : {AllocationType::externalHostPtr, AllocationType::mapAllocation, AllocationType::bufferHostMemory}) {
        auto allocation = createAllocation(nullptr, cpuMemory, gpuAddress, MemoryConstants::pageSize, MemoryPool::system4KBPages);
        allocation->setAllocationType(allocationType);
        EXPECT_TRUE(MockTbxCsr<FamilyType>::isNonSvmHostPtrAllocation(*allocation));
        EXPECT_TRUE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));
    }
    EXPECT_EQ(3u, aubManager->reserveOnlyPhysicalSpaceCalled);

    auto allocationWithDriverMemory = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize, MemoryPool::system4KBPages);
    allocationWithDriverMemory->setAllocationType(AllocationType::externalHostPtr);
    EXPECT_FALSE(MockTbxCsr<FamilyType>::isNonSvmHostPtrAllocation(*allocationWithDriverMemory));

    auto allocationWithFragments = createAllocation(nullptr, cpuMemory, gpuAddress, MemoryConstants::pageSize, MemoryPool::system4KBPages);
    allocationWithFragments->setAllocationType(AllocationType::externalHostPtr);
    OsHandleStorage fragments;
    fragments.fragmentCount = 1;
    allocationWithFragments->fragmentsStorage = std::make_unique<OsHandleStorage>(fragments);
    EXPECT_FALSE(MockTbxCsr<FamilyType>::isNonSvmHostPtrAllocation(*allocationWithFragments));
    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocationWithFragments));

    auto allocationIn64KBPages = createAllocation(nullptr, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system64KBPages);
    allocationIn64KBPages->setAllocationType(AllocationType::externalHostPtr);
    EXPECT_FALSE(MockTbxCsr<FamilyType>::isNonSvmHostPtrAllocation(*allocationIn64KBPages));
    EXPECT_FALSE(tbxCsr->shareAllocationMemoryWithSimulator(*allocationIn64KBPages));

    EXPECT_EQ(3u, aubManager->reserveOnlyPhysicalSpaceCalled);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenNonSvmHostPtrAllocationWithGpuVaNotAlignedToPhysicalPageSizeWhenSharingAllocationMemoryThenHostRangeIsMappedAtItsOffsetInPhysicalReservation) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    constexpr uint64_t offsetInWindow = MemoryConstants::pageSize64k - MemoryConstants::pageSize;
    auto allocation = createAllocation(nullptr, cpuMemory, gpuAddress + offsetInWindow, 2 * MemoryConstants::pageSize, MemoryPool::system4KBPages);
    allocation->setAllocationType(AllocationType::externalHostPtr);

    EXPECT_TRUE(tbxCsr->shareAllocationMemoryWithSimulator(*allocation));

    ASSERT_EQ(1u, aubManager->reservedPhysicalSpaceParams.size());
    EXPECT_EQ(gpuAddress, aubManager->reservedPhysicalSpaceParams[0].gfxAddress);
    EXPECT_EQ(2 * MemoryConstants::pageSize64k, aubManager->reservedPhysicalSpaceParams[0].size);
    ASSERT_EQ(1u, aubManager->mappedSystemMemoryRanges.size());
    EXPECT_EQ(physicalAddress + offsetInWindow, aubManager->mappedSystemMemoryRanges[0].physicalAddress);
    EXPECT_EQ(2 * MemoryConstants::pageSize, aubManager->mappedSystemMemoryRanges[0].size);
    EXPECT_EQ(cpuMemory, aubManager->mappedSystemMemoryRanges[0].systemMemory);
    ASSERT_EQ(1u, aubManager->mappedGpuVaPhysicalAddresses.size());
    EXPECT_EQ(physicalAddress + offsetInWindow, aubManager->mappedGpuVaPhysicalAddresses[0]);
    EXPECT_EQ(gpuAddress + offsetInWindow, aubManager->mappedGpuVaParams[0].gfxAddress);
    EXPECT_EQ(2 * MemoryConstants::pageSize, aubManager->mappedGpuVaParams[0].size);
    EXPECT_EQ(MemoryConstants::pageSize, aubManager->mappedGpuVaParams[0].pageSize);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenTbxFaultableAllocationWhenSharingAllocationMemoryThenNothingIsMapped) {
    DebugManagerStateRestore stateRestore;
    debugManager.flags.SetCommandStreamReceiver.set(static_cast<int32_t>(CommandStreamReceiverType::tbx));
    debugManager.flags.EnableTbxPageFaultManager.set(1);
    MockTbxCsrForPageFaultTests<FamilyType> tbxCsr(*pDevice->executionEnvironment, pDevice->getDeviceBitfield());
    tbxCsr.setupContext(*pDevice->getDefaultEngine().osContext);
    tbxCsr.allocationMemorySharedWithSimulator = true;
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);
    allocation->setAllocationType(AllocationType::bufferHostMemory);

    EXPECT_TRUE(tbxCsr.isAllocTbxFaultable(allocation.get()));
    EXPECT_FALSE(tbxCsr.shareAllocationMemoryWithSimulator(*allocation));
    EXPECT_EQ(0u, aubManager->reserveOnlyPhysicalSpaceCalled);
}

HWTEST_F(TbxAllocationMemorySharingTests, givenAllocationMemorySharedWithSimulatorWhenUploadingAllocationChunkThenMemoryIsSharedInsteadOfCopied) {
    auto tbxCsr = createCsrSharingAllocationMemory<FamilyType>();
    auto allocation = createAllocation(cpuMemory, cpuMemory, gpuAddress, MemoryConstants::pageSize64k, MemoryPool::system4KBPages);

    tbxCsr->uploadAllocationChunkImpl(*allocation, 0u, MemoryConstants::pageSize);

    EXPECT_TRUE(allocation->isSimulationMemoryShared());
    EXPECT_FALSE(aubManager->writeMemory2Called);
}

struct TbxStarvedHardwareContextsTest : public TbxCommandSteamSimpleTest {
    template <typename FamilyType>
    MockHardwareContext *registerCsrWithTaskCount(MockTbxCsrRegisterDownloadedAllocations<FamilyType> &csr, TaskCountType completedTaskCount) {
        auto osContext = pDevice->getMemoryManager()->createAndRegisterOsContext(&csr, EngineDescriptorHelper::getDefaultDescriptor({aub_stream::ENGINE_BCS, EngineUsage::lowPriority}, pDevice->getDeviceBitfield()));
        csr.setupContext(*osContext);
        csr.initializeTagAllocation();
        csr.taskCount = 1u;
        *csr.getTagAddress() = 0u;
        auto hardwareContext = static_cast<MockHardwareContext *>(csr.hardwareContextController->hardwareContexts[0].get());
        hardwareContext->readMemoryResult.resize(sizeof(TagAddressType));
        *reinterpret_cast<TagAddressType *>(hardwareContext->readMemoryResult.data()) = completedTaskCount;
        return hardwareContext;
    }
};

HWTEST_F(TbxStarvedHardwareContextsTest, givenOtherTbxCsrWithPendingWorkAndInactiveHardwareContextWhenResubmittingStarvedHardwareContextsThenItsHardwareContextIsResubmitted) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto pendingHardwareContext = registerCsrWithTaskCount(pendingCsr, 0u);

    waitingCsr.resubmitStarvedHardwareContexts();

    EXPECT_TRUE(pendingHardwareContext->resubmitCalled);
    EXPECT_EQ(pendingCsr.getTagAllocation()->getGpuAddress(), pendingHardwareContext->latestGpuVaForMemoryRead);
}

HWTEST_F(TbxStarvedHardwareContextsTest, givenOtherTbxCsrWithPendingWorkAndActiveHardwareContextWhenResubmittingStarvedHardwareContextsThenItsHardwareContextIsNotResubmitted) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto pendingHardwareContext = registerCsrWithTaskCount(pendingCsr, 0u);
    pendingHardwareContext->isActiveReturnValue = true;

    waitingCsr.resubmitStarvedHardwareContexts();

    EXPECT_FALSE(pendingHardwareContext->resubmitCalled);
}

HWTEST_F(TbxStarvedHardwareContextsTest, givenOtherTbxCsrWithCompletedWorkWhenResubmittingStarvedHardwareContextsThenItsHardwareContextIsNotResubmitted) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> completedCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto completedHardwareContext = registerCsrWithTaskCount(completedCsr, 1u);

    waitingCsr.resubmitStarvedHardwareContexts();

    EXPECT_FALSE(completedHardwareContext->resubmitCalled);
    EXPECT_TRUE(completedHardwareContext->readMemoryCalled);
    EXPECT_EQ(0u, *completedCsr.getTagAddress());
    EXPECT_FALSE(completedCsr.downloadedAllocations.contains(completedCsr.getTagAllocation()));
}

HWTEST_F(TbxStarvedHardwareContextsTest, givenOtherTbxCsrOwnedByAnotherThreadWhenResubmittingStarvedHardwareContextsThenItIsSkippedAndNextTbxCsrWithPendingWorkIsResubmitted) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> ownedCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto ownedHardwareContext = registerCsrWithTaskCount(ownedCsr, 0u);
    auto pendingHardwareContext = registerCsrWithTaskCount(pendingCsr, 0u);
    ownedCsr.tryObtainUniqueOwnershipFails = true;

    waitingCsr.resubmitStarvedHardwareContexts();

    EXPECT_FALSE(ownedHardwareContext->resubmitCalled);
    EXPECT_FALSE(ownedHardwareContext->readMemoryCalled);
    EXPECT_TRUE(pendingHardwareContext->resubmitCalled);
}

HWTEST_F(TbxStarvedHardwareContextsTest, givenStarvedHardwareContextsResubmittedRecentlyWhenResubmittingAgainThenNothingIsResubmittedUntilIntervalPasses) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto pendingHardwareContext = registerCsrWithTaskCount(pendingCsr, 0u);

    waitingCsr.resubmitStarvedHardwareContexts();
    EXPECT_TRUE(pendingHardwareContext->resubmitCalled);

    pendingHardwareContext->resubmitCalled = false;
    waitingCsr.resubmitStarvedHardwareContexts();
    EXPECT_FALSE(pendingHardwareContext->resubmitCalled);

    waitingCsr.lastStarvedHardwareContextsResubmitTime -= TbxCommandStreamReceiverHw<FamilyType>::starvedHardwareContextsResubmitIntervalNs;
    waitingCsr.resubmitStarvedHardwareContexts();
    EXPECT_TRUE(pendingHardwareContext->resubmitCalled);
}

HWTEST_F(TbxStarvedHardwareContextsTest, givenTwoTbxCsrsWithPendingWorkWhenResubmittingStarvedHardwareContextsThenCsrsAreResubmittedOneAtATimeInTurns) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr0{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr1{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto pendingHardwareContext0 = registerCsrWithTaskCount(pendingCsr0, 0u);
    auto pendingHardwareContext1 = registerCsrWithTaskCount(pendingCsr1, 0u);

    waitingCsr.resubmitStarvedHardwareContexts();
    EXPECT_TRUE(pendingHardwareContext0->resubmitCalled);
    EXPECT_FALSE(pendingHardwareContext1->resubmitCalled);

    pendingHardwareContext0->resubmitCalled = false;
    waitingCsr.lastStarvedHardwareContextsResubmitTime -= TbxCommandStreamReceiverHw<FamilyType>::starvedHardwareContextsResubmitIntervalNs;
    waitingCsr.resubmitStarvedHardwareContexts();
    EXPECT_FALSE(pendingHardwareContext0->resubmitCalled);
    EXPECT_TRUE(pendingHardwareContext1->resubmitCalled);
}

HWTEST_F(TbxStarvedHardwareContextsTest, givenTbxCsrWhenCheckingIfTaskCountIsCompletedByDeviceThenTagIsReadFromSimulatorWithoutUpdatingHostTag) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> csr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto hardwareContext = registerCsrWithTaskCount(csr, 5u);

    EXPECT_TRUE(csr.isTaskCountCompletedByDevice(5u));
    EXPECT_FALSE(csr.isTaskCountCompletedByDevice(6u));
    EXPECT_EQ(csr.getTagAllocation()->getGpuAddress(), hardwareContext->latestGpuVaForMemoryRead);
    EXPECT_EQ(0u, *csr.getTagAddress());
    EXPECT_FALSE(csr.downloadedAllocations.contains(csr.getTagAllocation()));
}

HWTEST_F(TbxStarvedHardwareContextsTest, givenOtherTbxCsrWithPendingWorkWhenTbxCsrPollsTagWhileFlushingSubmissionsThenStarvedHardwareContextIsResubmitted) {
    MockTbxCsrRegisterDownloadedAllocations<FamilyType> waitingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    MockOsContext osContext(0, EngineDescriptorHelper::getDefaultDescriptor(pDevice->getDeviceBitfield()));
    waitingCsr.setupContext(osContext);
    waitingCsr.initializeTagAllocation();
    *waitingCsr.getTagAddress() = 0u;
    waitingCsr.latestFlushedTaskCount = 1u;

    MockTbxCsrRegisterDownloadedAllocations<FamilyType> pendingCsr{*pDevice->executionEnvironment, pDevice->getRootDeviceIndex(), pDevice->getDeviceBitfield()};
    auto pendingHardwareContext = registerCsrWithTaskCount(pendingCsr, 0u);

    waitingCsr.flushSubmissionsAndDownloadAllocations(1u, true);

    EXPECT_TRUE(pendingHardwareContext->resubmitCalled);
}
