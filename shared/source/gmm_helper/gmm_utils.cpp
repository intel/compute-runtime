/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#
#include "shared/source/gmm_helper/gmm.h"
#include "shared/source/gmm_helper/gmm_resource_create_desc_helper.h"

using namespace NEO;

void Gmm::applyExtraMemoryFlags(const StorageInfo &storageInfo) {}
bool Gmm::extraMemoryFlagsRequired() { return false; }
void Gmm::applyAppResource(const StorageInfo &storageInfo) {}
void Gmm::applyExtraAuxInitFlag() {}
namespace NEO {
void applyCreateDescExtension(GMM_RESCREATE_PARAMS &params, const GmmResourceCreateDescExtension &extension) {}
} // namespace NEO
