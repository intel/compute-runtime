/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/non_copyable_or_moveable.h"
#include "shared/source/memory_manager/allocation_usage.h"
#include "shared/source/memory_manager/graphics_allocation.h"

#include <memory>
#include <mutex>
#include <vector>

namespace NEO {
class CommandStreamReceiver;
class Device;

class AllocationsList : NEO::NonCopyableAndNonMovableClass {
  public:
    enum class ReuseOrder : uint8_t {
        oldestFirst,
        newestFirst
    };

    AllocationsList() = default;
    AllocationsList(AllocationUsage allocationUsage);
    AllocationsList(ReuseOrder reuseOrder);

    void pushTailOne(GraphicsAllocation &allocation);
    void spliceFrom(AllocationsList &otherList);
    bool peekIsEmpty();
    bool peekHasNothingToClean();

    template <typename ShouldFreeFuncT, typename FreeFuncT>
    void freeOrKeepAllocations(const ShouldFreeFuncT &shouldFreeAllocation, const FreeFuncT &freeAllocation);

    std::unique_ptr<GraphicsAllocation> detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType);
    std::unique_ptr<GraphicsAllocation> detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound);
    std::unique_ptr<GraphicsAllocation> detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType);
    std::unique_ptr<GraphicsAllocation> detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound);
    std::unique_ptr<GraphicsAllocation> detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound, bool writableRequired);
    std::unique_ptr<GraphicsAllocation> detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, Device &device);
    void freeAllGraphicsAllocations(Device *neoDevice);

  protected:
    using AllocationsContainer = std::vector<std::unique_ptr<GraphicsAllocation>>;

    AllocationsContainer detachAll();
    AllocationsContainer detachAllLocked();
    AllocationsContainer detachAllForCleanup();
    void appendAll(AllocationsContainer &&otherAllocations);
    void finishCleanup(AllocationsContainer &&allocationsLeft);

    template <typename FindMatchingFuncT>
    std::unique_ptr<GraphicsAllocation> detachFirstMatching(const FindMatchingFuncT &findMatching);

    AllocationsContainer allocations;
    size_t oldestAllocationIndex = 0;
    uint32_t cleanupsInProgress = 0;
    std::mutex allocationsMutex;
    const AllocationUsage allocationUsage{REUSABLE_ALLOCATION};
    const ReuseOrder reuseOrder{ReuseOrder::oldestFirst};
};

template <typename ShouldFreeFuncT, typename FreeFuncT>
void AllocationsList::freeOrKeepAllocations(const ShouldFreeFuncT &shouldFreeAllocation, const FreeFuncT &freeAllocation) {
    auto detachedAllocations = this->detachAllForCleanup();

    AllocationsContainer allocationsLeft;
    for (auto &allocation : detachedAllocations) {
        if (shouldFreeAllocation(*allocation)) {
            freeAllocation(allocation.release());
        } else {
            allocationsLeft.push_back(std::move(allocation));
        }
    }

    this->finishCleanup(std::move(allocationsLeft));
}
} // namespace NEO
