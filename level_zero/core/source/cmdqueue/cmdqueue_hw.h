/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/stream_properties.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/hw_mapper.h"
#include "shared/source/helpers/pause_on_gpu_properties.h"
#include "shared/source/unified_memory/unified_memory.h"
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/core/source/cmdlist/command_to_patch.h"
#include "level_zero/core/source/cmdqueue/cmdqueue.h"

namespace NEO {
class ScratchSpaceController;
} // namespace NEO

namespace L0 {
struct CommandListExecutionContext;
struct CountersCrossSyncContainer;
struct PatchPreambleBarrier;
struct CommandList;

template <GFXCORE_FAMILY gfxCoreFamily>
struct CommandQueueHw : public CommandQueue {
    using CommandQueue::CommandQueue;
    using GfxFamily = typename NEO::GfxFamilyMapper<gfxCoreFamily>::GfxFamily;
    CommandQueueHw(Device *device, NEO::CommandStreamReceiver *csr, const ze_command_queue_desc_t *desc);
    ze_result_t createFence(const ze_fence_desc_t *desc, ze_fence_handle_t *phFence) override;
    ze_result_t executeCommandLists(uint32_t numCommandLists,
                                    ze_command_list_handle_t *phCommandLists,
                                    ze_fence_handle_t hFence,
                                    CommandListExecutionInternalOptions &internalOptions) override;

    void programStateBaseAddress(uint64_t gsba, bool useLocalMemoryForIndirectHeap, NEO::LinearStream &commandStream, bool cachedMOCSAllowed, NEO::StreamProperties *streamProperties);
    size_t estimateStateBaseAddressCmdSize();
    size_t estimatePatchPreambleCrossSyncSize(size_t numberCrossSyncs) {
        size_t waitSize = estimateSingleSynchronizationCommandSize(numberCrossSyncs, numberCrossSyncs);
        return waitSize;
    }
    size_t estimateSingleImmediateCompletionCrossSyncSize(size_t numberCrossSyncs, uint32_t partitions) {
        size_t waitSize = estimateSingleSynchronizationCommandSize(numberCrossSyncs * partitions, numberCrossSyncs);
        return waitSize;
    }
    size_t estimatePatchPreambleBarrierSize(const CountersCrossSyncContainer &countersCrossSyncContainer);
    MOCKABLE_VIRTUAL void programFrontEnd(uint64_t scratchAddress, uint32_t perThreadScratchSpaceSlot0Size, NEO::LinearStream &commandStream, NEO::StreamProperties &streamProperties);

    size_t estimateFrontEndCmdSize();
    size_t estimateFrontEndCmdSize(bool isFrontEndDirty);

    void programPipelineSelectIfGpgpuDisabled(NEO::LinearStream &commandStream);

    MOCKABLE_VIRTUAL bool handleScratchSpace(NEO::HeapContainer &heapContainer,
                                             NEO::ScratchSpaceController *scratchController,
                                             NEO::GraphicsAllocation *globalStatelessAllocation,
                                             bool &gsbaState, bool &frontEndState,
                                             uint32_t perThreadScratchSpaceSlot0Size,
                                             uint32_t perThreadScratchSpaceSlot1Size);

    bool getPreemptionCmdProgramming() override;
    void patchCommands(CommandList &commandList, uint64_t scratchAddress, bool patchNewScratchController,
                       bool patchPreambleEnabled, void **patchPreambleBuffer);
    void patchCommands(CommandList &commandList, uint64_t scratchAddress, uint32_t scratch0SizeAllocated, bool patchNewScratchController,
                       bool patchPreambleEnabled, void **patchPreambleBuffer);
    COLD_SECTION NEO::PauseOnGpuProperties::PauseSelection patchDebugPauses(ze_command_list_handle_t *phCommandLists, uint32_t numCommandLists);
    COLD_SECTION void programDebugPause(NEO::LinearStream &commandStream, bool isBlit, bool beforeWorkload);

  protected:
    struct EstimateRegularHeapfulPerCmdlistData {
        CommandListRequiredStateChange cmdListState;
        bool frontEndStateDirty = false;
        bool gpgpuEnabled = false;
        bool baseAddressStateDirty = false;
        bool scmStateDirty = false;
    };
    inline void processMemAdviseOperations(CommandList *commandList);

    MOCKABLE_VIRTUAL ze_result_t executeCommandListsRegularHeapless(CommandListExecutionContext &ctx,
                                                                    uint32_t numCommandLists,
                                                                    ze_command_list_handle_t *commandListHandles,
                                                                    ze_fence_handle_t hFence);

