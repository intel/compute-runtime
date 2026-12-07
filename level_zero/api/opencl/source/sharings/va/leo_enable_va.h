/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/api/opencl/source/sharings/va/leo_va_sharing_defines.h"

#include <memory>

namespace NEO {
namespace LEO {

class Context;

class VaSharingContextBuilder : public SharingContextBuilder {
  public:
    bool processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) override;
    bool finalizeProperties(Context &context, int32_t &errcodeRet) override;

  protected:
    VADisplay vaDisplay = nullptr;
};

class VaSharingBuilderFactory : public SharingBuilderFactory {
  public:
    std::unique_ptr<SharingContextBuilder> createContextBuilder() override;
    std::string getExtensions(DriverInfo *driverInfo) override;
    void fillGlobalDispatchTable() override;
    void *getExtensionFunctionAddress(const std::string &functionName) override;
    void *getExtensionFunctionAddressExtra(const std::string &functionName);
};

} // namespace LEO
} // namespace NEO
