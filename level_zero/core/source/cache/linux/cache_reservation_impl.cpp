/*
 * Copyright (C) 2021-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/core/source/cache/linux/cache_reservation_impl.h"

#include "shared/source/command_stream/command_stream_receiver.h"
#include "shared/source/helpers/common_types.h"
#include "shared/source/memory_manager/engine_completion_snapshot.h"
#include "shared/source/memory_manager/memory_operations_status.h"
#include "shared/source/memory_manager/unified_memory_manager.h"
#include "shared/source/os_interface/linux/cache_info.h"
#include "shared/source/os_interface/linux/drm_allocation.h"
#include "shared/source/os_interface/linux/drm_neo.h"

#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/driver/driver_handle.h"

namespace L0 {

std::unique_ptr<CacheReservation> CacheReservation::create(Device &device) {
    auto osInterface = device.getOsInterface();
    if (!osInterface) {
        return nullptr;
    }

    auto driverModel = osInterface->getDriverModel();
    if (driverModel->getDriverModelType() != NEO::DriverModelType::drm || driverModel->as<NEO::Drm>()->getCacheInfo() == nullptr) {
        return nullptr;
    }

    return std::make_unique<CacheReservationImpl>(device);
}

bool CacheReservationImpl::reserveCache(size_t cacheLevel, size_t cacheReservationSize) {
    using NEO::toCacheLevel;

    switch (cacheLevel) {
    case 2U:
        return reserveCacheForLevel(toCacheLevel(2U), cacheReservationSize, reservedL2CacheRegion, reservedL2CacheSize);
    case 3U:
        return reserveCacheForLevel(toCacheLevel(3U), cacheReservationSize, reservedL3CacheRegion, reservedL3CacheSize);
    default:
        return false;
    }

    return true;
}

bool CacheReservationImpl::reserveCacheForLevel(NEO::CacheLevel cacheLevel, size_t cacheReservationSize, NEO::CacheRegion &reservedCacheRegion, size_t &reservedCacheSize) {

    auto drm = device.getOsInterface()->getDriverModel()->as<NEO::Drm>();
    auto cacheInfo = drm->getCacheInfo();

    if (cacheReservationSize == 0) {
        cacheInfo->freeCacheRegion(cacheLevel, reservedCacheRegion);
        reservedCacheRegion = NEO::CacheRegion::none;
        reservedCacheSize = 0;
        return true;
    }

    if (reservedCacheRegion != NEO::CacheRegion::none || reservedCacheSize != 0U) {
        return false;
    }

    auto cacheRegion = cacheInfo->reserveCacheRegion(cacheLevel, cacheReservationSize);
    if (cacheRegion == NEO::CacheRegion::none) {
        return false;
    }

    reservedCacheRegion = cacheRegion;
    reservedCacheSize = cacheReservationSize;

    return true;
}

NEO::MemoryOperationsStatus CacheReservationImpl::setCacheAdvice(void *ptr, [[maybe_unused]] size_t regionSize, ze_cache_ext_region_t cacheRegion) {
    return setCacheAdviceImpl(ptr, regionSize, static_cast<uint32_t>(cacheRegion));
}

NEO::MemoryOperationsStatus CacheReservationImpl::setCacheAdviceImpl(void *ptr, size_t regionSize, uint32_t cacheRegion) {
    auto cacheRegionIdx = NEO::CacheRegion::defaultRegion;
    size_t cacheRegionSize = 0;

    constexpr auto l3CacheRegionId{static_cast<uint32_t>(ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_RESERVED)};
    constexpr auto l2CacheRegionId{1U + static_cast<uint32_t>(ze_cache_ext_region_t::ZE_CACHE_EXT_REGION_NON_RESERVED)};
    if (cacheRegion == l3CacheRegionId) {
        cacheRegionIdx = this->reservedL3CacheRegion;
        cacheRegionSize = this->reservedL3CacheSize;
    } else if (cacheRegion == l2CacheRegionId) {
        cacheRegionIdx = this->reservedL2CacheRegion;
        cacheRegionSize = this->reservedL2CacheSize;
    }

    if (cacheRegionIdx == NEO::CacheRegion::none) {
        return NEO::MemoryOperationsStatus::failed;
    }

    auto svmAllocsManager = device.getDriverHandle()->getSvmAllocsManager();
    auto allocData = svmAllocsManager->getSVMAlloc(ptr);
    if (allocData == nullptr) {
        return NEO::MemoryOperationsStatus::memoryNotFound;
    }

    NEO::EngineCompletionSnapshot submittedWork;
    svmAllocsManager->captureEngineCompletionSnapshot(allocData, submittedWork);
    for (const auto &[commandStreamReceiver, taskCount] : submittedWork) {
        commandStreamReceiver->flushTagUpdateIfRequired(taskCount);
    }

    auto drm = device.getOsInterface()->getDriverModel()->as<NEO::Drm>();

    auto gpuAllocation = allocData->gpuAllocations.getGraphicsAllocation(device.getRootDeviceIndex());
    auto drmAllocation = static_cast<NEO::DrmAllocation *>(gpuAllocation);

    const auto isAllocationInUse = [svmAllocsManager, allocData] {
        NEO::EngineCompletionSnapshot completionSnapshot;
        svmAllocsManager->captureEngineCompletionSnapshot(allocData, completionSnapshot);
        return !NEO::isEngineCompletionSnapshotReady(completionSnapshot);
    };
    return drmAllocation->setCacheAdvice(drm, cacheRegionSize, cacheRegionIdx, !drmAllocation->isAllocatedInLocalMemoryPool(), isAllocationInUse);
}

size_t CacheReservationImpl::getMaxCacheReservationSize(size_t cacheLevel) {
    using NEO::toCacheLevel;

    if (cacheLevel != 2U && cacheLevel != 3U) {
        return 0U;
    }

    auto drm = device.getOsInterface()->getDriverModel()->as<NEO::Drm>();

    auto cacheInfo = drm->getCacheInfo();
    return cacheInfo->getMaxReservationCacheSize(toCacheLevel(static_cast<uint16_t>(cacheLevel)));
}

} // namespace L0
