/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

namespace NEO {

enum class ImagePlane {
    noPlane = 0,
    planeY,
    planeU,
    planeV,
    planeUV
};

} // namespace NEO
