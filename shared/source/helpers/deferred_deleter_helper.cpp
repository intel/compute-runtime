/*
 * Copyright (C) 2019-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/helpers/deferred_deleter_helper.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/helpers/api_specific_config.h"

namespace NEO {
bool isDeferredDeleterEnabled() {
    if (debugManager.flags.EnableDeferredDeleter.get() != -1) {
        return debugManager.flags.EnableDeferredDeleter.get() != 0;
    }
    return ApiSpecificConfig::isDeferredDeleterEnabled();
}
} // namespace NEO