    MOCKABLE_VIRTUAL ze_result_t executeCommandListsRegular(CommandListExecutionContext &ctx,
                                                            uint32_t numCommandLists,
                                                            ze_command_list_handle_t *commandListHandles,
                                                            ze_fence_handle_t hFence);
    inline ze_result_t executeCommandListsCopyOnly(CommandListExecutionContext &ctx,
                                                   uint32_t numCommandLists,
                                                   ze_command_list_handle_t *phCommandLists,
                                                   ze_fence_handle_t hFence);
    inline size_t computeDebuggerCmdsSize(const CommandListExecutionContext &ctx);
    inline size_t computePreemptionSizeForCommandList(CommandListExecutionContext &ctx,
                                                      CommandList *commandList,
                                                      bool &dirtyState);
    inline ze_result_t setupCmdListsAndContextParams(CommandListExecutionContext &ctx,
                                                     ze_command_list_handle_t *phCommandLists,
                                                     uint32_t numCommandLists,
                                                     ze_fence_handle_t hFence);
    MOCKABLE_VIRTUAL bool isDispatchTaskCountPostSyncRequired(ze_fence_handle_t hFence, CommandListExecutionContext &ctx) const;
    inline size_t estimateLinearStreamSizeTotal(CommandListExecutionContext &ctx,
                                                ze_command_list_handle_t *commandListHandles,
                                                uint32_t numCommandLists);
    inline size_t estimateLinearStreamSizeSharedPerCmdList(CommandListExecutionContext &ctx,
                                                           CommandList *commandList);
    inline size_t estimateLinearStreamSizeRegularHeapfulPerCmdList(CommandListExecutionContext &ctx,
                                                                   CommandList *commandList,
                                                                   uint32_t index,
                                                                   EstimateRegularHeapfulPerCmdlistData &sharedData,
                                                                   NEO::StreamProperties &csrStreamProperties);
    inline size_t estimateLinearStreamSizeRegularHeapfulPostCmdList(CommandListExecutionContext &ctx);
    inline size_t estimateLinearStreamSizeSharedPostCmdList(CommandListExecutionContext &ctx, uint32_t numCommandLists);
    inline size_t estimateLinearStreamSizeSharedInitial(CommandListExecutionContext &ctx);
    inline size_t estimateCommandListSecondaryStart(CommandList *commandList);
    inline size_t estimateCommandListPrimaryStart(bool required);
    size_t estimateCommandListPatchPreambleWaitSyncSize(CommandListExecutionContext &ctx, ze_command_list_handle_t *commandListHandles, uint32_t numCommandLists);
    size_t estimateSingleSynchronizationCommandSize(size_t semaphoreCount, size_t indirectLoadCount);
    inline void dispatchSingleSynchronizationCommand(void *&inputCommandBuffer, uint64_t waitAddress, uint64_t waitValue, size_t semaphoreCount, uint32_t offset, NEO::GraphicsAllocation *waitAllocation);
    inline void dispatchSingleSynchronizationCommand(NEO::LinearStream &commandStream, uint64_t waitAddress, uint64_t waitValue, size_t semaphoreCount, uint32_t offset, NEO::GraphicsAllocation *waitAllocation);
    inline size_t estimateCommandListPatchPreambleRequiredSize(CommandListExecutionContext &ctx, CommandList *commandList);
    inline size_t estimateCommandListPatchPreambleInitialSize(CommandListExecutionContext &ctx, uint32_t numCommandLists);
    size_t estimateCommandListCrossSyncCommands(CommandListExecutionContext &ctx);
    inline void retrivePatchPreambleSpace(CommandListExecutionContext &ctx, NEO::LinearStream &commandStream);
    inline void dispatchPatchPreambleEnding(CommandListExecutionContext &ctx);
    inline void dispatchPatchPreambleInOrderNoop(CommandListExecutionContext &ctx, CommandList *commandList);
    inline void dispatchPatchPreambleAsyncPatchElems(CommandListExecutionContext &ctx, CommandList *commandList);
    inline void dispatchPatchPreambleCrossSync(CommandListExecutionContext &ctx, CommandList *commandList, NEO::LinearStream &commandStream);
    inline void dispatchPatchPreambleBarrierSignalAndWait(const PatchPreambleBarrier &barrier, uint64_t waitValue, NEO::LinearStream &commandStream);
    inline void ensurePatchPreambleCounterForSubCmdLists(CommandListExecutionContext &ctx, ze_command_list_handle_t *phCommandLists, uint32_t numCommandLists);
    inline size_t estimateCommandListResidencySize(CommandList *commandList);
    inline void setFrontEndStateProperties(CommandListExecutionContext &ctx);
    inline ze_result_t handleScratchSpaceAndUpdateGSBAStateDirtyFlag(CommandListExecutionContext &ctx);
    MOCKABLE_VIRTUAL ze_result_t makeAlignedChildStreamAndSetGpuBase(NEO::LinearStream &child, size_t requiredSize, CommandListExecutionContext &ctx, NEO::LinearStream *&streamForDispatch);
    inline void getGlobalFenceAndMakeItResident();
    inline void getWorkPartitionAndMakeItResident();
    inline void getGlobalStatelessHeapAndMakeItResident(CommandListExecutionContext &ctx);
    inline void getTagsManagerHeapsAndMakeThemResidentIfSWTagsEnabled(NEO::LinearStream &commandStream);
    inline void makeSbaTrackingBufferResidentIfL0DebuggerEnabled(bool isDebugEnabled);
    inline void programCommandQueueDebugCmdsForDebuggerIfEnabled(bool isDebugEnabled, NEO::LinearStream &commandStream);
    inline void programStateBaseAddressWithGsbaIfDirty(CommandListExecutionContext &ctx,
                                                       ze_command_list_handle_t hCommandList,
                                                       NEO::LinearStream &commandStream);
    inline void programCsrBaseAddressIfPreemptionModeInitial(bool isPreemptionModeInitial, NEO::LinearStream &commandStream);
    inline void programStateSip(bool isStateSipRequired, NEO::LinearStream &commandStream);
    inline void updateOneCmdListPreemptionModeAndCtxStatePreemption(NEO::LinearStream &commandStream,
                                                                    CommandListRequiredStateChange &cmdListRequired);
    inline void makePreemptionAllocationResidentForModeMidThread(bool isDevicePreemptionModeMidThread);
    inline void makeSipIsaResidentIfSipKernelUsed(CommandListExecutionContext &ctx);
    inline void makeDebugSurfaceResidentIfNEODebuggerActive(bool isNEODebuggerActive);
    inline void makeCsrTagAllocationResident();
    inline void makeRayTracingBufferResident(NEO::GraphicsAllocation *rtBuffer);

