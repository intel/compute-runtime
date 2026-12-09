/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/os_interface/os_library.h"

#include "leo_gl_types.h"

namespace NEO {
namespace LEO {

class GlFunctionHelper {
  public:
    GlFunctionHelper(OsLibrary *glLibrary, const std::string &functionName) {
        this->glFunctionPtr = (*glLibrary)[functionName];
    }

    ConvertibleProcAddr operator[](const char *name) {
        return ConvertibleProcAddr{reinterpret_cast<void *>(this->glFunctionPtr(name))};
    }
    bool ready() const {
        return this->glFunctionPtr != nullptr;
    }

  protected:
    GLFunctionType glFunctionPtr = nullptr;
};

} // namespace LEO
} // namespace NEO
