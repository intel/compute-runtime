/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/os_interface/windows/shared_section.h"
#include "shared/test/common/mocks/mock_gmm_resource_info.h"

namespace NEO {

MockGmmResourceInfo::MockGmmResourceInfo(const SharedSection &sharedSection) {
    this->mockResourceCreateParams = sharedSection.getGmmParams();
    this->setupDefaultActions();
}

GmmResourceInfo *GmmResourceInfo::create(GmmClientContext *clientContext, const SharedSection &sharedSection) {
    return new MockGmmResourceInfo(sharedSection);
}

} // namespace NEO
