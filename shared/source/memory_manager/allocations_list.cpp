/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/memory_manager/allocations_list.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/command_stream/task_count_helper.h"
#include "shared/source/device/device.h"
#include "shared/source/helpers/aligned_memory.h"
#include "shared/source/memory_manager/engine_completion_snapshot.h"
#include "shared/source/memory_manager/memory_manager.h"
#include "shared/source/os_interface/os_context.h"

#include <algorithm>
#include <iterator>

namespace {
struct ReusableAllocationRequirements {
    ReusableAllocationRequirements() = delete;
    ReusableAllocationRequirements(NEO::CommandStreamReceiver *csr, const void *requiredPtr, size_t requiredMinimalSize, NEO::AllocationType allocationType, bool forceSystemMemoryFlag, bool *nonUsmHostPtrPartialOverlapFound, bool writableRequired)
        : csr(csr), requiredPtr(requiredPtr), requiredMinimalSize(requiredMinimalSize), allocationType(allocationType), forceSystemMemoryFlag(forceSystemMemoryFlag), nonUsmHostPtrPartialOverlapFound(nonUsmHostPtrPartialOverlapFound), writableRequired(writableRequired) {

        if (csr) {
            csrTagAddress = csr->getTagAddress();
            csrUcTagAddress = csr->getUcTagAddress();
            contextId = csr->getOsContext().getContextId();
            rootDeviceIndex = csr->getRootDeviceIndex();
            deviceBitfield = csr->getOsContext().getDeviceBitfield();
            tagOffset = csr->getImmWritePostSyncWriteOffset();
        }
    }

    NEO::CommandStreamReceiver *csr = nullptr;
    NEO::Device *device = nullptr;
    const void *requiredPtr = nullptr;
    size_t requiredMinimalSize = 0;
    volatile TagAddressType *csrTagAddress = nullptr;
    volatile TagAddressType *csrUcTagAddress = nullptr;
    NEO::AllocationType allocationType = NEO::AllocationType::unknown;
    NEO::DeviceBitfield deviceBitfield = 1;
    uint32_t contextId = std::numeric_limits<uint32_t>::max();
    uint32_t rootDeviceIndex = 0;
    uint32_t tagOffset = 0;
    bool forceSystemMemoryFlag = false;
    bool *nonUsmHostPtrPartialOverlapFound = nullptr;
    bool writableRequired = false;
};

bool checkTagAddressReady(ReusableAllocationRequirements *requirements, NEO::GraphicsAllocation *gfxAllocation, volatile TagAddressType *tagAddress) {
    return NEO::TaskCountHelper::isReady(tagAddress, gfxAllocation->getTaskCount(requirements->contextId),
                                         requirements->deviceBitfield.count(), requirements->tagOffset);
}

bool checkTagAddressReady(ReusableAllocationRequirements *requirements, NEO::GraphicsAllocation *gfxAllocation) {
    if (gfxAllocation->isUsedByOsContext(requirements->contextId) == false) {
        return true;
    }
    if (requirements->allocationType == NEO::AllocationType::commandBuffer) {
        if (checkTagAddressReady(requirements, gfxAllocation, requirements->csrUcTagAddress)) {
            return true;
        }
    }
    return checkTagAddressReady(requirements, gfxAllocation, requirements->csrTagAddress);
}

void detectPartialOverlap(NEO::GraphicsAllocation *curr, const ReusableAllocationRequirements *req, NEO::AllocationUsage allocationUsage) {
    const bool detectPartialOverlap = (req->nonUsmHostPtrPartialOverlapFound != nullptr && curr->getAllocationType() == NEO::AllocationType::externalHostPtr && allocationUsage == NEO::TEMPORARY_ALLOCATION);
    if (detectPartialOverlap) {
        const auto importedStartPtr = curr->getUnderlyingBuffer();
        const auto pageAlignedSize = alignSizeWholePage(importedStartPtr, curr->getUnderlyingBufferSize()) - static_cast<size_t>(curr->getAllocationOffset());
        const auto importedEndPtr = ptrOffset(importedStartPtr, pageAlignedSize);
        const auto requiredStartPtr = req->requiredPtr;
        const auto requiredEndPtr = ptrOffset(requiredStartPtr, req->requiredMinimalSize);
        if (importedStartPtr <= requiredEndPtr && importedEndPtr >= requiredStartPtr) {
            *req->nonUsmHostPtrPartialOverlapFound = true;
        }
    }
}

template <typename IteratorT>
IteratorT findMatchingAllocation(IteratorT first, IteratorT last, NEO::AllocationUsage allocationUsage, ReusableAllocationRequirements *req) {
    for (auto it = first; it != last; ++it) {
        auto *curr = it->get();
        const bool typeMatch = (req->allocationType == curr->getAllocationType());
        const bool sizeMatch = (curr->getUnderlyingBufferSize() >= req->requiredMinimalSize);
        const bool memMatch = (curr->storageInfo.systemMemoryForced == req->forceSystemMemoryFlag);
        if (typeMatch && memMatch && req->writableRequired && curr->isReadOnlyGpuResource()) {
            detectPartialOverlap(curr, req, allocationUsage);
            continue;
        }

        if (typeMatch && memMatch) {
            if (sizeMatch) {
                const bool checkCommandBufferCompletion = req->device && req->allocationType == NEO::AllocationType::commandBuffer;
                if (!checkCommandBufferCompletion && req->csrTagAddress == nullptr) {
                    return it;
                }

                const bool ptrMatch = (req->requiredPtr == nullptr || req->requiredPtr == curr->getUnderlyingBuffer());
                const bool tileMatch = (req->deviceBitfield == curr->storageInfo.subDeviceBitfield) || (curr->storageInfo.subDeviceBitfield == 0);
                const bool placementMatch = (req->rootDeviceIndex == curr->getRootDeviceIndex()) && tileMatch;
                if (!ptrMatch || !placementMatch) {
                    continue;
                }

                if (checkCommandBufferCompletion) {
                    if (NEO::isCommandBufferReady(*curr, req->csr, *req->device->getMemoryManager())) {
                        return it;
                    }
                    continue;
                }

                const bool usageMatch = (allocationUsage == NEO::TEMPORARY_ALLOCATION || checkTagAddressReady(req, curr));
                if (usageMatch) {
                    if (allocationUsage == NEO::TEMPORARY_ALLOCATION) {
                        // We may not have proper task count yet, so set notReady to avoid releasing in a different thread
                        curr->updateTaskCount(NEO::CompletionStamp::notReady, req->contextId);
                    }
                    return it;
                }
            } else {
                detectPartialOverlap(curr, req, allocationUsage);
            }
        }
    }
    return last;
}
} // namespace

