/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/gmm_helper/gmm_lib.h"

namespace NEO {

struct GmmResourceCreateDesc;
struct GmmResourceCreateDescExtension;

GMM_RESCREATE_PARAMS toGmmResCreateParams(const GmmResourceCreateDesc &desc);
void applyCreateDescExtension(GMM_RESCREATE_PARAMS &params, const GmmResourceCreateDescExtension &extension);

} // namespace NEO
