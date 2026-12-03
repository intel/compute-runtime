/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "level_zero/api/opencl/source/mem_obj/leo_image.h"

#include "shared/source/built_ins/built_in_ops_base.h"
#include "shared/source/helpers/api_specific_config.h"
#include "shared/source/helpers/compiler_product_helper.h"
#include "shared/source/helpers/get_info.h"
#include "shared/source/memory_manager/graphics_allocation.h"
#include "shared/source/utilities/lookup_array.h"

#include "level_zero/api/opencl/source/cl_device/leo_cl_device.h"
#include "level_zero/api/opencl/source/context/leo_context.h"
#include "level_zero/api/opencl/source/helpers/image_enqueue_helpers.h"
#include "level_zero/api/opencl/source/helpers/leo_convert_color.h"
#include "level_zero/api/opencl/source/helpers/leo_get_info_status_mapper.h"
#include "level_zero/api/opencl/source/helpers/leo_surface_formats.h"
#include "level_zero/api/opencl/source/l0_dispatch/leo_l0_dispatch.h"
#include "level_zero/core/source/builtin/builtin_functions_lib.h"
#include "level_zero/core/source/cmdlist/cmdlist.h"
#include "level_zero/core/source/cmdlist/cmdlist_memory_copy_params.h"
#include "level_zero/core/source/device/device.h"
#include "level_zero/core/source/image/image_format_desc_helper.h"
#include "level_zero/core/source/image/image_imp.h"
#include "level_zero/core/source/image/internal_core_image_ext.h"
#include "level_zero/core/source/kernel/kernel.h"
#include <level_zero/ze_api.h>

#include "CL/cl_gl.h"

#include <algorithm>
#include <cstring>

