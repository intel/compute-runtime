/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/hw_info.h"
#include "shared/source/helpers/product_config_helper.h"
#include "shared/source/release_helpers/caps/caps_setup.h"

#include "gtest/gtest.h"

using namespace NEO;

TEST(CapsSetupTest, givenEveryEnabledProductConfigWhenResolvingCapsThenCapsAreReturned) {
    ProductConfigHelper productConfigHelper{};
    const auto &deviceAotInfos = productConfigHelper.getDeviceAotInfo();
    ASSERT_FALSE(deviceAotInfos.empty());

    for (const auto &deviceAotInfo : deviceAotInfos) {
        EXPECT_TRUE(resolveCaps(deviceAotInfo.aotConfig).has_value());
    }
}

TEST(CapsSetupTest, givenEveryEnabledProductConfigWhenSettingUpCapsThenHwInfoIsInitializedWithResolvedCaps) {
    ProductConfigHelper productConfigHelper{};

    for (const auto &deviceAotInfo : productConfigHelper.getDeviceAotInfo()) {
        ASSERT_NE(nullptr, deviceAotInfo.hwInfo);

        HardwareInfo hwInfo = *deviceAotInfo.hwInfo;
        hwInfo.caps = {};
        hwInfo.ipVersion = deviceAotInfo.aotConfig;

        setupCaps(hwInfo);

        auto expectedCaps = resolveCaps(deviceAotInfo.aotConfig);
        ASSERT_TRUE(expectedCaps.has_value());
        EXPECT_EQ(expectedCaps->forcedDeviceMemoryExtType, hwInfo.caps.forcedDeviceMemoryExtType);
        EXPECT_EQ(expectedCaps->forcedSharedSystemPatIndex, hwInfo.caps.forcedSharedSystemPatIndex);
        EXPECT_EQ(expectedCaps->forcedSystemMemoryPatIndex, hwInfo.caps.forcedSystemMemoryPatIndex);
        EXPECT_EQ(expectedCaps->blockScaledSystolicDotProductInputTypes, hwInfo.caps.blockScaledSystolicDotProductInputTypes);
        EXPECT_EQ(expectedCaps->blockScaledSystolicDotProductOutputTypes, hwInfo.caps.blockScaledSystolicDotProductOutputTypes);
        EXPECT_EQ(expectedCaps->cacheLineSize, hwInfo.caps.cacheLineSize);
        EXPECT_EQ(expectedCaps->commandBuffersPreallocatedPerCommandQueue, hwInfo.caps.commandBuffersPreallocatedPerCommandQueue);
        EXPECT_EQ(expectedCaps->defaultMidthreadPreemptionDelayTimer, hwInfo.caps.defaultMidthreadPreemptionDelayTimer);
        EXPECT_EQ(expectedCaps->defaultThreadArbitrationPolicy, hwInfo.caps.defaultThreadArbitrationPolicy);
        EXPECT_EQ(expectedCaps->implicitArgsVersion, hwInfo.caps.implicitArgsVersion);
        EXPECT_EQ(expectedCaps->kernelBFloat16AtomicCapabilities, hwInfo.caps.kernelBFloat16AtomicCapabilities);
        EXPECT_EQ(expectedCaps->kernelFp16AtomicCapabilities, hwInfo.caps.kernelFp16AtomicCapabilities);
        EXPECT_EQ(expectedCaps->maxNumSamplers, hwInfo.caps.maxNumSamplers);
        EXPECT_EQ(expectedCaps->minimalSimdSize, hwInfo.caps.minimalSimdSize);
        EXPECT_EQ(expectedCaps->numCacheRegions, hwInfo.caps.numCacheRegions);
        EXPECT_EQ(expectedCaps->planarYuvMaxHeight, hwInfo.caps.planarYuvMaxHeight);
        EXPECT_EQ(expectedCaps->preferredSlmThreadGroupHeadroom, hwInfo.caps.preferredSlmThreadGroupHeadroom);
        EXPECT_EQ(expectedCaps->preferredWorkgroupCountPerSubslice, hwInfo.caps.preferredWorkgroupCountPerSubslice);
        EXPECT_EQ(expectedCaps->rtasFormat, hwInfo.caps.rtasFormat);
        EXPECT_EQ(expectedCaps->shareMemoryWithoutNTHandle, hwInfo.caps.shareMemoryWithoutNTHandle);
        EXPECT_EQ(expectedCaps->stackSizePerRay, hwInfo.caps.stackSizePerRay);
        EXPECT_EQ(expectedCaps->systolicDotProductInputTypes, hwInfo.caps.systolicDotProductInputTypes);
        EXPECT_EQ(expectedCaps->systolicDotProductOutputTypes, hwInfo.caps.systolicDotProductOutputTypes);
        EXPECT_EQ(expectedCaps->systolicDotProductSimdLaneCount, hwInfo.caps.systolicDotProductSimdLaneCount);
        EXPECT_EQ(expectedCaps->max3dImageWidthOrHeight, hwInfo.caps.max3dImageWidthOrHeight);
        EXPECT_EQ(expectedCaps->svmCpuAlignment, hwInfo.caps.svmCpuAlignment);
        EXPECT_EQ(expectedCaps->adjustWalkOrderAvailable, hwInfo.caps.adjustWalkOrderAvailable);
        EXPECT_EQ(expectedCaps->appTransientCoherentPatRequired, hwInfo.caps.appTransientCoherentPatRequired);
        EXPECT_EQ(expectedCaps->auxSurfaceModeOverrideRequired, hwInfo.caps.auxSurfaceModeOverrideRequired);
        EXPECT_EQ(expectedCaps->availableSemaphore64, hwInfo.caps.availableSemaphore64);
        EXPECT_EQ(expectedCaps->bcsSplitAggregatedModeEnabled, hwInfo.caps.bcsSplitAggregatedModeEnabled);
        EXPECT_EQ(expectedCaps->bcsVirtualEngineForAllCopyEnginesSupported, hwInfo.caps.bcsVirtualEngineForAllCopyEnginesSupported);
        EXPECT_EQ(expectedCaps->bFloat16ConversionSupported, hwInfo.caps.bFloat16ConversionSupported);
        EXPECT_EQ(expectedCaps->bindlessAddressingDisabled, hwInfo.caps.bindlessAddressingDisabled);
        EXPECT_EQ(expectedCaps->blitImageAllowedForDepthFormat, hwInfo.caps.blitImageAllowedForDepthFormat);
        EXPECT_EQ(expectedCaps->block2DLoadSupported, hwInfo.caps.block2DLoadSupported);
        EXPECT_EQ(expectedCaps->block2DStoreSupported, hwInfo.caps.block2DStoreSupported);
        EXPECT_EQ(expectedCaps->bufferPoolAllocatorSupported, hwInfo.caps.bufferPoolAllocatorSupported);
        EXPECT_EQ(expectedCaps->cacheFlushPriorToImageReadRequired, hwInfo.caps.cacheFlushPriorToImageReadRequired);
        EXPECT_EQ(expectedCaps->compactPageTableForLocalMemory, hwInfo.caps.compactPageTableForLocalMemory);
        EXPECT_EQ(expectedCaps->deviceConfigStringTileCountIncluded, hwInfo.caps.deviceConfigStringTileCountIncluded);
        EXPECT_EQ(expectedCaps->deviceConfigStringXeCuSegmentIncluded, hwInfo.caps.deviceConfigStringXeCuSegmentIncluded);
        EXPECT_EQ(expectedCaps->directSubmissionLightSupported, hwInfo.caps.directSubmissionLightSupported);
        EXPECT_EQ(expectedCaps->dotProductAccumulateSystolicSupported, hwInfo.caps.dotProductAccumulateSystolicSupported);
        EXPECT_EQ(expectedCaps->dummyBlitWaRequired, hwInfo.caps.dummyBlitWaRequired);
        EXPECT_EQ(expectedCaps->forceEmuInt32DivRemSPRequired, hwInfo.caps.forceEmuInt32DivRemSPRequired);
        EXPECT_EQ(expectedCaps->ftrXe2Compression, hwInfo.caps.ftrXe2Compression);
        EXPECT_EQ(expectedCaps->globalBindlessAllocatorEnabled, hwInfo.caps.globalBindlessAllocatorEnabled);
        EXPECT_EQ(expectedCaps->goSyncWithWalkerPostSyncRequired, hwInfo.caps.goSyncWithWalkerPostSyncRequired);
        EXPECT_EQ(expectedCaps->grfLimitedPreferredSlmSizeEnabled, hwInfo.caps.grfLimitedPreferredSlmSizeEnabled);
        EXPECT_EQ(expectedCaps->hvAlign4Required, hwInfo.caps.hvAlign4Required);
        EXPECT_EQ(expectedCaps->initBuiltinAsyncSupported, hwInfo.caps.initBuiltinAsyncSupported);
        EXPECT_EQ(expectedCaps->initDeviceWithFirstSubmissionRequired, hwInfo.caps.initDeviceWithFirstSubmissionRequired);
        EXPECT_EQ(expectedCaps->latePreemptionStartSupported, hwInfo.caps.latePreemptionStartSupported);
        EXPECT_EQ(expectedCaps->leoNonUniformWorkGroupsEnabled, hwInfo.caps.leoNonUniformWorkGroupsEnabled);
        EXPECT_EQ(expectedCaps->leoSupported, hwInfo.caps.leoSupported);
        EXPECT_EQ(expectedCaps->localOnlyAllowed, hwInfo.caps.localOnlyAllowed);
        EXPECT_EQ(expectedCaps->memSetExtendedPayloadSupported, hwInfo.caps.memSetExtendedPayloadSupported);
        EXPECT_EQ(expectedCaps->misalignedUserPtr2WayCoherent, hwInfo.caps.misalignedUserPtr2WayCoherent);
        EXPECT_EQ(expectedCaps->newCoherencyModelSupported, hwInfo.caps.newCoherencyModelSupported);
        EXPECT_EQ(expectedCaps->newResidencyModelSupported, hwInfo.caps.newResidencyModelSupported);
        EXPECT_EQ(expectedCaps->numRtStacksPerDssFixedValue, hwInfo.caps.numRtStacksPerDssFixedValue);
        EXPECT_EQ(expectedCaps->overrideGfxPartitionLayoutForWsl, hwInfo.caps.overrideGfxPartitionLayoutForWsl);
        EXPECT_EQ(expectedCaps->pipeControlPriorToNonPipelinedStateCommandsBaseWARequired, hwInfo.caps.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
        EXPECT_EQ(expectedCaps->pipeControlPriorToPipelineSelectWaRequired, hwInfo.caps.pipeControlPriorToPipelineSelectWaRequired);
        EXPECT_EQ(expectedCaps->postImageWriteFlushRequired, hwInfo.caps.postImageWriteFlushRequired);
        EXPECT_EQ(expectedCaps->preferredSlmForFullDssOccupancy, hwInfo.caps.preferredSlmForFullDssOccupancy);
        EXPECT_EQ(expectedCaps->preImageReadFlushRequired, hwInfo.caps.preImageReadFlushRequired);
        EXPECT_EQ(expectedCaps->programAdditionalStallPriorToBarrierWithTimestamp, hwInfo.caps.programAdditionalStallPriorToBarrierWithTimestamp);
        EXPECT_EQ(expectedCaps->programAllStateComputeCommandFieldsWARequired, hwInfo.caps.programAllStateComputeCommandFieldsWARequired);
        EXPECT_EQ(expectedCaps->programmaticDependentLaunchSupported, hwInfo.caps.programmaticDependentLaunchSupported);
        EXPECT_EQ(expectedCaps->queryPeerAccess, hwInfo.caps.queryPeerAccess);
        EXPECT_EQ(expectedCaps->rayTracingSupported, hwInfo.caps.rayTracingSupported);
        EXPECT_EQ(expectedCaps->rayTracingWalkerAdjustmentRequired, hwInfo.caps.rayTracingWalkerAdjustmentRequired);
        EXPECT_EQ(expectedCaps->rcsExposureDisabled, hwInfo.caps.rcsExposureDisabled);
        EXPECT_EQ(expectedCaps->readOnlyAllocationsSupported, hwInfo.caps.readOnlyAllocationsSupported);
        EXPECT_EQ(expectedCaps->reducedSurfaceStateSupported, hwInfo.caps.reducedSurfaceStateSupported);
        EXPECT_EQ(expectedCaps->scratchSpaceBasePointerInGrf, hwInfo.caps.scratchSpaceBasePointerInGrf);
        EXPECT_EQ(expectedCaps->sharedSystemPatIndexUsedForUserptr, hwInfo.caps.sharedSystemPatIndexUsedForUserptr);
        EXPECT_EQ(expectedCaps->sharedUsmAllocationReuseSupported, hwInfo.caps.sharedUsmAllocationReuseSupported);
        EXPECT_EQ(expectedCaps->singleDispatchRequiredForMultiCCS, hwInfo.caps.singleDispatchRequiredForMultiCCS);
        EXPECT_EQ(expectedCaps->splitMatrixMultiplyAccumulateSupported, hwInfo.caps.splitMatrixMultiplyAccumulateSupported);
        EXPECT_EQ(expectedCaps->storageInfoAdjustmentRequired, hwInfo.caps.storageInfoAdjustmentRequired);
        EXPECT_EQ(expectedCaps->textureCacheInvalidationOnTlbFlushRequired, hwInfo.caps.textureCacheInvalidationOnTlbFlushRequired);
        EXPECT_EQ(expectedCaps->useLocalPreferredForCacheableBuffers, hwInfo.caps.useLocalPreferredForCacheableBuffers);
    }
}

TEST(CapsSetupTest, givenUnknownIpVersionWhenResolvingCapsThenNulloptIsReturned) {
    HardwareIpVersion unknownIpVersion{};
    unknownIpVersion.architecture = 0x3ff;
    unknownIpVersion.release = 0xff;
    unknownIpVersion.revision = 0x3f;

    EXPECT_FALSE(resolveCaps(unknownIpVersion).has_value());
}

TEST(CapsTest, givenDefaultCapsThenValuesAreCorrect) {
    constexpr Caps caps{};

    EXPECT_FALSE(caps.forcedDeviceMemoryExtType.has_value());
    EXPECT_FALSE(caps.forcedSharedSystemPatIndex.has_value());
    EXPECT_FALSE(caps.forcedSystemMemoryPatIndex.has_value());
    EXPECT_EQ(0u, caps.blockScaledSystolicDotProductInputTypes);
    EXPECT_EQ(0u, caps.blockScaledSystolicDotProductOutputTypes);
    EXPECT_EQ(0u, caps.cacheLineSize);
    EXPECT_EQ(0u, caps.commandBuffersPreallocatedPerCommandQueue);
    EXPECT_EQ(0u, caps.defaultMidthreadPreemptionDelayTimer);
    EXPECT_EQ(0, caps.defaultThreadArbitrationPolicy);
    EXPECT_EQ(0u, caps.implicitArgsVersion);
    EXPECT_EQ(0u, caps.kernelBFloat16AtomicCapabilities);
    EXPECT_EQ(0u, caps.kernelFp16AtomicCapabilities);
    EXPECT_EQ(0u, caps.maxNumSamplers);
    EXPECT_EQ(0u, caps.minimalSimdSize);
    EXPECT_EQ(0u, caps.numCacheRegions);
    EXPECT_EQ(0u, caps.planarYuvMaxHeight);
    EXPECT_EQ(0u, caps.preferredSlmThreadGroupHeadroom);
    EXPECT_EQ(0u, caps.preferredWorkgroupCountPerSubslice);
    EXPECT_EQ(0u, caps.rtasFormat);
    EXPECT_EQ(0u, caps.shareMemoryWithoutNTHandle);
    EXPECT_EQ(0u, caps.stackSizePerRay);
    EXPECT_EQ(0u, caps.systolicDotProductInputTypes);
    EXPECT_EQ(0u, caps.systolicDotProductOutputTypes);
    EXPECT_EQ(0u, caps.systolicDotProductSimdLaneCount);
    EXPECT_EQ(0u, caps.max3dImageWidthOrHeight);
    EXPECT_EQ(0u, caps.svmCpuAlignment);
    EXPECT_FALSE(caps.adjustWalkOrderAvailable);
    EXPECT_FALSE(caps.appTransientCoherentPatRequired);
    EXPECT_FALSE(caps.auxSurfaceModeOverrideRequired);
    EXPECT_FALSE(caps.availableSemaphore64);
    EXPECT_FALSE(caps.bcsSplitAggregatedModeEnabled);
    EXPECT_FALSE(caps.bcsVirtualEngineForAllCopyEnginesSupported);
    EXPECT_FALSE(caps.bFloat16ConversionSupported);
    EXPECT_FALSE(caps.bindlessAddressingDisabled);
    EXPECT_FALSE(caps.blitImageAllowedForDepthFormat);
    EXPECT_FALSE(caps.block2DLoadSupported);
    EXPECT_FALSE(caps.block2DStoreSupported);
    EXPECT_FALSE(caps.bufferPoolAllocatorSupported);
    EXPECT_FALSE(caps.cacheFlushPriorToImageReadRequired);
    EXPECT_FALSE(caps.compactPageTableForLocalMemory);
    EXPECT_FALSE(caps.deviceConfigStringTileCountIncluded);
    EXPECT_FALSE(caps.deviceConfigStringXeCuSegmentIncluded);
    EXPECT_FALSE(caps.directSubmissionLightSupported);
    EXPECT_FALSE(caps.dotProductAccumulateSystolicSupported);
    EXPECT_FALSE(caps.dummyBlitWaRequired);
    EXPECT_FALSE(caps.forceEmuInt32DivRemSPRequired);
    EXPECT_FALSE(caps.ftrXe2Compression);
    EXPECT_FALSE(caps.globalBindlessAllocatorEnabled);
    EXPECT_FALSE(caps.goSyncWithWalkerPostSyncRequired);
    EXPECT_FALSE(caps.grfLimitedPreferredSlmSizeEnabled);
    EXPECT_FALSE(caps.hvAlign4Required);
    EXPECT_FALSE(caps.initBuiltinAsyncSupported);
    EXPECT_FALSE(caps.initDeviceWithFirstSubmissionRequired);
    EXPECT_FALSE(caps.latePreemptionStartSupported);
    EXPECT_FALSE(caps.leoNonUniformWorkGroupsEnabled);
    EXPECT_FALSE(caps.leoSupported);
    EXPECT_FALSE(caps.localOnlyAllowed);
    EXPECT_FALSE(caps.memSetExtendedPayloadSupported);
    EXPECT_FALSE(caps.misalignedUserPtr2WayCoherent);
    EXPECT_FALSE(caps.newCoherencyModelSupported);
    EXPECT_FALSE(caps.newResidencyModelSupported);
    EXPECT_FALSE(caps.numRtStacksPerDssFixedValue);
    EXPECT_FALSE(caps.overrideGfxPartitionLayoutForWsl);
    EXPECT_FALSE(caps.pipeControlPriorToNonPipelinedStateCommandsBaseWARequired);
    EXPECT_FALSE(caps.pipeControlPriorToPipelineSelectWaRequired);
    EXPECT_FALSE(caps.postImageWriteFlushRequired);
    EXPECT_FALSE(caps.preferredSlmForFullDssOccupancy);
    EXPECT_FALSE(caps.preImageReadFlushRequired);
    EXPECT_FALSE(caps.programAdditionalStallPriorToBarrierWithTimestamp);
    EXPECT_FALSE(caps.programAllStateComputeCommandFieldsWARequired);
    EXPECT_FALSE(caps.programmaticDependentLaunchSupported);
    EXPECT_FALSE(caps.queryPeerAccess);
    EXPECT_FALSE(caps.rayTracingSupported);
    EXPECT_FALSE(caps.rayTracingWalkerAdjustmentRequired);
    EXPECT_FALSE(caps.rcsExposureDisabled);
    EXPECT_FALSE(caps.readOnlyAllocationsSupported);
    EXPECT_FALSE(caps.reducedSurfaceStateSupported);
    EXPECT_FALSE(caps.scratchSpaceBasePointerInGrf);
    EXPECT_FALSE(caps.sharedSystemPatIndexUsedForUserptr);
    EXPECT_FALSE(caps.sharedUsmAllocationReuseSupported);
    EXPECT_FALSE(caps.singleDispatchRequiredForMultiCCS);
    EXPECT_FALSE(caps.splitMatrixMultiplyAccumulateSupported);
    EXPECT_FALSE(caps.storageInfoAdjustmentRequired);
    EXPECT_FALSE(caps.textureCacheInvalidationOnTlbFlushRequired);
    EXPECT_FALSE(caps.useLocalPreferredForCacheableBuffers);
}