    inline void programActivePartitionConfig(bool isProgramActivePartitionConfigRequired, NEO::LinearStream &commandStream);
    size_t estimateFrontEndCmdSizeForMultipleCommandLists(bool &isFrontEndStateDirty, CommandList *commandList,
                                                          NEO::StreamProperties &csrState,
                                                          const NEO::StreamProperties &cmdListRequired,
                                                          const NEO::StreamProperties &cmdListFinal,
                                                          NEO::StreamProperties &requiredState,
                                                          bool &propertyDirty,
                                                          bool &frontEndReturnPoint);
    inline void programOneCmdListFrontEndIfDirty(CommandListExecutionContext &ctx,
                                                 NEO::LinearStream &commandStream,
                                                 CommandListRequiredStateChange &cmdListRequiredState);
    inline void programOneCmdListBatchBufferStart(CommandList *commandList, NEO::LinearStream &commandStream, CommandListExecutionContext &ctx);
    inline void programOneCmdListBatchBufferStartPrimaryBatchBuffer(CommandList *commandList, NEO::LinearStream &commandStream, CommandListExecutionContext &ctx);
    inline void programOneCmdListBatchBufferStartSecondaryBatchBuffer(CommandList *commandList, NEO::LinearStream &commandStream, CommandListExecutionContext &ctx);
    inline void programLastCommandListReturnBbStart(
        NEO::LinearStream &commandStream,
        CommandListExecutionContext &ctx);
    inline void programFrontEndAndClearDirtyFlag(bool shouldFrontEndBeProgrammed,
                                                 CommandListExecutionContext &ctx,
                                                 NEO::LinearStream &commandStream,
                                                 NEO::StreamProperties &csrState);
    inline void collectPrintfContentsFromCommandsList(CommandList *commandList);
    inline void migrateSharedAllocationsIfRequested(bool isMigrationRequested, CommandList *commandList);
    inline void prefetchMemoryToDeviceAssociatedWithCmdList(CommandList *commandList);
    inline void assignCsrTaskCountToFenceIfAvailable(ze_fence_handle_t hFence);
    inline void dispatchTaskCountPostSyncRegular(bool isDispatchTaskCountPostSyncRequired, NEO::LinearStream &commandStream);
    inline void dispatchTaskCountPostSyncByMiFlushDw(bool isDispatchTaskCountPostSyncRequired, bool fenceRequired, NEO::LinearStream &commandStream);
    NEO::SubmissionStatus prepareAndSubmitBatchBuffer(CommandListExecutionContext &ctx, NEO::LinearStream &innerCommandStream);

