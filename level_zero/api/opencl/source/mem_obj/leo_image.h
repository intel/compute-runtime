/*
 * Copyright (C) 2026 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once
#include "level_zero/api/opencl/source/mem_obj/leo_mem_obj.h"

#include <array>
#include <map>
#include <vector>

namespace L0 {
struct Device;
struct ImageImp;
} // namespace L0

namespace NEO {
struct ImageInfo;

namespace LEO {

class ClDevice;
struct ClSurfaceFormatInfo;

struct MipLevelHostLayout {
    size_t offset = 0;
    size_t rowPitch = 0;
    size_t slicePitch = 0;
};

class Image : public MemObj {
  public:
    constexpr static cl_ulong maskMagic = 0xFFFFFFFFFFFFFFFFLL;
    constexpr static cl_ulong objectMagic = MemObj::objectMagic | 0x01;

    Image(Context *context, MemoryProperties &properties, cl_mem_flags flags, ze_image_handle_t imageHandle, void *cpuPtr, ze_image_handle_t baseImageHandle, bool externalHandle, cl_image_format originalFormat, cl_mem memObject);
    Image() = delete;
    ~Image() override;

    static ze_image_type_t clToL0ImageType(cl_mem_object_type clType);
    static void clToL0ImageFormat(ze_image_format_t &l0Format, cl_channel_order clChannelOrder, cl_channel_type clChannelType);
    static bool isSRGB(cl_channel_order clChannelOrder);
    static const ClSurfaceFormatInfo *getSurfaceFormatFromTable(cl_mem_flags flags, const cl_image_format *imageFormat);
    static size_t getRowPitchForImageFromBuffer(cl_mem_flags flags, const cl_image_format *imageFormat, const cl_image_desc *imageDesc);

    cl_int getImageInfo(cl_image_info paramName,
                        size_t paramValueSize,
                        void *paramValue,
                        size_t *paramValueSizeRet);
    cl_image_desc getClImageDesc() const;

    size_t calculateTotalSizeForImage(const std::array<size_t, 3> &sizes) const;
    size_t calculateHostPtrSizeForImage(const std::array<size_t, 3> &sizes, const MipLevelHostLayout &layout) const;
    size_t calculateHostPtrOffsetForImage(const std::array<size_t, 3> &origin, const MipLevelHostLayout &layout) const;
    MipLevelHostLayout getMipLevelHostLayout(uint32_t mipLevel) const;

    void getOsSpecificImageInfo(const cl_mem_info &paramName, size_t *srcParamSize, void **srcParam);

    cl_mem_object_type getClObjectType() const final;
    size_t getApiSize() const final;
    size_t getHostptrSize() const;
    bool isCompressionEnabled() final;
    GraphicsAllocation *getGraphicsAllocation(uint32_t rootDeviceIndex) final;

    ze_image_handle_t getL0Handle() const { return this->imageHandle; }
    ze_image_handle_t getL0Handle(uint32_t rootDeviceIndex) const {
        auto it = this->perDeviceImageHandles.find(rootDeviceIndex);
        return it == this->perDeviceImageHandles.end() ? this->imageHandle : it->second;
    }
    void addPerDeviceHandle(uint32_t rootDeviceIndex, ze_image_handle_t handle) { this->perDeviceImageHandles[rootDeviceIndex] = handle; }
    std::vector<ze_image_handle_t> getL0Handles() const;
    L0::ImageImp *getL0Object() const;
    L0::ImageImp *getL0Object(uint32_t rootDeviceIndex) const;
    cl_image_format getOriginalFormat() const { return this->originalFormat; }

    bool isMultiDevice() const { return !this->perDeviceImageHandles.empty(); }
    void setOwnerRootDeviceIndex(uint32_t rootDeviceIndex) { this->currentOwnerRootDeviceIndex = rootDeviceIndex; }
    void migrateTo(ze_command_list_handle_t cmdList, uint32_t targetRootDeviceIndex, bool outOfOrder,
                   uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents) {
        if (this->perDeviceImageHandles.empty() || this->associatedMemObject != nullptr) {
            return;
        }
        this->migrateMultiDeviceImageTo(cmdList, targetRootDeviceIndex, outOfOrder, numWaitEvents, phWaitEvents);
    }
    ze_result_t appendFill(ze_command_list_handle_t cmdList, ClDevice *device, const void *fillColor, const size_t *origin, const size_t *region,
                           ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);
    static ze_result_t appendFillWithBuiltin(ze_command_list_handle_t cmdList, L0::Device *l0Device, ze_image_handle_t l0Image, const cl_image_format &originalFormat,
                                             const void *fillColor, const ze_image_region_t &fillRegion, uint32_t mipLevel,
                                             ze_event_handle_t hSignalEvent, uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);

    size_t getHostPtrRowPitch() const { return hostPtrRowPitch; }
    size_t getHostPtrSlicePitch() const { return hostPtrSlicePitch; }
    void setHostPtrRowPitch(size_t pitch) { hostPtrRowPitch = pitch; }
    void setHostPtrSlicePitch(size_t pitch) { hostPtrSlicePitch = pitch; }

  protected:
    const ImageInfo &getImgInfo() const;
    size_t getHostRowPitch(const ImageInfo &imgInfo) const;
    size_t getHostSlicePitch(const ImageInfo &imgInfo) const;
    void migrateMultiDeviceImageTo(ze_command_list_handle_t cmdList, uint32_t targetRootDeviceIndex, bool outOfOrder,
                                   uint32_t numWaitEvents, ze_event_handle_t *phWaitEvents);

    cl_uint mediaPlane = 0;
    ze_image_handle_t imageHandle = nullptr;
    std::map<uint32_t, ze_image_handle_t> perDeviceImageHandles{};
    uint32_t currentOwnerRootDeviceIndex = 0;
    ze_image_handle_t baseImageHandle = nullptr;
    cl_image_format originalFormat = {};
    size_t hostPtrRowPitch = 0;
    size_t hostPtrSlicePitch = 0;
};

} // namespace LEO
} // namespace NEO
