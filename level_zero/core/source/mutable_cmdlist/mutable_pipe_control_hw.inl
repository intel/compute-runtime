/*
 * Copyright (C) 2025-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/ptr_math.h"

#include "level_zero/core/source/mutable_cmdlist/mutable_pipe_control_hw.h"

namespace L0::MCL {

template <typename GfxFamily>
void MutablePipeControlHw<GfxFamily>::setPostSyncAddress(GpuAddress postSyncAddress) {
    using Address = typename PipeControl::ADDRESS;
    constexpr uint32_t addressLowIndex = 2;
    constexpr uint32_t addressHighIndex = 3;

    postSyncAddress = (postSyncAddress >> Address::ADDRESS_BIT_SHIFT << Address::ADDRESS_BIT_SHIFT);

    auto pipeControlCmd = reinterpret_cast<PipeControl *>(pipeControl);
    pipeControlCmd->getRawData(addressLowIndex) = getLowPart(postSyncAddress);
    pipeControlCmd->getRawData(addressHighIndex) = getHighPart(postSyncAddress);
}

} // namespace L0::MCL