namespace NEO {
namespace LEO {

namespace {

struct ImageTypeMapping {
    cl_mem_object_type clType;
    ze_image_type_t zeType;
    ImageType neoType;
};

constexpr std::array imageTypeMappings{
    ImageTypeMapping{CL_MEM_OBJECT_IMAGE1D, ZE_IMAGE_TYPE_1D, ImageType::image1D},
    ImageTypeMapping{CL_MEM_OBJECT_IMAGE1D_BUFFER, ZE_IMAGE_TYPE_BUFFER, ImageType::image1DBuffer},
    ImageTypeMapping{CL_MEM_OBJECT_IMAGE1D_ARRAY, ZE_IMAGE_TYPE_1DARRAY, ImageType::image1DArray},
    ImageTypeMapping{CL_MEM_OBJECT_IMAGE2D, ZE_IMAGE_TYPE_2D, ImageType::image2D},
    ImageTypeMapping{CL_MEM_OBJECT_IMAGE2D_ARRAY, ZE_IMAGE_TYPE_2DARRAY, ImageType::image2DArray},
    ImageTypeMapping{CL_MEM_OBJECT_IMAGE3D, ZE_IMAGE_TYPE_3D, ImageType::image3D},
};

constexpr cl_mem_object_type toClObjectType(ImageType imageType) {
    const auto it = std::ranges::find(imageTypeMappings, imageType, &ImageTypeMapping::neoType);
    UNRECOVERABLE_IF(it == imageTypeMappings.end());
    return it->clType;
}

constexpr LookupArray<cl_channel_order, ze_image_format_layout_t, 5> mediaLayouts({{{CL_NV12_INTEL, ZE_IMAGE_FORMAT_LAYOUT_NV12},
                                                                                    {CL_YUYV_INTEL, ZE_IMAGE_FORMAT_LAYOUT_YUYV},
                                                                                    {CL_VYUY_INTEL, ZE_IMAGE_FORMAT_LAYOUT_VYUY},
                                                                                    {CL_YVYU_INTEL, ZE_IMAGE_FORMAT_LAYOUT_YVYU},
                                                                                    {CL_UYVY_INTEL, ZE_IMAGE_FORMAT_LAYOUT_UYVY}}});

using Swizzles = std::array<ze_image_format_swizzle_t, 4>;

struct ChannelOrderFormat {
    Swizzles swizzles;
    uint32_t numChannels;
};

constexpr auto swizzleR = ZE_IMAGE_FORMAT_SWIZZLE_R;
constexpr auto swizzleG = ZE_IMAGE_FORMAT_SWIZZLE_G;
constexpr auto swizzleB = ZE_IMAGE_FORMAT_SWIZZLE_B;
constexpr auto swizzleA = ZE_IMAGE_FORMAT_SWIZZLE_A;
constexpr auto swizzleD = ZE_IMAGE_FORMAT_SWIZZLE_D;
constexpr auto swizzle0 = ZE_IMAGE_FORMAT_SWIZZLE_0;
constexpr auto swizzle1 = ZE_IMAGE_FORMAT_SWIZZLE_1;
constexpr auto swizzleUnknown = ZE_IMAGE_FORMAT_SWIZZLE_FORCE_UINT32;

constexpr LookupArray<cl_channel_order, ChannelOrderFormat, 16> channelOrderFormats({{
    {CL_R, {{swizzleR, swizzle0, swizzle0, swizzle1}, 1}},
    {CL_A, {{swizzle0, swizzle0, swizzle0, swizzleR}, 1}},
    {CL_RG, {{swizzleR, swizzleG, swizzle0, swizzle1}, 2}},
    {CL_RA, {{swizzleR, swizzle0, swizzle0, swizzleG}, 2}},
    {CL_RGB, {{swizzleR, swizzleG, swizzleB, swizzle1}, 3}},
    {CL_sRGB, {{swizzleR, swizzleG, swizzleB, swizzle1}, 3}},
    {CL_RGBA, {{swizzleR, swizzleG, swizzleB, swizzleA}, 4}},
    {CL_sRGBA, {{swizzleR, swizzleG, swizzleB, swizzleA}, 4}},
    {CL_BGRA, {{swizzleB, swizzleG, swizzleR, swizzleA}, 4}},
    {CL_sBGRA, {{swizzleB, swizzleG, swizzleR, swizzleA}, 4}},
    {CL_ARGB, {{swizzleA, swizzleR, swizzleG, swizzleB}, 4}},
    {CL_ABGR, {{swizzleA, swizzleB, swizzleG, swizzleR}, 4}},
    {CL_LUMINANCE, {{swizzleR, swizzleR, swizzleR, swizzle1}, 1}},
    {CL_INTENSITY, {{swizzleR, swizzleR, swizzleR, swizzleR}, 1}},
    {CL_DEPTH, {{swizzleD, swizzle0, swizzle0, swizzle1}, 1}},
    {CL_DEPTH_STENCIL, {{swizzleD, swizzle0, swizzle0, swizzle1}, 1}},
}});

constexpr ChannelOrderFormat unknownChannelOrderFormat{{swizzleUnknown, swizzleUnknown, swizzleUnknown, swizzleUnknown}, 1};

using LayoutsPerChannelCount = std::array<ze_image_format_layout_t, 4>;

struct ChannelTypeFormat {
    LayoutsPerChannelCount layouts;
    ze_image_format_type_t type;
};

constexpr LayoutsPerChannelCount layouts8{ZE_IMAGE_FORMAT_LAYOUT_8, ZE_IMAGE_FORMAT_LAYOUT_8_8, ZE_IMAGE_FORMAT_LAYOUT_8_8_8, ZE_IMAGE_FORMAT_LAYOUT_8_8_8_8};
constexpr LayoutsPerChannelCount layouts16{ZE_IMAGE_FORMAT_LAYOUT_16, ZE_IMAGE_FORMAT_LAYOUT_16_16, ZE_IMAGE_FORMAT_LAYOUT_16_16_16, ZE_IMAGE_FORMAT_LAYOUT_16_16_16_16};
constexpr LayoutsPerChannelCount layouts32{ZE_IMAGE_FORMAT_LAYOUT_32, ZE_IMAGE_FORMAT_LAYOUT_32_32, ZE_IMAGE_FORMAT_LAYOUT_32_32_32, ZE_IMAGE_FORMAT_LAYOUT_32_32_32_32};

constexpr LayoutsPerChannelCount packedLayout(ze_image_format_layout_t layout) {
    return {layout, layout, layout, layout};
}

constexpr LookupArray<cl_channel_type, ChannelTypeFormat, 21> channelTypeFormats({{
    {CL_UNSIGNED_INT8, {layouts8, ZE_IMAGE_FORMAT_TYPE_UINT}},
    {CL_SIGNED_INT8, {layouts8, ZE_IMAGE_FORMAT_TYPE_SINT}},
    {CL_UNORM_INT8, {layouts8, ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_SNORM_INT8, {layouts8, ZE_IMAGE_FORMAT_TYPE_SNORM}},
    {CL_UNSIGNED_INT16, {layouts16, ZE_IMAGE_FORMAT_TYPE_UINT}},
    {CL_SIGNED_INT16, {layouts16, ZE_IMAGE_FORMAT_TYPE_SINT}},
    {CL_UNORM_INT16, {layouts16, ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_SNORM_INT16, {layouts16, ZE_IMAGE_FORMAT_TYPE_SNORM}},
    {CL_HALF_FLOAT, {layouts16, ZE_IMAGE_FORMAT_TYPE_FLOAT}},
    {CL_UNSIGNED_INT32, {layouts32, ZE_IMAGE_FORMAT_TYPE_UINT}},
    {CL_SIGNED_INT32, {layouts32, ZE_IMAGE_FORMAT_TYPE_SINT}},
    {CL_FLOAT, {layouts32, ZE_IMAGE_FORMAT_TYPE_FLOAT}},
    {CL_UNORM_INT_101010_2, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_10_10_10_2), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_UNORM_INT24, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_32), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_UNORM_SHORT_565, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_5_6_5), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_UNORM_SHORT_555, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_5_5_5_1), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_NV12_INTEL, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_NV12), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_YUYV_INTEL, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_YUYV), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_VYUY_INTEL, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_VYUY), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_YVYU_INTEL, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_YVYU), ZE_IMAGE_FORMAT_TYPE_UNORM}},
    {CL_UYVY_INTEL, {packedLayout(ZE_IMAGE_FORMAT_LAYOUT_UYVY), ZE_IMAGE_FORMAT_TYPE_UNORM}},
}});

