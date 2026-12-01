/*
 * Copyright (C) 2023-2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/gmm_helper/gmm_lib.h"

namespace NEO {
class Gdi;
class GmmResourceInfo;

class MapGpuVirtualAddressGmm {
  public:
    MapGpuVirtualAddressGmm(D3DDDI_MAPGPUVIRTUALADDRESS *mapGpuVirtualAddressParams, GmmResourceInfo *resourceInfoHandle, D3DGPU_VIRTUAL_ADDRESS *outVirtualAddress, Gdi *gdi) : mapGpuVirtualAddressParams(mapGpuVirtualAddressParams), resourceInfoHandle(resourceInfoHandle), outVirtualAddress(outVirtualAddress), gdi(gdi) {}
    D3DDDI_MAPGPUVIRTUALADDRESS *mapGpuVirtualAddressParams;
    GmmResourceInfo *resourceInfoHandle;
    D3DGPU_VIRTUAL_ADDRESS *outVirtualAddress;
    Gdi *gdi;
};

class ReserveGpuVirtualAddressGmm {
  public:
    ReserveGpuVirtualAddressGmm(D3DDDI_RESERVEGPUVIRTUALADDRESS *reserveGpuVirtualAddressParams, Gdi *gdi) : reserveGpuVirtualAddressParams(reserveGpuVirtualAddressParams), gdi(gdi) {}
    D3DDDI_RESERVEGPUVIRTUALADDRESS *reserveGpuVirtualAddressParams;
    Gdi *gdi;
};

class FreeReservedGpuVirtualAddressGmm {
  public:
    FreeReservedGpuVirtualAddressGmm(const D3DKMT_FREEGPUVIRTUALADDRESS *freeGpuVirtualAddressParams, Gdi *gdi) : freeGpuVirtualAddressParams(freeGpuVirtualAddressParams), gdi(gdi) {}
    const D3DKMT_FREEGPUVIRTUALADDRESS *freeGpuVirtualAddressParams;
    Gdi *gdi;
};

class FreeGpuVirtualAddressGmm {
  public:
    FreeGpuVirtualAddressGmm(D3DKMT_HANDLE hAdapter, D3DGPU_VIRTUAL_ADDRESS baseAddress, D3DGPU_SIZE_T size, GmmResourceInfo *resourceInfoHandle, Gdi *gdi, bool explicitFreeRequired) : hAdapter(hAdapter), baseAddress(baseAddress), size(size), resourceInfoHandle(resourceInfoHandle), gdi(gdi), explicitFreeRequired(explicitFreeRequired) {}
    D3DKMT_HANDLE hAdapter;
    D3DGPU_VIRTUAL_ADDRESS baseAddress;
    D3DGPU_SIZE_T size;
    GmmResourceInfo *resourceInfoHandle;
    Gdi *gdi;
    bool explicitFreeRequired;
};

class DeallocateGmm {
  public:
    DeallocateGmm(D3DKMT_DESTROYALLOCATION2 *destroyAllocation2, Gdi *gdi) : destroyAllocation2(destroyAllocation2), gdi(gdi) {}
    D3DKMT_DESTROYALLOCATION2 *destroyAllocation2;
    Gdi *gdi;
};

} // namespace NEO