    inline void cleanLeftoverMemory(NEO::LinearStream &outerCommandStream, NEO::LinearStream &innerCommandStream);
    inline void updateTaskCountAndPostSync(bool isDispatchTaskCountPostSyncRequired,
                                           uint32_t numCommandLists,
                                           ze_command_list_handle_t *commandListHandles);
    ze_result_t waitForCommandQueueCompletion(CommandListExecutionContext &ctx);
    inline ze_result_t handleNonParentImmediateStream(ze_fence_handle_t hFence, CommandListExecutionContext &ctx, uint32_t numCommandLists,
                                                      ze_command_list_handle_t *phCommandLists, NEO::LinearStream *streamForDispatch);
    inline ze_result_t handleSubmission(NEO::SubmissionStatus submitRet);
    inline size_t estimatePipelineSelectCmdSizeForMultipleCommandLists(NEO::StreamProperties &csrState,
                                                                       const NEO::StreamProperties &cmdListRequired,
                                                                       const NEO::StreamProperties &cmdListFinal,
                                                                       bool &gpgpuEnabled,
                                                                       NEO::StreamProperties &requiredState,
                                                                       bool &propertyDirty);
    inline size_t estimatePipelineSelectCmdSize();
    inline void programOneCmdListPipelineSelect(NEO::LinearStream &commandStream,
                                                CommandListRequiredStateChange &cmdListRequired);

    inline size_t estimateScmCmdSizeForMultipleCommandLists(NEO::StreamProperties &csrState,
                                                            bool &scmStateDirty,
                                                            const NEO::StreamProperties &cmdListRequired,
                                                            const NEO::StreamProperties &cmdListFinal,
                                                            NEO::StreamProperties &requiredState,
                                                            bool &propertyDirty);

    inline void programRequiredStateComputeModeForCommandList(NEO::LinearStream &commandStream,
                                                              CommandListRequiredStateChange &cmdListRequired);

    inline size_t estimateStateBaseAddressCmdDispatchSize(bool bindingTableBaseAddress);
    inline size_t estimateStateBaseAddressCmdSizeForMultipleCommandLists(bool &baseAddressStateDirty,
                                                                         NEO::HeapAddressModel commandListHeapAddressModel,
                                                                         NEO::StreamProperties &csrState,
                                                                         const NEO::StreamProperties &cmdListRequired,
                                                                         const NEO::StreamProperties &cmdListFinal,
                                                                         NEO::StreamProperties &requiredState,
                                                                         bool &propertyDirty);
    inline size_t estimateStateBaseAddressCmdSizeForGlobalStatelessCommandList(bool &baseAddressStateDirty,
                                                                               NEO::StreamProperties &csrState,
                                                                               const NEO::StreamProperties &cmdListRequired,
                                                                               const NEO::StreamProperties &cmdListFinal,
                                                                               NEO::StreamProperties &requiredState,
                                                                               bool &propertyDirty);
    inline size_t estimateStateBaseAddressCmdSizeForPrivateHeapCommandList(bool &baseAddressStateDirty,
                                                                           NEO::StreamProperties &csrState,
                                                                           const NEO::StreamProperties &cmdListRequired,
                                                                           const NEO::StreamProperties &cmdListFinal,
                                                                           NEO::StreamProperties &requiredState,
                                                                           bool &propertyDirty);
    inline size_t estimateStateBaseAddressDebugTracking();

    inline void programRequiredStateBaseAddressForCommandList(CommandListExecutionContext &ctx,
                                                              NEO::LinearStream &commandStream,
                                                              CommandListRequiredStateChange &cmdListRequired);
    inline void programRequiredCacheFlushes(CommandListExecutionContext &ctx,
                                            NEO::LinearStream &commandStream);
    inline void updateBaseAddressState(CommandList *lastCommandList);
    inline void updateDebugSurfaceState(CommandListExecutionContext &ctx);
    inline void patchCommands(CommandList &commandList, CommandListExecutionContext &ctx);
    inline void getScratchPatchParams(CommandList &commandList, CommandListExecutionContext &ctx, uint64_t &scratchAddress, bool &patchNewScratchController);
    inline bool isScratchPatchRequired(CommandList &commandList, CommandListExecutionContext &ctx);
    void prepareInOrderCommandList(CommandList *commandList, CommandListExecutionContext &ctx);
    inline void handleIndirectMigration(CommandListExecutionContext &ctx, std::unique_lock<std::mutex> &lockForIndirect);
    struct CommandsToPatchVisitor {
        CommandQueueHw &queue;
        uint32_t &hostFunctionsCounter;
        uint64_t scratchAddress;
        uint32_t scratch0SizeAllocated;
        void **patchPreambleBuffer;
        bool patchNewScratchController;
        bool patchPreambleEnabled;

        void operator()(PatchInvalidPatchType &patchElem) {
            UNRECOVERABLE_IF(true);
        }

        void operator()(PatchDebugPause &) {}

        void operator()(PatchFrontEndState &patchElem);
        void operator()(PatchComputeWalkerInlineDataScratch &patchElem);
        void operator()(PatchComputeWalkerImplicitArgsScratch &patchElem);
        void operator()(PatchNoopSpace &patchElem);
        void operator()(PatchHostFunctionId &patchElem);
        void operator()(PatchHostFunctionWait &patchElem);
    };

    size_t alignedChildStreamPadding{};
};

} // namespace L0
