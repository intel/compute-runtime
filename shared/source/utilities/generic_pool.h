/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "shared/source/utilities/device_buffers_pool.h"
#include "shared/source/utilities/pool_allocator_traits.h"

namespace NEO {

class SharedPoolAllocation;

template <PoolTraits Traits>
class GenericPool : public DeviceBuffersPool<GenericPool<Traits>> {
    using BaseType = DeviceBuffersPool<GenericPool<Traits>>;

  public:
    GenericPool(Device *device, size_t poolSize);

    GenericPool(GenericPool &&pool) noexcept = default;
    GenericPool &operator=(GenericPool &&) = delete;

    ~GenericPool() override = default;

    [[nodiscard]] SharedPoolAllocation *allocate(size_t size);
};

template <PoolTraits Traits>
class GenericViewPool : public DeviceBuffersPool<GenericViewPool<Traits>> {
    using BaseType = DeviceBuffersPool<GenericViewPool<Traits>>;

  public:
    GenericViewPool(Device *device, size_t poolSize);

    GenericViewPool(GenericViewPool &&pool) noexcept = default;
    GenericViewPool &operator=(GenericViewPool &&) = delete;

    ~GenericViewPool() override = default;

    [[nodiscard]] GraphicsAllocation *allocate(size_t size);
};

} // namespace NEO
