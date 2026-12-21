/*
 * Copyright (C) 2024-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/constants.h"
#include "shared/source/memory_manager/allocation_type.h"
#include "shared/source/unified_memory/unified_memory.h"

#include "aubstream/product_family.h"

#include <algorithm>
#include <array>

namespace NEO {

template <>
std::optional<aub_stream::ProductFamily> ProductHelperHw<gfxProduct>::getAubStreamProductFamily() const {
    return aub_stream::ProductFamily::Bmg;
};

template <>
std::optional<GfxMemoryAllocationMethod> ProductHelperHw<gfxProduct>::getPreferredAllocationMethod(AllocationType allocationType) const {
    if constexpr (is32bit) {
        if (allocationType == AllocationType::svmCpu) { // no heap SVM in allocateByKmd on 32 bit
            return GfxMemoryAllocationMethod::useUmdSystemPtr;
        }
    }
    return GfxMemoryAllocationMethod::allocateByKmd;
}

template <>
void ProductHelperHw<gfxProduct>::adjustNumberOfCcs(HardwareInfo &hwInfo) const {
    hwInfo.gtSystemInfo.CCSInfo.NumberOfCCSEnabled = 1;
}

template <>
bool ProductHelperHw<gfxProduct>::adjustDispatchAllRequired(const RootDeviceEnvironment &rootDeviceEnvironment) const {
    if (rootDeviceEnvironment.getNumberOfCcsExposedByKmd() > 1u) {
        return false;
    }
    return rootDeviceEnvironment.getHardwareInfo()->gtSystemInfo.SliceCount > 2u;
}

template <>
void ProductHelperHw<gfxProduct>::adjustScratchSize(size_t &requiredScratchSize) const {
    requiredScratchSize *= 2;
}

template <>
bool ProductHelperHw<gfxProduct>::checkBcsForDirectSubmissionStop() const {
    return true;
}

template <>
size_t ProductHelperHw<gfxProduct>::getCpuCopyThreshold(TransferType transferType) const {
    size_t threshold = 0u;

    switch (transferType) {
    case TransferType::deviceUsmToDeviceUsm:
        threshold = 4 * MemoryConstants::kiloByte;
        break;
    case TransferType::deviceUsmToHostUsm:
        threshold = 4 * MemoryConstants::kiloByte;
        break;
    case TransferType::deviceUsmToHostNonUsm:
        threshold = 64 * MemoryConstants::kiloByte;
        break;
    case TransferType::hostUsmToDeviceUsm:
        threshold = 64 * MemoryConstants::kiloByte;
        break;
    case TransferType::hostUsmToHostUsm:
        threshold = 1 * MemoryConstants::megaByte;
        break;
    case TransferType::hostUsmToHostNonUsm:
        threshold = 64 * MemoryConstants::megaByte;
        break;
    case TransferType::hostNonUsmToDeviceUsm:
        threshold = 10 * MemoryConstants::megaByte;
        break;
    case TransferType::hostNonUsmToHostUsm:
        threshold = 64 * MemoryConstants::megaByte;
        break;
    case TransferType::hostNonUsmToHostNonUsm:
        threshold = 64 * MemoryConstants::megaByte;
        break;
    default:
        break;
    }

    return threshold;
}

namespace {
struct BmgPublicSkuMemoryConfig {
    uint32_t memoryClockRateInMhz = 0u;
    uint32_t memoryBusWidthInBits = 0u;
};

BmgPublicSkuMemoryConfig getBmgPublicSkuMemoryConfig(unsigned short deviceId) {
    static constexpr std::array<unsigned short, 2> arcB580DeviceIds = {0xE209, 0xE20B};
    static constexpr std::array<unsigned short, 1> arcB570DeviceIds = {0xE20C};
    static constexpr std::array<unsigned short, 1> arcProB60DeviceIds = {0xE211};
    static constexpr std::array<unsigned short, 1> arcProB50DeviceIds = {0xE212};
    static constexpr std::array<unsigned short, 1> arcProB70DeviceIds = {0xE223};

    auto matches = [deviceId](const auto &deviceIds) {
        return std::find(deviceIds.begin(), deviceIds.end(), deviceId) != deviceIds.end();
    };

    if (matches(arcB580DeviceIds) || matches(arcProB60DeviceIds)) {
        return {19000u, 192u};
    }
    if (matches(arcB570DeviceIds)) {
        return {19000u, 160u};
    }
    if (matches(arcProB50DeviceIds)) {
        return {14000u, 128u};
    }
    if (matches(arcProB70DeviceIds)) {
        return {19000u, 256u};
    }
    return {};
}
} // namespace

template <>
uint32_t ProductHelperHw<gfxProduct>::getDeviceMemoryMaxBusWidthInBits(const HardwareInfo &hwInfo, const OSInterface *osIface) const {
    return getBmgPublicSkuMemoryConfig(hwInfo.platform.usDeviceID).memoryBusWidthInBits;
}
} // namespace NEO