constexpr ChannelTypeFormat unknownChannelTypeFormat{packedLayout(ZE_IMAGE_FORMAT_LAYOUT_FORCE_UINT32), ZE_IMAGE_FORMAT_TYPE_FORCE_UINT32};

size_t calculateHostPtrOffsetInMipLevel(const ImageInfo &imgInfo, const std::array<size_t, 3> &origin, const MipLevelHostLayout &layout) {
    auto offset = imgInfo.surfaceFormat->imageElementSizeInBytes * origin[0];

    switch (imgInfo.imgDesc.imageType) {
    case ImageType::image1DArray:
        offset += layout.slicePitch * origin[1];
        break;
    case ImageType::image2D:
        offset += layout.rowPitch * origin[1];
        break;
    case ImageType::image2DArray:
    case ImageType::image3D:
        offset += layout.rowPitch * origin[1] + layout.slicePitch * origin[2];
        break;
    default:
        break;
    }
    return offset;
}

size_t calculateHostPtrSizeInMipLevel(const ImageInfo &imgInfo, const std::array<size_t, 3> &sizes, const MipLevelHostLayout &layout) {
    const size_t precedingRows = sizes[1] > 0u ? sizes[1] - 1u : 0u;
    const size_t precedingSlices = sizes[2] > 0u ? sizes[2] - 1u : 0u;
    return calculateHostPtrOffsetInMipLevel(imgInfo, {sizes[0], precedingRows, precedingSlices}, layout);
}

