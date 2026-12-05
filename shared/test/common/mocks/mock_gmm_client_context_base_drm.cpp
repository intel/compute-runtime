/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/test/common/mocks/mock_gmm_client_context_base.h"

namespace NEO {
uint64_t MockGmmClientContextBase::mapGpuVirtualAddress(MapGpuVirtualAddressGmm *pMapGpuVa) {
    mapGpuVirtualAddressCalled++;
    return 0;
}
uint64_t MockGmmClientContextBase::freeGpuVirtualAddress(FreeGpuVirtualAddressGmm *pFreeGpuVa) {
    freeGpuVirtualAddressCalled++;
    return freeGpuVirtualAddressStatusToReturn;
}
uint64_t MockGmmClientContextBase::reserveGpuVirtualAddress(ReserveGpuVirtualAddressGmm *pReserveGpuVa) {
    return 0;
}
uint64_t MockGmmClientContextBase::freeReservedGpuVirtualAddress(FreeReservedGpuVirtualAddressGmm *pFreeReservedGpuVa) {
    return 0;
}
long MockGmmClientContextBase::deallocate2(DeallocateGmm *deallocateGmm) {
    return 0;
}
} // namespace NEO
