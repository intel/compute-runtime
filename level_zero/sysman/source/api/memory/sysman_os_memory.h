/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <level_zero/zes_api.h>
#include <level_zero/zes_intel_gpu_sysman.h>

#include <memory>

namespace L0 {
namespace Sysman {

struct OsSysman;
class OsMemory {
  public:
    virtual ze_result_t getProperties(zes_mem_properties_t *pProperties) = 0;
    virtual ze_result_t getBandwidth(zes_mem_bandwidth_t *pBandwidth) = 0;
    virtual ze_result_t getState(zes_mem_state_t *pState) = 0;
    virtual ze_result_t getExtensionProperties(void *pNext) = 0;
    virtual ze_result_t getBandwidthSample(size_t sampleSize, void *pSample) = 0;
    virtual ze_result_t calculateBandwidthFromSamples(size_t sampleSize, const void *pSampleStart, const void *pSampleEnd, zes_mem_bandwidth_sample_result_t *pBandwidth) = 0;
    virtual ze_result_t getVendorId(uint32_t *pVendorId) = 0;
    virtual bool isMemoryModuleSupported() = 0;
    void fillVendorInfo(zes_memory_vendor_info_ext_properties_t *pVendorInfo);
    static std::unique_ptr<OsMemory> create(OsSysman *pOsSysman, ze_bool_t onSubdevice, uint32_t subdeviceId);
    virtual ~OsMemory() {}
};

} // namespace Sysman
} // namespace L0
