/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/sharings/gl/leo_enable_gl.h"

#include <memory>

namespace NEO {
namespace LEO {

class Context;
struct GlCreateContextProperties;

class GlSharingContextBuilder : public SharingContextBuilder {
  public:
    GlSharingContextBuilder();
    ~GlSharingContextBuilder() override;
    bool processProperties(cl_context_properties &propertyType, cl_context_properties &propertyValue) override;
    bool finalizeProperties(Context &context, int32_t &errcodeRet) override;

  protected:
    std::unique_ptr<GlCreateContextProperties> contextData;
};

} // namespace LEO
} // namespace NEO
