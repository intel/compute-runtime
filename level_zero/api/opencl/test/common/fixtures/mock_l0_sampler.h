/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include "level_zero/core/source/sampler/sampler.h"

#include <span>

namespace NEO {
namespace LEO {
namespace ult {

struct MockL0Sampler : public L0::Sampler {
    MockL0Sampler(ze_sampler_address_mode_t addressMode, ze_sampler_filter_mode_t filterMode, ze_bool_t isNormalized) {
        this->samplerDesc.stype = ZE_STRUCTURE_TYPE_SAMPLER_DESC;
        this->samplerDesc.addressMode = addressMode;
        this->samplerDesc.filterMode = filterMode;
        this->samplerDesc.isNormalized = isNormalized;
    }

    ze_result_t destroy() override {
        destroyCalled++;
        return ZE_RESULT_SUCCESS;
    }

    void copySamplerStateToDSH(std::span<uint8_t>, const uint32_t) override {}

    uint32_t destroyCalled = 0u;
};

} // namespace ult
} // namespace LEO
} // namespace NEO
