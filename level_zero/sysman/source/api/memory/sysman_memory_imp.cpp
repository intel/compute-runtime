/*
 * Copyright (C) 2020-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/sysman/source/api/memory/sysman_memory_imp.h"

#include "shared/source/helpers/string.h"

#include <map>
#include <string>

namespace L0 {
namespace Sysman {

static const std::map<uint32_t, std::string> memoryVendorIdToNameMap = {
    {0x01u, "Samsung"},
    {0x13u, "CXMT"},
    {0x8Fu, "CXSH"},
    {0xFFu, "Micron"},
};

void OsMemory::fillVendorInfo(zes_memory_vendor_info_ext_properties_t *pVendorInfo) {
    uint32_t vendorId = 0;
    // A vendor ID of 0 indicates that the memory vendor ID could not be determined
    if (this->getVendorId(&vendorId) != ZE_RESULT_SUCCESS) {
        vendorId = 0;
    }
    pVendorInfo->vendorId = vendorId;
    // A length of 0 indicates that the memory vendor name could not be determined.
    pVendorInfo->length = 0;
    pVendorInfo->vendorName[0] = '\0';
    auto vendorNameIterator = memoryVendorIdToNameMap.find(vendorId);
    if (vendorNameIterator != memoryVendorIdToNameMap.end()) {
        const std::string &vendorName = vendorNameIterator->second;
        strncpy_s(pVendorInfo->vendorName, ZES_MEMORY_VENDOR_NAME_EXT_SIZE, vendorName.c_str(), vendorName.size());
        pVendorInfo->length = static_cast<uint16_t>(vendorName.length());
    }
}

ze_result_t MemoryImp::memoryGetBandwidth(zes_mem_bandwidth_t *pBandwidth) {
    return pOsMemory->getBandwidth(pBandwidth);
}

ze_result_t MemoryImp::memoryGetState(zes_mem_state_t *pState) {
    return pOsMemory->getState(pState);
}

ze_result_t MemoryImp::memoryGetBandwidthSample(size_t sampleSize, void *pSample) {
    return pOsMemory->getBandwidthSample(sampleSize, pSample);
}

ze_result_t MemoryImp::memoryCalculateBandwidthFromSamples(size_t sampleSize, const void *pSampleStart, const void *pSampleEnd, zes_mem_bandwidth_sample_result_t *pBandwidth) {
    return pOsMemory->calculateBandwidthFromSamples(sampleSize, pSampleStart, pSampleEnd, pBandwidth);
}

ze_result_t MemoryImp::memoryGetProperties(zes_mem_properties_t *pProperties) {
    void *pNext = pProperties->pNext;
    *pProperties = memoryProperties;
    pProperties->pNext = pNext;

    return pOsMemory->getExtensionProperties(pNext);
}

void MemoryImp::init() {
    this->initSuccess = pOsMemory->isMemoryModuleSupported();
    if (this->initSuccess == true) {
        pOsMemory->getProperties(&memoryProperties);
    }
}

MemoryImp::MemoryImp(OsSysman *pOsSysman, bool onSubdevice, uint32_t subDeviceId) {
    pOsMemory = OsMemory::create(pOsSysman, onSubdevice, subDeviceId);
    init();
}

MemoryImp::~MemoryImp() = default;

} // namespace Sysman
} // namespace L0
