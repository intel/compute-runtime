/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"

#include <memory>
#include <string>

namespace NEO {
namespace LEO {

class GlSharingBuilderFactory : public SharingBuilderFactory {
  public:
    std::unique_ptr<SharingContextBuilder> createContextBuilder() override;
    std::string getExtensions(DriverInfo *driverInfo) override;
    void fillGlobalDispatchTable() override;
    void *getExtensionFunctionAddress(const std::string &functionName) override;

  protected:
    static bool isGlSharingEnabledByDefault();
    static void *getExtensionFunctionAddressExtra(const std::string &functionName);
};

} // namespace LEO
} // namespace NEO
