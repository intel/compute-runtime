/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/api/leo_cl_types.h"
#include "level_zero/api/opencl/source/helpers/leo_base_object.h"
#include <level_zero/ze_api.h>

#include <limits>
#include <map>
#include <vector>

namespace NEO {
namespace LEO {
class Context;
class Sampler;

template <>
struct OpenCLObjectMapper<_cl_sampler> {
    using DerivedType = Sampler;
};

struct SamplerDesc {
    cl_bool normalizedCoords = CL_TRUE;
    cl_addressing_mode addressingMode = CL_ADDRESS_CLAMP;
    cl_filter_mode filterMode = CL_FILTER_NEAREST;
    cl_filter_mode mipFilterMode = CL_FILTER_NEAREST;
    float lodMin = 0.0f;
    float lodMax = std::numeric_limits<float>::max();
};

class Sampler : public BaseObject<_cl_sampler> {
  public:
    static constexpr cl_ulong objectMagic = 0x4684913AC213EF00LL;

    static Sampler *create(Context *context, const cl_sampler_properties *properties, std::vector<cl_sampler_properties> queryableProperties, cl_int &errcodeRet);

    Sampler(Context *context, std::map<uint32_t, ze_sampler_handle_t> samplerHandles, const SamplerDesc &desc, std::vector<cl_sampler_properties> properties);
    ~Sampler() override;

    cl_int getInfo(cl_sampler_info paramName, size_t paramValueSize,
                   void *paramValue, size_t *paramValueSizeRet) const;

    ze_sampler_handle_t getL0Handle(uint32_t rootDeviceIndex) const {
        const auto it = this->samplerHandles.find(rootDeviceIndex);
        return it == this->samplerHandles.end() ? this->samplerHandles.begin()->second : it->second;
    }

  protected:
    Context *context = nullptr;
    std::map<uint32_t, ze_sampler_handle_t> samplerHandles{};
    SamplerDesc desc{};
    std::vector<cl_sampler_properties> samplerProperties{};
};

} // namespace LEO
} // namespace NEO
