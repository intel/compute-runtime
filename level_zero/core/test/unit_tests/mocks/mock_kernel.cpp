/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/test/unit_tests/mocks/mock_kernel.h"

#include "shared/test/common/mocks/mock_graphics_allocation.h"

namespace L0 {
namespace ult {

Mock<::L0::KernelImp>::Mock(NEO::GmmHelper *gmmHelper) : BaseClass() {
    this->sharedState->kernelImmData = &immutableData;

    immutableData.isaGraphicsAllocation = std::make_unique<NEO::MockGraphicsAllocation>(gmmHelper, NEO::AllocationType::kernelIsa, nullptr, 0u, 4096u, NEO::MemoryPool::system4KBPages);

    descriptor.kernelAttributes.simdSize = 8;
    descriptor.kernelAttributes.numGrfRequired = 128;
    immutableData.kernelDescriptor = &descriptor;
    immutableData.kernelInfo = &info;
    privateState.crossThreadData.clear();
    privateState.crossThreadData.resize(100U, 0x0);

    privateState.groupSize[0] = 1;
    privateState.groupSize[1] = 1;
    privateState.groupSize[2] = 1;
}
Mock<::L0::KernelImp>::~Mock() {
    this->immutableData.isaGraphicsAllocation.reset();
}

} // namespace ult
} // namespace L0
