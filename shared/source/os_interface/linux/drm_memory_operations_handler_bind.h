/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/common_types.h"
#include "shared/source/helpers/device_bitfield.h"
#include "shared/source/os_interface/linux/drm_memory_operations_handler.h"

#include <span>

namespace NEO {
class DrmAllocation;
struct RootDeviceEnvironment;
class DrmMemoryOperationsHandlerBind : public DrmMemoryOperationsHandler {
  public:
    DrmMemoryOperationsHandlerBind(const RootDeviceEnvironment &rootDeviceEnvironment, uint32_t rootDeviceIndex);
    ~DrmMemoryOperationsHandlerBind() override;

    MemoryOperationsStatus makeResidentWithinOsContext(OsContext *osContext, std::span<GraphicsAllocation *> gfxAllocations, bool evictable, const bool forcePagingFence, const bool acquireLock) override;
    MemoryOperationsStatus makeResident(Device *device, std::span<GraphicsAllocation *> gfxAllocations, bool isDummyExecNeeded, const bool forcePagingFence) override;
    MemoryOperationsStatus decompress(Device *device, GraphicsAllocation &gfxAllocation) override;
    MemoryOperationsStatus lock(Device *device, std::span<GraphicsAllocation *> gfxAllocations) override;
    MemoryOperationsStatus evict(Device *device, GraphicsAllocation &gfxAllocation) override;
    MemoryOperationsStatus releaseExplicitResidency(Device *device, GraphicsAllocation &gfxAllocation) override;
    MemoryOperationsStatus evictWithinOsContext(OsContext *osContext, GraphicsAllocation &gfxAllocation) override;
    MemoryOperationsStatus isResident(Device *device, GraphicsAllocation &gfxAllocation) override;

    MemoryOperationsStatus mergeWithResidencyContainer(OsContext *osContext, ResidencyContainer &residencyContainer) override;
    [[nodiscard]] std::unique_lock<std::mutex> lockHandlerIfUsed() override;

    MemoryOperationsStatus evictUnusedAllocations(bool waitForCompletion, bool isLockNeeded) override;

    MemoryOperationsStatus makeResidentAsync(OsContext *osContext, GraphicsAllocation *gfxAllocation) override;
    MemoryOperationsStatus waitForAsyncResidency(OsContext *osContext, GraphicsAllocation *gfxAllocation) override;
    MemoryOperationsStatus changeBindingAttributes(DrmAllocation &drmAllocation, const std::function<bool()> &isAllocationInUse, const std::function<void()> &applyChange, const std::function<void()> &revertChange) override;

    void setKeepDriverAllocationsResidentByDefault(bool keepResident);
    MemoryOperationsStatus changeVirtualMemoryAccess(DrmAllocation &drmAllocation, bool readOnly, bool accessDenied);

  protected:
    const EngineControlContainer &getEnginesForResidency(Device *device) const;
    int evictImpl(OsContext *osContext, GraphicsAllocation &gfxAllocation, DeviceBitfield deviceBitfield) override;
    MemoryOperationsStatus rebindWithChangedAttributesLocked(DrmAllocation &drmAllocation, const std::function<void()> &applyChange, const std::function<void()> &revertChange);

    bool keepDriverAllocationsResident = true;
};
} // namespace NEO
