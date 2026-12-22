/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/release_helpers/caps/caps_xe_hpg.h"

#include "gtest/gtest.h"

#include <cstdint>
#include <optional>

using namespace NEO;

namespace {
HardwareIpVersion withUnsupportedRevision(uint32_t ipVersionValue) {
    HardwareIpVersion ipVersion{ipVersionValue};
    ipVersion.revision = 0x3f;
    return ipVersion;
}
} // namespace

TEST(CapsXeHpgTest, givenDg2G10IpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsDg2G10>(), resolveCapsDg2G10(AOT::DG2_G10_A0));
    EXPECT_EQ(materializeCaps<CapsDg2G10>(), resolveCapsDg2G10(AOT::DG2_G10_A1));
    EXPECT_EQ(materializeCaps<CapsDg2G10>(), resolveCapsDg2G10(AOT::DG2_G10_B0));
    EXPECT_EQ(materializeCaps<CapsDg2G10>(), resolveCapsDg2G10(AOT::DG2_G10_C0));
    EXPECT_EQ(std::nullopt, resolveCapsDg2G10(withUnsupportedRevision(AOT::DG2_G10_A0)));
}

TEST(CapsXeHpgTest, givenDg2G11IpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsDg2G11>(), resolveCapsDg2G11(AOT::DG2_G11_A0));
    EXPECT_EQ(materializeCaps<CapsDg2G11>(), resolveCapsDg2G11(AOT::DG2_G11_B0));
    EXPECT_EQ(materializeCaps<CapsDg2G11>(), resolveCapsDg2G11(AOT::DG2_G11_B1));
    EXPECT_EQ(std::nullopt, resolveCapsDg2G11(withUnsupportedRevision(AOT::DG2_G11_A0)));
}

TEST(CapsXeHpgTest, givenDg2G12IpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsDg2G12>(), resolveCapsDg2G12(AOT::DG2_G12_A0));
    EXPECT_EQ(std::nullopt, resolveCapsDg2G12(withUnsupportedRevision(AOT::DG2_G12_A0)));
}

