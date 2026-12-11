/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/os_interface/product_helper_hw.h"
#include "shared/test/common/test_macros/mock_method_macros.h"

namespace NEO {

enum class LocalMemAllocationMode : uint32_t;

struct MockProductHelper : ProductHelperHw<IGFX_UNKNOWN> {
    using BaseClass = ProductHelperHw<IGFX_UNKNOWN>;
    using ProductHelper::setupPreemptionSurfaceSize;
    MockProductHelper() = default;

    ADDMETHOD_CONST(getCpuCopyThresholdForNonStagedHostPtr, size_t, true, 0u, (TransferType transferType), (transferType));

    ADDMETHOD_CONST_NOBASE(setupHardwareInfo, bool, true, (HardwareInfo & hwInfo, const DeviceCapsReader &capsReader));
    ADDMETHOD_CONST_NOBASE(is48bResourceNeededForRayTracing, bool, true, ());
    ADDMETHOD_CONST_NOBASE(overrideAllocationCpuCacheable, bool, false, (const AllocationData &allocationData));
    ADDMETHOD_NOBASE(configureHwInfoWddm, int, 0, (const HardwareInfo *inHwInfo, HardwareInfo *outHwInfo, const RootDeviceEnvironment &rootDeviceEnvironment));
    ADDMETHOD_CONST_NOBASE(isBlitCopyRequiredForLocalMemory, bool, true, (const RootDeviceEnvironment &rootDeviceEnvironment, const GraphicsAllocation &allocation));
    ADDMETHOD_CONST_NOBASE(isPageTableManagerSupported, bool, false, (const HardwareInfo &hwInfo));
    ADDMETHOD_CONST_NOBASE(isDeviceUsmAllocationReuseSupported, bool, false, ());
    ADDMETHOD_CONST_NOBASE(isHostUsmAllocationReuseSupported, bool, false, ());
    ADDMETHOD_CONST_NOBASE(isHostUsmPoolAllocatorSupported, bool, false, ());
    ADDMETHOD_CONST(isDedicatedHighPriorityCopyEngineSupported, bool, true, true, (), ());
    ADDMETHOD_CONST_NOBASE(isDeviceUsmPoolAllocatorSupported, bool, false, ());
    ADDMETHOD_CONST_NOBASE(isMultiDeviceUsmPoolAllocatorSupported, bool, true, ());
    ADDMETHOD_CONST_NOBASE(is2MBLocalMemAlignmentEnabled, bool, false, ());
    ADDMETHOD_CONST_NOBASE(isDisableScratchPagesRequiredForDebugger, bool, true, ());
    ADDMETHOD_CONST_NOBASE(isEuDebugPageFaultSupported, bool, false, ());
    ADDMETHOD_CONST_NOBASE(getStorageInfoLocalOnlyFlag, bool, false, (LocalMemAllocationMode, bool));
    ADDMETHOD_CONST_NOBASE(isInterruptSupported, bool, false, (const RootDeviceEnvironment &rootDeviceEnvironment));
    ADDMETHOD_CONST_NOBASE(isDeviceCapsReaderSupported, bool, false, ());
    ADDMETHOD_CONST_NOBASE(initializeInternalEngineImmediately, bool, true, ());
    ADDMETHOD_CONST_NOBASE(sipUsesSubslicePools, bool, false, ());
    ADDMETHOD_CONST_NOBASE(isFlushBetweenBlitsRequired, bool, true, ());
    ADDMETHOD_CONST_NOBASE(isDualStreamCopyOffloadForRegularCmdListSupported, bool, false, ());
    ADDMETHOD_CONST_NOBASE(isStagingFor2MBAlignedHostPtrAllowed, bool, true, ());
    ADDMETHOD_CONST_NOBASE(isL3FlushAfterPostSyncSupported, bool, false, ());
    ADDMETHOD_CONST_NOBASE(useAdditionalBlitProperties, bool, false, (const BlitProperties &blitProperties));
    ADDMETHOD_CONST_NOBASE(deferMOCSToPatIndex, bool, false, (bool isWddmOnLinux));
    ADDMETHOD_CONST_NOBASE(useSharedSystemUsm, bool, false, ());
};
} // namespace NEO
