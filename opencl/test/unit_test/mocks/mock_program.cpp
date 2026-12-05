/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "opencl/test/unit_test/mocks/mock_program.h"

#include "shared/source/compiler_interface/compiler_cache.h"
#include "shared/source/helpers/hw_info.h"

#include "opencl/source/context/context.h"

#include <span>

namespace NEO {
ClDeviceVector toClDeviceVector(ClDevice &clDevice) {
    ClDeviceVector deviceVector;
    deviceVector.push_back(&clDevice);
    return deviceVector;
}

int MockProgram::getInternalOptionsCalled = 0;

std::string MockProgram::getCachedFileName() const {
    CompilerCache cache(CompilerCacheConfig{});
    std::string igcRevision = "0001";
    std::string igcRegKeys = "";
    size_t igcLibSize = 1000;
    time_t igcLibMTime = 0;
    auto hwInfo = this->context->getDevice(0)->getHardwareInfo();
    auto input = std::span<const char>(this->sourceCode);
    auto opts = std::span<const char>(this->options);
    auto internalOptions = getInternalOptions();
    auto internalOpts = std::span<const char>(internalOptions);
    return cache.getCachedFileName(hwInfo, input, opts, internalOpts, std::span<const char>(), std::span<const char>(), igcRevision, igcRegKeys, igcLibSize, igcLibMTime);
}

} // namespace NEO
