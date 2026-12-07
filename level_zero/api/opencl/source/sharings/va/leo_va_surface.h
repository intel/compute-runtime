/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/sharings/leo_sharing.h"
#include "level_zero/api/opencl/source/sharings/va/leo_va_sharing_functions.h"

namespace NEO {
namespace LEO {

class Context;
class Image;

class VASurface : public SharingHandler {
  public:
    static Image *createSharedVaSurface(Context *context, VASharingFunctions *sharingFunctions,
                                        cl_mem_flags flags, VASurfaceID *surface, cl_uint plane,
                                        cl_int *errcodeRet);

    void getMemObjectInfo(size_t &paramValueSize, void *&paramValue) override;

    static bool validate(cl_mem_flags flags, cl_uint plane);
    static bool isSupportedFourCCTwoPlaneFormat(uint32_t fourcc);
    static bool isSupportedFourCCThreePlaneFormat(uint32_t fourcc);
    static bool isSupportedPackedFormat(uint32_t fourcc);

  protected:
    VASurface(VASharingFunctions *sharingFunctions, VASurfaceID surfaceId, bool interopUserSync)
        : sharingFunctions(sharingFunctions), surfaceId(surfaceId), interopUserSync(interopUserSync) {}

    void synchronizeObject(UpdateData &updateData) override;

    VASharingFunctions *sharingFunctions = nullptr;
    VASurfaceID surfaceId;
    VASurfaceID *surfaceIdPtr = &surfaceId;
    bool interopUserSync;
};

} // namespace LEO
} // namespace NEO
