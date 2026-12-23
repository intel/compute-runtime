/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_container/command_encoder.h"
#include "shared/source/command_container/encode_surface_state.h"
#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/scratch_space_controller.h"
#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/in_order_cmd_helpers.h"
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/indirect_heap/indirect_heap.h"
#include "shared/source/kernel/kernel_descriptor.h"
#include "shared/source/os_interface/product_helper.h"
#include "shared/source/utilities/tag_allocator.h"

#include "implicit_args.h"

#include <algorithm>

namespace NEO {

template <typename Family>
void appendTdlRowArbitrationPolicy(typename Family::STATE_COMPUTE_MODE &stateComputeMode, uint32_t &maskBits2) {
    using TDL_ROW_ARBITRATION_POLICY = typename Family::STATE_COMPUTE_MODE::TDL_ROW_ARBITRATION_POLICY;

    if (debugManager.flags.ScmTdlRowArbitrationPolicyOverride.get() != -1) [[unlikely]] {
        stateComputeMode.setTdlRowArbitrationPolicy(static_cast<TDL_ROW_ARBITRATION_POLICY>(debugManager.flags.ScmTdlRowArbitrationPolicyOverride.get()));
        maskBits2 |= Family::stateComputeModeTdlRowArbitrationPolicyMask;
    }
}

template <typename Family>
void EncodeSurfaceState<Family>::setAuxParamsForMCSCCS(R_SURFACE_STATE *surfaceState, const HardwareInfo &hwInfo) {
    surfaceState->setAuxiliarySurfaceMode(AUXILIARY_SURFACE_MODE::AUXILIARY_SURFACE_MODE_AUX_MCS);
}

template <typename Family>
void EncodeSurfaceState<Family>::setPitchForScratch(R_SURFACE_STATE *surfaceState, uint32_t pitchInBytes, const ProductHelper &productHelper) {
    if (!productHelper.isAvailableExtendedScratch()) {
        surfaceState->setSurfacePitch(pitchInBytes);
        return;
    }
    auto pitchInUnitsOf64Bytes = pitchInBytes / 64;
    surfaceState->setSurfacePitch(pitchInUnitsOf64Bytes);
    surfaceState->setExtendScratchSurfaceSize(true);
}

template <typename Family>
uint32_t EncodeSurfaceState<Family>::getPitchForScratchInBytes(R_SURFACE_STATE *surfaceState, const ProductHelper &productHelper) {
    if (!productHelper.isAvailableExtendedScratch()) {
        return surfaceState->getSurfacePitch();
    }
    auto pitchInUnitsOf64Bytes = surfaceState->getSurfacePitch();
    return 64 * pitchInUnitsOf64Bytes;
}

template <typename Family>
bool EncodeDispatchKernel<Family>::setScratchAddress(uint64_t &scratchAddress, uint32_t requiredScratchSlot0Size, uint32_t requiredScratchSlot1Size, IndirectHeap *ssh, CommandStreamReceiver &submissionCsr) {

    if (requiredScratchSlot0Size > 0u || requiredScratchSlot1Size > 0u) {
        auto primaryCsr = submissionCsr.getPrimaryCsr();
        auto &scratchOwnerCsr = primaryCsr ? *primaryCsr : submissionCsr;
        auto scratchOwnerLock = scratchOwnerCsr.obtainUniqueOwnership();

        auto scratchController = submissionCsr.getPrimaryScratchSpaceController();
        UNRECOVERABLE_IF(scratchController == nullptr);
        bool sbaStateDirty = false;
        bool frontEndStateDirty = false;
        const bool scratchSpaceReady = scratchController->setRequiredScratchSpace(ssh->getCpuBase(), 0, requiredScratchSlot0Size, requiredScratchSlot1Size,
                                                                                  submissionCsr.getOsContext(), sbaStateDirty, frontEndStateDirty);
        if (!scratchSpaceReady) {
            return false;
        }
        if (scratchController->getScratchSpaceSlot0Allocation()) {
            submissionCsr.makeResident(*scratchController->getScratchSpaceSlot0Allocation());
        }
        if (scratchController->getScratchSpaceSlot1Allocation()) {
            submissionCsr.makeResident(*scratchController->getScratchSpaceSlot1Allocation());
        }

        scratchAddress = ssh->getGpuBase() + scratchController->getScratchPatchAddress();
    }
    return true;
}

template <typename Family>
template <typename InterfaceDescriptorType>
void EncodeDispatchKernel<Family>::encodeEuSchedulingPolicy(InterfaceDescriptorType *pInterfaceDescriptor, ThreadArbitrationPolicy kernelThreadArbitrationPolicy, int32_t defaultPipelinedThreadArbitrationPolicy) {
    auto pipelinedThreadArbitrationPolicy = kernelThreadArbitrationPolicy;

    if (pipelinedThreadArbitrationPolicy == ThreadArbitrationPolicy::NotPresent) {
        pipelinedThreadArbitrationPolicy = static_cast<ThreadArbitrationPolicy>(defaultPipelinedThreadArbitrationPolicy);
    }

    if (debugManager.flags.OverrideThreadArbitrationPolicy.get() != -1) [[unlikely]] {
        pipelinedThreadArbitrationPolicy = static_cast<ThreadArbitrationPolicy>(debugManager.flags.OverrideThreadArbitrationPolicy.get());
    }

    using EU_THREAD_SCHEDULING_MODE_OVERRIDE = typename InterfaceDescriptorType::EU_THREAD_SCHEDULING_MODE_OVERRIDE;

    switch (pipelinedThreadArbitrationPolicy) {
    case ThreadArbitrationPolicy::RoundRobin:
        pInterfaceDescriptor->setEuThreadSchedulingModeOverride(EU_THREAD_SCHEDULING_MODE_OVERRIDE::EU_THREAD_SCHEDULING_MODE_OVERRIDE_ROUND_ROBIN);
        break;
    case ThreadArbitrationPolicy::AgeBased:
        pInterfaceDescriptor->setEuThreadSchedulingModeOverride(EU_THREAD_SCHEDULING_MODE_OVERRIDE::EU_THREAD_SCHEDULING_MODE_OVERRIDE_OLDEST_FIRST);
        break;
    case ThreadArbitrationPolicy::RoundRobinAfterDependency:
        pInterfaceDescriptor->setEuThreadSchedulingModeOverride(EU_THREAD_SCHEDULING_MODE_OVERRIDE::EU_THREAD_SCHEDULING_MODE_OVERRIDE_STALL_BASED_ROUND_ROBIN);
        break;
    default:
        pInterfaceDescriptor->setEuThreadSchedulingModeOverride(EU_THREAD_SCHEDULING_MODE_OVERRIDE::EU_THREAD_SCHEDULING_MODE_OVERRIDE_STALL_BASED_ROUND_ROBIN);
    }
}

template <typename Family>
bool EncodeDispatchKernel<Family>::singleTileExecImplicitScalingRequired(bool cooperativeKernel) {
    if (debugManager.flags.SingleTileExecutionForCooperativeKernels.get() == 1) [[unlikely]] {
        return cooperativeKernel;
    }

    return false;
}

template <typename Family>
template <typename CommandType>
void EncodePostSync<Family>::encodeL3Flush(CommandType &cmd, const EncodePostSyncArgs &args) {

    using POSTSYNC_DATA_TYPE = decltype(Family::template getPostSyncType<CommandType>());
    if constexpr (std::is_same_v<POSTSYNC_DATA_TYPE, typename Family::POSTSYNC_DATA_2>) {
        bool l2Flush = args.dcFlushEnable && args.isFlushL3ForExternalAllocationRequired;
        bool l2TransientFlush = args.dcFlushEnable && args.isFlushL3ForHostUsmRequired;

        cmd.getPostSync().setL2Flush(l2Flush);
        cmd.getPostSync().setL2TransientFlush(l2TransientFlush);
    }
}

template <typename Family>
template <typename CommandType>
void EncodePostSync<Family>::setupPostSyncForInOrderExec(CommandType &cmd, const EncodePostSyncArgs &args) {
    using POSTSYNC_DATA_TYPE = decltype(Family::template getPostSyncType<CommandType>());
    auto gmmHelper = args.device->getGmmHelper();
    uint32_t mocs = args.dcFlushEnable ? gmmHelper->getUncachedMOCS() : gmmHelper->getL3EnabledMOCS();
    if (debugManager.flags.OverridePostSyncMocs.get() != -1) [[unlikely]] {
        mocs = debugManager.flags.OverridePostSyncMocs.get();
    }

    auto requiresSystemMemoryFence = args.requiresSystemMemoryFence();
    int32_t overrideProgramSystemMemoryFence = debugManager.flags.ProgramGlobalFenceAsPostSyncOperationInComputeWalker.get();
    if (overrideProgramSystemMemoryFence != -1) {
        requiresSystemMemoryFence = !!overrideProgramSystemMemoryFence;
    }

    const uint64_t deviceGpuVa = args.inOrderExecInfo->getBaseDeviceAddress() + args.inOrderExecInfo->getAllocationOffset();
    const uint64_t data = args.inOrderCounterValue;

    uint32_t postSyncId = 0;
    // COMPUTE_WALKER_2 reads the interrupt enable only from PostSync0

    if (args.inOrderExecInfo->isAtomicDeviceSignalling()) {
        setPostSyncData(getPostSync(cmd, postSyncId++), POSTSYNC_DATA_TYPE::OPERATION_ATOMIC_OPN, deviceGpuVa, args.inOrderAtomicSignallingValue,
                        static_cast<uint32_t>(POSTSYNC_DATA_TYPE::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B), mocs, args.interruptEvent, requiresSystemMemoryFence);
    } else {
        setPostSyncData(getPostSync(cmd, postSyncId++), POSTSYNC_DATA_TYPE::OPERATION_WRITE_IMMEDIATE_DATA, deviceGpuVa, data, 0, mocs, args.interruptEvent, requiresSystemMemoryFence);
    }

    if (args.inOrderExecInfo->isHostStorageDuplicated()) {
        setPostSyncData(getPostSync(cmd, postSyncId++), POSTSYNC_DATA_TYPE::OPERATION_WRITE_IMMEDIATE_DATA, args.inOrderExecInfo->getBaseHostGpuAddress(args.inOrderHostCounterSlot), data, 0, mocs, false, requiresSystemMemoryFence);
    }

    if (args.inOrderExecInfo->getInterruptFence()) {
        setPostSyncData(getPostSync(cmd, postSyncId++), POSTSYNC_DATA_TYPE::OPERATION_WRITE_IMMEDIATE_DATA, args.inOrderExecInfo->getInterruptFence()->getGpuAddress(), data, 0, mocs, false, requiresSystemMemoryFence);
    }

    if (args.eventAddress) {
        for (auto i = 0u; i < args.eventPacketsCount; ++i) {
            auto packetAddress = args.eventAddress + i * args.eventPacketSize;
            auto operationType = args.isTimestampEvent ? POSTSYNC_DATA_TYPE::OPERATION_WRITE_TIMESTAMP : POSTSYNC_DATA_TYPE::OPERATION_WRITE_IMMEDIATE_DATA;
            setPostSyncData(getPostSync(cmd, postSyncId++), operationType, packetAddress, args.postSyncImmValue, 0, mocs, false, requiresSystemMemoryFence);
        }
    }

    if (args.inOrderIncrementValue > 0) {
        setPostSyncData(getPostSync(cmd, postSyncId++), POSTSYNC_DATA_TYPE::OPERATION_ATOMIC_OPN, args.inOrderIncrementGpuAddress, args.inOrderIncrementValue,
                        static_cast<uint32_t>(POSTSYNC_DATA_TYPE::ATOMIC_OPCODE::ATOMIC_OPCODE_ATOMIC_ADD8B), mocs, false, requiresSystemMemoryFence);
    }

    UNRECOVERABLE_IF(postSyncId > 4);

    setCommandLevelInterrupt(cmd, args.interruptEvent);
    encodeL3Flush(cmd, args);
}

template <typename Family>
bool EncodeEnableRayTracing<Family>::is48bResourceNeededForRayTracing() {
    return false;
}

template <typename Family>
template <typename CmdType>
void EncodeCommandLevelMocs<Family>::apply(CmdType &cmd) {
    if constexpr (requires { cmd.setMocsIndex(0); }) {
        if (debugManager.flags.OverrideCommandLevelMocsIndex.get() >= 0) [[unlikely]] {
            cmd.setMocsIndex(static_cast<uint32_t>(debugManager.flags.OverrideCommandLevelMocsIndex.get()));
            return;
        }

        if (EncodeCommandLevelMocs<Family>::cmdMocsSupported) {
            cmd.setMocsIndex(EncodeCommandLevelMocs<Family>::defaultMocs);
        }
    }
}

template <typename Family>
void EncodeSemaphore<Family>::programMiSemaphoreWait(MI_SEMAPHORE_WAIT *cmd,
                                                     uint64_t compareAddress,
                                                     uint64_t compareData,
                                                     COMPARE_OPERATION compareMode,
                                                     bool registerPollMode,
                                                     bool waitMode,
                                                     bool useQwordData,
                                                     bool indirect,
                                                     bool switchOnUnsuccessful,
                                                     bool native64bCmd) {
    if (debugManager.flags.ForceSwitchQueueOnUnsuccessful.get() != -1) [[unlikely]] {
        switchOnUnsuccessful = debugManager.flags.ForceSwitchQueueOnUnsuccessful.get() == 1;
    }

    if (native64bCmd) {
        UNRECOVERABLE_IF(!waitMode) // WAIT_MODE_SIGNAL_MODE is not supported

        MI_SEMAPHORE_WAIT localCmd = Family::cmdInitMiSemaphoreWait;
        localCmd.setCompareOperation(compareMode);
        localCmd.setSemaphoreDataDword(compareData);
        localCmd.setSemaphoreGraphicsAddress(compareAddress);
        localCmd.setRegisterPollMode(registerPollMode ? MI_SEMAPHORE_WAIT::REGISTER_POLL_MODE::REGISTER_POLL_MODE_REGISTER_POLL : MI_SEMAPHORE_WAIT::REGISTER_POLL_MODE::REGISTER_POLL_MODE_MEMORY_POLL);
        localCmd.setIndirectSemaphoreDataDword(indirect);
        localCmd.set64BCompareDisable(useQwordData ? MI_SEMAPHORE_WAIT::_64B_COMPARE_DISABLE::_64B_COMPARE_DISABLE_64B_COMPARE : MI_SEMAPHORE_WAIT::_64B_COMPARE_DISABLE::_64B_COMPARE_DISABLE_32B_COMPARE);

        bool commandControlledInhibitContextSwitch = true;
        if (debugManager.flags.OverrideCommandControlledInhibitContextSwitch.get() != -1) [[unlikely]] {
            commandControlledInhibitContextSwitch = debugManager.flags.OverrideCommandControlledInhibitContextSwitch.get() == 1;
        }
        localCmd.setCommandControlledInhibitContextSwitch(commandControlledInhibitContextSwitch);

        bool semaphoreInterrupt = true;
        if (debugManager.flags.OverrideSemaphoreInterrupt.get() != -1) [[unlikely]] {
            semaphoreInterrupt = debugManager.flags.OverrideSemaphoreInterrupt.get() == 1;
        }
        localCmd.setSemaphoreInterrupt(semaphoreInterrupt);

        bool fastModePoll = false;
        if (debugManager.flags.OverrideFastModePoll.get() != -1) [[unlikely]] {
            fastModePoll = debugManager.flags.OverrideFastModePoll.get() == 1;
        }
        localCmd.setFastModePoll(fastModePoll);

        if (switchOnUnsuccessful) {
            localCmd.setQueueSwitchMode(MI_SEMAPHORE_WAIT::QUEUE_SWITCH_MODE::QUEUE_SWITCH_MODE_SWITCH_QUEUE_ON_UNSUCCESSFUL);
        }

        if (indirect && useQwordData) {
            localCmd.setSemaphoreDataDword(0);
        }

        EncodeCommandLevelMocs<Family>::apply(localCmd);
        *cmd = localCmd;
    } else {
        using MI_SEMAPHORE_WAIT_LEGACY = typename Family::MI_SEMAPHORE_WAIT_LEGACY;
        using COMPARE_OPERATION_LEGACY = typename MI_SEMAPHORE_WAIT_LEGACY::COMPARE_OPERATION;
        using _64B_COMPARE_ENABLE_WITH_GPR = typename MI_SEMAPHORE_WAIT_LEGACY::_64B_COMPARE_ENABLE_WITH_GPR;

        MI_SEMAPHORE_WAIT_LEGACY localCmd = Family::cmdInitMiSemaphoreWaitLegacy;
        localCmd.setCompareOperation(static_cast<COMPARE_OPERATION_LEGACY>(compareMode));
        localCmd.setSemaphoreDataDword(static_cast<uint32_t>(compareData));
        localCmd.setSemaphoreGraphicsAddress(compareAddress);
        localCmd.setWaitMode(waitMode ? MI_SEMAPHORE_WAIT_LEGACY::WAIT_MODE::WAIT_MODE_POLLING_MODE : MI_SEMAPHORE_WAIT_LEGACY::WAIT_MODE::WAIT_MODE_SIGNAL_MODE);
        localCmd.setRegisterPollMode(registerPollMode ? MI_SEMAPHORE_WAIT_LEGACY::REGISTER_POLL_MODE::REGISTER_POLL_MODE_REGISTER_POLL : MI_SEMAPHORE_WAIT_LEGACY::REGISTER_POLL_MODE::REGISTER_POLL_MODE_MEMORY_POLL);
        localCmd.setIndirectSemaphoreDataDword(indirect);

        if (indirect && useQwordData) {
            localCmd.set64BCompareEnableWithGpr(_64B_COMPARE_ENABLE_WITH_GPR::_64B_COMPARE_ENABLE_WITH_GPR_64B_GPR_COMPARE);
            localCmd.setIndirectSemaphoreDataDword(false);
            localCmd.setSemaphoreDataDword(0);
        }

        if (switchOnUnsuccessful) {
            localCmd.setQueueSwitchMode(MI_SEMAPHORE_WAIT_LEGACY::QUEUE_SWITCH_MODE::QUEUE_SWITCH_MODE_SWITCH_QUEUE_ON_UNSUCCESSFUL);
        }

        EncodeCommandLevelMocs<Family>::apply(localCmd);
        static_assert(sizeof(MI_SEMAPHORE_WAIT) == sizeof(typename Family::MI_SEMAPHORE_WAIT_LEGACY));
        static_assert(std::is_trivially_copyable_v<MI_SEMAPHORE_WAIT_LEGACY>);
        memcpy(cmd, &localCmd, sizeof(MI_SEMAPHORE_WAIT));
    }
}

template <typename Family>
void *EncodeSemaphore<Family>::allocateSemaphoreWaitCommand(bool native64bCmd) {
    if (native64bCmd) {
        return new typename Family::MI_SEMAPHORE_WAIT;
    } else {
        return new typename Family::MI_SEMAPHORE_WAIT_LEGACY;
    }
}

template <typename Family>
void EncodeSemaphore<Family>::deallocateSemaphoreWaitCommand(void *cmdBuffer, bool native64bCmd) {
    using MI_SEMAPHORE_WAIT = typename Family::MI_SEMAPHORE_WAIT;
    using MI_SEMAPHORE_WAIT_LEGACY = typename Family::MI_SEMAPHORE_WAIT_LEGACY;
    if (native64bCmd) {
        delete reinterpret_cast<MI_SEMAPHORE_WAIT *>(cmdBuffer);
    } else {
        delete reinterpret_cast<MI_SEMAPHORE_WAIT_LEGACY *>(cmdBuffer);
    }
}

template <typename Family>
size_t EncodeSemaphore<Family>::getMiSemaphoreWaitAddressOffset(bool native64bCmd) {
    return native64bCmd ? getSemaphoreAddressOffset<MI_SEMAPHORE_WAIT>() : getSemaphoreAddressOffset<typename Family::MI_SEMAPHORE_WAIT_LEGACY>();
}

} // namespace NEO
