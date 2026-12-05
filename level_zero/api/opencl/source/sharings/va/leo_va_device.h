/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "CL/cl_va_api_media_sharing_intel.h"

namespace NEO {
namespace LEO {
class ClDevice;
class Platform;

class VADevice {
  public:
    static ClDevice *getRootDeviceFromVaDisplay(Platform *pPlatform, VADisplay vaDisplay);
};
} // namespace LEO
} // namespace NEO
