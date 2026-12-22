/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/command_stream/thread_arbitration_policy.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/helpers/hw_ip_version.h"
#include "shared/source/kernel/kernel_properties.h"
#include "shared/source/release_helpers/caps/materialize_caps.h"

#include "platforms.h"

#include <optional>

namespace NEO {

struct CapsXe2HpgCore {
    static constexpr uint32_t cacheLineSize = 256u;
    static constexpr uint32_t commandBuffersPreallocatedPerCommandQueue = 2u;
    static constexpr int32_t defaultThreadArbitrationPolicy = ThreadArbitrationPolicy::RoundRobinAfterDependency;
    static constexpr uint32_t kernelFp16AtomicCapabilities = FpAtomicExtFlags::minMaxAtomicCaps | FpAtomicExtFlags::loadStoreAtomicCaps;
    static constexpr uint32_t maxNumSamplers = 16u;
    static constexpr uint32_t minimalSimdSize = 16u;
    static constexpr uint32_t planarYuvMaxHeight = 16128u;
    static constexpr uint32_t preferredSlmThreadGroupHeadroom = 1u;
    static constexpr uint32_t rtasFormat = 1u;
    static constexpr uint32_t shareMemoryWithoutNTHandle = 1u;
    static constexpr uint32_t systolicDotProductInputTypes = DotProductInputTypeFlags::int8Pack4 | DotProductInputTypeFlags::int4Pack8 | DotProductInputTypeFlags::int2Pack8 | DotProductInputTypeFlags::fp16Pack2 | DotProductInputTypeFlags::bf16Pack2;
    static constexpr uint32_t systolicDotProductOutputTypes = DotProductOutputTypeFlags::int32 | DotProductOutputTypeFlags::fp32 | DotProductOutputTypeFlags::fp16 | DotProductOutputTypeFlags::bf16;
    static constexpr uint32_t systolicDotProductSimdLaneCount = 16u;

    static constexpr size_t max3dImageWidthOrHeight = 16384u;
    static constexpr size_t svmCpuAlignment = MemoryConstants::pageSize64k;

    static constexpr bool auxSurfaceModeOverrideRequired = true;
    static constexpr bool bFloat16ConversionSupported = true;
    static constexpr bool blitImageAllowedForDepthFormat = true;
    static constexpr bool block2DLoadSupported = true;
    static constexpr bool block2DStoreSupported = true;
    static constexpr bool bufferPoolAllocatorSupported = true;
    static constexpr bool cacheFlushPriorToImageReadRequired = true;
    static constexpr bool deviceConfigStringTileCountIncluded = true;
    static constexpr bool dotProductAccumulateSystolicSupported = true;
    static constexpr bool globalBindlessAllocatorEnabled = true;
    static constexpr bool grfLimitedPreferredSlmSizeEnabled = true;
    static constexpr bool latePreemptionStartSupported = true;
    static constexpr bool newCoherencyModelSupported = true;
    static constexpr bool newResidencyModelSupported = true;
    static constexpr bool numRtStacksPerDssFixedValue = true;
    static constexpr bool preImageReadFlushRequired = true;
    static constexpr bool programmaticDependentLaunchSupported = true;
    static constexpr bool rayTracingSupported = true;
    static constexpr bool rcsExposureDisabled = true;
    static constexpr bool scratchSpaceBasePointerInGrf = true;
};

struct CapsBmg : CapsXe2HpgCore {
    static constexpr uint64_t forcedSharedSystemPatIndex = 0u;

    static constexpr uint32_t defaultMidthreadPreemptionDelayTimer = 3u; // MTP_TIMER_VAL_150 - give threads about to exit 150 us to retire instead of saving their state
    static constexpr bool ftrXe2Compression = true;
    static constexpr bool programAdditionalStallPriorToBarrierWithTimestamp = true;
    static constexpr bool queryPeerAccess = true;
    static constexpr bool readOnlyAllocationsSupported = true;
    static constexpr bool singleDispatchRequiredForMultiCCS = true;
};
struct CapsBmgG21 : CapsBmg {};
struct CapsBmgG31 : CapsBmg {};

struct CapsLnl : CapsXe2HpgCore {
    static constexpr uint64_t forcedSharedSystemPatIndex = 1u;

    static constexpr bool misalignedUserPtr2WayCoherent = true;
    static constexpr bool sharedUsmAllocationReuseSupported = true;
};

constexpr std::optional<Caps> resolveCapsBmgG21(HardwareIpVersion ipVersion) {
    switch (ipVersion.value) {
    case AOT::BMG_G21_A0:
    case AOT::BMG_G21_A1_RESERVED:
    case AOT::BMG_G21_B0_RESERVED:
        return materializeCaps<CapsBmgG21>();
    default:
        return std::nullopt;
    }
}

constexpr std::optional<Caps> resolveCapsBmgG31(HardwareIpVersion ipVersion) {
    switch (ipVersion.value) {
    case AOT::BMG_G31_A0:
        return materializeCaps<CapsBmgG31>();
    default:
        return std::nullopt;
    }
}

constexpr std::optional<Caps> resolveCapsLnl(HardwareIpVersion ipVersion) {
    switch (ipVersion.value) {
    case AOT::LNL_A0:
    case AOT::LNL_A1:
    case AOT::LNL_B0:
        return materializeCaps<CapsLnl>();
    default:
        return std::nullopt;
    }
}

} // namespace NEO
