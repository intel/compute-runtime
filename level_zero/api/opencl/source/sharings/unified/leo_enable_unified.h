/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"

#include <memory>

namespace NEO {
namespace LEO {

class Context;

class UnifiedSharingContextBuilder : public SharingContextBuilder {
  public:
    bool processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) override;
    bool finalizeProperties(Context &context, int32_t &errcodeRet) override;

  protected:
    bool unifiedSharingRequested = false;
};

class UnifiedSharingBuilderFactory : public SharingBuilderFactory {
  public:
    std::unique_ptr<SharingContextBuilder> createContextBuilder() override;
};

} // namespace LEO
} // namespace NEO
