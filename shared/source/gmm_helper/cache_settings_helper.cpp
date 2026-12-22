/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/cache_settings_helper.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/gmm_helper/gmm_resource_usage_type.h"
#include "shared/source/helpers/cache_policy.h"
#include "shared/source/helpers/debug_helpers.h"
#include "shared/source/helpers/hw_info.h"
#include "shared/source/memory_manager/allocation_type.h"
#include "shared/source/os_interface/product_helper.h"

namespace NEO {

namespace {
bool is2WayCoherentPatDisabled(const HardwareInfo &hwInfo) {
    return debugManager.flags.Disable2WayCoherencyOverride.get() || CacheSettingsHelper::isAppTransientCoherentPatRequired(hwInfo);
}
} // namespace

GmmResourceUsageType CacheSettingsHelper::getGmmUsageType(AllocationType allocationType, bool forceUncached, const ProductHelper &productHelper, const HardwareInfo &hwInfo) {
    if (debugManager.flags.ForceUncachedGmmUsageType.get()) {
        UNRECOVERABLE_IF(allocationType == AllocationType::unknown);
        if ((1llu << (static_cast<int64_t>(allocationType) - 1)) & debugManager.flags.ForceUncachedGmmUsageType.get()) {
            forceUncached = true;
        }
    }

    if (forceUncached || debugManager.flags.ForceAllResourcesUncached.get()) {
        return getDefaultUsageTypeWithCachingDisabled(allocationType, hwInfo);
    } else {
        return getDefaultUsageTypeWithCachingEnabled(allocationType, productHelper, hwInfo);
    }
}

// The CPU accesses these allocations directly (ISA through a persistent mmap, a lockable buffer through
// a lock), so unlike the generic usage types this one has to guarantee a cacheable resource on a coherent PAT index.
GmmResourceUsageType CacheSettingsHelper::getGmmUsageTypeForCpuMappedKmdAllocation(AllocationType allocationType, bool forceUncached, const ProductHelper &productHelper, const HardwareInfo &hwInfo) {
    DEBUG_BREAK_IF(allocationType != AllocationType::kernelIsa && allocationType != AllocationType::kernelIsaInternal && allocationType != AllocationType::buffer);

    const auto usageType = getGmmUsageType(allocationType, forceUncached, productHelper, hwInfo);
    if (isUncachedType(usageType)) {
        return usageType;
    }
    return GmmResourceUsageType::oclSystemMemoryBuffer;
}

bool CacheSettingsHelper::isUncachedType(GmmResourceUsageType gmmResourceUsageType) {
    return ((gmmResourceUsageType == GmmResourceUsageType::oclBufferCsrUc) ||
            (gmmResourceUsageType == GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned) ||
            (gmmResourceUsageType == GmmResourceUsageType::oclBufferCachelineMisaligned) ||
            (gmmResourceUsageType == GmmResourceUsageType::surfaceUncached));
}

bool CacheSettingsHelper::isCpuCachingOfDeviceBuffersAllowed(const RootDeviceEnvironment &rootDeviceEnvironment) {
    const auto &hwInfo = *rootDeviceEnvironment.getHardwareInfo();
    return (!hwInfo.caps.newCoherencyModelSupported || !hwInfo.capabilityTable.isIntegratedDevice);
}

bool CacheSettingsHelper::preferNoCpuAccess(GmmResourceUsageType gmmResourceUsageType, const RootDeviceEnvironment &rootDeviceEnvironment) {
    if (debugManager.flags.EnableCpuCacheForResources.get()) {
        return false;
    }
    if (rootDeviceEnvironment.isWddmOnLinux() && debugManager.flags.WddmOnLinuxForceNoCpuAccessCachingFlagCleared.get()) {
        return false;
    }
    if (isCpuCachingOfDeviceBuffersAllowed(rootDeviceEnvironment)) {
        return false;
    }
    return (gmmResourceUsageType != GmmResourceUsageType::oclSystemMemoryBuffer);
}

GmmResourceUsageType CacheSettingsHelper::getDefaultUsageTypeWithCachingEnabled(AllocationType allocationType, const ProductHelper &productHelper, const HardwareInfo &hwInfo) {
    if (debugManager.flags.ForceGmmSystemMemoryBufferForAllocations.get()) {
        UNRECOVERABLE_IF(allocationType == AllocationType::unknown);
        if ((1llu << (static_cast<int64_t>(allocationType))) & debugManager.flags.ForceGmmSystemMemoryBufferForAllocations.get()) {
            return GmmResourceUsageType::oclSystemMemoryBuffer;
        }
    }

    if (hwInfo.capabilityTable.isIntegratedDevice) {
        if (productHelper.isResourceUncachedForCS(allocationType) || AllocationType::tagBuffer == allocationType || AllocationType::hostFunction == allocationType) {
            return GmmResourceUsageType::oclBufferCsrUc;
        } else if (AllocationType::semaphoreBuffer == allocationType) {
            return GmmResourceUsageType::oclSystemMemoryBuffer;
        }
    }

    switch (allocationType) {
    case AllocationType::image:
        return GmmResourceUsageType::oclImage;
    case AllocationType::internalHeap:
    case AllocationType::linearStream:
        if (debugManager.flags.DisableCachingForHeaps.get()) {
            return getDefaultUsageTypeWithCachingDisabled(allocationType, hwInfo);
        }
        return GmmResourceUsageType::oclStateHeapBuffer;
    case AllocationType::constantSurface:
        if (debugManager.flags.ForceL1Caching.get() == 0) {
            return getDefaultUsageTypeWithCachingDisabled(allocationType, hwInfo);
        }
        return GmmResourceUsageType::oclBufferConst;
    case AllocationType::buffer:
    case AllocationType::sharedBuffer:
    case AllocationType::svmGpu:
    case AllocationType::unifiedSharedMemory:
        if (debugManager.flags.DisableCachingForStatefulBufferAccess.get()) {
            return getDefaultUsageTypeWithCachingDisabled(allocationType, hwInfo);
        }
        return GmmResourceUsageType::oclBuffer;
    case AllocationType::bufferHostMemory:
    case AllocationType::externalHostPtr:
    case AllocationType::fillPattern:
    case AllocationType::internalHostMemory:
    case AllocationType::mapAllocation:
    case AllocationType::svmCpu:
    case AllocationType::svmZeroCopy:
    case AllocationType::tagBuffer:
    case AllocationType::printfSurface:
    case AllocationType::hostFunction:
        if (debugManager.flags.DisableCachingForStatefulBufferAccess.get()) {
            return getDefaultUsageTypeWithCachingDisabled(allocationType, hwInfo);
        }
        return GmmResourceUsageType::oclSystemMemoryBuffer;
    case AllocationType::gpuTimestampDeviceBuffer:
    case AllocationType::timestampPacketTagBuffer:
        if (productHelper.isNonCoherentTimestampsModeEnabled()) {
            return GmmResourceUsageType::oclBuffer;
        }
        return getDefaultUsageTypeWithCachingDisabled(allocationType, hwInfo);
    default:
        return GmmResourceUsageType::oclBuffer;
    }
}

GmmResourceUsageType CacheSettingsHelper::getDefaultUsageTypeWithCachingDisabled(AllocationType allocationType, const HardwareInfo &hwInfo) {
    switch (allocationType) {
    case AllocationType::preemption:
        return GmmResourceUsageType::oclBufferCsrUc;
    case AllocationType::internalHeap:
    case AllocationType::linearStream:
        return GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned;
    default:
        return hwInfo.caps.newCoherencyModelSupported ? GmmResourceUsageType::oclBufferCsrUc : GmmResourceUsageType::oclBufferCachelineMisaligned;
    }
}

// A GPU-written cacheline shared with CPU-owned data needs 2-way coherency, or must bypass GPU caches
// when only the app-transient coherent PAT is available.
GmmResourceUsageType CacheSettingsHelper::getGmmUsageTypeForUserPtr(bool isCacheFlushRequired, const void *userPtr, size_t size, const HardwareInfo &hwInfo) {
    if (isCacheFlushRequired && !isL3Capable(userPtr, size)) {
        return getGmmUsageTypeForCachelineMisalignedUserPtr(hwInfo);
    }
    return GmmResourceUsageType::oclSystemMemoryBuffer;
}

GmmResourceUsageType CacheSettingsHelper::getGmmUsageTypeForCachelineMisalignedUserPtr(const HardwareInfo &hwInfo) {
    if (debugManager.flags.Disable2WayCoherencyOverride.get()) {
        return GmmResourceUsageType::oclSystemMemoryBuffer;
    }
    if (isAppTransientCoherentPatRequired(hwInfo)) {
        return GmmResourceUsageType::oclSystemMemoryBufferCachelineMisaligned;
    }
    if (hwInfo.caps.misalignedUserPtr2WayCoherent) {
        return GmmResourceUsageType::hwContext;
    }
    return GmmResourceUsageType::oclSystemMemoryBuffer;
}

bool CacheSettingsHelper::isAppTransientCoherentPatRequired(const HardwareInfo &hwInfo) {
    if (debugManager.flags.EnableOverrideToPat19ForSystemMemory.get() != -1) {
        return debugManager.flags.EnableOverrideToPat19ForSystemMemory.get() == 1;
    }
    return hwInfo.caps.appTransientCoherentPatRequired;
}

GmmResourceUsageType CacheSettingsHelper::getGmmUsageTypeForImage() {
    return GmmResourceUsageType::oclImage;
}

GmmResourceUsageType CacheSettingsHelper::getGmmUsageTypeForSharedSystemMemory(const HardwareInfo &hwInfo) {
    if (is2WayCoherentPatDisabled(hwInfo)) {
        return GmmResourceUsageType::oclSystemMemoryBuffer;
    }
    return GmmResourceUsageType::fineGrainedCoherent;
}

GmmResourceUsageType CacheSettingsHelper::getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType preferredUsageType, const ProductHelper &productHelper, const HardwareInfo &hwInfo) {

    if (!productHelper.isL3FlushAfterPostSyncSupported()) {
        return preferredUsageType;
    }

    if (is2WayCoherentPatDisabled(hwInfo)) {
        return GmmResourceUsageType::oclSystemMemoryBuffer;
    }

    // Promote to a 2-way coherent PAT if not App-transient coherent
    switch (preferredUsageType) {
    case GmmResourceUsageType::oclSystemMemoryBuffer:
    case GmmResourceUsageType::hwContext:
    case GmmResourceUsageType::fineGrainedCoherent:
        return preferredUsageType;
    default:
        return GmmResourceUsageType::fineGrainedCoherent;
    }
}

} // namespace NEO
