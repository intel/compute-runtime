/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/memory_manager/host_ptr_manager.h"

namespace NEO {
class MockHostPtrManager : public HostPtrManager {
  public:
    using HostPtrManager::allocationsMutex;
    using HostPtrManager::checkAllocationsForOverlapping;
    using HostPtrManager::getAllocationRequirements;
    using HostPtrManager::getFragmentAndCheckForOverlaps;
    using HostPtrManager::hasFragmentOverlappingAndBiggerThanStored;
    using HostPtrManager::populateAlreadyAllocatedFragments;
    size_t getFragmentCount() { return partialAllocations.size(); }
};
} // namespace NEO
