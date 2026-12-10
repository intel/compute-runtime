/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/surface_format_info.h"
#include "shared/source/utilities/arrayref.h"

#include "CL/cl.h"

#include <span>

namespace NEO {

struct ClSurfaceFormatInfo {
    cl_image_format oclImageFormat;
    SurfaceFormatInfo surfaceFormat;
};

class SurfaceFormats {
  private:
    static const ClSurfaceFormatInfo readOnlySurfaceFormats[];
    static const ClSurfaceFormatInfo writeOnlySurfaceFormats[];
    static const ClSurfaceFormatInfo readWriteSurfaceFormats[];
    static const ClSurfaceFormatInfo readOnlyDepthSurfaceFormats[];
    static const ClSurfaceFormatInfo readWriteDepthSurfaceFormats[];

    static const ClSurfaceFormatInfo packedYuvSurfaceFormats[];
    static const ClSurfaceFormatInfo planarYuvSurfaceFormats[];
    static const ClSurfaceFormatInfo packedSurfaceFormats[];

  public:
    static std::span<const ClSurfaceFormatInfo> readOnly() noexcept;
    static std::span<const ClSurfaceFormatInfo> writeOnly() noexcept;
    static std::span<const ClSurfaceFormatInfo> readWrite() noexcept;
    static std::span<const ClSurfaceFormatInfo> packedYuv() noexcept;
    static std::span<const ClSurfaceFormatInfo> planarYuv() noexcept;
    static std::span<const ClSurfaceFormatInfo> packed() noexcept;
    static std::span<const ClSurfaceFormatInfo> readOnlyDepth() noexcept;
    static std::span<const ClSurfaceFormatInfo> readWriteDepth() noexcept;

    static std::span<const ClSurfaceFormatInfo> surfaceFormats(cl_mem_flags flags) noexcept;
    static std::span<const ClSurfaceFormatInfo> surfaceFormats(cl_mem_flags flags, const cl_image_format *imageFormat) noexcept;
};

} // namespace NEO
