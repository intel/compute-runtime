/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "leo_surface_formats.h"

#include "shared/source/gmm_helper/gmm_format.h"

#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"

namespace NEO {
namespace LEO {

// clang-format off
#define COMMONFORMATS \
    {{CL_RGBA,            CL_UNORM_INT8},     {GmmFormat::r8g8b8a8Unorm,            GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UNORM          , 0, 4, 1, 4}}, \
    {{CL_RGBA,            CL_UNORM_INT16},    {GmmFormat::r16g16b16a16Unorm,        GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_UNORM      , 0, 4, 2, 8}}, \
    {{CL_RGBA,            CL_SIGNED_INT8},    {GmmFormat::r8g8b8a8Sint,             GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_SINT           , 0, 4, 1, 4}}, \
    {{CL_RGBA,            CL_SIGNED_INT16},   {GmmFormat::r16g16b16a16Sint,         GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_SINT       , 0, 4, 2, 8}}, \
    {{CL_RGBA,            CL_SIGNED_INT32},   {GmmFormat::r32g32b32a32Sint,         GFX3DSTATE_SURFACEFORMAT_R32G32B32A32_SINT       , 0, 4, 4, 16}}, \
    {{CL_RGBA,            CL_UNSIGNED_INT8},  {GmmFormat::r8g8b8a8Uint,             GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UINT           , 0, 4, 1, 4}}, \
    {{CL_RGBA,            CL_UNSIGNED_INT16}, {GmmFormat::r16g16b16a16Uint,         GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_UINT       , 0, 4, 2, 8}}, \
    {{CL_RGBA,            CL_UNSIGNED_INT32}, {GmmFormat::r32g32b32a32Uint,         GFX3DSTATE_SURFACEFORMAT_R32G32B32A32_UINT       , 0, 4, 4, 16}}, \
    {{CL_RGBA,            CL_HALF_FLOAT},     {GmmFormat::r16g16b16a16Float,        GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_FLOAT      , 0, 4, 2, 8}}, \
    {{CL_RGBA,            CL_FLOAT},          {GmmFormat::r32g32b32a32Float,        GFX3DSTATE_SURFACEFORMAT_R32G32B32A32_FLOAT      , 0, 4, 4, 16}}, \
    {{CL_BGRA,            CL_UNORM_INT8},     {GmmFormat::b8g8r8a8Unorm,            GFX3DSTATE_SURFACEFORMAT_B8G8R8A8_UNORM          , 0, 4, 1, 4}}, \
    {{CL_R,               CL_FLOAT},          {GmmFormat::r32Float,                 GFX3DSTATE_SURFACEFORMAT_R32_FLOAT               , 0, 1, 4, 4}}, \
    {{CL_R,               CL_UNORM_INT8},     {GmmFormat::r8Unorm,                  GFX3DSTATE_SURFACEFORMAT_R8_UNORM                , 0, 1, 1, 1}}, \
    {{CL_R,               CL_UNORM_INT16},    {GmmFormat::r16Unorm,                 GFX3DSTATE_SURFACEFORMAT_R16_UNORM               , 0, 1, 2, 2}}, \
    {{CL_R,               CL_SIGNED_INT8},    {GmmFormat::r8Sint,                   GFX3DSTATE_SURFACEFORMAT_R8_SINT                 , 0, 1, 1, 1}}, \
    {{CL_R,               CL_SIGNED_INT16},   {GmmFormat::r16Sint,                  GFX3DSTATE_SURFACEFORMAT_R16_SINT                , 0, 1, 2, 2}}, \
    {{CL_R,               CL_SIGNED_INT32},   {GmmFormat::r32Sint,                  GFX3DSTATE_SURFACEFORMAT_R32_SINT                , 0, 1, 4, 4}}, \
    {{CL_R,               CL_UNSIGNED_INT8},  {GmmFormat::r8Uint,                   GFX3DSTATE_SURFACEFORMAT_R8_UINT                 , 0, 1, 1, 1}}, \
    {{CL_R,               CL_UNSIGNED_INT16}, {GmmFormat::r16Uint,                  GFX3DSTATE_SURFACEFORMAT_R16_UINT                , 0, 1, 2, 2}}, \
    {{CL_R,               CL_UNSIGNED_INT32}, {GmmFormat::r32Uint,                  GFX3DSTATE_SURFACEFORMAT_R32_UINT                , 0, 1, 4, 4}}, \
    {{CL_R,               CL_HALF_FLOAT},     {GmmFormat::r16Float,                 GFX3DSTATE_SURFACEFORMAT_R16_FLOAT               , 0, 1, 2, 2}}, \
    {{CL_A,               CL_UNORM_INT8},     {GmmFormat::a8Unorm,                  GFX3DSTATE_SURFACEFORMAT_A8_UNORM                , 0, 1, 1, 1}}, \
    {{CL_RG,              CL_UNORM_INT8},     {GmmFormat::r8g8Unorm,                GFX3DSTATE_SURFACEFORMAT_R8G8_UNORM              , 0, 2, 1, 2}}, \
    {{CL_RG,              CL_UNORM_INT16},    {GmmFormat::r16g16Unorm,              GFX3DSTATE_SURFACEFORMAT_R16G16_UNORM            , 0, 2, 2, 4}}, \
    {{CL_RG,              CL_SIGNED_INT8},    {GmmFormat::r8g8Sint,                 GFX3DSTATE_SURFACEFORMAT_R8G8_SINT               , 0, 2, 1, 2}}, \
    {{CL_RG,              CL_SIGNED_INT16},   {GmmFormat::r16g16Sint,               GFX3DSTATE_SURFACEFORMAT_R16G16_SINT             , 0, 2, 2, 4}}, \
    {{CL_RG,              CL_SIGNED_INT32},   {GmmFormat::r32g32Sint,               GFX3DSTATE_SURFACEFORMAT_R32G32_SINT             , 0, 2, 4, 8}}, \
    {{CL_RG,              CL_UNSIGNED_INT8},  {GmmFormat::r8g8Uint,                 GFX3DSTATE_SURFACEFORMAT_R8G8_UINT               , 0, 2, 1, 2}}, \
    {{CL_RG,              CL_UNSIGNED_INT16}, {GmmFormat::r16g16Uint,               GFX3DSTATE_SURFACEFORMAT_R16G16_UINT             , 0, 2, 2, 4}}, \
    {{CL_RG,              CL_UNSIGNED_INT32}, {GmmFormat::r32g32Uint,               GFX3DSTATE_SURFACEFORMAT_R32G32_UINT             , 0, 2, 4, 8}}, \
    {{CL_RG,              CL_HALF_FLOAT},     {GmmFormat::r16g16Float,              GFX3DSTATE_SURFACEFORMAT_R16G16_FLOAT            , 0, 2, 2, 4}}, \
    {{CL_RG,              CL_FLOAT},          {GmmFormat::r32g32Float,              GFX3DSTATE_SURFACEFORMAT_R32G32_FLOAT            , 0, 2, 4, 8}}, \
    {{CL_R,               CL_SNORM_INT8},     {GmmFormat::r8Snorm,                  GFX3DSTATE_SURFACEFORMAT_R8_SNORM                , 0, 1, 1, 1}}, \
    {{CL_R,               CL_SNORM_INT16},    {GmmFormat::r16Snorm,                 GFX3DSTATE_SURFACEFORMAT_R16_SNORM               , 0, 1, 2, 2}}, \
    {{CL_RG,              CL_SNORM_INT8},     {GmmFormat::r8g8Snorm,                GFX3DSTATE_SURFACEFORMAT_R8G8_SNORM              , 0, 2, 1, 2}}, \
    {{CL_RG,              CL_SNORM_INT16},    {GmmFormat::r16g16Snorm,              GFX3DSTATE_SURFACEFORMAT_R16G16_SNORM            , 0, 2, 2, 4}}, \
    {{CL_RGBA,            CL_SNORM_INT8},     {GmmFormat::r8g8b8a8Snorm,            GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_SNORM          , 0, 4, 1, 4}}, \
    {{CL_RGBA,            CL_SNORM_INT16},    {GmmFormat::r16g16b16a16Snorm,        GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_SNORM      , 0, 4, 2, 8}}

#define READONLYFORMATS \
    {{CL_INTENSITY,       CL_UNORM_INT8},     {GmmFormat::generic8bit,              GFX3DSTATE_SURFACEFORMAT_I8_UNORM                , 0, 1, 1, 1}}, \
    {{CL_INTENSITY,       CL_UNORM_INT16},    {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_I16_UNORM               , 0, 1, 2, 2}}, \
    {{CL_INTENSITY,       CL_HALF_FLOAT},     {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_I16_FLOAT               , 0, 1, 2, 2}}, \
    {{CL_INTENSITY,       CL_FLOAT},          {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_I32_FLOAT               , 0, 1, 4, 4}}, \
    {{CL_LUMINANCE,       CL_UNORM_INT8},     {GmmFormat::generic8bit,              GFX3DSTATE_SURFACEFORMAT_L8_UNORM                , 0, 1, 1, 1}}, \
    {{CL_LUMINANCE,       CL_UNORM_INT16},    {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_L16_UNORM               , 0, 1, 2, 2}}, \
    {{CL_LUMINANCE,       CL_HALF_FLOAT},     {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_L16_FLOAT               , 0, 1, 2, 2}}, \
    {{CL_LUMINANCE,       CL_FLOAT},          {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_L32_FLOAT               , 0, 1, 4, 4}}, \
    {{CL_A,               CL_UNORM_INT16},    {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_A16_UNORM               , 0, 1, 2, 2}}, \
    {{CL_A,               CL_HALF_FLOAT},     {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_A16_FLOAT               , 0, 1, 2, 2}}, \
    {{CL_A,               CL_FLOAT},          {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_A32_FLOAT               , 0, 1, 4, 4}}

#define SRGBFORMATS \
    {{CL_sRGBA,           CL_UNORM_INT8},     {GmmFormat::r8g8b8a8UnormSrgb,        GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UNORM_SRGB     , 0, 4, 1, 4}}, \
    {{CL_sBGRA,           CL_UNORM_INT8},     {GmmFormat::b8g8r8a8UnormSrgb,        GFX3DSTATE_SURFACEFORMAT_B8G8R8A8_UNORM_SRGB     , 0, 4, 1, 4}}

#define DEPTHFORMATS \
    {{ CL_DEPTH,          CL_FLOAT},          {GmmFormat::r32Float,                 GFX3DSTATE_SURFACEFORMAT_R32_FLOAT               , 0, 1, 4, 4}}, \
    {{ CL_DEPTH,          CL_UNORM_INT16},    {GmmFormat::r16Unorm,                 GFX3DSTATE_SURFACEFORMAT_R16_UNORM               , 0, 1, 2, 2}}

#define DEPTHSTENCILFORMATS \
    {{ CL_DEPTH_STENCIL,  CL_UNORM_INT24},    {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_R24_UNORM_X8_TYPELESS   , 0, 1, 4, 4}}, \
    {{ CL_DEPTH_STENCIL,  CL_FLOAT},          {GmmFormat::r32g32Float,              GFX3DSTATE_SURFACEFORMAT_R32_FLOAT_X8X24_TYPELESS, 0, 2, 4, 8}}

//Initialize this with the required formats first.
//Append the optional one later

