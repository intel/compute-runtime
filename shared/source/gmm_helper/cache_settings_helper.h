/*
 * Copyright (C) 2022-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace CacheSettings {
inline constexpr uint32_t unknownMocs = -1;
} // namespace CacheSettings

namespace NEO {

enum class AllocationType;
enum class GmmResourceUsageType : uint32_t;
struct HardwareInfo;
class ProductHelper;
struct RootDeviceEnvironment;

struct CacheSettingsHelper {
    static GmmResourceUsageType getGmmUsageType(AllocationType allocationType, bool forceUncached, const ProductHelper &productHelper, const HardwareInfo &hwInfo);
    static GmmResourceUsageType getGmmUsageTypeForImage();
    static GmmResourceUsageType getGmmUsageTypeForCpuMappedKmdAllocation(AllocationType allocationType, bool forceUncached, const ProductHelper &productHelper, const HardwareInfo &hwInfo);
    static GmmResourceUsageType getGmmUsageTypeForUserPtr(bool isCacheFlushRequired, const void *userPtr, size_t size, const HardwareInfo &hwInfo);
    static GmmResourceUsageType getGmmUsageTypeForCachelineMisalignedUserPtr(const HardwareInfo &hwInfo);
    static GmmResourceUsageType getGmmUsageTypeForCoherentSystemMemory(GmmResourceUsageType preferredUsageType, const ProductHelper &productHelper, const HardwareInfo &hwInfo);
    static bool isAppTransientCoherentPatRequired(const HardwareInfo &hwInfo);
    static GmmResourceUsageType getGmmUsageTypeForSharedSystemMemory(const HardwareInfo &hwInfo);

    static bool isUncachedType(GmmResourceUsageType gmmResourceUsageType);

    static bool preferNoCpuAccess(GmmResourceUsageType gmmResourceUsageType, const RootDeviceEnvironment &rootDeviceEnvironment);

  protected:
    static GmmResourceUsageType getDefaultUsageTypeWithCachingEnabled(AllocationType allocationType, const ProductHelper &productHelper, const HardwareInfo &hwInfo);
    static GmmResourceUsageType getDefaultUsageTypeWithCachingDisabled(AllocationType allocationType, const HardwareInfo &hwInfo);
    static bool isCpuCachingOfDeviceBuffersAllowed(const RootDeviceEnvironment &rootDeviceEnvironment);
};
} // namespace NEO