std::array<size_t, 3> getMipLevelHostSizes(const ImageDescriptor &imgDesc, uint32_t mipLevel) {
    auto getMipLevelDimension = [mipLevel](size_t baseDimension) {
        return std::max<size_t>(baseDimension >> mipLevel, 1u);
    };

    switch (imgDesc.imageType) {
    case ImageType::image1DArray:
        return {getMipLevelDimension(imgDesc.imageWidth), imgDesc.imageArraySize, 1u};
    case ImageType::image2DArray:
        return {getMipLevelDimension(imgDesc.imageWidth), getMipLevelDimension(imgDesc.imageHeight), imgDesc.imageArraySize};
    default:
        return {getMipLevelDimension(imgDesc.imageWidth), getMipLevelDimension(imgDesc.imageHeight), getMipLevelDimension(imgDesc.imageDepth)};
    }
}

} // namespace

Image::Image(Context *context, MemoryProperties &properties, cl_mem_flags flags, ze_image_handle_t imageHandle,
             void *cpuPtr, ze_image_handle_t baseImageHandle, bool externalHandle, cl_image_format originalFormat,
             cl_mem memObject)
    : MemObj(context, properties, flags, cpuPtr, externalHandle, MemObjType::image),
      imageHandle(imageHandle), baseImageHandle(baseImageHandle), originalFormat(originalFormat) {
    magic = objectMagic;
    if (auto parent = castToObject<MemObj>(memObject)) {
        // Image borrows the parent's storage, so the parent must outlive it.
        this->setAssociatedMemObject(parent);
    }
}

Image::~Image() {
    std::vector<ze_image_handle_t> imageHandlesToDestroy;
    if (!externalHandle) {
        imageHandlesToDestroy.reserve(this->perDeviceImageHandles.size() + 2);
        if (this->imageHandle) {
            imageHandlesToDestroy.push_back(this->imageHandle);
        }
        for (const auto &[rootDeviceIndex, handle] : this->perDeviceImageHandles) {
            imageHandlesToDestroy.push_back(handle);
        }
    }
    if (this->baseImageHandle) {
        imageHandlesToDestroy.push_back(this->baseImageHandle);
    }
    this->context->destroyImageHandles(std::move(imageHandlesToDestroy), this->associatedMemObject);
}

ze_image_type_t Image::clToL0ImageType(cl_mem_object_type clType) {
    const auto it = std::ranges::find(imageTypeMappings, clType, &ImageTypeMapping::clType);
    return it == imageTypeMappings.end() ? ZE_IMAGE_TYPE_FORCE_UINT32 : it->zeType;
}

bool Image::isSRGB(cl_channel_order clChannelOrder) {
    return clChannelOrder == CL_sRGB ||
           clChannelOrder == CL_sRGBA ||
           clChannelOrder == CL_sBGRA;
}

void Image::clToL0ImageFormat(ze_image_format_t &l0Format, cl_channel_order clChannelOrder, cl_channel_type clChannelType) {
    // Media layouts ignore the format type and the swizzles, the layout alone describes them.
    if (const auto mediaLayout = mediaLayouts.find(clChannelOrder)) {
        l0Format.layout = *mediaLayout;
        return;
    }

    const auto order = channelOrderFormats.find(clChannelOrder).value_or(unknownChannelOrderFormat);
    l0Format.x = order.swizzles[0];
    l0Format.y = order.swizzles[1];
    l0Format.z = order.swizzles[2];
    l0Format.w = order.swizzles[3];

    const auto type = channelTypeFormats.find(clChannelType).value_or(unknownChannelTypeFormat);
    l0Format.layout = type.layouts[order.numChannels - 1];
    l0Format.type = type.type;
}

const ClSurfaceFormatInfo *Image::getSurfaceFormatFromTable(cl_mem_flags flags, const cl_image_format *imageFormat) {
    std::span<const ClSurfaceFormatInfo> formats = SurfaceFormats::surfaceFormats(flags, imageFormat);

    for (auto &format : formats) {
        if (format.oclImageFormat.image_channel_data_type == imageFormat->image_channel_data_type &&
            format.oclImageFormat.image_channel_order == imageFormat->image_channel_order) {
            return &format;
        }
    }
    return nullptr;
}

