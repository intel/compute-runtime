/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/helpers/surface_format_info.h"

namespace NEO {
enum class ImagePlane;

namespace LEO {

struct GmmTypesConverter {
    static GmmCubeFace getCubeFaceIndex(uint32_t target);
    static ImagePlane convertPlane(ImagePlane imagePlane);
};

} // namespace LEO
} // namespace NEO
