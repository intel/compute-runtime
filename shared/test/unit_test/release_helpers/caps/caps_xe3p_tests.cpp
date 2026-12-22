/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/common_types.h"
#include "shared/source/release_helpers/caps/caps_xe3p.h"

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

TEST(CapsXe3pTest, givenCriIpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsCri>(), resolveCapsCri(AOT::CRI_A0));
    EXPECT_EQ(std::nullopt, resolveCapsCri(withUnsupportedRevision(AOT::CRI_A0)));
}

TEST(CapsXe3pTest, givenNvlPIpVersionWhenResolvingCapsThenReleaseCapsAreReturned) {
    EXPECT_EQ(materializeCaps<CapsNvlPA0>(), resolveCapsNvlP(AOT::NVL_P_A0));
    EXPECT_EQ(materializeCaps<CapsNvlPB0>(), resolveCapsNvlP(AOT::NVL_P_B0));
    EXPECT_EQ(std::nullopt, resolveCapsNvlP(withUnsupportedRevision(AOT::NVL_P_A0)));
}

TEST(CapsXe3pTest, givenCriReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsCri = materializeCaps<CapsCri>();

    EXPECT_EQ(DeviceMemoryTypeConstants::lpddr5x, capsCri.forcedDeviceMemoryExtType);
    EXPECT_EQ(0u, capsCri.forcedSharedSystemPatIndex);
    EXPECT_FALSE(capsCri.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8 | DotProductInputTypeFlags::scalingUint8, capsCri.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsCri.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(256u, capsCri.cacheLineSize);
    EXPECT_EQ(2u, capsCri.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, capsCri.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::RoundRobinAfterDependency, capsCri.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsCri.implicitArgsVersion);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps, capsCri.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps, capsCri.kernelFp16AtomicCapabilities);
    EXPECT_EQ(0u, capsCri.maxNumSamplers);
    EXPECT_EQ(16u, capsCri.minimalSimdSize);
    EXPECT_EQ(toUnderlying(CacheRegion::count), capsCri.numCacheRegions);
    EXPECT_EQ(16128u, capsCri.planarYuvMaxHeight);
    EXPECT_EQ(0u, capsCri.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsCri.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(0u, capsCri.rtasFormat);
    EXPECT_EQ(1u, capsCri.shareMemoryWithoutNTHandle);
    EXPECT_EQ(64u, capsCri.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8, capsCri.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsCri.systolicDotProductOutputTypes);
    EXPECT_EQ(16u, capsCri.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsCri.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize64k, capsCri.svmCpuAlignment);
    EXPECT_FALSE(capsCri.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsCri.appTransientCoherentPatRequired);
    EXPECT_FALSE(capsCri.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsCri.availableSemaphore64);
    EXPECT_TRUE(capsCri.bcsSplitAggregatedModeEnabled);
    EXPECT_TRUE(capsCri.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsCri.bFloat16ConversionSupported);
    EXPECT_TRUE(capsCri.bindlessAddressingDisabled);
    EXPECT_TRUE(capsCri.blitImageAllowedForDepthFormat);
    EXPECT_TRUE(capsCri.block2DLoadSupported);
    EXPECT_TRUE(capsCri.block2DStoreSupported);
    EXPECT_TRUE(capsCri.bufferPoolAllocatorSupported);
    EXPECT_TRUE(capsCri.cacheFlushPriorToImageReadRequired);
    EXPECT_FALSE(capsCri.compactPageTableForLocalMemory);
    EXPECT_TRUE(capsCri.deviceConfigStringTileCountIncluded);
    EXPECT_TRUE(capsCri.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsCri.directSubmissionLightSupported);
    EXPECT_TRUE(capsCri.dotProductAccumulateSystolicSupported);
    EXPECT_FALSE(capsCri.dummyBlitWaRequired);
    EXPECT_FALSE(capsCri.forceEmuInt32DivRemSPRequired);
    EXPECT_FALSE(capsCri.ftrXe2Compression);
    EXPECT_TRUE(capsCri.globalBindlessAllocatorEnabled);
    EXPECT_TRUE(capsCri.goSyncWithWalkerPostSyncRequired);
    EXPECT_TRUE(capsCri.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsCri.hvAlign4Required);
    EXPECT_FALSE(capsCri.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsCri.initDeviceWithFirstSubmissionRequired);
    EXPECT_FALSE(capsCri.latePreemptionStartSupported);
    EXPECT_FALSE(capsCri.leoNonUniformWorkGroupsEnabled);
    EXPECT_TRUE(capsCri.leoSupported);
    EXPECT_FALSE(capsCri.localOnlyAllowed);
    EXPECT_FALSE(capsCri.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsCri.misalignedUserPtr2WayCoherent);
    EXPECT_TRUE(capsCri.newCoherencyModelSupported);
    EXPECT_TRUE(capsCri.newResidencyModelSupported);
    EXPECT_FALSE(capsCri.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsCri.overrideGfxPartitionLayoutForWsl);
    EXPECT_FALSE(capsCri.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsCri.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_TRUE(capsCri.postImageWriteFlushRequired);
    EXPECT_FALSE(capsCri.preferredSlmForFullDssOccupancy);
    EXPECT_FALSE(capsCri.preImageReadFlushRequired);
    EXPECT_FALSE(capsCri.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_FALSE(capsCri.programAllStateComputeCommandFieldsWARequired);
    EXPECT_TRUE(capsCri.programmaticDependentLaunchSupported);
    EXPECT_FALSE(capsCri.queryPeerAccess);
    EXPECT_FALSE(capsCri.rayTracingSupported);
    EXPECT_FALSE(capsCri.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsCri.rcsExposureDisabled);
    EXPECT_TRUE(capsCri.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsCri.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsCri.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(capsCri.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(capsCri.singleDispatchRequiredForMultiCCS);
    EXPECT_FALSE(capsCri.splitMatrixMultiplyAccumulateSupported);
    EXPECT_FALSE(capsCri.storageInfoAdjustmentRequired);
    EXPECT_FALSE(capsCri.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_FALSE(capsCri.useLocalPreferredForCacheableBuffers);
}

TEST(CapsXe3pTest, givenNvlPReleaseWhenMaterializingCapsThenCapabilitiesAreCorrect) {
    constexpr auto capsNvlPA0 = materializeCaps<CapsNvlPA0>();
    constexpr auto capsNvlPB0 = materializeCaps<CapsNvlPB0>();

    EXPECT_FALSE(capsNvlPA0.forcedDeviceMemoryExtType.has_value());
    EXPECT_EQ(19u, capsNvlPA0.forcedSharedSystemPatIndex);
    EXPECT_EQ(19u, capsNvlPA0.forcedSystemMemoryPatIndex);
    EXPECT_EQ(DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8 | DotProductInputTypeFlags::scalingUint8, capsNvlPA0.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsNvlPA0.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(256u, capsNvlPA0.cacheLineSize);
    EXPECT_EQ(2u, capsNvlPA0.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, capsNvlPA0.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::RoundRobinAfterDependency, capsNvlPA0.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsNvlPA0.implicitArgsVersion);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps, capsNvlPA0.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps, capsNvlPA0.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsNvlPA0.maxNumSamplers);
    EXPECT_EQ(16u, capsNvlPA0.minimalSimdSize);
    EXPECT_EQ(0u, capsNvlPA0.numCacheRegions);
    EXPECT_EQ(16128u, capsNvlPA0.planarYuvMaxHeight);
    EXPECT_EQ(0u, capsNvlPA0.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsNvlPA0.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(3u, capsNvlPA0.rtasFormat);
    EXPECT_EQ(1u, capsNvlPA0.shareMemoryWithoutNTHandle);
    EXPECT_EQ(64u, capsNvlPA0.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8, capsNvlPA0.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsNvlPA0.systolicDotProductOutputTypes);
    EXPECT_EQ(16u, capsNvlPA0.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsNvlPA0.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize64k, capsNvlPA0.svmCpuAlignment);
    EXPECT_FALSE(capsNvlPA0.adjustWalkOrderAvailable);
    EXPECT_TRUE(capsNvlPA0.appTransientCoherentPatRequired);
    EXPECT_FALSE(capsNvlPA0.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(capsNvlPA0.availableSemaphore64);
    EXPECT_FALSE(capsNvlPA0.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsNvlPA0.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsNvlPA0.bFloat16ConversionSupported);
    EXPECT_TRUE(capsNvlPA0.bindlessAddressingDisabled);
    EXPECT_TRUE(capsNvlPA0.blitImageAllowedForDepthFormat);
    EXPECT_TRUE(capsNvlPA0.block2DLoadSupported);
    EXPECT_TRUE(capsNvlPB0.block2DLoadSupported);
    EXPECT_TRUE(capsNvlPA0.block2DStoreSupported);
    EXPECT_TRUE(capsNvlPB0.block2DStoreSupported);
    EXPECT_TRUE(capsNvlPA0.bufferPoolAllocatorSupported);
    EXPECT_TRUE(capsNvlPA0.cacheFlushPriorToImageReadRequired);
    EXPECT_FALSE(capsNvlPA0.compactPageTableForLocalMemory);
    EXPECT_TRUE(capsNvlPA0.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsNvlPA0.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsNvlPA0.directSubmissionLightSupported);
    EXPECT_TRUE(capsNvlPA0.dotProductAccumulateSystolicSupported);
    EXPECT_FALSE(capsNvlPA0.dummyBlitWaRequired);
    EXPECT_FALSE(capsNvlPA0.forceEmuInt32DivRemSPRequired);
    EXPECT_TRUE(capsNvlPA0.ftrXe2Compression);
    EXPECT_TRUE(capsNvlPA0.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsNvlPA0.goSyncWithWalkerPostSyncRequired);
    EXPECT_TRUE(capsNvlPA0.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsNvlPA0.hvAlign4Required);
    EXPECT_FALSE(capsNvlPA0.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsNvlPA0.initDeviceWithFirstSubmissionRequired);
    EXPECT_FALSE(capsNvlPA0.latePreemptionStartSupported);
    EXPECT_FALSE(capsNvlPA0.leoNonUniformWorkGroupsEnabled);
    EXPECT_TRUE(capsNvlPA0.leoSupported);
    EXPECT_FALSE(capsNvlPA0.localOnlyAllowed);
    EXPECT_FALSE(capsNvlPA0.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsNvlPB0.memSetExtendedPayloadSupported);
    EXPECT_FALSE(capsNvlPA0.misalignedUserPtr2WayCoherent);
    EXPECT_TRUE(capsNvlPA0.newCoherencyModelSupported);
    EXPECT_TRUE(capsNvlPA0.newResidencyModelSupported);
    EXPECT_FALSE(capsNvlPA0.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsNvlPA0.overrideGfxPartitionLayoutForWsl);
    EXPECT_FALSE(capsNvlPA0.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsNvlPA0.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_TRUE(capsNvlPA0.postImageWriteFlushRequired);
    EXPECT_FALSE(capsNvlPA0.preferredSlmForFullDssOccupancy);
    EXPECT_TRUE(capsNvlPA0.preImageReadFlushRequired);
    EXPECT_FALSE(capsNvlPA0.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_FALSE(capsNvlPA0.programAllStateComputeCommandFieldsWARequired);
    EXPECT_TRUE(capsNvlPA0.programmaticDependentLaunchSupported);
    EXPECT_FALSE(capsNvlPA0.queryPeerAccess);
    EXPECT_TRUE(capsNvlPA0.rayTracingSupported);
    EXPECT_FALSE(capsNvlPA0.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsNvlPA0.rcsExposureDisabled);
    EXPECT_FALSE(capsNvlPA0.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsNvlPA0.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsNvlPA0.scratchSpaceBasePointerInGrf);
    EXPECT_TRUE(capsNvlPB0.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(capsNvlPA0.sharedSystemPatIndexUsedForUserptr);
    EXPECT_FALSE(capsNvlPA0.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(capsNvlPA0.singleDispatchRequiredForMultiCCS);
    EXPECT_FALSE(capsNvlPA0.splitMatrixMultiplyAccumulateSupported);
    EXPECT_FALSE(capsNvlPA0.storageInfoAdjustmentRequired);
    EXPECT_FALSE(capsNvlPA0.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_FALSE(capsNvlPA0.useLocalPreferredForCacheableBuffers);

    EXPECT_FALSE(capsNvlPB0.forcedDeviceMemoryExtType.has_value());
    EXPECT_EQ(2u, capsNvlPB0.forcedSharedSystemPatIndex);
    EXPECT_EQ(19u, capsNvlPB0.forcedSystemMemoryPatIndex);
    EXPECT_EQ(DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8 | DotProductInputTypeFlags::scalingUint8, capsNvlPB0.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsNvlPB0.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(256u, capsNvlPB0.cacheLineSize);
    EXPECT_EQ(2u, capsNvlPB0.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, capsNvlPB0.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(ThreadArbitrationPolicy::RoundRobinAfterDependency, capsNvlPB0.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, capsNvlPB0.implicitArgsVersion);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps, capsNvlPB0.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps, capsNvlPB0.kernelFp16AtomicCapabilities);
    EXPECT_EQ(16u, capsNvlPB0.maxNumSamplers);
    EXPECT_EQ(16u, capsNvlPB0.minimalSimdSize);
    EXPECT_EQ(0u, capsNvlPB0.numCacheRegions);
    EXPECT_EQ(16128u, capsNvlPB0.planarYuvMaxHeight);
    EXPECT_EQ(0u, capsNvlPB0.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, capsNvlPB0.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(3u, capsNvlPB0.rtasFormat);
    EXPECT_EQ(1u, capsNvlPB0.shareMemoryWithoutNTHandle);
    EXPECT_EQ(64u, capsNvlPB0.stackSizePerRay);
    EXPECT_EQ(DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8, capsNvlPB0.systolicDotProductInputTypes);
    EXPECT_EQ(DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16, capsNvlPB0.systolicDotProductOutputTypes);
    EXPECT_EQ(16u, capsNvlPB0.systolicDotProductSimdLaneCount);
    EXPECT_EQ(16384u, capsNvlPB0.max3dImageWidthOrHeight);
    EXPECT_EQ(MemoryConstants::pageSize64k, capsNvlPB0.svmCpuAlignment);
    EXPECT_FALSE(capsNvlPB0.adjustWalkOrderAvailable);
    EXPECT_FALSE(capsNvlPB0.appTransientCoherentPatRequired);
    EXPECT_FALSE(capsNvlPB0.auxSurfaceModeOverrideRequired);
    EXPECT_TRUE(capsNvlPB0.availableSemaphore64);
    EXPECT_FALSE(capsNvlPB0.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(capsNvlPB0.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_TRUE(capsNvlPB0.bFloat16ConversionSupported);
    EXPECT_TRUE(capsNvlPB0.bindlessAddressingDisabled);
    EXPECT_TRUE(capsNvlPB0.blitImageAllowedForDepthFormat);
    EXPECT_TRUE(capsNvlPB0.bufferPoolAllocatorSupported);
    EXPECT_TRUE(capsNvlPB0.cacheFlushPriorToImageReadRequired);
    EXPECT_FALSE(capsNvlPB0.compactPageTableForLocalMemory);
    EXPECT_TRUE(capsNvlPB0.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(capsNvlPB0.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(capsNvlPB0.directSubmissionLightSupported);
    EXPECT_TRUE(capsNvlPB0.dotProductAccumulateSystolicSupported);
    EXPECT_FALSE(capsNvlPB0.dummyBlitWaRequired);
    EXPECT_FALSE(capsNvlPB0.forceEmuInt32DivRemSPRequired);
    EXPECT_TRUE(capsNvlPB0.ftrXe2Compression);
    EXPECT_TRUE(capsNvlPB0.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(capsNvlPB0.goSyncWithWalkerPostSyncRequired);
    EXPECT_TRUE(capsNvlPB0.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(capsNvlPB0.hvAlign4Required);
    EXPECT_FALSE(capsNvlPB0.initBuiltinAsyncSupported);
    EXPECT_FALSE(capsNvlPB0.initDeviceWithFirstSubmissionRequired);
    EXPECT_FALSE(capsNvlPB0.latePreemptionStartSupported);
    EXPECT_FALSE(capsNvlPB0.leoNonUniformWorkGroupsEnabled);
    EXPECT_TRUE(capsNvlPB0.leoSupported);
    EXPECT_FALSE(capsNvlPB0.localOnlyAllowed);
    EXPECT_FALSE(capsNvlPB0.misalignedUserPtr2WayCoherent);
    EXPECT_TRUE(capsNvlPB0.newCoherencyModelSupported);
    EXPECT_TRUE(capsNvlPB0.newResidencyModelSupported);
    EXPECT_FALSE(capsNvlPB0.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(capsNvlPB0.overrideGfxPartitionLayoutForWsl);
    EXPECT_FALSE(capsNvlPB0.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(capsNvlPB0.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_TRUE(capsNvlPB0.postImageWriteFlushRequired);
    EXPECT_FALSE(capsNvlPB0.preferredSlmForFullDssOccupancy);
    EXPECT_TRUE(capsNvlPB0.preImageReadFlushRequired);
    EXPECT_FALSE(capsNvlPB0.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_FALSE(capsNvlPB0.programAllStateComputeCommandFieldsWARequired);
    EXPECT_TRUE(capsNvlPB0.programmaticDependentLaunchSupported);
    EXPECT_FALSE(capsNvlPB0.queryPeerAccess);
    EXPECT_TRUE(capsNvlPB0.rayTracingSupported);
    EXPECT_FALSE(capsNvlPB0.rayTracingWalkerAdjustmentRequired);
    EXPECT_TRUE(capsNvlPB0.rcsExposureDisabled);
    EXPECT_FALSE(capsNvlPB0.readOnlyAllocationsSupported);
    EXPECT_FALSE(capsNvlPB0.reducedSurfaceStateSupported);
    EXPECT_TRUE(capsNvlPB0.sharedSystemPatIndexUsedForUserptr);
    EXPECT_FALSE(capsNvlPB0.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(capsNvlPB0.singleDispatchRequiredForMultiCCS);
    EXPECT_FALSE(capsNvlPB0.splitMatrixMultiplyAccumulateSupported);
    EXPECT_FALSE(capsNvlPB0.storageInfoAdjustmentRequired);
    EXPECT_FALSE(capsNvlPB0.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_FALSE(capsNvlPB0.useLocalPreferredForCacheableBuffers);
}
