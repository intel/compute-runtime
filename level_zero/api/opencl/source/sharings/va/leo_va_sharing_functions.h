/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "shared/source/utilities/mockable_virtual_defaults.h"

#include "level_zero/api/opencl/source/sharings/leo_sharing.h"
#include "level_zero/api/opencl/source/sharings/va/leo_va_sharing_defines.h"
#include <level_zero/ze_api.h>

#include <functional>
#include <mutex>
#include <vector>

namespace NEO {
namespace LEO {

class VASharingFunctions : public SharingFunctions {
  public:
    explicit VASharingFunctions(VADisplay vaDisplay);
    ~VASharingFunctions() override;

    static const uint32_t sharingId;

    MOCKABLE_VIRTUAL bool isValidVaDisplay() {
        return this->vaDisplayIsValidPFN(this->vaDisplay) == 1;
    }

    MOCKABLE_VIRTUAL VAStatus deriveImage(VASurfaceID vaSurface, VAImage *vaImage) {
        return this->vaDeriveImagePFN(this->vaDisplay, vaSurface, vaImage);
    }

    MOCKABLE_VIRTUAL VAStatus destroyImage(VAImageID vaImageId) {
        return this->vaDestroyImagePFN(this->vaDisplay, vaImageId);
    }

    MOCKABLE_VIRTUAL VAStatus extGetSurfaceHandle(VASurfaceID *vaSurface, unsigned int *handleId) {
        return this->vaExtGetSurfaceHandlePFN(this->vaDisplay, vaSurface, handleId);
    }

    MOCKABLE_VIRTUAL VAStatus exportSurfaceHandle(VASurfaceID vaSurface, uint32_t memType, uint32_t flags, void *descriptor) {
        return this->vaExportSurfaceHandlePFN(this->vaDisplay, vaSurface, memType, flags, descriptor);
    }

    MOCKABLE_VIRTUAL VAStatus syncSurface(VASurfaceID vaSurface) {
        return this->vaSyncSurfacePFN(this->vaDisplay, vaSurface);
    }

    MOCKABLE_VIRTUAL VAStatus queryImageFormats(VAImageFormat *formatList, int *numFormats) {
        return this->vaQueryImageFormatsPFN(this->vaDisplay, formatList, numFormats);
    }

    MOCKABLE_VIRTUAL int maxNumImageFormats() {
        if (this->vaMaxNumImageFormatsPFN) {
            return this->vaMaxNumImageFormatsPFN(this->vaDisplay);
        }
        return 0;
    }

    void querySupportedVaImageFormats();

    cl_int getSupportedFormats(cl_mem_flags flags,
                               cl_mem_object_type imageType,
                               cl_uint plane,
                               cl_uint numEntries,
                               VAImageFormat *formats,
                               cl_uint *numImageFormats) const;

    static std::function<void *(const char *, int)> fdlopen;
    static std::function<void *(void *handle, const char *symbol)> fdlsym;
    static std::function<int(void *handle)> fdlclose;

    static bool isVaLibraryAvailable();

    std::mutex mutex;

  protected:
    void initFunctions();
    void *getLibFunc(const char *func) {
        if (this->vaGetLibFuncPFN) {
            return this->vaGetLibFuncPFN(this->vaDisplay, func);
        }
        return nullptr;
    }

    void *libHandle = nullptr;
    VADisplay vaDisplay = nullptr;
    VADisplayIsValidPFN vaDisplayIsValidPFN = [](VADisplay vaDisplay) { return 0; };
    VADeriveImagePFN vaDeriveImagePFN = nullptr;
    VADestroyImagePFN vaDestroyImagePFN = nullptr;
    VASyncSurfacePFN vaSyncSurfacePFN = nullptr;
    VAExtGetSurfaceHandlePFN vaExtGetSurfaceHandlePFN = nullptr;
    VAExportSurfaceHandlePFN vaExportSurfaceHandlePFN = nullptr;
    VAGetLibFuncPFN vaGetLibFuncPFN = nullptr;
    VAQueryImageFormatsPFN vaQueryImageFormatsPFN = nullptr;
    VAMaxNumImageFormatsPFN vaMaxNumImageFormatsPFN = nullptr;

    std::vector<VAImageFormat> supportedPackedFormats;
    std::vector<VAImageFormat> supported2PlaneFormats;
    std::vector<VAImageFormat> supported3PlaneFormats;
};

} // namespace LEO
} // namespace NEO
