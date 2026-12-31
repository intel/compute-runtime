/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/gfx_core_helper.h"
#include "shared/source/memory_manager/memory_operations_handler.h"
#include "shared/source/memory_manager/residency_container.h"

#include <functional>
#include <memory>
#include <mutex>

namespace NEO {
class Drm;
class DrmAllocation;
class OsContext;
class DrmMemoryOperationsHandler : public MemoryOperationsHandler {
  public:
    DrmMemoryOperationsHandler(const RootDeviceEnvironment &rootDeviceEnvironment, uint32_t rootDeviceIndex) : rootDeviceIndex(rootDeviceIndex), rootDeviceEnvironment(rootDeviceEnvironment) {};
    ~DrmMemoryOperationsHandler() override = default;

    virtual MemoryOperationsStatus mergeWithResidencyContainer(OsContext *osContext, ResidencyContainer &residencyContainer) = 0;
    virtual std::unique_lock<std::mutex> lockHandlerIfUsed() = 0;

    virtual MemoryOperationsStatus evictUnusedAllocations(bool waitForCompletion, bool isLockNeeded) = 0;

    static std::unique_ptr<DrmMemoryOperationsHandler> create(Drm &drm, uint32_t rootDeviceIndex, bool withAubDump);

    uint32_t getRootDeviceIndex() const {
        return this->rootDeviceIndex;
    }
    void setRootDeviceIndex(uint32_t index) {
        this->rootDeviceIndex = index;
    }

    virtual bool obtainAndResetNewResourcesSinceLastRingSubmit() { return false; }
    virtual void appendMissingResidency(ResidencyContainer &residencyContainer) const {}

    virtual MemoryOperationsStatus changeBindingAttributes(DrmAllocation &drmAllocation, const std::function<bool()> &isAllocationInUse, const std::function<void()> &applyChange, const std::function<void()> &revertChange) {
        applyChange();
        return MemoryOperationsStatus::success;
    }

  protected:
    virtual int evictImpl(OsContext *osContext, GraphicsAllocation &gfxAllocation, DeviceBitfield deviceBitfield) = 0;
    MemoryOperationsStatus evictUnusedAllocationsImpl(std::vector<GraphicsAllocation *> &allocationsForEviction, bool waitForCompletion, bool evictApplicationDataOnly);
    bool isEvictableUnderMemoryPressure(const GraphicsAllocation &allocation) const;

    std::mutex mutex;
    uint32_t rootDeviceIndex = 0;
    const RootDeviceEnvironment &rootDeviceEnvironment;
};
} // namespace NEO
