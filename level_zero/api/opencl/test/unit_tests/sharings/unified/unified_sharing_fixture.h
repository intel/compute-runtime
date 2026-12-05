/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/api/opencl/source/sharings/unified/leo_unified_sharing_types.h"
#include "level_zero/api/opencl/test/common/fixtures/leo_context_fixture.h"

namespace NEO {
namespace LEO {
namespace ult {

struct UnifiedSharingFixture : public LeoContextFixture<ImageDescCapturingContext> {
    void SetUp() override {
        getDriverHandleCallBase = true;
        LeoContextFixture::SetUp();
    }

    UnifiedSharingMemoryDescription description(UnifiedSharingHandleType type) const {
        UnifiedSharingMemoryDescription extMem{};
        extMem.type = type;
        extMem.handle = reinterpret_cast<void *>(0x10);
        extMem.size = memorySize;
        return extMem;
    }

    static constexpr size_t memorySize = 64u;
};

} // namespace ult
} // namespace LEO
} // namespace NEO