namespace NEO {
AllocationsList::AllocationsList(AllocationUsage allocationUsage)
    : allocationUsage(allocationUsage) {}

AllocationsList::AllocationsList(ReuseOrder reuseOrder)
    : reuseOrder(reuseOrder) {}

template <typename FindMatchingFuncT>
std::unique_ptr<GraphicsAllocation> AllocationsList::detachFirstMatching(const FindMatchingFuncT &findMatching) {
    const auto oldestAllocation = this->allocations.begin() + this->oldestAllocationIndex;

    if (this->reuseOrder == ReuseOrder::newestFirst) {
        const auto pastOldestAllocation = std::make_reverse_iterator(oldestAllocation);
        const auto match = findMatching(this->allocations.rbegin(), pastOldestAllocation);
        if (match == pastOldestAllocation) {
            return nullptr;
        }
        const auto position = std::prev(match.base());
        auto allocation = std::move(*position);
        this->allocations.erase(position);
        return allocation;
    }

    const auto match = findMatching(oldestAllocation, this->allocations.end());
    if (match == this->allocations.end()) {
        return nullptr;
    }
    auto allocation = std::move(*match);
    std::move_backward(oldestAllocation, match, std::next(match));
    ++this->oldestAllocationIndex;

    const auto remainingAllocations = this->allocations.size() - this->oldestAllocationIndex;
    if (this->oldestAllocationIndex >= remainingAllocations) {
        this->allocations.erase(this->allocations.begin(), this->allocations.begin() + this->oldestAllocationIndex);
        this->oldestAllocationIndex = 0;
    }
    return allocation;
}

std::unique_ptr<GraphicsAllocation> AllocationsList::detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType) {
    return this->detachAllocation(requiredMinimalSize, requiredPtr, false, commandStreamReceiver, allocationType);
}

