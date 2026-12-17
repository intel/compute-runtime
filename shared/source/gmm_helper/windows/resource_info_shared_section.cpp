/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/client_context/gmm_client_context.h"
#include "shared/source/gmm_helper/resource_info.h"
#include "shared/source/os_interface/windows/shared_section.h"

namespace NEO {

GmmResourceInfo::GmmResourceInfo(GmmClientContext *clientContext, const SharedSection &sharedSection) : clientContext(clientContext) {
    auto createParams = sharedSection.getGmmParams();
    this->createResourceInfo(clientContext->createResInfoObject(&createParams));
}

} // namespace NEO
