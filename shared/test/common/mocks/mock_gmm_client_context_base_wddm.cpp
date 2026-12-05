/*
 * Copyright (C) 2018-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/client_context/map_gpu_va_gmm.h"
#include "shared/source/os_interface/windows/gdi_interface.h"
#include "shared/test/common/mocks/mock_gmm_client_context_base.h"

namespace NEO {
uint64_t MockGmmClientContextBase::mapGpuVirtualAddress(MapGpuVirtualAddressGmm *pMapGpuVa) {
    mapGpuVirtualAddressCalled++;
    passedWrite = pMapGpuVa->mapGpuVirtualAddressParams->Protection.Write;
    passedNoAccess = pMapGpuVa->mapGpuVirtualAddressParams->Protection.NoAccess;
    if (failMapGpuVirtualAddress) {
        return STATUS_UNSUCCESSFUL;
    }
    return pMapGpuVa->gdi->mapGpuVirtualAddress(pMapGpuVa->mapGpuVirtualAddressParams);
}
uint64_t MockGmmClientContextBase::freeGpuVirtualAddress(FreeGpuVirtualAddressGmm *pFreeGpuVa) {
    freeGpuVirtualAddressCalled++;
    freeGpuVirtualAddressBaseAddressPassed = pFreeGpuVa->baseAddress;
    freeGpuVirtualAddressExplicitFreeRequiredPassed = pFreeGpuVa->explicitFreeRequired;
    return freeGpuVirtualAddressStatusToReturn;
}
uint64_t MockGmmClientContextBase::reserveGpuVirtualAddress(ReserveGpuVirtualAddressGmm *pReserveGpuVa) {
    reserveGpuVirtualAddressCalled++;
    return pReserveGpuVa->gdi->reserveGpuVirtualAddress(pReserveGpuVa->reserveGpuVirtualAddressParams);
}
uint64_t MockGmmClientContextBase::freeReservedGpuVirtualAddress(FreeReservedGpuVirtualAddressGmm *pFreeReservedGpuVa) {
    freeReservedGpuVirtualAddressCalled++;
    return pFreeReservedGpuVa->gdi->freeGpuVirtualAddress(pFreeReservedGpuVa->freeGpuVirtualAddressParams);
}
long MockGmmClientContextBase::deallocate2(DeallocateGmm *deallocateGmm) {
    return deallocateGmm->gdi->destroyAllocation2(deallocateGmm->destroyAllocation2);
}
} // namespace NEO
