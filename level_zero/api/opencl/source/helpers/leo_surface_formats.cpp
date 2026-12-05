/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/helpers/leo_surface_formats.h"

#include "shared/source/gmm_helper/gmm_format.h"

#include "level_zero/api/opencl/source/helpers/leo_cl_validators.h"

#include <algorithm>
#include <array>

namespace NEO {
namespace LEO {

namespace {

template <typename T, size_t... sizes>
consteval auto concat(const std::array<T, sizes> &...arrays) {
    std::array<T, (sizes + ...)> result{};
    auto output = result.begin();
    ((output = std::ranges::copy(arrays, output).out), ...);
    return result;
}

// clang-format off
constexpr auto commonFormats = std::to_array<ClSurfaceFormatInfo>({
    {{CL_RGBA,            CL_UNORM_INT8},     {GmmFormat::r8g8b8a8Unorm,            GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UNORM          , 0, 4, 1, 4}},
    {{CL_RGBA,            CL_UNORM_INT16},    {GmmFormat::r16g16b16a16Unorm,        GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_UNORM      , 0, 4, 2, 8}},
    {{CL_RGBA,            CL_SIGNED_INT8},    {GmmFormat::r8g8b8a8Sint,             GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_SINT           , 0, 4, 1, 4}},
    {{CL_RGBA,            CL_SIGNED_INT16},   {GmmFormat::r16g16b16a16Sint,         GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_SINT       , 0, 4, 2, 8}},
    {{CL_RGBA,            CL_SIGNED_INT32},   {GmmFormat::r32g32b32a32Sint,         GFX3DSTATE_SURFACEFORMAT_R32G32B32A32_SINT       , 0, 4, 4, 16}},
    {{CL_RGBA,            CL_UNSIGNED_INT8},  {GmmFormat::r8g8b8a8Uint,             GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UINT           , 0, 4, 1, 4}},
    {{CL_RGBA,            CL_UNSIGNED_INT16}, {GmmFormat::r16g16b16a16Uint,         GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_UINT       , 0, 4, 2, 8}},
    {{CL_RGBA,            CL_UNSIGNED_INT32}, {GmmFormat::r32g32b32a32Uint,         GFX3DSTATE_SURFACEFORMAT_R32G32B32A32_UINT       , 0, 4, 4, 16}},
    {{CL_RGBA,            CL_HALF_FLOAT},     {GmmFormat::r16g16b16a16Float,        GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_FLOAT      , 0, 4, 2, 8}},
    {{CL_RGBA,            CL_FLOAT},          {GmmFormat::r32g32b32a32Float,        GFX3DSTATE_SURFACEFORMAT_R32G32B32A32_FLOAT      , 0, 4, 4, 16}},
    {{CL_BGRA,            CL_UNORM_INT8},     {GmmFormat::b8g8r8a8Unorm,            GFX3DSTATE_SURFACEFORMAT_B8G8R8A8_UNORM          , 0, 4, 1, 4}},
    {{CL_R,               CL_FLOAT},          {GmmFormat::r32Float,                 GFX3DSTATE_SURFACEFORMAT_R32_FLOAT               , 0, 1, 4, 4}},
    {{CL_R,               CL_UNORM_INT8},     {GmmFormat::r8Unorm,                  GFX3DSTATE_SURFACEFORMAT_R8_UNORM                , 0, 1, 1, 1}},
    {{CL_R,               CL_UNORM_INT16},    {GmmFormat::r16Unorm,                 GFX3DSTATE_SURFACEFORMAT_R16_UNORM               , 0, 1, 2, 2}},
    {{CL_R,               CL_SIGNED_INT8},    {GmmFormat::r8Sint,                   GFX3DSTATE_SURFACEFORMAT_R8_SINT                 , 0, 1, 1, 1}},
    {{CL_R,               CL_SIGNED_INT16},   {GmmFormat::r16Sint,                  GFX3DSTATE_SURFACEFORMAT_R16_SINT                , 0, 1, 2, 2}},
    {{CL_R,               CL_SIGNED_INT32},   {GmmFormat::r32Sint,                  GFX3DSTATE_SURFACEFORMAT_R32_SINT                , 0, 1, 4, 4}},
    {{CL_R,               CL_UNSIGNED_INT8},  {GmmFormat::r8Uint,                   GFX3DSTATE_SURFACEFORMAT_R8_UINT                 , 0, 1, 1, 1}},
    {{CL_R,               CL_UNSIGNED_INT16}, {GmmFormat::r16Uint,                  GFX3DSTATE_SURFACEFORMAT_R16_UINT                , 0, 1, 2, 2}},
    {{CL_R,               CL_UNSIGNED_INT32}, {GmmFormat::r32Uint,                  GFX3DSTATE_SURFACEFORMAT_R32_UINT                , 0, 1, 4, 4}},
    {{CL_R,               CL_HALF_FLOAT},     {GmmFormat::r16Float,                 GFX3DSTATE_SURFACEFORMAT_R16_FLOAT               , 0, 1, 2, 2}},
    {{CL_A,               CL_UNORM_INT8},     {GmmFormat::a8Unorm,                  GFX3DSTATE_SURFACEFORMAT_A8_UNORM                , 0, 1, 1, 1}},
    {{CL_RG,              CL_UNORM_INT8},     {GmmFormat::r8g8Unorm,                GFX3DSTATE_SURFACEFORMAT_R8G8_UNORM              , 0, 2, 1, 2}},
    {{CL_RG,              CL_UNORM_INT16},    {GmmFormat::r16g16Unorm,              GFX3DSTATE_SURFACEFORMAT_R16G16_UNORM            , 0, 2, 2, 4}},
    {{CL_RG,              CL_SIGNED_INT8},    {GmmFormat::r8g8Sint,                 GFX3DSTATE_SURFACEFORMAT_R8G8_SINT               , 0, 2, 1, 2}},
    {{CL_RG,              CL_SIGNED_INT16},   {GmmFormat::r16g16Sint,               GFX3DSTATE_SURFACEFORMAT_R16G16_SINT             , 0, 2, 2, 4}},
    {{CL_RG,              CL_SIGNED_INT32},   {GmmFormat::r32g32Sint,               GFX3DSTATE_SURFACEFORMAT_R32G32_SINT             , 0, 2, 4, 8}},
    {{CL_RG,              CL_UNSIGNED_INT8},  {GmmFormat::r8g8Uint,                 GFX3DSTATE_SURFACEFORMAT_R8G8_UINT               , 0, 2, 1, 2}},
    {{CL_RG,              CL_UNSIGNED_INT16}, {GmmFormat::r16g16Uint,               GFX3DSTATE_SURFACEFORMAT_R16G16_UINT             , 0, 2, 2, 4}},
    {{CL_RG,              CL_UNSIGNED_INT32}, {GmmFormat::r32g32Uint,               GFX3DSTATE_SURFACEFORMAT_R32G32_UINT             , 0, 2, 4, 8}},
    {{CL_RG,              CL_HALF_FLOAT},     {GmmFormat::r16g16Float,              GFX3DSTATE_SURFACEFORMAT_R16G16_FLOAT            , 0, 2, 2, 4}},
    {{CL_RG,              CL_FLOAT},          {GmmFormat::r32g32Float,              GFX3DSTATE_SURFACEFORMAT_R32G32_FLOAT            , 0, 2, 4, 8}},
    {{CL_R,               CL_SNORM_INT8},     {GmmFormat::r8Snorm,                  GFX3DSTATE_SURFACEFORMAT_R8_SNORM                , 0, 1, 1, 1}},
    {{CL_R,               CL_SNORM_INT16},    {GmmFormat::r16Snorm,                 GFX3DSTATE_SURFACEFORMAT_R16_SNORM               , 0, 1, 2, 2}},
    {{CL_RG,              CL_SNORM_INT8},     {GmmFormat::r8g8Snorm,                GFX3DSTATE_SURFACEFORMAT_R8G8_SNORM              , 0, 2, 1, 2}},
    {{CL_RG,              CL_SNORM_INT16},    {GmmFormat::r16g16Snorm,              GFX3DSTATE_SURFACEFORMAT_R16G16_SNORM            , 0, 2, 2, 4}},
    {{CL_RGBA,            CL_SNORM_INT8},     {GmmFormat::r8g8b8a8Snorm,            GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_SNORM          , 0, 4, 1, 4}},
    {{CL_RGBA,            CL_SNORM_INT16},    {GmmFormat::r16g16b16a16Snorm,        GFX3DSTATE_SURFACEFORMAT_R16G16B16A16_SNORM      , 0, 4, 2, 8}}});

constexpr auto readOnlyExtraFormats = std::to_array<ClSurfaceFormatInfo>({
    {{CL_INTENSITY,       CL_UNORM_INT8},     {GmmFormat::generic8bit,              GFX3DSTATE_SURFACEFORMAT_I8_UNORM                , 0, 1, 1, 1}},
    {{CL_INTENSITY,       CL_UNORM_INT16},    {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_I16_UNORM               , 0, 1, 2, 2}},
    {{CL_INTENSITY,       CL_HALF_FLOAT},     {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_I16_FLOAT               , 0, 1, 2, 2}},
    {{CL_INTENSITY,       CL_FLOAT},          {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_I32_FLOAT               , 0, 1, 4, 4}},
    {{CL_LUMINANCE,       CL_UNORM_INT8},     {GmmFormat::generic8bit,              GFX3DSTATE_SURFACEFORMAT_L8_UNORM                , 0, 1, 1, 1}},
    {{CL_LUMINANCE,       CL_UNORM_INT16},    {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_L16_UNORM               , 0, 1, 2, 2}},
    {{CL_LUMINANCE,       CL_HALF_FLOAT},     {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_L16_FLOAT               , 0, 1, 2, 2}},
    {{CL_LUMINANCE,       CL_FLOAT},          {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_L32_FLOAT               , 0, 1, 4, 4}},
    {{CL_A,               CL_UNORM_INT16},    {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_A16_UNORM               , 0, 1, 2, 2}},
    {{CL_A,               CL_HALF_FLOAT},     {GmmFormat::generic16bit,             GFX3DSTATE_SURFACEFORMAT_A16_FLOAT               , 0, 1, 2, 2}},
    {{CL_A,               CL_FLOAT},          {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_A32_FLOAT               , 0, 1, 4, 4}}});

constexpr auto srgbFormats = std::to_array<ClSurfaceFormatInfo>({
    {{CL_sRGBA,           CL_UNORM_INT8},     {GmmFormat::r8g8b8a8UnormSrgb,        GFX3DSTATE_SURFACEFORMAT_R8G8B8A8_UNORM_SRGB     , 0, 4, 1, 4}},
    {{CL_sBGRA,           CL_UNORM_INT8},     {GmmFormat::b8g8r8a8UnormSrgb,        GFX3DSTATE_SURFACEFORMAT_B8G8R8A8_UNORM_SRGB     , 0, 4, 1, 4}}});

constexpr auto depthFormats = std::to_array<ClSurfaceFormatInfo>({
    {{ CL_DEPTH,          CL_FLOAT},          {GmmFormat::r32Float,                 GFX3DSTATE_SURFACEFORMAT_R32_FLOAT               , 0, 1, 4, 4}},
    {{ CL_DEPTH,          CL_UNORM_INT16},    {GmmFormat::r16Unorm,                 GFX3DSTATE_SURFACEFORMAT_R16_UNORM               , 0, 1, 2, 2}}});

constexpr auto depthStencilFormats = std::to_array<ClSurfaceFormatInfo>({
    {{ CL_DEPTH_STENCIL,  CL_UNORM_INT24},    {GmmFormat::generic32bit,             GFX3DSTATE_SURFACEFORMAT_R24_UNORM_X8_TYPELESS   , 0, 1, 4, 4}},
    {{ CL_DEPTH_STENCIL,  CL_FLOAT},          {GmmFormat::r32g32Float,              GFX3DSTATE_SURFACEFORMAT_R32_FLOAT_X8X24_TYPELESS, 0, 2, 4, 8}}});

constexpr auto packedYuvFormats = std::to_array<ClSurfaceFormatInfo>({
    {{CL_YUYV_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbNormal,              GFX3DSTATE_SURFACEFORMAT_YCRCB_NORMAL            , 0, 2, 1, 2}},
    {{CL_UYVY_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbSwapy,               GFX3DSTATE_SURFACEFORMAT_YCRCB_SWAPY             , 0, 2, 1, 2}},
    {{CL_YVYU_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbSwapuv,              GFX3DSTATE_SURFACEFORMAT_YCRCB_SWAPUV            , 0, 2, 1, 2}},
    {{CL_VYUY_INTEL,      CL_UNORM_INT8},     {GmmFormat::ycrcbSwapuvy,             GFX3DSTATE_SURFACEFORMAT_YCRCB_SWAPUVY           , 0, 2, 1, 2}}});

constexpr auto planarYuvFormats = std::to_array<ClSurfaceFormatInfo>({
    {{CL_NV12_INTEL,      CL_UNORM_INT8},     {GmmFormat::nv12,                     GFX3DSTATE_SURFACEFORMAT_PLANAR_420_8            , 0, 1, 1, 1}}});
// clang-format on

constexpr auto readOnlyFormats = concat(commonFormats, readOnlyExtraFormats, srgbFormats);
constexpr auto readOnlyDepthFormats = concat(depthFormats, depthStencilFormats);

} // namespace

std::span<const ClSurfaceFormatInfo> SurfaceFormats::readOnly() noexcept {
    return readOnlyFormats;
}

std::span<const ClSurfaceFormatInfo> SurfaceFormats::writeOnly() noexcept {
    return commonFormats;
}

std::span<const ClSurfaceFormatInfo> SurfaceFormats::readWrite() noexcept {
    return commonFormats;
}

std::span<const ClSurfaceFormatInfo> SurfaceFormats::packedYuv() noexcept {
    return packedYuvFormats;
}

std::span<const ClSurfaceFormatInfo> SurfaceFormats::planarYuv() noexcept {
    return planarYuvFormats;
}

std::span<const ClSurfaceFormatInfo> SurfaceFormats::readOnlyDepth() noexcept {
    return readOnlyDepthFormats;
}

std::span<const ClSurfaceFormatInfo> SurfaceFormats::readWriteDepth() noexcept {
    return depthFormats;
}

std::span<const ClSurfaceFormatInfo> SurfaceFormats::surfaceFormats(cl_mem_flags flags, const cl_image_format *imageFormat) noexcept {
    if (isNV12Image(imageFormat)) {
        return planarYuv();
    }
    if (isPackedYuvImage(imageFormat)) {
        return packedYuv();
    }
    const bool readOnlyAccess = (flags & CL_MEM_READ_ONLY) != 0;
    if (isDepthFormat(*imageFormat)) {
        return readOnlyAccess ? readOnlyDepth() : readWriteDepth();
    }
    if (readOnlyAccess) {
        return readOnly();
    }
    return (flags & CL_MEM_WRITE_ONLY) ? writeOnly() : readWrite();
}

} // namespace LEO
} // namespace NEO
