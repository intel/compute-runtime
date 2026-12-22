/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/command_stream/thread_arbitration_policy.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/hw_ip_version.h"
#include "shared/source/kernel/kernel_properties.h"
#include "shared/source/release_helpers/caps/materialize_caps.h"

#include "platforms.h"

#include <optional>

namespace NEO {

struct CapsXe3pCore {
    static constexpr uint32_t blockScaledSystolicDotProductInputTypes = DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8 | DotProductInputTypeFlags::scalingUint8;
    static constexpr uint32_t blockScaledSystolicDotProductOutputTypes = DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16;
    static constexpr uint32_t cacheLineSize = 256u;
    static constexpr uint32_t commandBuffersPreallocatedPerCommandQueue = 2u;
    static constexpr int32_t defaultThreadArbitrationPolicy = ThreadArbitrationPolicy::RoundRobinAfterDependency;
    static constexpr uint32_t kernelBFloat16AtomicCapabilities = FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps;
    static constexpr uint32_t kernelFp16AtomicCapabilities = FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps | FpAtomicExtFlags::addAtomicCaps;
    static constexpr uint32_t minimalSimdSize = 16u;
    static constexpr uint32_t planarYuvMaxHeight = 16128u;
    static constexpr uint32_t shareMemoryWithoutNTHandle = 1u;
    static constexpr uint32_t stackSizePerRay = 64u;
    static constexpr uint32_t systolicDotProductInputTypes = DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2 | DotProductInputTypeFlags::fp8Pack4 | DotProductInputTypeFlags::bf8Pack4 | DotProductInputTypeFlags::e2m1Pack8;
    static constexpr uint32_t systolicDotProductOutputTypes = DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16;
    static constexpr uint32_t systolicDotProductSimdLaneCount = 16u;

    static constexpr size_t max3dImageWidthOrHeight = 16384u;
    static constexpr size_t svmCpuAlignment = MemoryConstants::pageSize64k;

    static constexpr bool bFloat16ConversionSupported = true;
    static constexpr bool bindlessAddressingDisabled = true;
    static constexpr bool blitImageAllowedForDepthFormat = true;
    static constexpr bool block2DLoadSupported = true;
    static constexpr bool block2DStoreSupported = true;
    static constexpr bool bufferPoolAllocatorSupported = true;
    static constexpr bool cacheFlushPriorToImageReadRequired = true;
    static constexpr bool deviceConfigStringTileCountIncluded = true;
    static constexpr bool dotProductAccumulateSystolicSupported = true;
    static constexpr bool globalBindlessAllocatorEnabled = true;
    static constexpr bool grfLimitedPreferredSlmSizeEnabled = true;
    static constexpr bool leoSupported = true;
    static constexpr bool newCoherencyModelSupported = true;
    static constexpr bool newResidencyModelSupported = true;
    static constexpr bool postImageWriteFlushRequired = true;
    static constexpr bool programmaticDependentLaunchSupported = true;
    static constexpr bool rcsExposureDisabled = true;
    static constexpr bool scratchSpaceBasePointerInGrf = true;
};

struct CapsCri : CapsXe3pCore {
    static constexpr uint32_t forcedDeviceMemoryExtType = DeviceMemoryTypeConstants::lpddr5x;
    static constexpr uint64_t forcedSharedSystemPatIndex = 0u;

    static constexpr uint32_t numCacheRegions = toUnderlying(CacheRegion::count);

    static constexpr bool bcsSplitAggregatedModeEnabled = true;
    static constexpr bool bcsVirtualEngineForAllCopyEnginesSupported = true;
    static constexpr bool deviceConfigStringXeCuSegmentIncluded = true;
    static constexpr bool goSyncWithWalkerPostSyncRequired = true;
    static constexpr bool readOnlyAllocationsSupported = true;
};
struct CapsNvlP : CapsXe3pCore {
    static constexpr uint64_t forcedSharedSystemPatIndex = 19u;
    static constexpr uint64_t forcedSystemMemoryPatIndex = 19u;

    static constexpr uint32_t maxNumSamplers = 16u;
    static constexpr uint32_t rtasFormat = 3u;

    static constexpr bool ftrXe2Compression = true;
    static constexpr bool preImageReadFlushRequired = true;
    static constexpr bool rayTracingSupported = true;
};
struct CapsNvlPA0 : CapsNvlP {
    static constexpr bool appTransientCoherentPatRequired = true;
};
struct CapsNvlPB0 : CapsNvlP {
    static constexpr uint64_t forcedSharedSystemPatIndex = 2u;

    static constexpr bool availableSemaphore64 = true;
    static constexpr bool sharedSystemPatIndexUsedForUserptr = true;
};

constexpr std::optional<Caps> resolveCapsCri(HardwareIpVersion ipVersion) {
    switch (ipVersion.value) {
    case AOT::CRI_A0:
        return materializeCaps<CapsCri>();
    default:
        return std::nullopt;
    }
}

constexpr std::optional<Caps> resolveCapsNvlP(HardwareIpVersion ipVersion) {
    switch (ipVersion.value) {
    case AOT::NVL_P_A0:
        return materializeCaps<CapsNvlPA0>();
    case AOT::NVL_P_B0:
        return materializeCaps<CapsNvlPB0>();
    default:
        return std::nullopt;
    }
}

} // namespace NEO