size_t Image::getRowPitchForImageFromBuffer(cl_mem_flags flags, const cl_image_format *imageFormat, const cl_image_desc *imageDesc) {
    // Per the OpenCL spec, when image_row_pitch is 0 it is calculated as
    // image_width * size of element in bytes.
    if (imageDesc->mem_object == nullptr || imageDesc->image_row_pitch != 0) {
        return imageDesc->image_row_pitch;
    }
    auto surfaceFormat = getSurfaceFormatFromTable(flags, imageFormat);
    if (surfaceFormat == nullptr) {
        return imageDesc->image_row_pitch;
    }
    return imageDesc->image_width * surfaceFormat->surfaceFormat.imageElementSizeInBytes;
}

const ImageInfo &Image::getImgInfo() const {
    return this->getL0Object()->getImageInfo();
}

cl_image_desc Image::getClImageDesc() const {
    const auto &imgInfo = this->getImgInfo();
    const auto imageType = imgInfo.imgDesc.imageType;
    auto getBaseMipLevelDimension = [&imgInfo](size_t dimension) {
        if ((dimension == 0) || (imgInfo.baseMipLevel == 0)) {
            return dimension;
        }
        return std::max(dimension >> imgInfo.baseMipLevel, static_cast<size_t>(1));
    };

    cl_image_desc clImageDesc{};
    clImageDesc.image_type = toClObjectType(imageType);
    clImageDesc.image_width = getBaseMipLevelDimension(imgInfo.imgDesc.imageWidth);
    clImageDesc.image_height = getBaseMipLevelDimension(imgInfo.imgDesc.imageHeight * !((imageType == ImageType::image1D) ||
                                                                                        (imageType == ImageType::image1DArray) ||
                                                                                        (imageType == ImageType::image1DBuffer)));
    clImageDesc.image_depth = getBaseMipLevelDimension(imgInfo.imgDesc.imageDepth * (imageType == ImageType::image3D));
    clImageDesc.image_array_size = imgInfo.imgDesc.imageArraySize * ((imageType == ImageType::image1DArray) ||
                                                                     (imageType == ImageType::image2DArray));
    clImageDesc.num_mip_levels = static_cast<cl_uint>(imgInfo.imgDesc.numMipLevels);
    clImageDesc.num_samples = static_cast<cl_uint>(imgInfo.imgDesc.numSamples);
    if (clImageDesc.num_samples > 1) {
        clImageDesc.image_row_pitch = imgInfo.imgDesc.imageWidth * imgInfo.surfaceFormat->imageElementSizeInBytes * clImageDesc.num_samples;
    } else {
        clImageDesc.image_row_pitch = this->getHostRowPitch(imgInfo);
    }
    clImageDesc.image_slice_pitch = this->getHostSlicePitch(imgInfo);
    clImageDesc.mem_object = static_cast<cl_mem>(this->associatedMemObject);
    return clImageDesc;
}

