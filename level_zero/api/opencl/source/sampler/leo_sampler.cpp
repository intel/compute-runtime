/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sampler/leo_sampler.h"

#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/helpers/leo_property_list.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/core/source/sampler/sampler.h"

namespace NEO {
namespace LEO {

Sampler::Sampler(Context *context, std::map<uint32_t, ze_sampler_handle_t> samplerHandles, const cl_sampler_properties *properties) : context(context), samplerHandles(std::move(samplerHandles)) {
    context->incRefInternal();
    this->storeProperties(properties);
}

Sampler::~Sampler() {
    context->decRefInternal();
    for (auto &[rootDeviceIndex, samplerHandle] : this->samplerHandles) {
        zeSamplerDestroy(samplerHandle);
    }
}

cl_int Sampler::getInfo(cl_sampler_info paramName, size_t paramValueSize,
                        void *paramValue, size_t *paramValueSizeRet) {
    const auto samplerDesc = L0::Sampler::fromHandle(this->getL0Handle())->getSamplerDesc();

    const cl_bool normalized = samplerDesc.isNormalized;

    cl_addressing_mode addressingMode{};
    switch (samplerDesc.addressMode) {
    case ZE_SAMPLER_ADDRESS_MODE_NONE:
        addressingMode = CL_ADDRESS_NONE;
        break;
    case ZE_SAMPLER_ADDRESS_MODE_CLAMP:
        addressingMode = CL_ADDRESS_CLAMP_TO_EDGE;
        break;
    case ZE_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER:
        addressingMode = CL_ADDRESS_CLAMP;
        break;
    case ZE_SAMPLER_ADDRESS_MODE_REPEAT:
        addressingMode = CL_ADDRESS_REPEAT;
        break;
    case ZE_SAMPLER_ADDRESS_MODE_MIRROR:
        addressingMode = CL_ADDRESS_MIRRORED_REPEAT;
        break;
    default:
        break;
    }

    cl_filter_mode filterMode{};
    switch (samplerDesc.filterMode) {
    case ZE_SAMPLER_FILTER_MODE_NEAREST:
        filterMode = CL_FILTER_NEAREST;
        break;
    case ZE_SAMPLER_FILTER_MODE_LINEAR:
        filterMode = CL_FILTER_LINEAR;
        break;
    default:
        break;
    }

    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_SAMPLER_CONTEXT:
        return infoWriter.writeValue<cl_context>(this->context);

    case CL_SAMPLER_NORMALIZED_COORDS:
        return infoWriter.writeValue(normalized);

    case CL_SAMPLER_ADDRESSING_MODE:
        return infoWriter.writeValue(addressingMode);

    case CL_SAMPLER_FILTER_MODE:
        return infoWriter.writeValue(filterMode);

    case CL_SAMPLER_REFERENCE_COUNT:
        return infoWriter.writeValue(static_cast<cl_uint>(this->getReference()));

    case CL_SAMPLER_PROPERTIES:
        return infoWriter.writeBytes(this->samplerProperties.data(), this->samplerProperties.size() * sizeof(cl_sampler_properties));

    default:
        return CL_INVALID_VALUE;
    }
}

void Sampler::resetProperties() {
    this->samplerProperties.clear();
}

void Sampler::storeProperties(const cl_sampler_properties *properties) {
    this->samplerProperties = copyPropertyList(properties);
}

} // namespace LEO
} // namespace NEO
