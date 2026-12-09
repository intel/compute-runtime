/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/helpers/leo_gmm_types_converter.h"

#include "shared/source/gmm_helper/gmm_lib.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/source/os_interface/gl_wrapper.h"

#include "GL/glext.h"

namespace NEO {
namespace LEO {

ImagePlane GmmTypesConverter::convertPlane(ImagePlane imagePlane) {
    return imagePlane == ImagePlane::planeUV ? ImagePlane::planeU : imagePlane;
}

GmmCubeFace GmmTypesConverter::getCubeFaceIndex(uint32_t target) {
    switch (target) {
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_X:
        return __GMM_CUBE_FACE_NEG_X;
    case GL_TEXTURE_CUBE_MAP_POSITIVE_X:
        return __GMM_CUBE_FACE_POS_X;
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Y:
        return __GMM_CUBE_FACE_NEG_Y;
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Y:
        return __GMM_CUBE_FACE_POS_Y;
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Z:
        return __GMM_CUBE_FACE_NEG_Z;
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Z:
        return __GMM_CUBE_FACE_POS_Z;
    default:
        return __GMM_NO_CUBE_MAP;
    }
}

} // namespace LEO
} // namespace NEO