cl_int Image::getImageInfo(cl_image_info paramName,
                           size_t paramValueSize,
                           void *paramValue,
                           size_t *paramValueSizeRet) {
    cl_int retVal = CL_SUCCESS;
    size_t srcParamSize = GetInfo::invalidSourceSize;
    void *srcParam = nullptr;

    auto clImageDesc = this->getClImageDesc();
    size_t elementSize = this->getImgInfo().surfaceFormat->imageElementSizeInBytes;
    std::vector<ze_image_handle_t> l0Handles{};

    switch (paramName) {
    case CL_IMAGE_FORMAT:
        srcParamSize = sizeof(cl_image_format);
        srcParam = &originalFormat;
        break;

    case CL_IMAGE_ELEMENT_SIZE:
        srcParamSize = sizeof(size_t);
        srcParam = &elementSize;
        break;

    case CL_IMAGE_ROW_PITCH:
        srcParamSize = sizeof(size_t);
        srcParam = &clImageDesc.image_row_pitch;
        break;

    case CL_IMAGE_SLICE_PITCH:
        srcParamSize = sizeof(size_t);
        srcParam = &clImageDesc.image_slice_pitch;
        break;

    case CL_IMAGE_WIDTH:
        srcParamSize = sizeof(size_t);
        srcParam = &clImageDesc.image_width;
        break;

    case CL_IMAGE_HEIGHT:
        srcParamSize = sizeof(size_t);
        srcParam = &clImageDesc.image_height;
        break;

    case CL_IMAGE_DEPTH:
        srcParamSize = sizeof(size_t);
        srcParam = &clImageDesc.image_depth;
        break;

    case CL_IMAGE_ARRAY_SIZE:
        srcParamSize = sizeof(size_t);
        srcParam = &clImageDesc.image_array_size;
        break;

    case CL_IMAGE_BUFFER:
        srcParamSize = sizeof(cl_mem);
        srcParam = &clImageDesc.mem_object;
        break;

    case CL_IMAGE_NUM_MIP_LEVELS:
        srcParamSize = sizeof(cl_uint);
        srcParam = &clImageDesc.num_mip_levels;
        break;

    case CL_IMAGE_NUM_SAMPLES:
        srcParamSize = sizeof(cl_uint);
        srcParam = &clImageDesc.num_samples;
        break;

    case CL_IMAGE_L0_HANDLE_INTEL:
        l0Handles = this->getL0Handles();
        srcParamSize = l0Handles.size() * sizeof(ze_image_handle_t);
        srcParam = l0Handles.data();
        break;

    default:
        getOsSpecificImageInfo(paramName, &srcParamSize, &srcParam);
        break;
    }

    auto getInfoStatus = GetInfo::getInfo(paramValue, paramValueSize, srcParam, srcParamSize);
    retVal = changeGetInfoStatusToCLResultType(getInfoStatus);
    GetInfo::setParamValueReturnSize(paramValueSizeRet, srcParamSize, getInfoStatus);

    return retVal;
}

size_t Image::calculateTotalSizeForImage(const std::array<size_t, 3> &sizes) const {
    const auto &imgInfo = this->getImgInfo();
    return calculateHostPtrOffsetInMipLevel(imgInfo, sizes, {0u, imgInfo.rowPitch, imgInfo.slicePitch});
}

cl_mem_object_type Image::getClObjectType() const {
    return toClObjectType(this->getImgInfo().imgDesc.imageType);
}

size_t Image::getApiSize() const {
    const auto &imgDesc = this->getImgInfo().imgDesc;
    return this->calculateTotalSizeForImage({imgDesc.imageWidth, imgDesc.imageHeight, imgDesc.imageDepth});
}

size_t Image::calculateHostPtrSizeForImage(const std::array<size_t, 3> &sizes, const MipLevelHostLayout &layout) const {
    return calculateHostPtrSizeInMipLevel(this->getImgInfo(), sizes, layout);
}

size_t Image::calculateHostPtrOffsetForImage(const std::array<size_t, 3> &origin, const MipLevelHostLayout &layout) const {
    return layout.offset + calculateHostPtrOffsetInMipLevel(this->getImgInfo(), origin, layout);
}

MipLevelHostLayout Image::getMipLevelHostLayout(uint32_t mipLevel) const {
    const auto &imgInfo = this->getImgInfo();
    const auto elementSize = imgInfo.surfaceFormat->imageElementSizeInBytes;
    MipLevelHostLayout layout{0u, this->getHostRowPitch(imgInfo), this->getHostSlicePitch(imgInfo)};
    auto levelSizes = getMipLevelHostSizes(imgInfo.imgDesc, 0u);

    for (uint32_t level = 1; level <= mipLevel; level++) {
        layout.offset += calculateHostPtrSizeInMipLevel(imgInfo, levelSizes, layout);

        levelSizes = getMipLevelHostSizes(imgInfo.imgDesc, level);
        layout.rowPitch = levelSizes[0] * elementSize;
        switch (imgInfo.imgDesc.imageType) {
        case ImageType::image1DArray:
            layout.slicePitch = layout.rowPitch;
            break;
        case ImageType::image2DArray:
        case ImageType::image3D:
            layout.slicePitch = layout.rowPitch * levelSizes[1];
            break;
        default:
            layout.slicePitch = 0u;
            break;
        }
    }
    return layout;
}

size_t Image::getHostRowPitch(const ImageInfo &imgInfo) const {
    if (this->hostPtrRowPitch != 0) {
        return this->hostPtrRowPitch;
    }
    return imgInfo.imgDesc.imageWidth * imgInfo.surfaceFormat->imageElementSizeInBytes;
}

