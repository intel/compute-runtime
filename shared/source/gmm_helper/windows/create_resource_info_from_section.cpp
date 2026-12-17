/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/helpers/debug_helpers.h"

namespace NEO {

GmmResourceInfo *GmmResourceInfo::create(GmmClientContext *clientContext, const SharedSection &sharedSection) {
    auto resourceInfo = new GmmResourceInfo(clientContext, sharedSection);
    UNRECOVERABLE_IF(resourceInfo->peekHandle() == 0);
    return resourceInfo;
}

} // namespace NEO
