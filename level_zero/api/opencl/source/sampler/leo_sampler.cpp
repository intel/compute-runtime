/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/sampler/leo_sampler.h"

#include "shared/source/utilities/stackvec.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/l0_to_cl_return_types_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_info_writer.h"
#include "level_zero/api/opencl/source/helpers/leo_per_root_device_handles.h"
#include "level_zero/api/opencl/source/helpers/leo_property_list.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"

#include "CL/cl_ext.h"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <optional>
#include <utility>

namespace NEO {
namespace LEO {

namespace {

constexpr size_t supportedPropertyCount = 6;

constexpr std::array<std::pair<cl_addressing_mode, ze_sampler_address_mode_t>, 5> addressingModes{{
    {CL_ADDRESS_NONE, ZE_SAMPLER_ADDRESS_MODE_NONE},
    {CL_ADDRESS_CLAMP_TO_EDGE, ZE_SAMPLER_ADDRESS_MODE_CLAMP},
    {CL_ADDRESS_CLAMP, ZE_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER},
    {CL_ADDRESS_REPEAT, ZE_SAMPLER_ADDRESS_MODE_REPEAT},
    {CL_ADDRESS_MIRRORED_REPEAT, ZE_SAMPLER_ADDRESS_MODE_MIRROR},
}};

constexpr std::array<std::pair<cl_filter_mode, ze_sampler_filter_mode_t>, 2> filterModes{{
    {CL_FILTER_NEAREST, ZE_SAMPLER_FILTER_MODE_NEAREST},
    {CL_FILTER_LINEAR, ZE_SAMPLER_FILTER_MODE_LINEAR},
}};

template <typename ClModeT, typename ZeModeT, size_t count>
constexpr std::optional<ZeModeT> toL0Mode(const std::array<std::pair<ClModeT, ZeModeT>, count> &modes, cl_sampler_properties clMode) {
    const auto it = std::ranges::find_if(modes, [clMode](const auto &mode) { return static_cast<cl_sampler_properties>(mode.first) == clMode; });
    return it == modes.end() ? std::nullopt : std::optional{it->second};
}

template <typename ClModeT, typename ZeModeT, size_t count>
cl_int parseMode(const std::array<std::pair<ClModeT, ZeModeT>, count> &modes, cl_sampler_properties value, ClModeT &mode) {
    if (!toL0Mode(modes, value)) {
        return CL_INVALID_VALUE;
    }
    mode = static_cast<ClModeT>(value);
    return CL_SUCCESS;
}

cl_int parseLod(cl_sampler_properties value, float &lod) {
    const auto parsedLod = std::bit_cast<float>(static_cast<uint32_t>(value));
    if (parsedLod < 0.0f || parsedLod > std::numeric_limits<float>::max()) {
        return CL_INVALID_VALUE;
    }
    lod = parsedLod;
    return CL_SUCCESS;
}

cl_int parseProperty(cl_sampler_properties name, cl_sampler_properties value, SamplerDesc &desc) {
    switch (name) {
    case CL_SAMPLER_NORMALIZED_COORDS:
        if (value != CL_TRUE && value != CL_FALSE) {
            return CL_INVALID_VALUE;
        }
        desc.normalizedCoords = static_cast<cl_bool>(value);
        return CL_SUCCESS;
    case CL_SAMPLER_ADDRESSING_MODE:
        return parseMode(addressingModes, value, desc.addressingMode);
    case CL_SAMPLER_FILTER_MODE:
        return parseMode(filterModes, value, desc.filterMode);
    case CL_SAMPLER_MIP_FILTER_MODE_KHR:
        return parseMode(filterModes, value, desc.mipFilterMode);
    case CL_SAMPLER_LOD_MIN_KHR:
        return parseLod(value, desc.lodMin);
    case CL_SAMPLER_LOD_MAX_KHR:
        return parseLod(value, desc.lodMax);
    default:
        return CL_INVALID_VALUE;
    }
}

cl_int parseProperties(const PropertyList<cl_sampler_properties> &propertyList, SamplerDesc &desc) {
    StackVec<cl_sampler_properties, supportedPropertyCount> parsedNames;
    for (const auto &property : propertyList) {
        if (std::find(parsedNames.begin(), parsedNames.end(), property.name) != parsedNames.end()) {
            return CL_INVALID_VALUE;
        }
        parsedNames.push_back(property.name);
        if (const auto result = parseProperty(property.name, property.value(), desc); result != CL_SUCCESS) {
            return result;
        }
    }
    return CL_SUCCESS;
}

} // namespace

Sampler *Sampler::create(Context *context, const cl_sampler_properties *properties, std::vector<cl_sampler_properties> queryableProperties, cl_int &errcodeRet) {
    const PropertyList propertyList{properties};
    SamplerDesc desc{};
    errcodeRet = parseProperties(propertyList, desc);
    if (errcodeRet != CL_SUCCESS) {
        return nullptr;
    }

    L0::ze_sampler_lod_ext_desc_t lodDesc{};
    lodDesc.lodMin = desc.lodMin;
    lodDesc.lodMax = desc.lodMax;
    lodDesc.mipFilterLinear = (desc.mipFilterMode == CL_FILTER_LINEAR);

    const ze_sampler_desc_t samplerDesc{ZE_STRUCTURE_TYPE_SAMPLER_DESC, &lodDesc,
                                        toL0Mode(addressingModes, desc.addressingMode).value_or(ZE_SAMPLER_ADDRESS_MODE_FORCE_UINT32),
                                        toL0Mode(filterModes, desc.filterMode).value_or(ZE_SAMPLER_FILTER_MODE_FORCE_UINT32),
                                        desc.normalizedCoords == CL_TRUE};

    std::map<uint32_t, ze_sampler_handle_t> samplerHandles{};
    const auto l0ContextHandle = context->getL0ContextHandle();
    const auto createResult = createPerRootDevice(
        context->getClDevices(),
        [](const ClDevice *clDevice) { return clDevice->getRootDeviceIndex(); },
        [l0ContextHandle, &samplerDesc](const ClDevice *clDevice, ze_sampler_handle_t &samplerHandle) { return zeSamplerCreate(l0ContextHandle, clDevice->getL0Handle(), &samplerDesc, &samplerHandle); },
        [](ze_sampler_handle_t samplerHandle) { zeSamplerDestroy(samplerHandle); },
        samplerHandles);
    if (createResult != ZE_RESULT_SUCCESS) {
        errcodeRet = L0ToClResultMapper(createResult);
        return nullptr;
    }

    return new Sampler(context, std::move(samplerHandles), desc, std::move(queryableProperties));
}

Sampler::Sampler(Context *context, std::map<uint32_t, ze_sampler_handle_t> samplerHandles, const SamplerDesc &desc, std::vector<cl_sampler_properties> properties)
    : context(context), samplerHandles(std::move(samplerHandles)), desc(desc), samplerProperties(std::move(properties)) {
    this->context->incRefInternal();
}

Sampler::~Sampler() {
    for (const auto &[rootDeviceIndex, samplerHandle] : this->samplerHandles) {
        zeSamplerDestroy(samplerHandle);
    }
    this->context->decRefInternal();
}

cl_int Sampler::getInfo(cl_sampler_info paramName, size_t paramValueSize,
                        void *paramValue, size_t *paramValueSizeRet) const {
    const InfoWriter infoWriter(paramValue, paramValueSize, paramValueSizeRet);

    switch (paramName) {
    case CL_SAMPLER_CONTEXT:
        return infoWriter.writeValue<cl_context>(this->context);

    case CL_SAMPLER_NORMALIZED_COORDS:
        return infoWriter.writeValue(this->desc.normalizedCoords);

    case CL_SAMPLER_ADDRESSING_MODE:
        return infoWriter.writeValue(this->desc.addressingMode);

    case CL_SAMPLER_FILTER_MODE:
        return infoWriter.writeValue(this->desc.filterMode);

    case CL_SAMPLER_MIP_FILTER_MODE:
        return infoWriter.writeValue(this->desc.mipFilterMode);

    case CL_SAMPLER_LOD_MIN:
        return infoWriter.writeValue(this->desc.lodMin);

    case CL_SAMPLER_LOD_MAX:
        return infoWriter.writeValue(this->desc.lodMax);

    case CL_SAMPLER_REFERENCE_COUNT:
        return infoWriter.writeValue(static_cast<cl_uint>(this->getReference()));

    case CL_SAMPLER_PROPERTIES:
        return infoWriter.writeBytes(this->samplerProperties.data(), this->samplerProperties.size() * sizeof(cl_sampler_properties));

    default:
        return CL_INVALID_VALUE;
    }
}

} // namespace LEO
} // namespace NEO
