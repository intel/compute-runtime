/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/release_helpers/caps/caps.h"

#include <concepts>
#include <type_traits>

namespace NEO {

#define NEO_CAP_FIELDS(NEO_COPY_CAP_FUNC)                                        \
    NEO_COPY_CAP_FUNC(forcedDeviceMemoryExtType)                                 \
    NEO_COPY_CAP_FUNC(forcedSharedSystemPatIndex)                                \
    NEO_COPY_CAP_FUNC(forcedSystemMemoryPatIndex)                                \
                                                                                 \
    NEO_COPY_CAP_FUNC(blockScaledSystolicDotProductInputTypes)                   \
    NEO_COPY_CAP_FUNC(blockScaledSystolicDotProductOutputTypes)                  \
    NEO_COPY_CAP_FUNC(cacheLineSize)                                             \
    NEO_COPY_CAP_FUNC(commandBuffersPreallocatedPerCommandQueue)                 \
    NEO_COPY_CAP_FUNC(defaultMidthreadPreemptionDelayTimer)                      \
    NEO_COPY_CAP_FUNC(defaultThreadArbitrationPolicy)                            \
    NEO_COPY_CAP_FUNC(implicitArgsVersion)                                       \
    NEO_COPY_CAP_FUNC(kernelBFloat16AtomicCapabilities)                          \
    NEO_COPY_CAP_FUNC(kernelFp16AtomicCapabilities)                              \
    NEO_COPY_CAP_FUNC(maxNumSamplers)                                            \
    NEO_COPY_CAP_FUNC(minimalSimdSize)                                           \
    NEO_COPY_CAP_FUNC(numCacheRegions)                                           \
    NEO_COPY_CAP_FUNC(planarYuvMaxHeight)                                        \
    NEO_COPY_CAP_FUNC(preferredSlmThreadGroupHeadroom)                           \
    NEO_COPY_CAP_FUNC(preferredWorkgroupCountPerSubslice)                        \
    NEO_COPY_CAP_FUNC(rtasFormat)                                                \
    NEO_COPY_CAP_FUNC(shareMemoryWithoutNTHandle)                                \
    NEO_COPY_CAP_FUNC(stackSizePerRay)                                           \
    NEO_COPY_CAP_FUNC(systolicDotProductInputTypes)                              \
    NEO_COPY_CAP_FUNC(systolicDotProductOutputTypes)                             \
    NEO_COPY_CAP_FUNC(systolicDotProductSimdLaneCount)                           \
                                                                                 \
    NEO_COPY_CAP_FUNC(max3dImageWidthOrHeight)                                   \
    NEO_COPY_CAP_FUNC(svmCpuAlignment)                                           \
                                                                                 \
    NEO_COPY_CAP_FUNC(adjustWalkOrderAvailable)                                  \
    NEO_COPY_CAP_FUNC(appTransientCoherentPatRequired)                           \
    NEO_COPY_CAP_FUNC(auxSurfaceModeOverrideRequired)                            \
    NEO_COPY_CAP_FUNC(availableSemaphore64)                                      \
    NEO_COPY_CAP_FUNC(bcsSplitAggregatedModeEnabled)                             \
    NEO_COPY_CAP_FUNC(bcsVirtualEngineForAllCopyEnginesSupported)                \
    NEO_COPY_CAP_FUNC(bFloat16ConversionSupported)                               \
    NEO_COPY_CAP_FUNC(bindlessAddressingDisabled)                                \
    NEO_COPY_CAP_FUNC(blitImageAllowedForDepthFormat)                            \
    NEO_COPY_CAP_FUNC(block2DLoadSupported)                                      \
    NEO_COPY_CAP_FUNC(block2DStoreSupported)                                     \
    NEO_COPY_CAP_FUNC(bufferPoolAllocatorSupported)                              \
    NEO_COPY_CAP_FUNC(cacheFlushPriorToImageReadRequired)                        \
    NEO_COPY_CAP_FUNC(compactPageTableForLocalMemory)                            \
    NEO_COPY_CAP_FUNC(deviceConfigStringTileCountIncluded)                       \
    NEO_COPY_CAP_FUNC(deviceConfigStringXeCuSegmentIncluded)                     \
    NEO_COPY_CAP_FUNC(directSubmissionLightSupported)                            \
    NEO_COPY_CAP_FUNC(dotProductAccumulateSystolicSupported)                     \
    NEO_COPY_CAP_FUNC(dummyBlitWaRequired)                                       \
    NEO_COPY_CAP_FUNC(forceEmuInt32DivRemSPRequired)                             \
    NEO_COPY_CAP_FUNC(ftrXe2Compression)                                         \
    NEO_COPY_CAP_FUNC(globalBindlessAllocatorEnabled)                            \
    NEO_COPY_CAP_FUNC(goSyncWithWalkerPostSyncRequired)                          \
    NEO_COPY_CAP_FUNC(grfLimitedPreferredSlmSizeEnabled)                         \
    NEO_COPY_CAP_FUNC(hvAlign4Required)                                          \
    NEO_COPY_CAP_FUNC(initBuiltinAsyncSupported)                                 \
    NEO_COPY_CAP_FUNC(initDeviceWithFirstSubmissionRequired)                     \
    NEO_COPY_CAP_FUNC(latePreemptionStartSupported)                              \
    NEO_COPY_CAP_FUNC(leoNonUniformWorkGroupsEnabled)                            \
    NEO_COPY_CAP_FUNC(leoSupported)                                              \
    NEO_COPY_CAP_FUNC(localOnlyAllowed)                                          \
    NEO_COPY_CAP_FUNC(memSetExtendedPayloadSupported)                            \
    NEO_COPY_CAP_FUNC(misalignedUserPtr2WayCoherent)                             \
    NEO_COPY_CAP_FUNC(newCoherencyModelSupported)                                \
    NEO_COPY_CAP_FUNC(newResidencyModelSupported)                                \
    NEO_COPY_CAP_FUNC(numRtStacksPerDssFixedValue)                               \
    NEO_COPY_CAP_FUNC(overrideGfxPartitionLayoutForWsl)                          \
    NEO_COPY_CAP_FUNC(pipeControlPriorToNonPipelinedStateCommandsBaseWARequired) \
    NEO_COPY_CAP_FUNC(pipeControlPriorToPipelineSelectWaRequired)                \
    NEO_COPY_CAP_FUNC(postImageWriteFlushRequired)                               \
    NEO_COPY_CAP_FUNC(preferredSlmForFullDssOccupancy)                           \
    NEO_COPY_CAP_FUNC(preImageReadFlushRequired)                                 \
    NEO_COPY_CAP_FUNC(programAdditionalStallPriorToBarrierWithTimestamp)         \
    NEO_COPY_CAP_FUNC(programAllStateComputeCommandFieldsWARequired)             \
    NEO_COPY_CAP_FUNC(programmaticDependentLaunchSupported)                      \
    NEO_COPY_CAP_FUNC(queryPeerAccess)                                           \
    NEO_COPY_CAP_FUNC(rayTracingSupported)                                       \
    NEO_COPY_CAP_FUNC(rayTracingWalkerAdjustmentRequired)                        \
    NEO_COPY_CAP_FUNC(rcsExposureDisabled)                                       \
    NEO_COPY_CAP_FUNC(readOnlyAllocationsSupported)                              \
    NEO_COPY_CAP_FUNC(reducedSurfaceStateSupported)                              \
    NEO_COPY_CAP_FUNC(scratchSpaceBasePointerInGrf)                              \
    NEO_COPY_CAP_FUNC(sharedSystemPatIndexUsedForUserptr)                        \
    NEO_COPY_CAP_FUNC(sharedUsmAllocationReuseSupported)                         \
    NEO_COPY_CAP_FUNC(singleDispatchRequiredForMultiCCS)                         \
    NEO_COPY_CAP_FUNC(splitMatrixMultiplyAccumulateSupported)                    \
    NEO_COPY_CAP_FUNC(storageInfoAdjustmentRequired)                             \
    NEO_COPY_CAP_FUNC(textureCacheInvalidationOnTlbFlushRequired)                \
    NEO_COPY_CAP_FUNC(useLocalPreferredForCacheableBuffers)

template <typename SourceCaps>
constexpr Caps materializeCaps() {
    Caps result{};

#define NEO_COPY_CAP(CAP)                                                               \
    if constexpr (requires { SourceCaps::CAP; }) {                                      \
        using DestinationType = std::remove_cvref_t<decltype(result.CAP)>;              \
        static_assert(std::convertible_to<decltype(SourceCaps::CAP), DestinationType>); \
        result.CAP = SourceCaps::CAP;                                                   \
    }

    NEO_CAP_FIELDS(NEO_COPY_CAP)

#undef NEO_COPY_CAP

    return result;
}

} // namespace NEO
