/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/test/unit_tests/mocks/mock_builtin_functions_lib_impl.h"

#include "level_zero/core/source/device/device.h"

namespace L0 {
namespace ult {

MockBuiltInKernelLibImpl::MockBuiltInKernelLibImpl(L0::Device *device, NEO::BuiltIns *builtInsLib) : BuiltInKernelLibImpl(device, builtInsLib) {
    this->dummyKernel = std::make_unique<Mock<::L0::KernelImp>>(device->getNEODevice()->getGmmHelper());
    this->dummyModule = std::make_unique<Mock<Module>>(device, nullptr);
    this->dummyKernel->module = this->dummyModule.get();
    this->mockModule = std::make_unique<Mock<Module>>(device, nullptr);
}

std::unique_ptr<BuiltInKernelLibImpl::BuiltInKernelData> MockBuiltInKernelLibImpl::loadBuiltIn(NEO::BuiltIn::BaseKernel baseKernel, const NEO::BuiltIn::AddressingMode &mode, const char *kernelName) {
    std::unique_ptr<Kernel> mockKernel = std::make_unique<Mock<::L0::KernelImp>>(this->device->getNEODevice()->getGmmHelper());

    return std::unique_ptr<BuiltInKernelData>(new BuiltInKernelData{this->mockModule.get(), std::move(mockKernel)});
}

} // namespace ult
} // namespace L0
