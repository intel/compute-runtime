/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

namespace NEO {
template <typename GfxFamily>
concept UsesRenderPipeControlFlags = requires(typename GfxFamily::PIPE_CONTROL &pipeControl) {
    pipeControl.setRenderTargetCacheFlushEnable(true);
};

} // namespace NEO
