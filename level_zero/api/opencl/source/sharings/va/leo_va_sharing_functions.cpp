/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "leo_va_sharing_functions.h"

#include "shared/source/debug_settings/debug_settings_manager.h"
#include "shared/source/os_interface/os_library.h"

#include "level_zero/api/opencl/source/sharings/leo_sharing_factory.h"
#include "level_zero/api/opencl/source/sharings/va/leo_va_surface.h"

#include <algorithm>
#include <dlfcn.h>
#include <memory>

namespace Os {
extern const char *libvaDllName;
}

namespace NEO {
namespace LEO {

const uint32_t VASharingFunctions::sharingId = SharingType::VA_SHARING;

std::function<void *(const char *, int)> VASharingFunctions::fdlopen = dlopen;
std::function<void *(void *handle, const char *symbol)> VASharingFunctions::fdlsym = dlsym;
std::function<int(void *handle)> VASharingFunctions::fdlclose = dlclose;

VASharingFunctions::VASharingFunctions(VADisplay vaDisplay) : vaDisplay(vaDisplay) {
    this->initFunctions();
}

VASharingFunctions::~VASharingFunctions() {
    if (this->libHandle != nullptr) {
        fdlclose(this->libHandle);
    }
}

bool VASharingFunctions::isVaLibraryAvailable() {
    auto lib = fdlopen(Os::libvaDllName, RTLD_LAZY);
    if (lib) {
        fdlclose(lib);
        return true;
    }
    return false;
}

void VASharingFunctions::initFunctions() {
    if (debugManager.flags.EnableVaLibCalls.get() == 0) {
        return;
    }

    this->libHandle = fdlopen(Os::libvaDllName, RTLD_LAZY);
    if (!this->libHandle) {
        this->vaDisplayIsValidPFN = nullptr;
        return;
    }

    auto loadSymbol = [this](const char *name) { return ConvertibleProcAddr{fdlsym(this->libHandle, name)}; };
    this->vaDisplayIsValidPFN = loadSymbol("vaDisplayIsValid");
    this->vaDeriveImagePFN = loadSymbol("vaDeriveImage");
    this->vaDestroyImagePFN = loadSymbol("vaDestroyImage");
    this->vaSyncSurfacePFN = loadSymbol("vaSyncSurface");
    this->vaGetLibFuncPFN = loadSymbol("vaGetLibFunc");
    this->vaExtGetSurfaceHandlePFN = ConvertibleProcAddr{this->getLibFunc("DdiMedia_ExtGetSurfaceHandle")};
    this->vaExportSurfaceHandlePFN = loadSymbol("vaExportSurfaceHandle");
    this->vaQueryImageFormatsPFN = loadSymbol("vaQueryImageFormats");
    this->vaMaxNumImageFormatsPFN = loadSymbol("vaMaxNumImageFormats");
}

void VASharingFunctions::querySupportedVaImageFormats() {
    int maxFormats = this->maxNumImageFormats();
    if (maxFormats <= 0) {
        return;
    }

    auto allVaFormats = std::make_unique_for_overwrite<VAImageFormat[]>(maxFormats);
    if (this->queryImageFormats(allVaFormats.get(), &maxFormats) != VA_STATUS_SUCCESS) {
        return;
    }

    for (int i = 0; i < maxFormats; i++) {
        const auto &vaFormat = allVaFormats[i];
        if (VASurface::isSupportedFourCCTwoPlaneFormat(vaFormat.fourcc)) {
            this->supported2PlaneFormats.push_back(vaFormat);
        } else if (VASurface::isSupportedFourCCThreePlaneFormat(vaFormat.fourcc)) {
            this->supported3PlaneFormats.push_back(vaFormat);
        } else if (VASurface::isSupportedPackedFormat(vaFormat.fourcc)) {
            this->supportedPackedFormats.push_back(vaFormat);
        }
    }
}

cl_int VASharingFunctions::getSupportedFormats(cl_mem_flags flags,
                                               cl_mem_object_type imageType,
                                               cl_uint plane,
                                               cl_uint numEntries,
                                               VAImageFormat *formats,
                                               cl_uint *numImageFormats) const {
    if (flags != CL_MEM_READ_ONLY && flags != CL_MEM_WRITE_ONLY && flags != CL_MEM_READ_WRITE &&
        flags != CL_MEM_KERNEL_READ_AND_WRITE) {
        return CL_INVALID_VALUE;
    }

    if (imageType != CL_MEM_OBJECT_IMAGE2D || plane > 2) {
        return CL_SUCCESS;
    }

    size_t availableFormatsCount = 0u;
    size_t remainingEntries = numEntries;
    auto appendFormats = [&](const std::vector<VAImageFormat> &formatList) {
        availableFormatsCount += formatList.size();
        if (formats != nullptr) {
            const auto elementsToCopy = std::min(remainingEntries, formatList.size());
            formats = std::copy_n(formatList.begin(), elementsToCopy, formats);
            remainingEntries -= elementsToCopy;
        }
    };

    if (plane == 2) {
        appendFormats(this->supported3PlaneFormats);
    } else {
        appendFormats(this->supported2PlaneFormats);
        appendFormats(this->supported3PlaneFormats);
        appendFormats(this->supportedPackedFormats);
    }

    if (numImageFormats != nullptr) {
        *numImageFormats = static_cast<cl_uint>(availableFormatsCount);
    }

    return CL_SUCCESS;
}

} // namespace LEO
} // namespace NEO