    const ClSurfaceFormatInfo SurfaceFormats::readOnlySurfaceFormats[] = { COMMONFORMATS, READONLYFORMATS, SRGBFORMATS };

    const ClSurfaceFormatInfo SurfaceFormats::writeOnlySurfaceFormats[] = { COMMONFORMATS };

    const ClSurfaceFormatInfo SurfaceFormats::readWriteSurfaceFormats[] = { COMMONFORMATS };

    const ClSurfaceFormatInfo SurfaceFormats::packedYuvSurfaceFormats[] = {
        {{CL_YUYV_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbNormal,              GFX3DSTATE_SURFACEFORMAT_YCRCB_NORMAL            , 0, 2, 1, 2}},
        {{CL_UYVY_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbSwapy,               GFX3DSTATE_SURFACEFORMAT_YCRCB_SWAPY             , 0, 2, 1, 2}},
        {{CL_YVYU_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbSwapuv,              GFX3DSTATE_SURFACEFORMAT_YCRCB_SWAPUV            , 0, 2, 1, 2}},
        {{CL_VYUY_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbSwapuvy,             GFX3DSTATE_SURFACEFORMAT_YCRCB_SWAPUVY           , 0, 2, 1, 2}}
    };

    const ClSurfaceFormatInfo SurfaceFormats::planarYuvSurfaceFormats[] = {
        {{CL_NV12_INTEL,      CL_UNORM_INT8},     {GmmFormat::nv12,                     GFX3DSTATE_SURFACEFORMAT_PLANAR_420_8            , 0, 1, 1, 1}}
    };

