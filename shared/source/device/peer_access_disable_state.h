/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace NEO {

class PeerAccessDisableState {
  public:
    void init(size_t numRootDevices) {
        disabled = std::vector<std::atomic<bool>>(numRootDevices);
    }

    bool isDisabled(uint32_t peerRootDeviceIndex) const {
        return disabled[peerRootDeviceIndex].load(std::memory_order_relaxed);
    }

    bool isAnyDisabled() const {
        return anyDisabled.load(std::memory_order_relaxed);
    }

    static void setPair(PeerAccessDisableState &first, uint32_t firstRootDeviceIndex,
                        PeerAccessDisableState &second, uint32_t secondRootDeviceIndex, bool value) {
        std::scoped_lock lock(first.mutex, second.mutex);
        first.setLocked(secondRootDeviceIndex, value);
        second.setLocked(firstRootDeviceIndex, value);
    }

  protected:
    void setLocked(uint32_t peerRootDeviceIndex, bool value) {
        disabled[peerRootDeviceIndex].store(value, std::memory_order_relaxed);
        bool any = false;
        for (const auto &flag : disabled) {
            any |= flag.load(std::memory_order_relaxed);
        }
        anyDisabled.store(any, std::memory_order_relaxed);
    }

    std::vector<std::atomic<bool>> disabled;
    std::mutex mutex;
    std::atomic<bool> anyDisabled = false;
};

} // namespace NEO
