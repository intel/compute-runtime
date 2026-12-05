/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_format_helper.h"

#include "shared/source/gmm_helper/gmm_format.h"

namespace NEO {

GMM_RESOURCE_FORMAT toGmmResourceFormat(GmmFormat format) {
    switch (format) {
#define NEO_GMM_FORMAT(neoName, gmmName) \
    case GmmFormat::neoName:             \
        return GMM_FORMAT_##gmmName;
#include "shared/source/gmm_helper/gmm_formats.inl"
#undef NEO_GMM_FORMAT
    default:
        return GMM_FORMAT_INVALID;
    }
}

} // namespace NEO