size_t Image::getHostSlicePitch(const ImageInfo &imgInfo) const {
    switch (imgInfo.imgDesc.imageType) {
    case ImageType::image1DArray:
        return this->hostPtrSlicePitch != 0 ? this->hostPtrSlicePitch : this->getHostRowPitch(imgInfo);
    case ImageType::image2DArray:
    case ImageType::image3D:
        return this->hostPtrSlicePitch != 0 ? this->hostPtrSlicePitch : this->getHostRowPitch(imgInfo) * imgInfo.imgDesc.imageHeight;
    default:
        return 0u;
    }
}

size_t Image::getHostptrSize() const {
    const auto &imgInfo = this->getImgInfo();
    const uint32_t lastMipLevel = std::max(imgInfo.imgDesc.numMipLevels, 1u) - 1u;
    const auto lastMipLevelLayout = this->getMipLevelHostLayout(lastMipLevel);
    return lastMipLevelLayout.offset + calculateHostPtrSizeInMipLevel(imgInfo, getMipLevelHostSizes(imgInfo.imgDesc, lastMipLevel), lastMipLevelLayout);
}

bool Image::isCompressionEnabled() {
    return false;
}

GraphicsAllocation *Image::getGraphicsAllocation(uint32_t rootDeviceIndex) { return static_cast<GraphicsAllocation *>(getL0Object(rootDeviceIndex)->getAllocation()); };

L0::ImageImp *Image::getL0Object() const {
    return static_cast<L0::ImageImp *>(L0::Image::fromHandle(this->imageHandle));
}

L0::ImageImp *Image::getL0Object(uint32_t rootDeviceIndex) const {
    return static_cast<L0::ImageImp *>(L0::Image::fromHandle(this->getL0Handle(rootDeviceIndex)));
}

std::vector<ze_image_handle_t> Image::getL0Handles() const {
    const auto &rootDeviceIndices = this->context->getRootDeviceIndices();
    std::vector<ze_image_handle_t> handles{};
    handles.reserve(rootDeviceIndices.size());
    for (const auto &rootDeviceIndex : rootDeviceIndices) {
        handles.push_back(this->getL0Handle(rootDeviceIndex));
    }
    return handles;
}

void Image::migrateMultiDeviceImageTo(ze_command_list_handle_t cmdList, uint32_t targetRootDeviceIndex, bool outOfOrder,
                                      uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    if (this->currentOwnerRootDeviceIndex == targetRootDeviceIndex) {
        return;
    }

    auto ownerHandle = this->getL0Handle(this->currentOwnerRootDeviceIndex);
    auto targetHandle = this->getL0Handle(targetRootDeviceIndex);
    if (ownerHandle == targetHandle) {
        return;
    }

    auto ret = zeCommandListAppendImageCopy(cmdList, targetHandle, ownerHandle, nullptr, numWaitEvents, phWaitEvents);
    if (ret != ZE_RESULT_SUCCESS) {
        return;
    }

    if (outOfOrder) {
        zeCommandListAppendBarrier(cmdList, nullptr, 0, nullptr);
    }

    this->currentOwnerRootDeviceIndex = targetRootDeviceIndex;
}

static void packFillColor(const ImageInfo &imgInfo, const cl_image_format &originalFormat, const void *fillColor, uint8_t (&packedFillColor)[16]) {
    int32_t convertedFillColor[4] = {0};
    convertFillColor(fillColor, convertedFillColor, originalFormat, redescribeFillColor(imgInfo));

    auto numChannels = imgInfo.surfaceFormat->numChannels;
    auto perChannelSize = imgInfo.surfaceFormat->perChannelSizeInBytes;
    for (uint32_t ch = 0; ch < numChannels; ch++) {
        memcpy(&packedFillColor[ch * perChannelSize], &convertedFillColor[ch], perChannelSize);
    }
}

