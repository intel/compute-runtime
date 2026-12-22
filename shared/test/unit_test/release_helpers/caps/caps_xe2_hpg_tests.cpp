/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/release_helpers/caps/caps_xe2_hpg.h"
#include "shared/source/xe2_hpg_core/hw_cmds_bmg.h"

#include "gtest/gtest.h"

#include <cstdint>
#include <optional>

using namespace NEO;

namespace {
constexpr uint32_t midthreadPreemptionDelayTimer150Us = BMG::STATE_COMPUTE_MODE::MIDTHREAD_PREEMPTION_DELAY_TIMER::MIDTHREAD_PREEMPTION_DELAY_TIMER_MTP_TIMER_VAL_150;

HardwareIpVersion withUnsupportedRevision(uint32_t ipVersionValue) {
    HardwareIpVersion ipVersion{ipVersionValue};
    ipVersion.revision = 0x3f;
    return ipVersion;
}
} // namespace

TEST(CapsXe2HpgTest, givenBmgG21IpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsBmgG21>(), resolveCapsBmgG21(AOT::BMG_G21_A0));
    EXPECT_EQ(materializeCaps<CapsBmgG21>(), resolveCapsBmgG21(AOT::BMG_G21_A1_RESERVED));
    EXPECT_EQ(materializeCaps<CapsBmgG21>(), resolveCapsBmgG21(AOT::BMG_G21_B0_RESERVED));
    EXPECT_EQ(std::nullopt, resolveCapsBmgG21(withUnsupportedRevision(AOT::BMG_G21_A0)));
}

TEST(CapsXe2HpgTest, givenBmgG31IpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsBmgG31>(), resolveCapsBmgG31(AOT::BMG_G31_A0));
    EXPECT_EQ(std::nullopt, resolveCapsBmgG31(withUnsupportedRevision(AOT::BMG_G31_A0)));
}

TEST(CapsXe2HpgTest, givenLnlIpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsLnl>(), resolveCapsLnl(AOT::LNL_A0));
    EXPECT_EQ(materializeCaps<CapsLnl>(), resolveCapsLnl(AOT::LNL_A1));
    EXPECT_EQ(materializeCaps<CapsLnl>(), resolveCapsLnl(AOT::LNL_B0));
    EXPECT_EQ(std::nullopt, resolveCapsLnl(withUnsupportedRevision(AOT::LNL_A0)));
}

