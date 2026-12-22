/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace NEO {

struct Caps {
    std::optional<uint32_t> forcedDeviceMemoryExtType;
    std::optional<uint64_t> forcedSharedSystemPatIndex;
    std::optional<uint64_t> forcedSystemMemoryPatIndex;

    uint32_t blockScaledSystolicDotProductInputTypes = 0u;
    uint32_t blockScaledSystolicDotProductOutputTypes = 0u;
    uint32_t cacheLineSize = 0u;
    uint32_t commandBuffersPreallocatedPerCommandQueue = 0u;
    uint32_t defaultMidthreadPreemptionDelayTimer = 0u; // STATE_COMPUTE_MODE field encoding, not microseconds
    int32_t defaultThreadArbitrationPolicy = 0;
    uint32_t implicitArgsVersion = 0u;
    uint32_t kernelBFloat16AtomicCapabilities = 0u;
    uint32_t kernelFp16AtomicCapabilities = 0u;
    uint32_t maxNumSamplers = 0u;
    uint32_t minimalSimdSize = 0u;
    uint32_t numCacheRegions = 0u;
    uint32_t planarYuvMaxHeight = 0u;
    uint32_t preferredSlmThreadGroupHeadroom = 0u;
    uint32_t preferredWorkgroupCountPerSubslice = 0u;
    uint32_t rtasFormat = 0u;
    uint32_t shareMemoryWithoutNTHandle = 0u;
    uint32_t stackSizePerRay = 0u;
    uint32_t systolicDotProductInputTypes = 0u;
    uint32_t systolicDotProductOutputTypes = 0u;
    uint32_t systolicDotProductSimdLaneCount = 0u;

    size_t max3dImageWidthOrHeight = 0u;
    size_t svmCpuAlignment = 0u;

    bool adjustWalkOrderAvailable = false;
    bool appTransientCoherentPatRequired = false;
    bool auxSurfaceModeOverrideRequired = false;
    bool availableSemaphore64 = false;
    bool bcsSplitAggregatedModeEnabled = false;
    bool bcsVirtualEngineForAllCopyEnginesSupported = false;
    bool bFloat16ConversionSupported = false;
    bool bindlessAddressingDisabled = false;
    bool blitImageAllowedForDepthFormat = false;
    bool block2DLoadSupported = false;
    bool block2DStoreSupported = false;
    bool bufferPoolAllocatorSupported = false;
    bool cacheFlushPriorToImageReadRequired = false;
    bool compactPageTableForLocalMemory = false;
    bool deviceConfigStringTileCountIncluded = false;
    bool deviceConfigStringXeCuSegmentIncluded = false;
    bool directSubmissionLightSupported = false;
    bool dotProductAccumulateSystolicSupported = false;
    bool dummyBlitWaRequired = false;
    bool forceEmuInt32DivRemSPRequired = false;
    bool ftrXe2Compression = false;
    bool globalBindlessAllocatorEnabled = false;
    bool goSyncWithWalkerPostSyncRequired = false;
    bool grfLimitedPreferredSlmSizeEnabled = false;
    bool hvAlign4Required = false;
    bool initBuiltinAsyncSupported = false;
    bool initDeviceWithFirstSubmissionRequired = false;
    bool latePreemptionStartSupported = false;
    bool leoNonUniformWorkGroupsEnabled = false;
    bool leoSupported = false;
    bool localOnlyAllowed = false;
    bool memSetExtendedPayloadSupported = false;
    bool misalignedUserPtr2WayCoherent = false;
    bool newCoherencyModelSupported = false;
    bool newResidencyModelSupported = false;
    bool numRtStacksPerDssFixedValue = false;
    bool overrideGfxPartitionLayoutForWsl = false;
    bool pipeControlPriorToNonPipelinedStateCommandsBaseWARequired = false;
    bool pipeControlPriorToPipelineSelectWaRequired = false;
    bool postImageWriteFlushRequired = false;
    bool preferredSlmForFullDssOccupancy = false;
    bool preImageReadFlushRequired = false;
    bool programAdditionalStallPriorToBarrierWithTimestamp = false;
    bool programAllStateComputeCommandFieldsWARequired = false;
    bool programmaticDependentLaunchSupported = false;
    bool queryPeerAccess = false;
    bool rayTracingSupported = false;
    bool rayTracingWalkerAdjustmentRequired = false;
    bool rcsExposureDisabled = false;
    bool readOnlyAllocationsSupported = false;
    bool reducedSurfaceStateSupported = false;
    bool scratchSpaceBasePointerInGrf = false;
    bool sharedSystemPatIndexUsedForUserptr = false;
    bool sharedUsmAllocationReuseSupported = false;
    bool singleDispatchRequiredForMultiCCS = false;
    bool splitMatrixMultiplyAccumulateSupported = false;
    bool storageInfoAdjustmentRequired = false;
    bool textureCacheInvalidationOnTlbFlushRequired = false;
    bool useLocalPreferredForCacheableBuffers = false;

    constexpr bool operator==(const Caps &) const = default;
};

} // namespace NEO