    const ClSurfaceFormatInfo SurfaceFormats::packedSurfaceFormats[] = {
        {{CL_RGBA,            CL_UNORM_INT16},    {GmmFormat::y210,                     GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_UNORM      , 0, 4, 2, 8}},
        {{CL_RG,              CL_UNORM_INT16},    {GmmFormat::yuy22x1,                  GFX3DSTATE_SURFACEFORMAT_R10G10B10A2_UNORM       , 0, 2, 2, 4}}
    };

    const ClSurfaceFormatInfo SurfaceFormats::readOnlyDepthSurfaceFormats[] = { DEPTHFORMATS, DEPTHSTENCILFORMATS };

    const ClSurfaceFormatInfo SurfaceFormats::readWriteDepthSurfaceFormats[] = { DEPTHFORMATS };

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::readOnly() noexcept {
        return ArrayRef<const ClSurfaceFormatInfo>(readOnlySurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::writeOnly() noexcept {
        return ArrayRef<const ClSurfaceFormatInfo>(writeOnlySurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::readWrite() noexcept {
        return ArrayRef<const ClSurfaceFormatInfo>(readWriteSurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::packedYuv() noexcept {
        return ArrayRef<const ClSurfaceFormatInfo>(packedYuvSurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::planarYuv() noexcept {
        return ArrayRef<const ClSurfaceFormatInfo>(planarYuvSurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::packed() noexcept
    {
        return ArrayRef<const ClSurfaceFormatInfo>(packedSurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::readOnlyDepth() noexcept {
        return ArrayRef<const ClSurfaceFormatInfo>(readOnlyDepthSurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::readWriteDepth() noexcept {
        return ArrayRef<const ClSurfaceFormatInfo>(readWriteDepthSurfaceFormats);
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::surfaceFormats(cl_mem_flags flags) noexcept {
        if (flags & CL_MEM_READ_ONLY) {
            return readOnly();
        }
        else if (flags & CL_MEM_WRITE_ONLY) {
            return writeOnly();
        }
        else {
            return readWrite();
        }
    }

    ArrayRef<const ClSurfaceFormatInfo> SurfaceFormats::surfaceFormats(cl_mem_flags flags, const cl_image_format* imageFormat) noexcept {
        if (NEO::LEO::isNV12Image(imageFormat)) {
            return planarYuv();
        }
        else if (isPackedYuvImage(imageFormat)) {
            return packedYuv();
        }
        else if (isDepthFormat(*imageFormat)) {
            if (flags & CL_MEM_READ_ONLY) {
                return readOnlyDepth();
            }
            else {
                return readWriteDepth();
            }
        }
        else if (flags & CL_MEM_READ_ONLY) {
            return readOnly();
        }
        else if (flags & CL_MEM_WRITE_ONLY) {
            return writeOnly();
        }
        else {
            return readWrite();
        }
    }

// clang-format on

} // namespace LEO
} // namespace NEO