TEST(CapsXe2HpgTest, givenBmgG21ReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsBmgG21 = materializeCaps<CapsBmgG21>();

    EXPECT_FALSE(capsBmgG21.forcedDeviceMemoryExtType.has_value());
    EXPECT_EQ(0u, capsBmgG21.forcedSharedSystemPatIndex);
    EXPECT_FALSE(capsBmgG21.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(0u, capsBmgG21.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(0u, capsBmgG21.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(256u, capsBmgG21.cacheLineSize);
    EXPECT_EQ(2u, capsBmgG21.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(midthreadPreemptionDelayTimer150Us, capsBmgG21.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::RoundRobinAfterDependency, capsBmgG21.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsBmgG21.implicitArgsVersion);
    EXPECT_EQ(0u, capsBmgG21.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps, capsBmgG21.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsBmgG21.maxNumSamplers);
    EXPECT_EQ(16u, capsBmgG21.minimalSimdSize);
    EXPECT_EQ(0u, capsBmgG21.numCacheRegions);
    EXPECT_EQ(16128u, capsBmgG21.planarYuvMaxHeight);
    EXPECT_EQ(1u, capsBmgG21.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsBmgG21.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(1u, capsBmgG21.rtasFormat);
    EXPECT_EQ(1u, capsBmgG21.shareMemoryWithoutNTHandle);
    EXPECT_EQ(0u, capsBmgG21.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::int2Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2, capsBmgG21.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsBmgG21.systolicDotProductOutputTypes);
    EXPECT_EQ(16u, capsBmgG21.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsBmgG21.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize64k, capsBmgG21.svmCpuAlignment);
    EXPECT_FALSE(capsBmgG21.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsBmgG21.appTransientCoherentPatRequired);
    EXPECT_TRUE(capsBmgG21.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsBmgG21.availableSemaphore64);
    EXPECT_FALSE(capsBmgG21.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsBmgG21.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsBmgG21.bFloat16ConversionSupported);
    EXPECT_FALSE(capsBmgG21.bindlessAddressingDisabled);
    EXPECT_TRUE(capsBmgG21.blitImageAllowedForDepthFormat);
    EXPECT_TRUE(capsBmgG21.block2DLoadSupported);
    EXPECT_TRUE(capsBmgG21.block2DStoreSupported);
    EXPECT_TRUE(capsBmgG21.bufferPoolAllocatorSupported);
    EXPECT_TRUE(capsBmgG21.cacheFlushPriorToImageReadRequired);
    EXPECT_FALSE(capsBmgG21.compactPageTableForLocalMemory);
    EXPECT_TRUE(capsBmgG21.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsBmgG21.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsBmgG21.directSubmissionLightSupported);
    EXPECT_TRUE(capsBmgG21.dotProductAccumulateSystolicSupported);
    EXPECT_FALSE(capsBmgG21.dummyBlitWaRequired);
    EXPECT_FALSE(capsBmgG21.forceEmuInt32DivRemSPRequired);
    EXPECT_TRUE(capsBmgG21.ftrXe2Compression);
    EXPECT_TRUE(capsBmgG21.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsBmgG21.goSyncWithWalkerPostSyncRequired);
    EXPECT_TRUE(capsBmgG21.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsBmgG21.hvAlign4Required);
    EXPECT_FALSE(capsBmgG21.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsBmgG21.initDeviceWithFirstSubmissionRequired);
    EXPECT_TRUE(capsBmgG21.latePreemptionStartSupported);
    EXPECT_FALSE(capsBmgG21.leoNonUniformWorkGroupsEnabled);
    EXPECT_FALSE(capsBmgG21.leoSupported);
    EXPECT_FALSE(capsBmgG21.localOnlyAllowed);
    EXPECT_FALSE(capsBmgG21.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsBmgG21.misalignedUserPtr2WayCoherent);
    EXPECT_TRUE(capsBmgG21.newCoherencyModelSupported);
    EXPECT_TRUE(capsBmgG21.newResidencyModelSupported);
    EXPECT_TRUE(capsBmgG21.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsBmgG21.overrideGfxPartitionLayoutForWsl);
    EXPECT_FALSE(capsBmgG21.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsBmgG21.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_FALSE(capsBmgG21.postImageWriteFlushRequired);
    EXPECT_FALSE(capsBmgG21.preferredSlmForFullDssOccupancy);
    EXPECT_TRUE(capsBmgG21.preImageReadFlushRequired);
    EXPECT_TRUE(capsBmgG21.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_FALSE(capsBmgG21.programAllStateComputeCommandFieldsWARequired);
    EXPECT_TRUE(capsBmgG21.programmaticDependentLaunchSupported);
    EXPECT_TRUE(capsBmgG21.queryPeerAccess);
    EXPECT_TRUE(capsBmgG21.rayTracingSupported);
    EXPECT_FALSE(capsBmgG21.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsBmgG21.rcsExposureDisabled);
    EXPECT_TRUE(capsBmgG21.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsBmgG21.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsBmgG21.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(capsBmgG21.sharedUsmAllocationReuseSupported);
    EXPECT_TRUE(capsBmgG21.singleDispatchRequiredForMultiCCS);
    EXPECT_FALSE(capsBmgG21.splitMatrixMultiplyAccumulateSupported);
    EXPECT_FALSE(capsBmgG21.storageInfoAdjustmentRequired);
    EXPECT_FALSE(capsBmgG21.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_FALSE(capsBmgG21.useLocalPreferredForCacheableBuffers);
}

TEST(CapsXe2HpgTest, givenBmgG31ReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsBmgG31 = materializeCaps<CapsBmgG31>();

    EXPECT_FALSE(capsBmgG31.forcedDeviceMemoryExtType.has_value());
    EXPECT_EQ(0u, capsBmgG31.forcedSharedSystemPatIndex);
    EXPECT_FALSE(capsBmgG31.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(0u, capsBmgG31.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(0u, capsBmgG31.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(256u, capsBmgG31.cacheLineSize);
    EXPECT_EQ(2u, capsBmgG31.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(midthreadPreemptionDelayTimer150Us, capsBmgG31.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::RoundRobinAfterDependency, capsBmgG31.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsBmgG31.implicitArgsVersion);
    EXPECT_EQ(0u, capsBmgG31.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps, capsBmgG31.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsBmgG31.maxNumSamplers);
    EXPECT_EQ(16u, capsBmgG31.minimalSimdSize);
    EXPECT_EQ(0u, capsBmgG31.numCacheRegions);
    EXPECT_EQ(16128u, capsBmgG31.planarYuvMaxHeight);
    EXPECT_EQ(1u, capsBmgG31.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsBmgG31.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(1u, capsBmgG31.rtasFormat);
    EXPECT_EQ(1u, capsBmgG31.shareMemoryWithoutNTHandle);
    EXPECT_EQ(0u, capsBmgG31.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::int2Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2, capsBmgG31.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsBmgG31.systolicDotProductOutputTypes);
    EXPECT_EQ(16u, capsBmgG31.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsBmgG31.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize64k, capsBmgG31.svmCpuAlignment);
    EXPECT_FALSE(capsBmgG31.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsBmgG31.appTransientCoherentPatRequired);
    EXPECT_TRUE(capsBmgG31.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsBmgG31.availableSemaphore64);
    EXPECT_FALSE(capsBmgG31.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsBmgG31.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsBmgG31.bFloat16ConversionSupported);
    EXPECT_FALSE(capsBmgG31.bindlessAddressingDisabled);
    EXPECT_TRUE(capsBmgG31.blitImageAllowedForDepthFormat);
    EXPECT_TRUE(capsBmgG31.block2DLoadSupported);
    EXPECT_TRUE(capsBmgG31.block2DStoreSupported);
    EXPECT_TRUE(capsBmgG31.bufferPoolAllocatorSupported);
    EXPECT_TRUE(capsBmgG31.cacheFlushPriorToImageReadRequired);
    EXPECT_FALSE(capsBmgG31.compactPageTableForLocalMemory);
    EXPECT_TRUE(capsBmgG31.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsBmgG31.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsBmgG31.directSubmissionLightSupported);
    EXPECT_TRUE(capsBmgG31.dotProductAccumulateSystolicSupported);
    EXPECT_FALSE(capsBmgG31.dummyBlitWaRequired);
    EXPECT_FALSE(capsBmgG31.forceEmuInt32DivRemSPRequired);
    EXPECT_TRUE(capsBmgG31.ftrXe2Compression);
    EXPECT_TRUE(capsBmgG31.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsBmgG31.goSyncWithWalkerPostSyncRequired);
    EXPECT_TRUE(capsBmgG31.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsBmgG31.hvAlign4Required);
    EXPECT_FALSE(capsBmgG31.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsBmgG31.initDeviceWithFirstSubmissionRequired);
    EXPECT_TRUE(capsBmgG31.latePreemptionStartSupported);
    EXPECT_FALSE(capsBmgG31.leoNonUniformWorkGroupsEnabled);
    EXPECT_FALSE(capsBmgG31.leoSupported);
    EXPECT_FALSE(capsBmgG31.localOnlyAllowed);
    EXPECT_FALSE(capsBmgG31.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsBmgG31.misalignedUserPtr2WayCoherent);
    EXPECT_TRUE(capsBmgG31.newCoherencyModelSupported);
    EXPECT_TRUE(capsBmgG31.newResidencyModelSupported);
    EXPECT_TRUE(capsBmgG31.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsBmgG31.overrideGfxPartitionLayoutForWsl);
    EXPECT_FALSE(capsBmgG31.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsBmgG31.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_FALSE(capsBmgG31.postImageWriteFlushRequired);
    EXPECT_FALSE(capsBmgG31.preferredSlmForFullDssOccupancy);
    EXPECT_TRUE(capsBmgG31.preImageReadFlushRequired);
    EXPECT_TRUE(capsBmgG31.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_FALSE(capsBmgG31.programAllStateComputeCommandFieldsWARequired);
    EXPECT_TRUE(capsBmgG31.programmaticDependentLaunchSupported);
    EXPECT_TRUE(capsBmgG31.queryPeerAccess);
    EXPECT_TRUE(capsBmgG31.rayTracingSupported);
    EXPECT_FALSE(capsBmgG31.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsBmgG31.rcsExposureDisabled);
    EXPECT_TRUE(capsBmgG31.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsBmgG31.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsBmgG31.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(capsBmgG31.sharedUsmAllocationReuseSupported);
    EXPECT_TRUE(capsBmgG31.singleDispatchRequiredForMultiCCS);
    EXPECT_FALSE(capsBmgG31.splitMatrixMultiplyAccumulateSupported);
    EXPECT_FALSE(capsBmgG31.storageInfoAdjustmentRequired);
    EXPECT_FALSE(capsBmgG31.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_FALSE(capsBmgG31.useLocalPreferredForCacheableBuffers);
}

TEST(CapsXe2HpgTest, givenLnlReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsLnl = materializeCaps<CapsLnl>();

    EXPECT_FALSE(capsLnl.forcedDeviceMemoryExtType.has_value());
    EXPECT_EQ(1u, capsLnl.forcedSharedSystemPatIndex);
    EXPECT_FALSE(capsLnl.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(0u, capsLnl.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(0u, capsLnl.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(256u, capsLnl.cacheLineSize);
    EXPECT_EQ(2u, capsLnl.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, capsLnl.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::RoundRobinAfterDependency, capsLnl.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsLnl.implicitArgsVersion);
    EXPECT_EQ(0u, capsLnl.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps, capsLnl.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsLnl.maxNumSamplers);
    EXPECT_EQ(16u, capsLnl.minimalSimdSize);
    EXPECT_EQ(0u, capsLnl.numCacheRegions);
    EXPECT_EQ(16128u, capsLnl.planarYuvMaxHeight);
    EXPECT_EQ(1u, capsLnl.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsLnl.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(1u, capsLnl.rtasFormat);
    EXPECT_EQ(1u, capsLnl.shareMemoryWithoutNTHandle);
    EXPECT_EQ(0u, capsLnl.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::int2Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2, capsLnl.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsLnl.systolicDotProductOutputTypes);
    EXPECT_EQ(16u, capsLnl.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsLnl.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize64k, capsLnl.svmCpuAlignment);
    EXPECT_FALSE(capsLnl.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsLnl.appTransientCoherentPatRequired);
    EXPECT_TRUE(capsLnl.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsLnl.availableSemaphore64);
    EXPECT_FALSE(capsLnl.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsLnl.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsLnl.bFloat16ConversionSupported);
    EXPECT_FALSE(capsLnl.bindlessAddressingDisabled);
    EXPECT_TRUE(capsLnl.blitImageAllowedForDepthFormat);
    EXPECT_TRUE(capsLnl.block2DLoadSupported);
    EXPECT_TRUE(capsLnl.block2DStoreSupported);
    EXPECT_TRUE(capsLnl.bufferPoolAllocatorSupported);
    EXPECT_TRUE(capsLnl.cacheFlushPriorToImageReadRequired);
    EXPECT_FALSE(capsLnl.compactPageTableForLocalMemory);
    EXPECT_TRUE(capsLnl.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsLnl.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsLnl.directSubmissionLightSupported);
    EXPECT_TRUE(capsLnl.dotProductAccumulateSystolicSupported);
    EXPECT_FALSE(capsLnl.dummyBlitWaRequired);
    EXPECT_FALSE(capsLnl.forceEmuInt32DivRemSPRequired);
    EXPECT_FALSE(capsLnl.ftrXe2Compression);
    EXPECT_TRUE(capsLnl.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsLnl.goSyncWithWalkerPostSyncRequired);
    EXPECT_TRUE(capsLnl.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsLnl.hvAlign4Required);
    EXPECT_FALSE(capsLnl.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsLnl.initDeviceWithFirstSubmissionRequired);
    EXPECT_TRUE(capsLnl.latePreemptionStartSupported);
    EXPECT_FALSE(capsLnl.leoNonUniformWorkGroupsEnabled);
    EXPECT_FALSE(capsLnl.leoSupported);
    EXPECT_FALSE(capsLnl.localOnlyAllowed);
    EXPECT_FALSE(capsLnl.memSetExtendedPayloadSupported);
    EXPECT_TRUE(capsLnl.misalignedUserPtr2WayCoherent);
    EXPECT_TRUE(capsLnl.newCoherencyModelSupported);
    EXPECT_TRUE(capsLnl.newResidencyModelSupported);
    EXPECT_TRUE(capsLnl.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsLnl.overrideGfxPartitionLayoutForWsl);
    EXPECT_FALSE(capsLnl.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsLnl.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_FALSE(capsLnl.postImageWriteFlushRequired);
    EXPECT_FALSE(capsLnl.preferredSlmForFullDssOccupancy);
    EXPECT_TRUE(capsLnl.preImageReadFlushRequired);
    EXPECT_FALSE(capsLnl.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_FALSE(capsLnl.programAllStateComputeCommandFieldsWARequired);
    EXPECT_TRUE(capsLnl.programmaticDependentLaunchSupported);
    EXPECT_FALSE(capsLnl.queryPeerAccess);
    EXPECT_TRUE(capsLnl.rayTracingSupported);
    EXPECT_FALSE(capsLnl.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsLnl.rcsExposureDisabled);
    EXPECT_FALSE(capsLnl.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsLnl.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsLnl.scratchSpaceBasePointerInGrf);
    EXPECT_TRUE(capsLnl.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(capsLnl.singleDispatchRequiredForMultiCCS);
    EXPECT_FALSE(capsLnl.splitMatrixMultiplyAccumulateSupported);
    EXPECT_FALSE(capsLnl.storageInfoAdjustmentRequired);
    EXPECT_FALSE(capsLnl.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_FALSE(capsLnl.useLocalPreferredForCacheableBuffers);
}
