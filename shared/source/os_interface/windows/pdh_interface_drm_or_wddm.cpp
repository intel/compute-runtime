/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/execution_environment/execution_environment.h"
#include "shared/source/execution_environment/root_device_environment.h"
#include "shared/source/os_interface/os_interface.h"
#include "shared/source/os_interface/windows/gdi_interface.h"
#include "shared/source/os_interface/windows/pdh_interface.h"
#include "shared/source/os_interface/windows/wddm/wddm.h"

namespace NEO {

class PdhInterfaceDrmOrWddm : public PdhInterface {
  public:
    PdhInterfaceDrmOrWddm(ExecutionEnvironment &executionEnvironment) : executionEnvironment(executionEnvironment) {}

    uint64_t getCurrentMemoryUsage(uint32_t rootDeviceIndex, bool dedicatedCounter) override {
        auto &wddm = *executionEnvironment.rootDeviceEnvironments[rootDeviceIndex]->osInterface->getDriverModel()->as<Wddm>();
        auto gdi = wddm.getGdi();
        if (!gdi->queryStatistics) {
            return 0;
        }

        D3DKMT_QUERYSTATISTICS adapterStatistics = {};
        adapterStatistics.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        adapterStatistics.AdapterLuid = wddm.getAdapterLuid();
        if (gdi->queryStatistics(&adapterStatistics) != STATUS_SUCCESS) {
            return 0;
        }

        uint64_t memoryUsage = 0;
        for (uint32_t segmentId = 0; segmentId < adapterStatistics.QueryResult.AdapterInformation.NbSegments; segmentId++) {
            D3DKMT_QUERYSTATISTICS segmentStatistics = {};
            segmentStatistics.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
            segmentStatistics.AdapterLuid = adapterStatistics.AdapterLuid;
            segmentStatistics.QuerySegment.SegmentId = segmentId;
            if (gdi->queryStatistics(&segmentStatistics) != STATUS_SUCCESS) {
                continue;
            }
            const auto &segmentInformation = segmentStatistics.QueryResult.SegmentInformation;
            const bool isDedicatedSegment = segmentInformation.Aperture == 0;
            if (isDedicatedSegment == dedicatedCounter) {
                memoryUsage += segmentInformation.BytesResident;
            }
        }
        return memoryUsage;
    }

  protected:
    ExecutionEnvironment &executionEnvironment;
};

std::unique_ptr<PdhInterface> PdhInterface::create(ExecutionEnvironment &executionEnvironment) {
    return std::make_unique<PdhInterfaceDrmOrWddm>(executionEnvironment);
}

} // namespace NEO
