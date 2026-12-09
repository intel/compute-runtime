/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "shared/source/gmm_helper/gmm_lib.h"
#include "shared/source/helpers/image_plane.h"
#include "shared/test/common/test_macros/test.h"

#include "level_zero/api/opencl/source/helpers/leo_gmm_types_converter.h"

namespace NEO {
namespace LEO {
namespace ult {

constexpr uint32_t glTextureCubeMapPositiveX = 0x8515;
constexpr uint32_t glTextureCubeMapNegativeX = 0x8516;
constexpr uint32_t glTextureCubeMapPositiveY = 0x8517;
constexpr uint32_t glTextureCubeMapNegativeY = 0x8518;
constexpr uint32_t glTextureCubeMapPositiveZ = 0x8519;
constexpr uint32_t glTextureCubeMapNegativeZ = 0x851A;
constexpr uint32_t glTexture2d = 0x0DE1;
constexpr uint32_t glTexture3d = 0x806F;

TEST(GmmTypesConverterConvertPlaneTests, givenPlaneUVWhenConvertPlaneThenReturnsPlaneU) {
    EXPECT_EQ(ImagePlane::planeU, GmmTypesConverter::convertPlane(ImagePlane::planeUV));
}

TEST(GmmTypesConverterConvertPlaneTests, givenAnyOtherPlaneWhenConvertPlaneThenReturnsSamePlane) {
    EXPECT_EQ(ImagePlane::noPlane, GmmTypesConverter::convertPlane(ImagePlane::noPlane));
    EXPECT_EQ(ImagePlane::planeY, GmmTypesConverter::convertPlane(ImagePlane::planeY));
    EXPECT_EQ(ImagePlane::planeU, GmmTypesConverter::convertPlane(ImagePlane::planeU));
    EXPECT_EQ(ImagePlane::planeV, GmmTypesConverter::convertPlane(ImagePlane::planeV));
}

TEST(GmmTypesConverterCubeFaceTests, givenCubeMapTargetsWhenGetCubeFaceIndexThenReturnsMatchingFace) {
    EXPECT_EQ(__GMM_CUBE_FACE_NEG_X, GmmTypesConverter::getCubeFaceIndex(glTextureCubeMapNegativeX));
    EXPECT_EQ(__GMM_CUBE_FACE_POS_X, GmmTypesConverter::getCubeFaceIndex(glTextureCubeMapPositiveX));
    EXPECT_EQ(__GMM_CUBE_FACE_NEG_Y, GmmTypesConverter::getCubeFaceIndex(glTextureCubeMapNegativeY));
    EXPECT_EQ(__GMM_CUBE_FACE_POS_Y, GmmTypesConverter::getCubeFaceIndex(glTextureCubeMapPositiveY));
    EXPECT_EQ(__GMM_CUBE_FACE_NEG_Z, GmmTypesConverter::getCubeFaceIndex(glTextureCubeMapNegativeZ));
    EXPECT_EQ(__GMM_CUBE_FACE_POS_Z, GmmTypesConverter::getCubeFaceIndex(glTextureCubeMapPositiveZ));
}

TEST(GmmTypesConverterCubeFaceTests, givenNonCubeMapTargetWhenGetCubeFaceIndexThenReturnsNoCubeMap) {
    EXPECT_EQ(__GMM_NO_CUBE_MAP, GmmTypesConverter::getCubeFaceIndex(glTexture2d));
    EXPECT_EQ(__GMM_NO_CUBE_MAP, GmmTypesConverter::getCubeFaceIndex(glTexture3d));
    EXPECT_EQ(__GMM_NO_CUBE_MAP, GmmTypesConverter::getCubeFaceIndex(0u));
    EXPECT_EQ(__GMM_NO_CUBE_MAP, GmmTypesConverter::getCubeFaceIndex(glTextureCubeMapNegativeZ + 1u));
}

} // namespace ult
} // namespace LEO
} // namespace NEO