ze_result_t Image::appendFill(ze_command_list_handle_t cmdList, ClDevice *device, const void *fillColor, const size_t *origin, const size_t *region,
                              ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    const auto rootDeviceIndex = device->getRootDeviceIndex();

    if (this->getClObjectType() == CL_MEM_OBJECT_IMAGE1D_BUFFER) {
        auto l0ImageImp = this->getL0Object(rootDeviceIndex);
        const auto &imgInfo = l0ImageImp->getImageInfo();

        uint8_t packedFillColor[16] = {0};
        packFillColor(imgInfo, this->getOriginalFormat(), fillColor, packedFillColor);

        auto elementSize = imgInfo.surfaceFormat->imageElementSizeInBytes;
        auto dstPtr = reinterpret_cast<void *>(l0ImageImp->getAllocation()->getGpuAddress() + imgInfo.offset + origin[0] * elementSize);
        auto fillSize = region[0] * elementSize;

        if (l0ImageImp->isImageFromBuffer()) {
            return zeCommandListAppendMemoryFill(cmdList, dstPtr, packedFillColor, elementSize, fillSize, hSignalEvent, numWaitEvents, phWaitEvents);
        }
        L0::CmdListMemoryCopyParams memoryCopyParams{};
        memoryCopyParams.dstAllocInfo.explicitAlloc = l0ImageImp->getAllocation();
        return L0::CommandList::fromHandle(cmdList)->appendMemoryFill(dstPtr, packedFillColor, elementSize, fillSize, hSignalEvent,
                                                                      numWaitEvents, phWaitEvents, memoryCopyParams);
    }

    auto fillRegion = createZeImageRegionWithMipLevel(this, origin, region);
    return appendFillWithBuiltin(cmdList, device->getL0Object(), this->getL0Handle(rootDeviceIndex), this->getOriginalFormat(), fillColor, fillRegion, fillRegion.mipLevel,
                                 hSignalEvent, numWaitEvents, phWaitEvents);
}

ze_result_t Image::appendFillWithBuiltin(ze_command_list_handle_t cmdList, L0::Device *l0Device, ze_image_handle_t l0Image, const cl_image_format &originalFormat,
                                         const void *fillColor, const ze_image_region_t &fillRegion, uint32_t mipLevel,
                                         ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
    uint8_t packedFillColor[16] = {0};
    packFillColor(L0::Image::fromHandle(l0Image)->getImageInfo(), originalFormat, fillColor, packedFillColor);

    auto builtInMode = l0Device->getCompilerProductHelper().getDefaultBuiltInAddressingMode(
        NEO::ApiSpecificConfig::getBindlessMode(*l0Device->getNEODevice()));

    auto lock = l0Device->getBuiltinFunctionsLib()->obtainUniqueOwnership();
    auto *builtinKernel = l0Device->getBuiltinFunctionsLib()->getImageFunction(L0::ImageBuiltIn::fillImage3d, builtInMode);

    builtinKernel->setArgRedescribedImage(0u, l0Image, false, mipLevel);
    builtinKernel->setArgumentValue(1u, sizeof(packedFillColor), packedFillColor);

    uint32_t dstOffset[] = {fillRegion.originX, fillRegion.originY, fillRegion.originZ, 0u};
    builtinKernel->setArgumentValue(2u, sizeof(dstOffset), dstOffset);

    const uint32_t regionX = fillRegion.width;
    const uint32_t regionY = std::max(fillRegion.height, 1u);
    const uint32_t regionZ = std::max(fillRegion.depth, 1u);

    uint32_t groupSizeX = regionX;
    uint32_t groupSizeY = regionY;
    uint32_t groupSizeZ = regionZ;

    builtinKernel->suggestGroupSize(groupSizeX, groupSizeY, groupSizeZ, &groupSizeX, &groupSizeY, &groupSizeZ);
    builtinKernel->setGroupSize(groupSizeX, groupSizeY, groupSizeZ);

    ze_group_count_t groupCount{regionX / groupSizeX, regionY / groupSizeY, regionZ / groupSizeZ};

    return zeCommandListAppendLaunchKernel(cmdList, builtinKernel->toHandle(), &groupCount, hSignalEvent, numWaitEvents, phWaitEvents);
}

} // namespace LEO
} // namespace NEO