std::unique_ptr<GraphicsAllocation> AllocationsList::detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound) {
    return this->detachAllocation(requiredMinimalSize, requiredPtr, false, commandStreamReceiver, allocationType, nonUsmHostPtrPartialOverlapFound);
}

std::unique_ptr<GraphicsAllocation> AllocationsList::detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType) {
    return this->detachAllocation(requiredMinimalSize, requiredPtr, forceSystemMemoryFlag, commandStreamReceiver, allocationType, nullptr);
}

std::unique_ptr<GraphicsAllocation> AllocationsList::detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound) {
    return this->detachAllocation(requiredMinimalSize, requiredPtr, forceSystemMemoryFlag, commandStreamReceiver, allocationType, nonUsmHostPtrPartialOverlapFound, false);
}

std::unique_ptr<GraphicsAllocation> AllocationsList::detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, bool *nonUsmHostPtrPartialOverlapFound, bool writableRequired) {
    ReusableAllocationRequirements req(commandStreamReceiver, requiredPtr, requiredMinimalSize, allocationType, forceSystemMemoryFlag, nonUsmHostPtrPartialOverlapFound, writableRequired);

    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    return this->detachFirstMatching([&](auto first, auto last) { return findMatchingAllocation(first, last, this->allocationUsage, &req); });
}

std::unique_ptr<GraphicsAllocation> AllocationsList::detachAllocation(size_t requiredMinimalSize, const void *requiredPtr, bool forceSystemMemoryFlag, CommandStreamReceiver *commandStreamReceiver, AllocationType allocationType, Device &device) {
    ReusableAllocationRequirements req(commandStreamReceiver, requiredPtr, requiredMinimalSize, allocationType, forceSystemMemoryFlag, nullptr, false);
    req.device = &device;
    if (!commandStreamReceiver) {
        req.rootDeviceIndex = device.getRootDeviceIndex();
        req.deviceBitfield = device.getDeviceBitfield();
    }

    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    return this->detachFirstMatching([&](auto first, auto last) { return findMatchingAllocation(first, last, this->allocationUsage, &req); });
}

void AllocationsList::freeAllGraphicsAllocations(Device *neoDevice) {
    for (auto &allocation : this->detachAll()) {
        neoDevice->getMemoryManager()->freeGraphicsMemory(allocation.release());
    }
}

void AllocationsList::pushTailOne(GraphicsAllocation &allocation) {
    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    this->allocations.emplace_back(&allocation);
}

void AllocationsList::spliceFrom(AllocationsList &otherList) {
    this->appendAll(otherList.detachAll());
}

bool AllocationsList::peekIsEmpty() {
    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    return this->allocations.empty();
}

bool AllocationsList::peekHasNothingToClean() {
    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    return this->allocations.empty() && this->cleanupsInProgress == 0;
}

AllocationsList::AllocationsContainer AllocationsList::detachAll() {
    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    return this->detachAllLocked();
}

AllocationsList::AllocationsContainer AllocationsList::detachAllForCleanup() {
    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    this->cleanupsInProgress++;
    return this->detachAllLocked();
}

AllocationsList::AllocationsContainer AllocationsList::detachAllLocked() {
    AllocationsContainer detachedAllocations;
    detachedAllocations.swap(this->allocations);
    detachedAllocations.erase(detachedAllocations.begin(), detachedAllocations.begin() + this->oldestAllocationIndex);
    this->oldestAllocationIndex = 0;
    return detachedAllocations;
}

void AllocationsList::finishCleanup(AllocationsContainer &&allocationsLeft) {
    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    this->allocations.insert(this->allocations.end(), std::make_move_iterator(allocationsLeft.begin()), std::make_move_iterator(allocationsLeft.end()));
    this->cleanupsInProgress--;
}

void AllocationsList::appendAll(AllocationsContainer &&otherAllocations) {
    if (otherAllocations.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(this->allocationsMutex);
    this->allocations.insert(this->allocations.end(), std::make_move_iterator(otherAllocations.begin()), std::make_move_iterator(otherAllocations.end()));
}
} // namespace NEO