TEST(CapsXeHpgTest, givenDg2G10ReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsDg2G10 = materializeCaps<CapsDg2G10>();

    EXPECT_FALSE(capsDg2G10.forcedDeviceMemoryExtType.has_value());
    EXPECT_FALSE(capsDg2G10.forcedSharedSystemPatIndex.has_value());
    EXPECT_FALSE(capsDg2G10.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(0u, capsDg2G10.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(0u, capsDg2G10.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(64u, capsDg2G10.cacheLineSize);
    EXPECT_EQ(2u, capsDg2G10.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, capsDg2G10.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::AgeBased, capsDg2G10.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsDg2G10.implicitArgsVersion);
    EXPECT_EQ(0u, capsDg2G10.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps, capsDg2G10.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsDg2G10.maxNumSamplers);
    EXPECT_EQ(8u, capsDg2G10.minimalSimdSize);
    EXPECT_EQ(0u, capsDg2G10.numCacheRegions);
    EXPECT_EQ(16128u, capsDg2G10.planarYuvMaxHeight);
    EXPECT_EQ(0u, capsDg2G10.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsDg2G10.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(1u, capsDg2G10.rtasFormat);
    EXPECT_EQ(1u, capsDg2G10.shareMemoryWithoutNTHandle);
    EXPECT_EQ(0u, capsDg2G10.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::int2Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2, capsDg2G10.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32, capsDg2G10.systolicDotProductOutputTypes);
    EXPECT_EQ(8u, capsDg2G10.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsDg2G10.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize2M, capsDg2G10.svmCpuAlignment);
    EXPECT_FALSE(capsDg2G10.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsDg2G10.appTransientCoherentPatRequired);
    EXPECT_FALSE(capsDg2G10.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsDg2G10.availableSemaphore64);
    EXPECT_FALSE(capsDg2G10.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsDg2G10.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsDg2G10.bFloat16ConversionSupported);
    EXPECT_FALSE(capsDg2G10.bindlessAddressingDisabled);
    EXPECT_FALSE(capsDg2G10.blitImageAllowedForDepthFormat);
    EXPECT_FALSE(capsDg2G10.block2DLoadSupported);
    EXPECT_FALSE(capsDg2G10.block2DStoreSupported);
    EXPECT_TRUE(capsDg2G10.bufferPoolAllocatorSupported);
    EXPECT_FALSE(capsDg2G10.cacheFlushPriorToImageReadRequired);
    EXPECT_TRUE(capsDg2G10.compactPageTableForLocalMemory);
    EXPECT_FALSE(capsDg2G10.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsDg2G10.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsDg2G10.directSubmissionLightSupported);
    EXPECT_TRUE(capsDg2G10.dotProductAccumulateSystolicSupported);
    EXPECT_TRUE(capsDg2G10.dummyBlitWaRequired);
    EXPECT_FALSE(capsDg2G10.forceEmuInt32DivRemSPRequired);
    EXPECT_FALSE(capsDg2G10.ftrXe2Compression);
    EXPECT_TRUE(capsDg2G10.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsDg2G10.goSyncWithWalkerPostSyncRequired);
    EXPECT_FALSE(capsDg2G10.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsDg2G10.hvAlign4Required);
    EXPECT_FALSE(capsDg2G10.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsDg2G10.initDeviceWithFirstSubmissionRequired);
    EXPECT_FALSE(capsDg2G10.latePreemptionStartSupported);
    EXPECT_FALSE(capsDg2G10.leoNonUniformWorkGroupsEnabled);
    EXPECT_FALSE(capsDg2G10.leoSupported);
    EXPECT_TRUE(capsDg2G10.localOnlyAllowed);
    EXPECT_FALSE(capsDg2G10.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsDg2G10.misalignedUserPtr2WayCoherent);
    EXPECT_FALSE(capsDg2G10.newCoherencyModelSupported);
    EXPECT_TRUE(capsDg2G10.newResidencyModelSupported);
    EXPECT_TRUE(capsDg2G10.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsDg2G10.overrideGfxPartitionLayoutForWsl);
    EXPECT_TRUE(capsDg2G10.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsDg2G10.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_TRUE(capsDg2G10.postImageWriteFlushRequired);
    EXPECT_TRUE(capsDg2G10.preferredSlmForFullDssOccupancy);
    EXPECT_FALSE(capsDg2G10.preImageReadFlushRequired);
    EXPECT_FALSE(capsDg2G10.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_TRUE(capsDg2G10.programAllStateComputeCommandFieldsWARequired);
    EXPECT_FALSE(capsDg2G10.programmaticDependentLaunchSupported);
    EXPECT_FALSE(capsDg2G10.queryPeerAccess);
    EXPECT_TRUE(capsDg2G10.rayTracingSupported);
    EXPECT_FALSE(capsDg2G10.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsDg2G10.rcsExposureDisabled);
    EXPECT_FALSE(capsDg2G10.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsDg2G10.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsDg2G10.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(capsDg2G10.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(capsDg2G10.singleDispatchRequiredForMultiCCS);
    EXPECT_TRUE(capsDg2G10.splitMatrixMultiplyAccumulateSupported);
    EXPECT_EQ(is32bit, capsDg2G10.storageInfoAdjustmentRequired);
    EXPECT_TRUE(capsDg2G10.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_TRUE(capsDg2G10.useLocalPreferredForCacheableBuffers);
}

TEST(CapsXeHpgTest, givenDg2G11ReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsDg2G11 = materializeCaps<CapsDg2G11>();

    EXPECT_FALSE(capsDg2G11.forcedDeviceMemoryExtType.has_value());
    EXPECT_FALSE(capsDg2G11.forcedSharedSystemPatIndex.has_value());
    EXPECT_FALSE(capsDg2G11.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(0u, capsDg2G11.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(0u, capsDg2G11.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(64u, capsDg2G11.cacheLineSize);
    EXPECT_EQ(2u, capsDg2G11.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, capsDg2G11.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::AgeBased, capsDg2G11.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsDg2G11.implicitArgsVersion);
    EXPECT_EQ(0u, capsDg2G11.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps, capsDg2G11.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsDg2G11.maxNumSamplers);
    EXPECT_EQ(8u, capsDg2G11.minimalSimdSize);
    EXPECT_EQ(0u, capsDg2G11.numCacheRegions);
    EXPECT_EQ(16128u, capsDg2G11.planarYuvMaxHeight);
    EXPECT_EQ(0u, capsDg2G11.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsDg2G11.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(1u, capsDg2G11.rtasFormat);
    EXPECT_EQ(1u, capsDg2G11.shareMemoryWithoutNTHandle);
    EXPECT_EQ(0u, capsDg2G11.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::int2Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2, capsDg2G11.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32, capsDg2G11.systolicDotProductOutputTypes);
    EXPECT_EQ(8u, capsDg2G11.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsDg2G11.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize2M, capsDg2G11.svmCpuAlignment);
    EXPECT_FALSE(capsDg2G11.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsDg2G11.appTransientCoherentPatRequired);
    EXPECT_FALSE(capsDg2G11.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsDg2G11.availableSemaphore64);
    EXPECT_FALSE(capsDg2G11.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsDg2G11.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsDg2G11.bFloat16ConversionSupported);
    EXPECT_FALSE(capsDg2G11.bindlessAddressingDisabled);
    EXPECT_FALSE(capsDg2G11.blitImageAllowedForDepthFormat);
    EXPECT_FALSE(capsDg2G11.block2DLoadSupported);
    EXPECT_FALSE(capsDg2G11.block2DStoreSupported);
    EXPECT_TRUE(capsDg2G11.bufferPoolAllocatorSupported);
    EXPECT_FALSE(capsDg2G11.cacheFlushPriorToImageReadRequired);
    EXPECT_TRUE(capsDg2G11.compactPageTableForLocalMemory);
    EXPECT_FALSE(capsDg2G11.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsDg2G11.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsDg2G11.directSubmissionLightSupported);
    EXPECT_TRUE(capsDg2G11.dotProductAccumulateSystolicSupported);
    EXPECT_TRUE(capsDg2G11.dummyBlitWaRequired);
    EXPECT_FALSE(capsDg2G11.forceEmuInt32DivRemSPRequired);
    EXPECT_FALSE(capsDg2G11.ftrXe2Compression);
    EXPECT_TRUE(capsDg2G11.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsDg2G11.goSyncWithWalkerPostSyncRequired);
    EXPECT_FALSE(capsDg2G11.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsDg2G11.hvAlign4Required);
    EXPECT_FALSE(capsDg2G11.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsDg2G11.initDeviceWithFirstSubmissionRequired);
    EXPECT_FALSE(capsDg2G11.latePreemptionStartSupported);
    EXPECT_FALSE(capsDg2G11.leoNonUniformWorkGroupsEnabled);
    EXPECT_FALSE(capsDg2G11.leoSupported);
    EXPECT_TRUE(capsDg2G11.localOnlyAllowed);
    EXPECT_FALSE(capsDg2G11.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsDg2G11.misalignedUserPtr2WayCoherent);
    EXPECT_FALSE(capsDg2G11.newCoherencyModelSupported);
    EXPECT_TRUE(capsDg2G11.newResidencyModelSupported);
    EXPECT_TRUE(capsDg2G11.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsDg2G11.overrideGfxPartitionLayoutForWsl);
    EXPECT_TRUE(capsDg2G11.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsDg2G11.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_TRUE(capsDg2G11.postImageWriteFlushRequired);
    EXPECT_TRUE(capsDg2G11.preferredSlmForFullDssOccupancy);
    EXPECT_FALSE(capsDg2G11.preImageReadFlushRequired);
    EXPECT_FALSE(capsDg2G11.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_TRUE(capsDg2G11.programAllStateComputeCommandFieldsWARequired);
    EXPECT_FALSE(capsDg2G11.programmaticDependentLaunchSupported);
    EXPECT_FALSE(capsDg2G11.queryPeerAccess);
    EXPECT_TRUE(capsDg2G11.rayTracingSupported);
    EXPECT_FALSE(capsDg2G11.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsDg2G11.rcsExposureDisabled);
    EXPECT_FALSE(capsDg2G11.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsDg2G11.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsDg2G11.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(capsDg2G11.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(capsDg2G11.singleDispatchRequiredForMultiCCS);
    EXPECT_TRUE(capsDg2G11.splitMatrixMultiplyAccumulateSupported);
    EXPECT_EQ(is32bit, capsDg2G11.storageInfoAdjustmentRequired);
    EXPECT_TRUE(capsDg2G11.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_TRUE(capsDg2G11.useLocalPreferredForCacheableBuffers);
}

TEST(CapsXeHpgTest, givenDg2G12ReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsDg2G12 = materializeCaps<CapsDg2G12>();

    EXPECT_FALSE(capsDg2G12.forcedDeviceMemoryExtType.has_value());
    EXPECT_FALSE(capsDg2G12.forcedSharedSystemPatIndex.has_value());
    EXPECT_FALSE(capsDg2G12.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(0u, capsDg2G12.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(0u, capsDg2G12.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(64u, capsDg2G12.cacheLineSize);
    EXPECT_EQ(2u, capsDg2G12.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, capsDg2G12.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::AgeBased, capsDg2G12.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsDg2G12.implicitArgsVersion);
    EXPECT_EQ(0u, capsDg2G12.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps, capsDg2G12.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsDg2G12.maxNumSamplers);
    EXPECT_EQ(8u, capsDg2G12.minimalSimdSize);
    EXPECT_EQ(0u, capsDg2G12.numCacheRegions);
    EXPECT_EQ(16128u, capsDg2G12.planarYuvMaxHeight);
    EXPECT_EQ(0u, capsDg2G12.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsDg2G12.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(1u, capsDg2G12.rtasFormat);
    EXPECT_EQ(1u, capsDg2G12.shareMemoryWithoutNTHandle);
    EXPECT_EQ(0u, capsDg2G12.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::int2Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2, capsDg2G12.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32, capsDg2G12.systolicDotProductOutputTypes);
    EXPECT_EQ(8u, capsDg2G12.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsDg2G12.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize2M, capsDg2G12.svmCpuAlignment);
    EXPECT_FALSE(capsDg2G12.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsDg2G12.appTransientCoherentPatRequired);
    EXPECT_FALSE(capsDg2G12.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsDg2G12.availableSemaphore64);
    EXPECT_FALSE(capsDg2G12.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsDg2G12.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsDg2G12.bFloat16ConversionSupported);
    EXPECT_FALSE(capsDg2G12.bindlessAddressingDisabled);
    EXPECT_FALSE(capsDg2G12.blitImageAllowedForDepthFormat);
    EXPECT_FALSE(capsDg2G12.block2DLoadSupported);
    EXPECT_FALSE(capsDg2G12.block2DStoreSupported);
    EXPECT_TRUE(capsDg2G12.bufferPoolAllocatorSupported);
    EXPECT_FALSE(capsDg2G12.cacheFlushPriorToImageReadRequired);
    EXPECT_TRUE(capsDg2G12.compactPageTableForLocalMemory);
    EXPECT_FALSE(capsDg2G12.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsDg2G12.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsDg2G12.directSubmissionLightSupported);
    EXPECT_TRUE(capsDg2G12.dotProductAccumulateSystolicSupported);
    EXPECT_TRUE(capsDg2G12.dummyBlitWaRequired);
    EXPECT_FALSE(capsDg2G12.forceEmuInt32DivRemSPRequired);
    EXPECT_FALSE(capsDg2G12.ftrXe2Compression);
    EXPECT_TRUE(capsDg2G12.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsDg2G12.goSyncWithWalkerPostSyncRequired);
    EXPECT_FALSE(capsDg2G12.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsDg2G12.hvAlign4Required);
    EXPECT_FALSE(capsDg2G12.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsDg2G12.initDeviceWithFirstSubmissionRequired);
    EXPECT_FALSE(capsDg2G12.latePreemptionStartSupported);
    EXPECT_FALSE(capsDg2G12.leoNonUniformWorkGroupsEnabled);
    EXPECT_FALSE(capsDg2G12.leoSupported);
    EXPECT_TRUE(capsDg2G12.localOnlyAllowed);
    EXPECT_FALSE(capsDg2G12.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsDg2G12.misalignedUserPtr2WayCoherent);
    EXPECT_FALSE(capsDg2G12.newCoherencyModelSupported);
    EXPECT_TRUE(capsDg2G12.newResidencyModelSupported);
    EXPECT_TRUE(capsDg2G12.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsDg2G12.overrideGfxPartitionLayoutForWsl);
    EXPECT_TRUE(capsDg2G12.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsDg2G12.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_TRUE(capsDg2G12.postImageWriteFlushRequired);
    EXPECT_TRUE(capsDg2G12.preferredSlmForFullDssOccupancy);
    EXPECT_FALSE(capsDg2G12.preImageReadFlushRequired);
    EXPECT_FALSE(capsDg2G12.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_TRUE(capsDg2G12.programAllStateComputeCommandFieldsWARequired);
    EXPECT_FALSE(capsDg2G12.programmaticDependentLaunchSupported);
    EXPECT_FALSE(capsDg2G12.queryPeerAccess);
    EXPECT_TRUE(capsDg2G12.rayTracingSupported);
    EXPECT_FALSE(capsDg2G12.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsDg2G12.rcsExposureDisabled);
    EXPECT_FALSE(capsDg2G12.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsDg2G12.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsDg2G12.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(capsDg2G12.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(capsDg2G12.singleDispatchRequiredForMultiCCS);
    EXPECT_TRUE(capsDg2G12.splitMatrixMultiplyAccumulateSupported);
    EXPECT_EQ(is32bit, capsDg2G12.storageInfoAdjustmentRequired);
    EXPECT_TRUE(capsDg2G12.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_TRUE(capsDg2G12.useLocalPreferredForCacheableBuffers);
}
