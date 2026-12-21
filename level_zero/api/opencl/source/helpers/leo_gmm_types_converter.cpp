/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/helpers/leo_gmm_types_converter.h"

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
        return gmmCubeFaceNegX;
    case GL_TEXTURE_CUBE_MAP_POSITIVE_X:
        return gmmCubeFacePosX;
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Y:
        return gmmCubeFaceNegY;
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Y:
        return gmmCubeFacePosY;
    case GL_TEXTURE_CUBE_MAP_NEGATIVE_Z:
        return gmmCubeFaceNegZ;
    case GL_TEXTURE_CUBE_MAP_POSITIVE_Z:
        return gmmCubeFacePosZ;
    default:
        return gmmNoCubeMap;
    }
}

} // namespace LEO
} // namespace NEO
