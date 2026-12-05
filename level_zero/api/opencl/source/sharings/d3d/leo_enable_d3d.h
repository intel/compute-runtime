/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"

namespace NEO {
namespace LEO {

class Context;

template <typename D3D>
class D3DSharingContextBuilder : public SharingContextBuilder {
  protected:
    typename D3D::D3DDevice *pDevice = nullptr;
    bool argumentsDefined = false;

  public:
    bool processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) override;
    bool finalizeProperties(Context &context, int32_t &errcodeRet) override;
};

template <typename D3D>
class D3DSharingBuilderFactory : public SharingBuilderFactory {
  public:
    std::unique_ptr<SharingContextBuilder> createContextBuilder() override;
    std::string getExtensions(DriverInfo *driverInfo) override;
    void fillGlobalDispatchTable() override;
    void *getExtensionFunctionAddress(const std::string &functionName) override;
    void setExtensionEnabled(DriverInfo *driverInfo) override;
    bool extensionEnabled = true;
};

} // namespace LEO
} // namespace NEO
