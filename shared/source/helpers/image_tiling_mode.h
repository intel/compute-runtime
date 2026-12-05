/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

namespace NEO {

enum class ImageTilingMode {
    tiledX,
    tiledY,
    tiledW,
    notTiled,
    tiled4,
    tiled64,
    tiledYf,
    tiledYs,
};

} // namespace NEO
